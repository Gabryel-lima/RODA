/**
 * @file test_runtime.cpp
 * @brief Testes do ::roda::Runtime (Fase 3) com dispositivos falsos (atraso e falhas programadas)
 * e, no fim, com os dispositivos reais do registro.
 * @details Cada caso protege uma regra de D-008: atribuição explícita, fila compartilhada que dá
 * mais trabalho ao mais rápido, dispositivo perdido sai do runtime, nova tentativa em outro,
 * tarefa impossível falha na hora, cancelamento e exceção dentro da tarefa.
 */
#include "check.hpp"
#include "cli.hpp"
#include "fault_backend.hpp"
#include "roda/log.hpp"
#include "roda/matmul.hpp"
#include "roda/runtime.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <thread>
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

/**
 * @brief `SchedPolicy::cost_aware` no `matmul` (pendência "política de fila para a cauda"): com um dispositivo rápido e um lento
 *        que **já têm média**, a cauda inteira vai ao rápido; o lento não pega nenhum bloco.
 * @details Sem ordenar nada por tempo: o aquecimento é determinístico (`only` manda todos os blocos a um dispositivo, e a chamada
 *          só volta com tudo pronto, então a média existe). A diferença é de duas ordens de grandeza (1 ms contra 150 ms por bloco),
 *          com folga para um runner lento (ASan/TSan): o rápido teria de levar mais de 75 ms por bloco para a decisão mudar.
 *          O `gemm` falso não calcula (só conta e espera), então o resultado de C não é conferido aqui: quem confere é a conformidade.
 */
void test_cost_aware_matmul_tail() {
    FaultSpec fast;
    fast.name = "fast";
    fast.budget = 4u << 20;
    fast.has_gemm = true;
    fast.gemm_delay_ms = 1;
    FaultSpec slow = fast;
    slow.name = "slow";
    slow.gemm_delay_ms = 150;
    constexpr std::size_t kDim = 256; // 256^3 = 2^24 multiplicações: o limite em que o matmul já corta (kMinSplitMacs)
    std::vector<float> a(kDim * kDim, 1.0f), b(kDim * kDim, 1.0f), c(kDim * kDim, 0.0f);
    auto run = [&](roda::Runtime &rt, const roda::Registry &reg, std::vector<std::string> only) {
        roda::MatmulOptions o;
        o.parts = 2;
        o.only = std::move(only);
        return roda::matmul(rt, reg, kDim, kDim, kDim, a, b, c, o);
    };
    // cost_aware: aquece o lento (2 blocos nele) e o rápido (2 blocos nele); depois a chamada livre manda os 2 blocos ao rápido.
    {
        auto reg = fake_registry({fast, slow});
        roda::RuntimeOptions ro;
        ro.policy = roda::SchedPolicy::cost_aware;
        roda::Runtime rt(reg, ro);
        CHECK_OK(run(rt, reg, {"fault:1"}).status());
        CHECK_OK(run(rt, reg, {"fault:0"}).status());
        CHECK(metrics_of(rt, "fault:1").tasks_ok == 2 && metrics_of(rt, "fault:0").tasks_ok == 2);
        CHECK_OK(run(rt, reg, {}).status());
        CHECK(metrics_of(rt, "fault:0").tasks_ok == 4); // os 2 blocos novos foram para o rápido
        CHECK(metrics_of(rt, "fault:1").tasks_ok == 2); // o lento não pegou nenhum
    }
    // o mesmo roteiro sem média de ninguém (nenhum aquecimento): cost_aware puxa como o pull (não afirma nada que não sabe).
    {
        auto reg = fake_registry({fast, slow});
        roda::RuntimeOptions ro;
        ro.policy = roda::SchedPolicy::cost_aware;
        roda::Runtime rt(reg, ro);
        CHECK_OK(run(rt, reg, {}).status());
        CHECK(metrics_of(rt, "fault:0").tasks_ok + metrics_of(rt, "fault:1").tasks_ok == 2); // os 2 blocos rodaram, sem travar
    }
}

