/**
 * @file test_runtime.cpp
 * @brief Testes do ::roda::Runtime (Fase 3) com dispositivos falsos (atraso e falhas programadas)
 * e, no fim, com os dispositivos reais do registro.
 * @details Cada caso protege uma regra de D-008: atribuição explícita, fila compartilhada que dá
 * mais trabalho ao mais rápido, dispositivo perdido sai do runtime, nova tentativa em outro,
 * tarefa impossível falha na hora, cancelamento e exceção dentro da tarefa.
 */
#include "check.hpp"
#include "fault_backend.hpp"
#include "roda/log.hpp"
#include "roda/runtime.hpp"

#include <chrono>
#include <cstring>
#include <future>
#include <span>
#include <stdexcept>
#include <vector>

using roda_test::FaultBackend;
using roda_test::FaultSpec;

namespace {

/**
 * @brief Tarefa de teste: saxpy de n floats com conferência.
 * @param n Elementos.
 * @return A função da tarefa; mismatch vira ::roda::Errc::internal.
 */
roda::TaskFn saxpy_task(std::size_t n) {
    return [n](roda::Device &d) -> roda::Status {
        std::vector<float> x(n), y(n), out(n);
        for (std::size_t i = 0; i < n; ++i) {
            x[i] = static_cast<float>(i);
            y[i] = 1.0f;
        }
        auto bx = d.create_buffer(n * 4);
        if (!bx.is_ok())
            return bx.status();
        auto by = d.create_buffer(n * 4);
        if (!by.is_ok())
            return by.status();
        if (auto s = d.write(*bx.value(), 0, std::as_bytes(std::span(x))); !s.is_ok())
            return s;
        if (auto s = d.write(*by.value(), 0, std::as_bytes(std::span(y))); !s.is_ok())
            return s;
        if (auto s = d.saxpy(2.0f, *bx.value(), *by.value(), n); !s.is_ok())
            return s;
        if (auto s = d.read(*by.value(), 0, std::as_writable_bytes(std::span(out))); !s.is_ok())
            return s;
        for (std::size_t i = 0; i < n; ++i)
            if (out[i] != 2.0f * x[i] + 1.0f)
                return roda::Status(roda::Errc::internal, "resultado errado");
        return roda::Status::ok();
    };
}

/** @brief Registro só com os dispositivos falsos dados. @param specs Comportamentos. @return Registro com probe. */
roda::Registry fake_registry(std::vector<FaultSpec> specs) {
    roda::Registry reg;
    reg.add(std::make_unique<FaultBackend>(std::move(specs)));
    reg.probe();
    return reg;
}

/** @brief Métricas de um id. @param rt Runtime. @param id Id. @return Cópia das métricas. */
roda::DeviceMetrics metrics_of(const roda::Runtime &rt, const std::string &id) {
    for (auto &m : rt.metrics())
        if (m.id == id)
            return m;
    return {};
}

/** @brief Dispositivo explícito roda lá; id inexistente falha na hora. */
void test_explicit() {
    auto reg = fake_registry({{}, {}});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:1");
    auto r = rt.submit(saxpy_task(100), o).get();
    CHECK_OK(r.status);
    CHECK(r.device_id == "fault:1");
    CHECK(r.tried.size() == 1);
    o.placement = roda::Placement::on("fault:9");
    CHECK_ERRC(rt.submit(saxpy_task(1), o).get().status, roda::Errc::invalid_argument);
    CHECK_ERRC(rt.submit(nullptr).get().status, roda::Errc::invalid_argument);
    roda::TaskOptions bad;
    bad.max_attempts = 0;
    CHECK_ERRC(rt.submit(saxpy_task(1), bad).get().status, roda::Errc::invalid_argument);
}

/** @brief Fila compartilhada: o dispositivo 10× mais rápido faz a maior parte das tarefas. */
void test_shared_queue_balances() {
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 20;
    FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 2;
    auto reg = fake_registry({slow, fast});
    roda::Runtime rt(reg);
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 40; ++i)
        futs.push_back(rt.submit(saxpy_task(64)));
    int ok = 0;
    for (auto &f : futs)
        ok += f.get().status.is_ok() ? 1 : 0;
    CHECK(ok == 40);
    const auto ms = metrics_of(rt, "fault:0");
    const auto mf = metrics_of(rt, "fault:1");
    CHECK(ms.tasks_ok + mf.tasks_ok == 40);
    // Com 20 ms contra 2 ms, o rápido deveria fazer ~36; exige só a maioria para não ser frágil.
    CHECK(mf.tasks_ok >= 25);
    CHECK(ms.tasks_ok >= 1); // o lento também trabalha (é uma fila compartilhada, não "o melhor só")
}

/** @brief device_lost: o dispositivo sai, a tarefa vai para o outro, a fila explícita dele falha. */
void test_device_lost_retry() {
    FaultSpec dying;
    dying.name = "dying";
    dying.fail_after = 0; // a primeira operação já perde a placa
    dying.delay_ms = 0;
    FaultSpec ok;
    ok.name = "ok";
    ok.delay_ms = 40;
    auto reg = fake_registry({dying, ok});
    roda::Runtime rt(reg);
    // Ocupa o "ok" com uma tarefa explícita: as da fila compartilhada começam pelo "dying".
    roda::TaskOptions on_ok;
    on_ok.placement = roda::Placement::on("fault:1");
    auto blocker = rt.submit(saxpy_task(8), on_ok);
    roda::TaskOptions retry;
    retry.max_attempts = 2;
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 6; ++i)
        futs.push_back(rt.submit(saxpy_task(32), retry));
    for (auto &f : futs) {
        auto r = f.get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:1");
    }
    auto m = metrics_of(rt, "fault:0");
    CHECK(!m.healthy);
    CHECK(m.failure.find("device_lost") != std::string::npos);
    CHECK(m.tasks_failed >= 1);
    CHECK_OK(blocker.get().status);
    // Depois disso: explícito no perdido falha na hora; sem nova tentativa, a tarefa não muda de lugar.
    roda::TaskOptions there;
    there.placement = roda::Placement::on("fault:0");
    CHECK_ERRC(rt.submit(saxpy_task(1), there).get().status, roda::Errc::device_lost);
}

/** @brief Sem nova tentativa, a falha chega ao chamador com o erro original. */
void test_no_retry_reports_error() {
    FaultSpec dying;
    dying.fail_after = 0;
    auto reg = fake_registry({dying});
    roda::Runtime rt(reg);
    auto r = rt.submit(saxpy_task(8)).get();
    CHECK_ERRC(r.status, roda::Errc::device_lost);
    CHECK(r.device_id == "fault:0");
    // Era o único: a próxima tarefa "qualquer um" não tem para onde ir.
    CHECK_ERRC(rt.submit(saxpy_task(8)).get().status, roda::Errc::not_supported);
}

/** @brief Memória: só entra onde cabe; acima de todos falha na hora; OOM em execução tenta outro. */
void test_memory_rules() {
    FaultSpec small;
    small.name = "small";
    small.budget = 1024;
    FaultSpec big;
    big.name = "big";
    big.budget = 1u << 20;
    big.delay_ms = 3;
    auto reg = fake_registry({small, big});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.memory_bytes = 8000; // 2 buffers de 1000 floats: não cabe no "small"
    for (int i = 0; i < 5; ++i) {
        auto r = rt.submit(saxpy_task(1000), o).get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:1");
    }
    o.memory_bytes = 2u << 20;
    CHECK_ERRC(rt.submit(saxpy_task(1), o).get().status, roda::Errc::not_supported);

    // Memória livre, não só o orçamento total: um buffer de fora ocupa o "big"; a tarefa que cabe
    // no total dele mas não no livre vai para onde cabe agora.
    {
        FaultSpec a, b;
        a.budget = 10000;
        b.budget = 10000;
        b.delay_ms = 1;
        auto reg3 = fake_registry({a, b});
        auto hold = reg3.find("fault:0")->create_buffer(6000);
        CHECK_OK(hold);
        roda::Runtime rt3(reg3);
        roda::TaskOptions o3;
        o3.memory_bytes = 8000;
        for (int i = 0; i < 3; ++i)
            CHECK(rt3.submit(saxpy_task(1000), o3).get().device_id == "fault:1");
    }

    // Estimativa errada (diz 0): roda no small, dá out_of_memory, e a segunda tentativa vai ao big.
    FaultSpec s2 = small;
    FaultSpec b2 = big;
    b2.delay_ms = 50; // garante que a primeira tentativa pegue o small
    auto reg2 = fake_registry({s2, b2});
    roda::Runtime rt2(reg2);
    roda::TaskOptions retry;
    retry.max_attempts = 2;
    roda::TaskOptions on_big;
    on_big.placement = roda::Placement::on("fault:1");
    auto blocker = rt2.submit(saxpy_task(8), on_big);
    auto r = rt2.submit(saxpy_task(1000), retry).get();
    CHECK_OK(r.status);
    CHECK(r.tried.size() == 2 && r.tried[0] == "fault:0" && r.device_id == "fault:1");
    CHECK(metrics_of(rt2, "fault:0").healthy); // OOM não tira o dispositivo
    CHECK_OK(blocker.get().status);
}