/** @brief A decisão pura de `slow_devices`: quem passa de `ratio` vezes o mais rápido sai; sem comparação não exclui ninguém; lixo não conta. */
void test_slow_devices_pure() {
    using P = std::vector<std::pair<std::string, double>>;
    using V = std::vector<std::string>;
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", 20.0}}, 8.0) == V{"b"}));
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", 8.0}}, 8.0).empty()));      // exatamente 8x ainda recebe
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", 8.01}}, 8.0) == V{"b"}));
    CHECK((roda::slow_devices(P{{"a", 5.0}, {"b", 100.0}, {"c", 30.0}, {"d", 50.0}}, 8.0) == V{"b", "d"})); // o mínimo é 5: limite 40
    CHECK((roda::slow_devices(P{{"a", 3.0}}, 8.0).empty()));                 // um só: nada a comparar
    CHECK((roda::slow_devices(P{}, 8.0).empty()));
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", 20.0}}, 1.0).empty()));    // razão <= 1 não exclui
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", 20.0}}, 0.0).empty()));
    const double nan = std::nan("");
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", nan}, {"c", -4.0}, {"d", 0.0}}, 8.0).empty())); // só um válido
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", nan}, {"c", 9.0}}, 8.0) == V{"c"}));            // inválido ignorado, o resto compara
    CHECK((roda::slow_devices(P{{"a", 1.0}, {"b", HUGE_VAL}, {"c", 9.0}}, 8.0) == V{"c"}));        // infinito não conta como medida
}

/** @brief O livro de vazão do runtime: média móvel, medida ruim ignorada, validade por idade. */
void test_throughput_ledger() {
    auto reg = fake_registry({{}});
    roda::Runtime rt(reg);
    CHECK(!rt.ms_per_gmac("fault:0").has_value()); // nunca medido
    rt.note_throughput("fault:0", 2e9, 10.0);       // 10 ms por 2e9 mac = 5 ms por 1e9
    CHECK(rt.ms_per_gmac("fault:0").value_or(-1.0) == 5.0);
    rt.note_throughput("fault:0", 1e9, 9.0);        // amostra 9: média de 5 e 9 com peso 0,5 = 7
    CHECK(rt.ms_per_gmac("fault:0").value_or(-1.0) == 7.0);
    // Medidas inválidas não mudam nada.
    const double nan = std::nan("");
    rt.note_throughput("fault:0", 0.0, 5.0);
    rt.note_throughput("fault:0", -1e9, 5.0);
    rt.note_throughput("fault:0", 1e9, 0.0);
    rt.note_throughput("fault:0", 1e9, -3.0);
    rt.note_throughput("fault:0", nan, 5.0);
    rt.note_throughput("fault:0", 1e9, nan);
    rt.note_throughput("", 1e9, 5.0);
    CHECK(rt.ms_per_gmac("fault:0").value_or(-1.0) == 7.0);
    CHECK(!rt.ms_per_gmac("").has_value());
    // Idade: com validade 0 nenhuma medida vale; com a padrão ainda vale.
    CHECK(!rt.ms_per_gmac("fault:0", std::chrono::milliseconds(0)).has_value());
    CHECK(rt.ms_per_gmac("fault:0").has_value());
}

/**
 * @brief `MatmulOptions::skip_slow` (D-057): com a vazão de cada um já medida, o dispositivo muito mais lento fica de fora e o número de blocos é refeito para os que sobraram.
 * @details Aquecimento determinístico (`only` manda uma chamada a um dispositivo só, e ela volta com tudo pronto, então a medida existe). A razão entre os dois é de
 *          duas ordens de grandeza (1 ms contra 150 ms por bloco), com folga para o runner lento.
 */