/** @brief allow_software = false não usa dispositivo por software. */
void test_software_filter() {
    FaultSpec sw;
    sw.is_software = true;
    FaultSpec hw;
    hw.delay_ms = 3;
    auto reg = fake_registry({sw, hw});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.allow_software = false;
    for (int i = 0; i < 5; ++i)
        CHECK(rt.submit(saxpy_task(16), o).get().device_id == "fault:1");
    auto reg2 = fake_registry({sw});
    roda::Runtime rt2(reg2);
    CHECK_ERRC(rt2.submit(saxpy_task(16), o).get().status, roda::Errc::not_supported);
}

/** @brief cancel_pending cancela o que não começou; o que já roda termina. */
void test_cancel() {
    FaultSpec s;
    s.delay_ms = 30;
    auto reg = fake_registry({s});
    roda::Runtime rt(reg);
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 5; ++i)
        futs.push_back(rt.submit(saxpy_task(8)));
    // Espera a primeira tarefa começar (a primeira operação dela é contada no dispositivo).
    auto *dev = dynamic_cast<roda_test::FaultDevice *>(reg.find("fault:0"));
    while (dev && dev->ops.load() == 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const std::size_t n = rt.cancel_pending();
    int ok = 0, cancelled = 0;
    for (auto &f : futs) {
        auto r = f.get();
        ok += r.status.is_ok();
        cancelled += r.status.code() == roda::Errc::cancelled;
    }
    CHECK(n == 4 && ok == 1 && cancelled == 4);
    rt.wait_idle();
}

/** @brief Exceção dentro da tarefa vira internal e a thread continua. */
void test_exception() {
    auto reg = fake_registry({{}});
    roda::Runtime rt(reg);
    auto r = rt.submit([](roda::Device &) -> roda::Status { throw std::runtime_error("boom"); }).get();
    CHECK_ERRC(r.status, roda::Errc::internal);
    CHECK(r.status.message().find("boom") != std::string::npos);
    CHECK_OK(rt.submit(saxpy_task(4)).get().status);
}

/**
 * @brief Espera uma tarefa terminar; se não terminar no prazo, cancela o que estiver pendente.
 * @details Um bug de política pode deixar a tarefa parada para sempre; sem isto, o destrutor do runtime
 *          (que espera tudo terminar) travaria o teste em vez de ele falhar com uma mensagem.
 * @param rt Runtime. @param fut Futuro da tarefa. @param ms Prazo em ms. @return true se terminou no prazo.
 */
bool done_or_cancel(roda::Runtime &rt, std::future<roda::TaskResult> &fut, int ms) {
    if (fut.wait_for(std::chrono::milliseconds(ms)) == std::future_status::ready)
        return true;
    rt.cancel_pending();
    return false;
}

/**
 * @brief A cauda de D-008 e a política `cost_aware` (D-014), de forma determinística.
 * @details Dois dispositivos, o 0 lento (40 ms por saxpy) e o 1 rápido (2 ms). O rápido é segurado por uma
 *          tarefa explícita presa num portão (sem `sleep` para ordenar nada), e o lento fica livre. Com
 *          `pull` o lento pega a tarefa compartilhada na hora (a cauda); com `cost_aware`, depois de os dois
 *          terem média, o lento a deixa para o rápido, que a pega quando o portão abre.
 * @param policy Política. @param warm true faz uma tarefa em cada dispositivo antes (dá a média a cada um).
 * @param expect_slow true se o esperado é o lento rodar a tarefa.
 */
void run_tail(roda::SchedPolicy policy, bool warm, bool expect_slow) {
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 40;
    FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 2;
    auto reg = fake_registry({slow, fast});
    roda::RuntimeOptions ro;
    ro.policy = policy;
    roda::Runtime rt(reg, ro);
    if (warm) {
        for (const char *id : {"fault:0", "fault:1"}) {
            roda::TaskOptions o;
            o.placement = roda::Placement::on(id);
            CHECK_OK(rt.submit(saxpy_task(64), o).get().status);
        }
    }
    // Segura o rápido numa tarefa explícita presa no portão; só segue depois de ela ter começado.
    std::promise<void> started, gate;
    auto gate_f = gate.get_future().share();
    roda::TaskOptions hold;
    hold.placement = roda::Placement::on("fault:1");
    auto held = rt.submit(
        [&started, gate_f](roda::Device &) -> roda::Status {
            started.set_value();
            gate_f.wait();
            // Falha de propósito: uma falha não entra na média do dispositivo. Se esta tarefa, presa por
            // centenas de ms, contasse, a média do rápido subiria e o lento deixaria de adiar (a média
            // assume tarefas de tamanho parecido; é limite documentado).
            return roda::Status(roda::Errc::invalid_argument, "tarefa de segurar");
        },
        hold);
    started.get_future().wait();
    auto fut = rt.submit(saxpy_task(64)); // a tarefa compartilhada
    if (expect_slow) {
        // O lento está livre e pega na hora: termina em ~40 ms mesmo com o rápido preso.
        CHECK(done_or_cancel(rt, fut, 5000));
        gate.set_value();
        auto r = fut.get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:0");
    } else {
        // O lento a deixa para o rápido: com o rápido preso, nada pode concluí-la, então nunca fica pronta.
        CHECK(fut.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout);
        gate.set_value();
        const bool finished = done_or_cancel(rt, fut, 5000);
        CHECK(finished);
        auto r = fut.get();
        if (finished) {
            CHECK_OK(r.status);
            CHECK(r.device_id == "fault:1");
        }
    }
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief `pull` deixa o lento pegar a última tarefa; `cost_aware` não, mas só com dado; sem dado, puxa. */
void test_cost_aware_tail() {
    run_tail(roda::SchedPolicy::pull, true, true);        // a cauda de D-008, reproduzida
    run_tail(roda::SchedPolicy::cost_aware, true, false); // evitada
    run_tail(roda::SchedPolicy::cost_aware, false, true); // sem média de ninguém: puxa como sempre
}

/**
 * @brief `cost_aware` não adia para quem não consegue começar: espera eterna seria pior que a cauda.
 * @details O rápido está parado, mas outro consumidor (um buffer alocado fora do runtime) ocupa quase todo o
 *          orçamento dele, então a tarefa não cabe ali agora. O lento tem de pegá-la. Se a política adiasse
 *          para o rápido, a tarefa ficaria parada para sempre; o teste libera o buffer para não travar.
 */
void test_cost_aware_memory_guard() {
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 40;
    FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 2;
    auto reg = fake_registry({slow, fast});
    roda::RuntimeOptions ro;
    ro.policy = roda::SchedPolicy::cost_aware;
    roda::Runtime rt(reg, ro);
    for (const char *id : {"fault:0", "fault:1"}) { // dá a média a cada um
        roda::TaskOptions o;
        o.placement = roda::Placement::on(id);
        CHECK_OK(rt.submit(saxpy_task(64), o).get().status);
    }
    auto ext = reg.find("fault:1")->create_buffer(900000); // 900000 de 1048576: sobram ~148 KB no rápido
    CHECK(ext.is_ok());
    roda::TaskOptions big;
    big.memory_bytes = 500000; // cabe no orçamento total dos dois, mas não na sobra do rápido agora
    auto fut = rt.submit(saxpy_task(64), big);
    const bool ready = done_or_cancel(rt, fut, 5000);
    CHECK(ready);
    ext = roda::Result<std::unique_ptr<roda::Buffer>>(roda::Status(roda::Errc::internal, "liberado")); // libera a memória
    auto r = fut.get();
    if (ready) {
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:0");
    }
}

/** @brief Com `cost_aware` nenhuma tarefa se perde: 30 tarefas terminam todas, nos dois dispositivos. */
void test_cost_aware_completes() {
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 10;
    FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 1;
    auto reg = fake_registry({slow, fast});
    roda::RuntimeOptions ro;
    ro.policy = roda::SchedPolicy::cost_aware;
    roda::Runtime rt(reg, ro);
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 30; ++i)
        futs.push_back(rt.submit(saxpy_task(64)));
    int ok = 0;
    for (auto &f : futs) {
        done_or_cancel(rt, f, 10000); // uma política que adia sempre pararia tudo: cancela e a conta abaixo falha
        ok += f.get().status.is_ok() ? 1 : 0;
    }
    CHECK(ok == 30);
    CHECK(metrics_of(rt, "fault:0").tasks_ok + metrics_of(rt, "fault:1").tasks_ok == 30);
}