void test_matmul_skip_slow() {
    FaultSpec fast;
    fast.name = "fast";
    fast.budget = 4u << 20;
    fast.has_gemm = true;
    fast.gemm_delay_ms = 1;
    FaultSpec slow = fast;
    slow.name = "slow";
    slow.gemm_delay_ms = 150;
    constexpr std::size_t kDim = 256; // 256^3 = 2^24: já corta; automático = 4 blocos por dispositivo elegível
    std::vector<float> a(kDim * kDim, 1.0f), b(kDim * kDim, 1.0f), c(kDim * kDim, 0.0f);
    auto run = [&](roda::Runtime &rt, const roda::Registry &reg, std::vector<std::string> only, bool skip) {
        roda::MatmulOptions o;
        o.only = std::move(only);
        o.skip_slow = skip;
        return roda::matmul(rt, reg, kDim, kDim, kDim, a, b, c, o);
    };
    auto tasks_of = [](const roda::Runtime &rt, const std::string &id) { return metrics_of(rt, id).tasks_ok; };
    // Medida só do lento: sem comparação, skip_slow não exclui ninguém (os dois recebem, 8 blocos no total).
    {
        auto reg = fake_registry({fast, slow});
        roda::Runtime rt(reg);
        CHECK_OK(run(rt, reg, {"fault:1"}, false).status()); // 4 blocos no lento
        CHECK(rt.ms_per_gmac("fault:1").has_value() && !rt.ms_per_gmac("fault:0").has_value());
        CHECK_OK(run(rt, reg, {}, true).status());
        CHECK(tasks_of(rt, "fault:0") + tasks_of(rt, "fault:1") == 4 + 8); // 4 do aquecimento + 8 desta chamada (2 elegíveis)
    }
    // Medida dos dois: o lento (centenas de vezes mais lento por multiplicação) sai, e os blocos são refeitos para um só elegível.
    {
        auto reg = fake_registry({fast, slow});
        roda::Runtime rt(reg);
        CHECK_OK(run(rt, reg, {"fault:1"}, false).status());
        CHECK_OK(run(rt, reg, {"fault:0"}, false).status());
        CHECK(rt.ms_per_gmac("fault:0").has_value() && rt.ms_per_gmac("fault:1").has_value()); // as duas medidas foram gravadas pelo matmul
        const double f = rt.ms_per_gmac("fault:0").value_or(0.0), sl = rt.ms_per_gmac("fault:1").value_or(0.0);
        CHECK(f > 0.0 && sl > roda::kSkipSlowRatio * f);
        const uint64_t slow_before = tasks_of(rt, "fault:1"), fast_before = tasks_of(rt, "fault:0");
        CHECK_OK(run(rt, reg, {}, true).status());
        CHECK(tasks_of(rt, "fault:1") == slow_before);       // o lento não pegou nenhum bloco
        CHECK(tasks_of(rt, "fault:0") == fast_before + 4);   // 4 blocos (1 elegível), e não 8
    }
    // Sem a opção, o padrão continua o de antes: nada é excluído por vazão (8 blocos, os dois elegíveis).
    {
        auto reg = fake_registry({fast, slow});
        roda::Runtime rt(reg);
        CHECK_OK(run(rt, reg, {"fault:1"}, false).status());
        CHECK_OK(run(rt, reg, {"fault:0"}, false).status());
        const uint64_t before = tasks_of(rt, "fault:0") + tasks_of(rt, "fault:1");
        CHECK_OK(run(rt, reg, {}, false).status());
        CHECK(tasks_of(rt, "fault:0") + tasks_of(rt, "fault:1") == before + 8);
    }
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

// ---------------------------------------------------------------------------------------------------------------------
// Duplicação da última tarefa (A3): sempre com portões (promise/future), nunca com sleep para ordenar eventos.
// ---------------------------------------------------------------------------------------------------------------------

/** @brief Portão: `wait()` bloqueia até `open()`; `open()` é idempotente (vale chamar de novo no fim do teste). */
struct Gate {
    std::promise<void> p;                                  /**< Quem abre. */
    std::shared_future<void> f{p.get_future().share()};    /**< Quem espera. */
    std::once_flag once;                                   /**< Garante um único set_value. */
    /** @brief Abre o portão (idempotente). */
    void open() {
        std::call_once(once, [this] { p.set_value(); });
    }
    /** @brief Espera abrir. */
    void wait() const { f.wait(); }
};

/** @brief Abre os portões ao sair do escopo: uma falha de CHECK não pode deixar o destrutor do runtime esperando para sempre. */
struct OpenOnExit {
    std::vector<std::shared_ptr<Gate>> gates; /**< Portões a abrir. */
    ~OpenOnExit() {
        for (auto &g : gates)
            g->open();
    }
};

/**
 * @brief Dois dispositivos falsos (0 lento, 1 rápido) e um runtime, com ou sem duplicação e com ou sem média de cada um.
 * @details Declare-o ANTES dos portões e do ::OpenOnExit, para ser destruído depois deles.
 */
struct HedgeRig {
    roda::Registry reg;  /**< Os dois dispositivos. */
    roda::Runtime rt;    /**< O runtime (começa depois do registro). */

    /** @brief Cria. @param hedge Liga ::roda::RuntimeOptions::hedge. @param warm true dá uma média a cada dispositivo (uma tarefa explícita em cada). */
    HedgeRig(bool hedge, bool warm) : reg(make_reg()), rt(reg, options(hedge)) {
        if (warm) {
            for (const char *id : {"fault:0", "fault:1"}) {
                roda::TaskOptions o;
                o.placement = roda::Placement::on(id);
                CHECK_OK(rt.submit(saxpy_task(64), o).get().status);
            }
        }
    }

    /** @brief Os dois dispositivos: o 0 leva 40 ms por saxpy, o 1 leva 2 ms. @return O registro. */
    static roda::Registry make_reg() {
        FaultSpec slow;
        slow.name = "slow";
        slow.delay_ms = 40;
        FaultSpec fast;
        fast.name = "fast";
        fast.delay_ms = 2;
        return fake_registry({slow, fast});
    }
    /** @brief Opções do runtime. @param hedge Duplicação ligada ou não. @return As opções. */
    static roda::RuntimeOptions options(bool hedge) {
        roda::RuntimeOptions o;
        o.hedge = hedge;
        return o;
    }
};

/**
 * @brief Segura o dispositivo rápido numa tarefa explícita presa num portão.
 * @details A tarefa falha de propósito ao soltar, para não entrar na média do dispositivo (como em run_tail). Só volta depois de a tarefa ter começado.
 * @param rt Runtime. @param gate O portão que a solta. @return O futuro da tarefa de segurar.
 */
std::future<roda::TaskResult> hold_fast(roda::Runtime &rt, const std::shared_ptr<Gate> &gate) {
    auto started = std::make_shared<std::promise<void>>();
    auto started_f = started->get_future();
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:1");
    auto fut = rt.submit(
        [started, gate](roda::Device &) -> roda::Status {
            started->set_value();
            gate->wait();
            return roda::Status(roda::Errc::invalid_argument, "hold task");
        },
        o);
    started_f.wait();
    return fut;
}

/** @brief Estado de uma tarefa duplicável de teste: portões, resultado de cada tentativa e contadores. */
struct HedgeTask {
    std::shared_ptr<Gate> started = std::make_shared<Gate>(); /**< Aberto quando a tentativa 0 começa. */
    std::shared_ptr<Gate> gate0 = std::make_shared<Gate>();   /**< A tentativa 0 só termina depois de abrir. */
    std::shared_ptr<Gate> gate1 = std::make_shared<Gate>();   /**< A tentativa 1 só termina depois de abrir, se `block1`. */
    bool block1 = false;                                      /**< true: a tentativa 1 espera `gate1`. */
    roda::Status r0;                                          /**< Resultado da tentativa 0. */
    roda::Status r1;                                          /**< Resultado da tentativa 1. */
    std::atomic<int> runs0{0};                                /**< Quantas vezes a tentativa 0 rodou. */
    std::atomic<int> runs1{0};                                /**< Quantas vezes a tentativa 1 rodou. */
};

/** @brief A função de uma tarefa duplicável de teste. @param st O estado (vive até a última tentativa voltar). @return A função. */
roda::HedgedTaskFn hedge_fn(const std::shared_ptr<HedgeTask> &st) {
    return [st](roda::Device &, unsigned attempt) -> roda::Status {
        if (attempt == 0) {
            ++st->runs0;
            st->started->open();
            st->gate0->wait();
            return st->r0;
        }
        ++st->runs1;
        if (st->block1)
            st->gate1->wait();
        return st->r1;
    };
}

/** @brief Com duplicação, médias e o rápido ocioso: a cópia vence, o futuro fica pronto com a original ainda presa e a perdedora é contada. */
void test_hedge_wins() {
    HedgeRig rig(true, true);
    auto fast_gate = std::make_shared<Gate>();
    auto st = std::make_shared<HedgeTask>();
    OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
    auto held = hold_fast(rig.rt, fast_gate);
    auto fut = rig.rt.submit_hedged(hedge_fn(st));
    st->started->wait(); // o lento pegou a tarefa (o rápido está preso) e está nela
    fast_gate->open();   // o rápido fica ocioso: pelas médias a cópia termina antes
    const bool ready = fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    CHECK(ready); // pronto SEM o portão da original aberto: o futuro não espera a perdedora
    if (ready) {
        auto r = fut.get();
        CHECK_OK(r.status);
        CHECK(r.winner_attempt == 1);
        CHECK(r.device_id == "fault:1");
        CHECK(r.hedged);
        CHECK(r.tried.size() == 1); // só a vencedora até agora
    }
    st->gate0->open(); // a original termina depois, em segundo plano
    rig.rt.wait_idle(); // e wait_idle a espera
    CHECK(st->runs0 == 1 && st->runs1 == 1);
    const auto m0 = metrics_of(rig.rt, "fault:0");
    const auto m1 = metrics_of(rig.rt, "fault:1");
    CHECK(m0.hedges_lost == 1 && m0.hedges_started == 0);
    CHECK(m1.hedges_started == 1 && m1.hedges_lost == 0);
    CHECK(m0.tasks_ok == 1);  // só a tarefa de aquecimento: a original perdeu e não conta como sucesso
    CHECK(m1.tasks_ok == 2);  // aquecimento + a cópia vencedora
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief Mesmo cenário de `test_hedge_wins`, mas a tarefa entra por `roda::cli::submit_spread_task` (o que o `spread` usa no caso
 * conjunto): a cópia tem de poder vencer. Cai se o caso conjunto deixar de usar `submit_hedged`. Com dispositivo exigido a tarefa
 * roda uma vez, como tarefa comum, e não recebe erro de `submit_hedged`. */
void test_spread_task_is_hedgeable() {
    {
        HedgeRig rig(true, true);
        auto fast_gate = std::make_shared<Gate>();
        auto st = std::make_shared<HedgeTask>();
        OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
        auto held = hold_fast(rig.rt, fast_gate);
        auto fut = roda::cli::submit_spread_task(rig.rt, hedge_fn(st), roda::TaskOptions{});
        st->started->wait();
        fast_gate->open();
        const bool ready = fut.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
        CHECK(ready);
        if (ready) {
            auto r = fut.get();
            CHECK_OK(r.status);
            CHECK(r.winner_attempt == 1 && r.hedged && r.device_id == "fault:1");
        }
        st->gate0->open();
        rig.rt.wait_idle();
        CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
    }
    {
        HedgeRig rig(true, true);
        auto st = std::make_shared<HedgeTask>();
        st->gate0->open(); // termina sozinha
        roda::TaskOptions o;
        o.placement = roda::Placement::on("fault:0");
        auto r = roda::cli::submit_spread_task(rig.rt, hedge_fn(st), o).get();
        CHECK_OK(r.status);
        CHECK(r.winner_attempt == 0 && !r.hedged && r.device_id == "fault:0");
        CHECK(st->runs0 == 1 && st->runs1 == 0);
    }
}

/** @brief Sem `RuntimeOptions::hedge` (o padrão) nada é duplicado: a original termina sozinha, mesmo com o rápido ocioso e com médias. */
void test_hedge_off_by_default() {
    HedgeRig rig(false, true);
    auto fast_gate = std::make_shared<Gate>();
    auto st = std::make_shared<HedgeTask>();
    OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
    auto held = hold_fast(rig.rt, fast_gate);
    auto fut = rig.rt.submit_hedged(hedge_fn(st));
    st->started->wait();
    fast_gate->open();
    CHECK(fut.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout); // nenhuma cópia ajudou
    st->gate0->open();
    auto r = fut.get();
    CHECK_OK(r.status);
    CHECK(r.winner_attempt == 0 && r.device_id == "fault:0" && !r.hedged);
    rig.rt.wait_idle();
    CHECK(st->runs1 == 0);
    CHECK(metrics_of(rig.rt, "fault:1").hedges_started == 0);
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief Sem média de nenhum dispositivo não se duplica no escuro, mesmo com a opção ligada. */
void test_hedge_needs_history() {
    HedgeRig rig(true, false);
    auto fast_gate = std::make_shared<Gate>();
    auto st = std::make_shared<HedgeTask>();
    OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
    auto held = hold_fast(rig.rt, fast_gate);
    auto fut = rig.rt.submit_hedged(hedge_fn(st));
    st->started->wait();
    fast_gate->open();
    CHECK(fut.wait_for(std::chrono::milliseconds(300)) == std::future_status::timeout);
    st->gate0->open();
    auto r = fut.get();
    CHECK_OK(r.status);
    CHECK(r.winner_attempt == 0 && !r.hedged);
    rig.rt.wait_idle();
    CHECK(st->runs1 == 0);
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief As duas tentativas falham: o futuro entrega o erro da ÚLTIMA a voltar, uma vez só, e nada trava. */
void test_hedge_both_fail() {
    HedgeRig rig(true, true);
    auto fast_gate = std::make_shared<Gate>();
    auto st = std::make_shared<HedgeTask>();
    st->r0 = roda::Status(roda::Errc::invalid_argument, "original failed");
    st->r1 = roda::Status(roda::Errc::invalid_argument, "copy failed");
    OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
    auto held = hold_fast(rig.rt, fast_gate);
    auto fut = rig.rt.submit_hedged(hedge_fn(st));
    st->started->wait();
    fast_gate->open();
    // A cópia falha logo, mas a original segue presa: ainda não há resultado (outra tentativa decide).
    for (int i = 0; i < 400 && st->runs1 == 0; ++i)
        std::this_thread::yield();
    CHECK(fut.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout);
    CHECK(st->runs1 == 1);
    st->gate0->open(); // a original falha por último: o erro dela vale
    auto r = fut.get();
    CHECK_ERRC(r.status, roda::Errc::invalid_argument);
    CHECK(r.status.message() == "original failed");
    CHECK(r.hedged && r.tried.size() == 2);
    rig.rt.wait_idle();
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief A original falha enquanto a cópia ainda roda: a falha não encerra a tarefa; a cópia, ao dar certo, vale. */
void test_hedge_first_fails_second_wins() {
    HedgeRig rig(true, true);
    auto fast_gate = std::make_shared<Gate>();
    auto st = std::make_shared<HedgeTask>();
    st->block1 = true;
    st->r0 = roda::Status(roda::Errc::invalid_argument, "original failed");
    OpenOnExit guard{{fast_gate, st->started, st->gate0, st->gate1}};
    auto held = hold_fast(rig.rt, fast_gate);
    auto fut = rig.rt.submit_hedged(hedge_fn(st));
    st->started->wait();
    fast_gate->open();
    for (int i = 0; i < 4000 && st->runs1 == 0; ++i)
        std::this_thread::yield(); // espera a cópia começar (ela fica presa em gate1)
    CHECK(st->runs1 == 1);
    st->gate0->open(); // a original falha agora, com a cópia ainda em curso
    CHECK(fut.wait_for(std::chrono::milliseconds(200)) == std::future_status::timeout); // a falha NÃO encerrou a tarefa
    st->gate1->open();
    auto r = fut.get();
    CHECK_OK(r.status);
    CHECK(r.winner_attempt == 1 && r.device_id == "fault:1");
    rig.rt.wait_idle();
    CHECK_ERRC(held.get().status, roda::Errc::invalid_argument);
}

/** @brief Erros de uso de `submit_hedged`: sem função, ou com dispositivo explícito (não há outro para a cópia). */
void test_hedge_submit_errors() {
    auto reg = fake_registry({{}, {}});
    roda::Runtime rt(reg);
    CHECK_ERRC(rt.submit_hedged(nullptr).get().status, roda::Errc::invalid_argument);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    auto r = rt.submit_hedged([](roda::Device &, unsigned) { return roda::Status::ok(); }, o).get();
    CHECK_ERRC(r.status, roda::Errc::invalid_argument);
    CHECK(r.status.message().find("Placement::any") != std::string::npos);
    // Sem duplicação ligada, a tarefa duplicável roda uma vez, na tentativa 0.
    auto ok = rt.submit_hedged([](roda::Device &, unsigned a) { return a == 0 ? roda::Status::ok() : roda::Status(roda::Errc::internal, "copy ran"); }).get();
    CHECK_OK(ok.status);
    CHECK(ok.winner_attempt == 0 && !ok.hedged);
}

/**
 * @brief Muitas tarefas duplicáveis com duplicação ligada: cada uma entrega um resultado só, lido do estado do vencedor, e as
 *        contas fecham. É o caso que o ThreadSanitizer (`make tsan`) precisa ver: duas tentativas na mesma tarefa em threads diferentes.
 */
void test_hedge_stress() {
    FaultSpec slow;
    slow.name = "slow";
    slow.delay_ms = 6;
    FaultSpec fast;
    fast.name = "fast";
    fast.delay_ms = 1;
    auto reg = fake_registry({slow, fast});
    roda::RuntimeOptions ro;
    ro.hedge = true;
    roda::Runtime rt(reg, ro);
    for (const char *id : {"fault:0", "fault:1"}) { // médias
        roda::TaskOptions o;
        o.placement = roda::Placement::on(id);
        CHECK_OK(rt.submit(saxpy_task(64), o).get().status);
    }
    constexpr int kTasks = 60;
    struct Out { int slot[2] = {0, 0}; }; // uma posição por tentativa (contrato de HedgedTaskFn)
    std::vector<std::shared_ptr<Out>> outs;
    std::vector<std::future<roda::TaskResult>> futs;
    for (int i = 0; i < kTasks; ++i) {
        auto out = std::make_shared<Out>();
        outs.push_back(out);
        futs.push_back(rt.submit_hedged([out, i](roda::Device &d, unsigned attempt) -> roda::Status {
            if (auto s = saxpy_task(64)(d); !s.is_ok())
                return s;
            out->slot[attempt] = 1000 + i; // só a posição desta tentativa
            return roda::Status::ok();
        }));
    }
    int hedged = 0;
    for (int i = 0; i < kTasks; ++i) {
        auto r = futs[static_cast<std::size_t>(i)].get();
        CHECK_OK(r.status);
        CHECK(r.winner_attempt <= 1);
        CHECK(outs[static_cast<std::size_t>(i)]->slot[r.winner_attempt] == 1000 + i); // o estado do vencedor está completo
        hedged += r.hedged ? 1 : 0;
    }
    rt.wait_idle();
    uint64_t ok = 0, started = 0, lost = 0;
    for (auto &m : rt.metrics()) {
        ok += m.tasks_ok;
        started += m.hedges_started;
        lost += m.hedges_lost;
    }
    CHECK(ok == kTasks + 2); // cada tarefa conta UM sucesso (a perdedora não), mais as duas de aquecimento
    CHECK(lost <= started); // toda perdedora veio de uma duplicata iniciada
    CHECK(static_cast<uint64_t>(hedged) <= started);
}

/** @brief Espera por um evento (não por um tempo fixo) com prazo; para os estados do runtime que mudam em outra thread. @param pred O que esperar. @return true se aconteceu dentro do prazo. */
template <class Pred>
bool wait_until(Pred pred) {
    constexpr int kDeadlineMs = 10000; // só limita a espera; o caso termina assim que o evento ocorre
    for (int i = 0; i < kDeadlineMs && !pred(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return pred();
}

/** @brief O resultado de um futuro, com prazo (um defeito não pode travar o teste). @param f O futuro. @param[out] out Recebe o resultado. @return true se ficou pronto. */
bool get_within(std::future<roda::TaskResult> &f, roda::TaskResult &out) {
    if (f.wait_for(std::chrono::seconds(10)) != std::future_status::ready)
        return false;
    out = f.get();
    return true;
}

/** @brief Dispositivo recuperável que cai: fica suspenso, a tarefa que chega durante a queda ESPERA (não falha) e roda quando ele volta (D-022). */
void test_suspended_recovers() {
    FaultSpec a;
    a.name = "a";
    a.fail_after = 0; // a primeira operação perde o dispositivo
    a.recoverable = true;
    a.recover_gate = std::make_shared<std::atomic<int>>(0);
    auto reg = fake_registry({a});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost); // a tarefa que viu a queda falha como sempre
    CHECK(wait_until([&] { return metrics_of(rt, "fault:0").suspended; }));
    CHECK(!metrics_of(rt, "fault:0").healthy);
    // Durante a suspensão: a tarefa explícita e a da fila compartilhada são aceitas e esperam.
    auto waiting_own = rt.submit(saxpy_task(16), o);
    auto waiting_any = rt.submit(saxpy_task(16));
    CHECK(waiting_own.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout); // ainda esperando: não falhou
    CHECK(waiting_any.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout);
    a.recover_gate->store(1); // volta
    roda::TaskResult r1, r2;
    CHECK(get_within(waiting_own, r1) && get_within(waiting_any, r2));
    CHECK_OK(r1.status);
    CHECK_OK(r2.status);
    CHECK(r1.device_id == "fault:0" && r2.device_id == "fault:0");
    const auto m = metrics_of(rt, "fault:0");
    CHECK(m.healthy && !m.suspended && m.recoveries == 1 && m.failure.empty());
}

/** @brief Enquanto um dispositivo está suspenso, os outros seguem trabalhando (a fila compartilhada não trava). */
void test_suspended_does_not_block_others() {
    FaultSpec a;
    a.name = "a";
    a.fail_after = 0;
    a.recoverable = true;
    a.recover_gate = std::make_shared<std::atomic<int>>(0);
    FaultSpec b;
    b.name = "b";
    auto reg = fake_registry({a, b});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost);
    CHECK(wait_until([&] { return metrics_of(rt, "fault:0").suspended; }));
    for (int i = 0; i < 5; ++i) { // a está suspenso: o b faz tudo, e o portão do a continua fechado
        auto r = rt.submit(saxpy_task(16)).get();
        CHECK_OK(r.status);
        CHECK(r.device_id == "fault:1");
    }
    CHECK(metrics_of(rt, "fault:0").suspended);
    a.recover_gate->store(1);
    CHECK(wait_until([&] { return metrics_of(rt, "fault:0").healthy; }));
}

/** @brief Tarefa que JÁ estava na fila do dispositivo quando ele caiu espera a recuperação, em vez de falhar junto com a que viu a queda. */
void test_suspended_keeps_queued_tasks() {
    FaultSpec a;
    a.name = "a";
    a.fail_after = 5; // as operações 0 a 4 (até o saxpy) passam; a leitura seguinte perde o dispositivo
    a.recoverable = true;
    a.recover_gate = std::make_shared<std::atomic<int>>(0);
    a.hold_saxpy = std::make_shared<std::atomic<bool>>(true); // prende a primeira tarefa no saxpy, com a segunda ainda na fila
    auto reg = fake_registry({a});
    auto *dev = static_cast<roda_test::FaultDevice *>(reg.find("fault:0"));
    CHECK(dev != nullptr);
    if (!dev)
        return;
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    auto first = rt.submit(saxpy_task(16), o);
    CHECK(wait_until([&] { return dev->ops.load() >= 5; })); // a primeira está no saxpy, presa
    auto queued = rt.submit(saxpy_task(16), o);               // entra na fila do dispositivo ocupado
    a.hold_saxpy->store(false);                               // solta: a leitura falha e o dispositivo cai
    roda::TaskResult r1, r2;
    CHECK(get_within(first, r1));
    CHECK_ERRC(r1.status, roda::Errc::device_lost);
    CHECK(wait_until([&] { return metrics_of(rt, "fault:0").suspended; }));
    CHECK(queued.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout); // a que estava na fila ESPERA
    a.recover_gate->store(1);
    CHECK(get_within(queued, r2));
    CHECK_OK(r2.status);
    CHECK(r2.device_id == "fault:0");
}

/** @brief Se não volta, o dispositivo sai do runtime como em D-008: o que esperava por ele falha, e nada novo é aceito para ele. */
void test_recovery_fails_permanently() {
    FaultSpec a;
    a.name = "a";
    a.fail_after = 0;
    a.recoverable = true;
    a.recover_gate = std::make_shared<std::atomic<int>>(0);
    auto reg = fake_registry({a});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost);
    CHECK(wait_until([&] { return metrics_of(rt, "fault:0").suspended; }));
    auto waiting_own = rt.submit(saxpy_task(16), o);
    auto waiting_any = rt.submit(saxpy_task(16));
    a.recover_gate->store(2); // não volta
    roda::TaskResult r1, r2;
    CHECK(get_within(waiting_own, r1) && get_within(waiting_any, r2));
    CHECK_ERRC(r1.status, roda::Errc::device_lost);   // a explícita nele
    CHECK(!r2.status.is_ok());                         // a da fila compartilhada, que só ele poderia rodar
    const auto m = metrics_of(rt, "fault:0");
    CHECK(!m.healthy && !m.suspended && m.recoveries == 0);
    CHECK(m.failure.find("did not come back") != std::string::npos);
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost); // nada novo é aceito para ele
}

/** @brief Dispositivo que NÃO é recuperável continua saindo de vez, na hora (D-008), mesmo com um portão de recuperação por perto. */
void test_not_recoverable_leaves_at_once() {
    FaultSpec a;
    a.name = "a";
    a.fail_after = 0;
    a.recoverable = false;
    a.recover_gate = std::make_shared<std::atomic<int>>(1); // se alguém chamasse try_recover, voltaria: não deve chamar
    auto reg = fake_registry({a});
    roda::Runtime rt(reg);
    roda::TaskOptions o;
    o.placement = roda::Placement::on("fault:0");
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost);
    const auto m = metrics_of(rt, "fault:0");
    CHECK(!m.healthy && !m.suspended && m.recoveries == 0);
    CHECK_ERRC(rt.submit(saxpy_task(16), o).get().status, roda::Errc::device_lost);
}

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
    test_cost_aware_matmul_tail();
    test_slow_devices_pure();
    test_throughput_ledger();
    test_matmul_skip_slow();
    test_hedge_wins();
    test_spread_task_is_hedgeable();
    test_hedge_off_by_default();
    test_hedge_needs_history();
    test_hedge_both_fail();
    test_hedge_first_fails_second_wins();
    test_hedge_submit_errors();
    test_hedge_stress();
    test_suspended_recovers();
    test_suspended_does_not_block_others();
    test_suspended_keeps_queued_tasks();
    test_recovery_fails_permanently();
    test_not_recoverable_leaves_at_once();
    test_real_devices();
    return roda_test::finish("runtime");
}