/** @brief `exclude`: o dispositivo excluído nunca recebe a tarefa compartilhada; todos excluídos falha na hora. */
void test_exclude() {
    FaultSpec fast;
    fast.name = "fast";
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 5;
    auto reg = fake_registry({fast, slow}); // sem exclusão, o rápido (fault:0) faria quase tudo
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.exclude = {"fault:0"};
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 12; ++i)
        futs.push_back(rt.submit(saxpy_task(16), o));
    for (auto &f : futs) {
        auto r = f.get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:1");
    }
    CHECK(metrics_of(rt, "fault:0").tasks_ok == 0);
    o.exclude = {"fault:0", "fault:1"};
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::not_supported);
}

/** @brief Capacidades: tarefa que precisa do gemm só vai a quem o anuncia; ninguém anuncia = falha na hora. */
void test_needs_ops() {
    FaultSpec fast; // o rápido NÃO anuncia gemm: sem o filtro, ele pegaria quase tudo
    fast.name = "fast";
    FaultSpec able;
    able.name = "able";
    able.delay_ms = 5;
    able.has_gemm = true;
    auto reg = fake_registry({fast, able});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.needs_gemm = true;
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 12; ++i)
        futs.push_back(rt.submit(saxpy_task(16), o));
    for (auto &f : futs) {
        auto r = f.get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:1");
    }
    CHECK(metrics_of(rt, "fault:0").tasks_ok == 0);
    roda::TaskOptions none;
    none.needs_reduce_sum = true; // nenhum dispositivo falso anuncia reduce_sum
    CHECK_ERRC(rt.submit(saxpy_task(16), none).get().status, roda::Errc::not_supported);
}

/** @brief Os dispositivos reais (cpu:0, vulkan:N): tarefas independentes pela fila compartilhada. */
void test_real_devices() {
    roda::Registry reg = roda::Registry::with_default_backends();
    reg.probe();
    roda::Runtime rt(reg);
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < 24; ++i)
        futs.push_back(rt.submit(saxpy_task(4096)));
    for (auto &f : futs)
        CHECK_OK(f.get().status);
    uint64_t total = 0;
    for (auto &m : rt.metrics()) {
        total += m.tasks_ok;
        std::printf("  %s: %llu tarefas, %.1f ms ocupado\n", m.id.c_str(), static_cast<unsigned long long>(m.tasks_ok),
                    m.busy_ms);
    }
    CHECK(total == 24);
}

} // namespace

int main() {
    roda::log_set_level(roda::LogLevel::error); // os avisos de falha programada são esperados
    test_explicit();
    test_shared_queue_balances();
    test_device_lost_retry();
    test_no_retry_reports_error();
    test_memory_rules();
    test_software_filter();
    test_cancel();
    test_exception();
    test_cost_aware_tail();
    test_cost_aware_completes();
    test_cost_aware_memory_guard();
    test_exclude();
    test_needs_ops();
    test_real_devices();
    return roda_test::finish("runtime");
}
