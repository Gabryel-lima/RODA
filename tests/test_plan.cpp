/**
 * @file test_plan.cpp
 * @brief Testes do planejador por papéis (::roda::plan_placement, D-042): função pura, sem hardware.
 * @details O cenário principal é o do dono (H-049): LTX-2.5 no ComfyUI com 6 GB (RTX 4050 local), 8 GB (RX 5700 remota), 8 GB de RAM no notebook e 16 GB no
 * desktop; as contas usam os tamanhos do log (modelo de difusão 20 484 MB, codificador de texto 14 612 MB, VAE 1 404 MB).
 */
#include "check.hpp"
#include "fault_backend.hpp"
#include "roda/backend.hpp"
#include "roda/measure.hpp"
#include "roda/plan.hpp"
#include "roda/registry.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <vector>

namespace {

using namespace roda;

/** @brief Um MiB em bytes. */
constexpr uint64_t kMiB = 1ull << 20;

/** @brief Os quatro dispositivos do cenário: placa local, CPU local, placa remota, CPU remota (orçamentos em MiB: 90% da VRAM, 50% da RAM). */
std::vector<PlanDevice> owner_devices() {
    return {
        {"vulkan:0", false, false, 5400 * kMiB},   // RTX 4050 do notebook (6 GB)
        {"cpu:0", false, true, 4096 * kMiB},       // 8 GB de RAM do notebook
        {"remote:1", true, false, 7200 * kMiB},    // RX 5700 do desktop (8 GB)
        {"remote:0", true, true, 8192 * kMiB},     // 16 GB de RAM do desktop
    };
}

/** @brief Estágio com tamanhos em MiB. */
PlanStage stage(const char *name, uint64_t weights_mib, uint64_t peak_mib, StageRuns runs, uint64_t out_mib) {
    return {name, weights_mib * kMiB, peak_mib * kMiB, runs, out_mib * kMiB};
}

/** @brief Acha a colocação de um estágio pelo nome. @param plan Plano. @param name Nome. @return Ponteiro, ou NULL. */
const StagePlacement *find(const Plan &plan, const std::string &name) {
    for (const StagePlacement &p : plan.placements)
        if (p.stage == name)
            return &p;
    return nullptr;
}

/** @brief O plano tem um aviso que contém o texto? @param plan Plano. @param needle Trecho. @return true se tem. */
bool warns(const Plan &plan, const std::string &needle) {
    return std::any_of(plan.warnings.begin(), plan.warnings.end(), [&](const std::string &w) { return w.find(needle) != std::string::npos; });
}

/** @brief O caso real de H-049: o que não cabe é dito como não cabe, com a conta dos bytes transmitidos. */
void test_owner_scenario() {
    const auto devs = owner_devices();
    const std::vector<PlanStage> stages = {stage("text-encoder", 14612, 1000, StageRuns::once, 8), stage("diffusion", 20484, 2000, StageRuns::loop, 100),
                                           stage("vae", 1404, 3000, StageRuns::once, 0)};
    auto r = plan_placement(devs, stages, 100.0 * kMiB);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    const Plan &p = r.value();
    const StagePlacement *enc = find(p, "text-encoder"), *dit = find(p, "diffusion"), *vae = find(p, "vae");
    CHECK(enc && dit && vae);
    if (!enc || !dit || !vae)
        return;
    // Nem o codificador (15,6 GB) nem a difusão (22,5 GB) cabem em placa ou RAM nenhuma: o plano diz quanto é transmitido.
    CHECK(!enc->fits);
    CHECK(!dit->fits);
    CHECK(dit->device_id == "remote:1"); // a placa de maior sobra; nunca uma CPU quando há placa
    CHECK(dit->resident_bytes == 5200 * kMiB); // 7200 - pico de 2000
    CHECK(dit->streamed_bytes_per_run == (20484 - 5200) * kMiB);
    CHECK(enc->resident_bytes + enc->streamed_bytes_per_run == 14612 * kMiB);
    // O VAE cabe (3 + 1,4 GB) na placa local, antes da remota.
    CHECK(vae->fits);
    CHECK(vae->device_id == "vulkan:0");
    CHECK(warns(p, "does not fit"));
    CHECK(warns(p, "roda model-put"));
    // A difusão (remota) entrega ao VAE (local): atravessa a rede, 100 MiB a 100 MiB/s = 1 s.
    CHECK(p.transfers.size() == 1);
    if (p.transfers.size() == 1) {
        CHECK(p.transfers[0].from == "diffusion" && p.transfers[0].to == "vae");
        CHECK(p.transfers[0].bytes == 100 * kMiB);
        CHECK(p.transfers[0].seconds > 0.99 && p.transfers[0].seconds < 1.01);
    }
}

/** @brief Com o codificador quantizado (7 GB) só a RAM do desktop o comporta: vai para lá, e a difusão pequena fica na placa local. */
void test_quantized_encoder_goes_to_ram() {
    const auto devs = owner_devices();
    const std::vector<PlanStage> stages = {stage("text-encoder", 7000, 500, StageRuns::once, 8), stage("diffusion", 4000, 1000, StageRuns::loop, 50)};
    auto r = plan_placement(devs, stages, 100.0 * kMiB);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    const Plan &p = r.value();
    CHECK(find(p, "text-encoder")->fits);
    CHECK(find(p, "text-encoder")->device_id == "remote:0"); // 7,5 GB: nem o 5,4 da RTX, nem o 7,2 da RX 5700, nem os 4 GB do notebook
    CHECK(find(p, "diffusion")->fits);
    CHECK(find(p, "diffusion")->device_id == "vulkan:0"); // cabe local: não vai para a rede só por ter mais sobra
    CHECK(p.transfers.size() == 1 && p.transfers[0].bytes == 8 * kMiB);
}

/** @brief Estágios em laço disputam a memória; o que sobra para o segundo não cabe no mesmo lugar e ele vai a outro dispositivo. */
void test_loop_stages_compete() {
    const auto devs = owner_devices();
    const std::vector<PlanStage> stages = {stage("a", 3000, 1000, StageRuns::loop, 1), stage("b", 3000, 1000, StageRuns::loop, 1)};
    auto r = plan_placement(devs, stages, 0);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(find(r.value(), "a")->device_id == "vulkan:0");
    CHECK(find(r.value(), "b")->device_id == "remote:1"); // sobram 2400 MiB locais (5400 - 3000): 4000 não cabe
    CHECK(find(r.value(), "a")->fits && find(r.value(), "b")->fits);
    CHECK(warns(r.value(), "bandwidth was not given")); // há passagem pela rede e a banda não foi dada
    CHECK(r.value().transfers.size() == 1 && r.value().transfers[0].seconds < 0);
}

/** @brief O estágio de uma vez descarrega: não disputa a memória com o que fica em laço (a regra que o codificador de texto precisa). */
void test_once_stage_does_not_compete() {
    const std::vector<PlanDevice> devs = {{"vulkan:0", false, false, 5400 * kMiB}};
    const std::vector<PlanStage> stages = {stage("encoder", 5000, 0, StageRuns::once, 1), stage("diffusion", 5000, 0, StageRuns::loop, 1)};
    auto r = plan_placement(devs, stages, 0);
    CHECK(r.is_ok());
    if (!r.is_ok())
        return;
    CHECK(find(r.value(), "encoder")->fits);
    CHECK(find(r.value(), "diffusion")->fits); // se o codificador contasse, sobrariam 400 MiB e a difusão não caberia
    CHECK(r.value().transfers.empty());
}

/** @brief Cabendo nos dois, placa antes de CPU. */
void test_gpu_before_cpu() {
    const std::vector<PlanDevice> devs = {{"cpu:0", false, true, 8192 * kMiB}, {"vulkan:0", false, false, 5400 * kMiB}};
    const std::vector<PlanStage> stages = {stage("s", 100, 100, StageRuns::loop, 1)};
    auto r = plan_placement(devs, stages, 0);
    CHECK(r.is_ok() && find(r.value(), "s")->device_id == "vulkan:0");
}

/** @brief Entre placas locais que cabem, a mais rápida **medida** ganha, mesmo com menos sobra; sem a medida nas duas, vale a sobra. */
void test_faster_device_wins() {
    std::vector<PlanDevice> devs = {{"vulkan:0", false, false, 6000 * kMiB, 10.0, 0}, {"vulkan:1", false, false, 5000 * kMiB, 20.0, 0}};
    const std::vector<PlanStage> stages = {stage("s", 1000, 100, StageRuns::loop, 1)};
    auto r = plan_placement(devs, stages, 0);
    CHECK(r.is_ok() && find(r.value(), "s")->device_id == "vulkan:1"); // 20 GFLOP/s com 5000 MiB ganha de 10 GFLOP/s com 6000 MiB
    devs[1].gflops = 0; // sem a medida de uma das duas: volta a valer a sobra
    auto r2 = plan_placement(devs, stages, 0);
    CHECK(r2.is_ok() && find(r2.value(), "s")->device_id == "vulkan:0");
}

/** @brief O tempo de trazer pesos de novo: só com a banda medida e em dispositivo local; remoto e banda desconhecida ficam negativos; cabendo é 0. */
void test_streamed_seconds() {
    const uint64_t gib_s = 1024 * kMiB; // 1 GiB/s
    const std::vector<PlanStage> big = {stage("w", 3000, 0, StageRuns::loop, 1)}; // 3000 MiB de pesos
    // Local, 1000 MiB de memória, banda de 1024 MiB/s: ficam 1000 residentes e 2000 MiB são trazidos de novo: 2000/1024 s.
    std::vector<PlanDevice> local = {{"vulkan:0", false, false, 1000 * kMiB, 0, static_cast<double>(gib_s)}};
    auto r = plan_placement(local, big, 0);
    CHECK(r.is_ok());
    if (r.is_ok()) {
        CHECK(!find(r.value(), "w")->fits);
        CHECK(find(r.value(), "w")->streamed_seconds_per_run > 1.95 && find(r.value(), "w")->streamed_seconds_per_run < 1.96);
        CHECK(warns(r.value(), "RAM-to-device bandwidth"));
    }
    // Banda não medida: desconhecido (negativo).
    local[0].h2d_bytes_per_s = 0;
    auto r2 = plan_placement(local, big, 0);
    CHECK(r2.is_ok() && find(r2.value(), "w")->streamed_seconds_per_run < 0);
    // Remoto com a banda medida **lá** (D-044): o tempo é calculado como num local; sem a medida de lá, continua desconhecido.
    std::vector<PlanDevice> remote = {{"remote:0", true, false, 1000 * kMiB, 0, static_cast<double>(gib_s)}};
    auto r3 = plan_placement(remote, big, 0);
    CHECK(r3.is_ok() && find(r3.value(), "w")->streamed_seconds_per_run > 1.95 && find(r3.value(), "w")->streamed_seconds_per_run < 1.96);
    remote[0].h2d_bytes_per_s = 0;
    auto r3b = plan_placement(remote, big, 0);
    CHECK(r3b.is_ok() && find(r3b.value(), "w")->streamed_seconds_per_run < 0);
    // Cabendo, nada é transmitido: 0 s.
    const std::vector<PlanStage> small = {stage("w", 100, 0, StageRuns::loop, 1)};
    local[0].h2d_bytes_per_s = static_cast<double>(gib_s);
    auto r4 = plan_placement(local, small, 0);
    CHECK(r4.is_ok() && find(r4.value(), "w")->fits && find(r4.value(), "w")->streamed_seconds_per_run == 0.0);
}

/** @brief Pesos maiores que a RAM local vêm do disco: o tempo usa o menor entre a escrita no dispositivo e o disco; sem o disco é um piso; cabendo na RAM, o disco não entra. */
void test_disk_bound_streaming() {
    const double mib_s = static_cast<double>(kMiB);
    // RAM local de 1000 MiB (o dispositivo de CPU), placa local de 500 MiB com escrita a 1024 MiB/s.
    const std::vector<PlanDevice> devs = {{"cpu:0", false, true, 1000 * kMiB, 0, 0}, {"vulkan:0", false, false, 500 * kMiB, 0, 1024 * mib_s}};
    const std::vector<PlanStage> big = {stage("w", 2000, 0, StageRuns::loop, 1)}; // 2000 MiB > 1000 MiB de RAM
    // Disco a 512 MiB/s: 500 residentes, 1500 MiB vêm do disco e o disco (512) limita mais que a escrita (1024): 1500/512 s.
    auto r = plan_placement(devs, big, 0, 512 * mib_s);
    CHECK(r.is_ok());
    if (r.is_ok()) {
        const StagePlacement *p = find(r.value(), "w");
        CHECK(p && p->device_id == "vulkan:0" && !p->fits && p->from_disk);
        CHECK(p && p->streamed_seconds_per_run > 2.92 && p->streamed_seconds_per_run < 2.94);
        CHECK(warns(r.value(), "reading them from disk"));
    }
    // Disco mais rápido que a escrita: a escrita limita (1024 MiB/s): 1500/1024 s.
    auto fast = plan_placement(devs, big, 0, 4096 * mib_s);
    CHECK(fast.is_ok() && find(fast.value(), "w")->streamed_seconds_per_run > 1.46 && find(fast.value(), "w")->streamed_seconds_per_run < 1.47);
    // Disco não dado: o tempo é um piso (só a escrita) e o plano diz que o disco limita mais.
    auto none = plan_placement(devs, big, 0, 0);
    CHECK(none.is_ok());
    if (none.is_ok()) {
        CHECK(find(none.value(), "w")->from_disk);
        CHECK(find(none.value(), "w")->streamed_seconds_per_run > 1.46 && find(none.value(), "w")->streamed_seconds_per_run < 1.47);
        CHECK(warns(none.value(), "whose speed was not given"));
    }
    // Pesos que cabem na RAM (800 MiB <= 1000) mas não na placa (500): um estágio maior (900 MiB) ocupa a CPU primeiro, o de 800 cai na placa e transmite 300 MiB **da RAM**: o disco dado não entra.
    const std::vector<PlanStage> ram_sized = {stage("w", 800, 0, StageRuns::loop, 1), stage("big", 900, 0, StageRuns::loop, 1)};
    auto ram = plan_placement(devs, ram_sized, 0, 100 * mib_s);
    CHECK(ram.is_ok());
    if (ram.is_ok()) {
        CHECK(find(ram.value(), "big")->device_id == "cpu:0" && find(ram.value(), "big")->fits);
        CHECK(find(ram.value(), "w")->device_id == "vulkan:0" && !find(ram.value(), "w")->fits);
        CHECK(!find(ram.value(), "w")->from_disk);
        CHECK(find(ram.value(), "w")->streamed_seconds_per_run > 0.29 && find(ram.value(), "w")->streamed_seconds_per_run < 0.30);
    }
    // A RAM que conta é a **desta** máquina: um estágio grande ocupa a CPU remota (8000 MiB), e o de 2000 MiB, que não cabe em lugar nenhum, cai na placa local e vem do disco local
    // (2000 > 1000 MiB de RAM local), mesmo havendo uma CPU remota com RAM maior que ele.
    const std::vector<PlanDevice> with_remote_cpu = {{"cpu:0", false, true, 1000 * kMiB, 0, 0}, {"vulkan:0", false, false, 500 * kMiB, 0, 1024 * mib_s},
                                                     {"remote:0", true, true, 8000 * kMiB, 0, 0}};
    const std::vector<PlanStage> two = {stage("w", 2000, 0, StageRuns::loop, 1), stage("huge", 7000, 0, StageRuns::loop, 1)};
    auto rem = plan_placement(with_remote_cpu, two, 0, 512 * mib_s);
    CHECK(rem.is_ok());
    if (rem.is_ok()) {
        CHECK(find(rem.value(), "huge")->device_id == "remote:0");
        CHECK(find(rem.value(), "w")->device_id == "vulkan:0" && !find(rem.value(), "w")->fits);
        CHECK(find(rem.value(), "w")->from_disk);
    }
    // Banda de disco inválida.
    CHECK_ERRC(plan_placement(devs, big, 0, -1.0), Errc::invalid_argument);
    CHECK_ERRC(plan_placement(devs, big, 0, std::numeric_limits<double>::infinity()), Errc::invalid_argument);
}

/** @brief A RAM e o disco que valem para um estágio são os da máquina do **dispositivo** onde ele ficou, não os da máquina que roda o plano (D-044). */
void test_remote_machine_ram_and_disk() {
    const double mib_s = static_cast<double>(kMiB);
    // Local: RAM de 500 MiB e placa de 300 MiB. Remota: RAM de 1000 MiB e placa de 500 MiB (a de maior sobra: o que não cabe em lugar nenhum vai para ela).
    const std::vector<PlanDevice> base = {{"cpu:0", false, true, 500 * kMiB, 0, 0},
                                          {"vulkan:0", false, false, 300 * kMiB, 0, 4096 * mib_s},
                                          {"remote:0", true, true, 1000 * kMiB, 0, 0},
                                          {"remote:1", true, false, 500 * kMiB, 0, 1024 * mib_s, 256 * mib_s}};
    // 2000 MiB passa da RAM remota (1000): vem do disco **dela** (256 MiB/s, o menor): 1500 MiB / 256 s. O disco local dado (4096) não vale para o remoto.
    const std::vector<PlanStage> big = {stage("w", 2000, 0, StageRuns::loop, 1)};
    auto r = plan_placement(base, big, 0, 4096 * mib_s);
    CHECK(r.is_ok());
    if (r.is_ok()) {
        const StagePlacement *p = find(r.value(), "w");
        CHECK(p && p->device_id == "remote:1" && !p->fits && p->from_disk);
        CHECK(p && p->streamed_seconds_per_run > 5.85 && p->streamed_seconds_per_run < 5.87);
        CHECK(warns(r.value(), "reading them from disk"));
    }
    // Disco do remoto não medido: o tempo é um piso e o plano diz que o disco de lá não foi dado (o disco local dado não o substitui).
    std::vector<PlanDevice> no_remote_disk = base;
    no_remote_disk[3].disk_bytes_per_s = 0;
    auto r2 = plan_placement(no_remote_disk, big, 0, 4096 * mib_s);
    CHECK(r2.is_ok());
    if (r2.is_ok()) {
        CHECK(find(r2.value(), "w")->from_disk);
        CHECK(find(r2.value(), "w")->streamed_seconds_per_run > 1.46 && find(r2.value(), "w")->streamed_seconds_per_run < 1.47); // só a escrita (1024): piso
        CHECK(warns(r2.value(), "whose speed was not given"));
    }
    // 800 MiB cabem na RAM remota (1000) mas passam da local (500): no remoto vêm da RAM, não do disco; um ocupante prévio tira a placa remota do caminho.
    const std::vector<PlanStage> ram_sized = {stage("w", 800, 0, StageRuns::loop, 1)};
    auto r3 = plan_placement(base, ram_sized, 0, 4096 * mib_s);
    CHECK(r3.is_ok());
    if (r3.is_ok()) {
        const StagePlacement *p = find(r3.value(), "w");
        CHECK(p && p->device_id == "remote:0" && p->fits); // cabe na CPU remota (1000): nada é transmitido
    }
    std::vector<PlanDevice> small_remote_cpu = base;
    small_remote_cpu[2].memory_bytes = 1000 * kMiB;
    const std::vector<PlanStage> two = {stage("w", 800, 0, StageRuns::loop, 1), stage("hog", 900, 0, StageRuns::loop, 1)};
    auto r4 = plan_placement(small_remote_cpu, two, 0, 4096 * mib_s); // hog ocupa a CPU remota; w cai na placa remota (500) e transmite 300 MiB da RAM remota
    CHECK(r4.is_ok());
    if (r4.is_ok()) {
        CHECK(find(r4.value(), "hog")->device_id == "remote:0" && find(r4.value(), "hog")->fits);
        const StagePlacement *p = find(r4.value(), "w");
        CHECK(p && p->device_id == "remote:1" && !p->fits);
        CHECK(p && !p->from_disk); // 800 <= 1000 de RAM **remota**; com a RAM local (500) a conta daria "disco"
        CHECK(p && p->streamed_seconds_per_run > 0.29 && p->streamed_seconds_per_run < 0.30);
    }
}

/** @brief Entradas inválidas voltam invalid_argument com o motivo, sem plano. */
void test_invalid_input() {
    const auto devs = owner_devices();
    const std::vector<PlanStage> ok_stage = {stage("s", 1, 1, StageRuns::loop, 0)};
    CHECK_ERRC(plan_placement({}, ok_stage, 0), Errc::invalid_argument);
    CHECK_ERRC(plan_placement(devs, {}, 0), Errc::invalid_argument);
    CHECK_ERRC(plan_placement(devs, ok_stage, -1.0), Errc::invalid_argument);
    CHECK_ERRC(plan_placement(devs, ok_stage, std::numeric_limits<double>::infinity()), Errc::invalid_argument);
    const std::vector<PlanStage> dup = {stage("s", 1, 1, StageRuns::loop, 0), stage("s", 1, 1, StageRuns::once, 0)};
    CHECK_ERRC(plan_placement(devs, dup, 0), Errc::invalid_argument);
    const std::vector<PlanStage> unnamed = {stage("", 1, 1, StageRuns::loop, 0)};
    CHECK_ERRC(plan_placement(devs, unnamed, 0), Errc::invalid_argument);
    std::vector<PlanStage> huge = {stage("s", 1, 1, StageRuns::loop, 0)};
    huge[0].weights_bytes = kMaxPlanBytes + 1;
    CHECK_ERRC(plan_placement(devs, huge, 0), Errc::invalid_argument);
    std::vector<PlanStage> many;
    for (unsigned i = 0; i <= kMaxPlanStages; ++i)
        many.push_back(stage(("s" + std::to_string(i)).c_str(), 1, 1, StageRuns::loop, 0));
    CHECK_ERRC(plan_placement(devs, many, 0), Errc::invalid_argument);
    const std::vector<PlanDevice> dup_dev = {{"x", false, false, 1}, {"x", false, false, 1}};
    CHECK_ERRC(plan_placement(dup_dev, ok_stage, 0), Errc::invalid_argument);
}

} // namespace

/** @brief `RODA_MEASURE_GEMM_DIM` (só para testes): vale de 16 a 1024; texto, zero, abaixo, acima e vazio são ignorados e voltam ao padrão. Com um GEMM pequeno a medição de verdade acaba na hora. */
void test_measure_gemm_dim_env() {
    unsetenv("RODA_MEASURE_GEMM_DIM");
    CHECK(roda::measure_gemm_dim() == roda::kMeasureGemmDim);
    for (const char *ok : {"16", "64", "1024"}) {
        setenv("RODA_MEASURE_GEMM_DIM", ok, 1);
        CHECK(roda::measure_gemm_dim() == static_cast<std::size_t>(std::atoi(ok)));
    }
    for (const char *bad : {"", "abc", "0", "15", "1025", "-5", "64x", " 64", "99999999999999999999"}) {
        setenv("RODA_MEASURE_GEMM_DIM", bad, 1);
        CHECK(roda::measure_gemm_dim() == roda::kMeasureGemmDim);
    }
    // A medição de verdade, com o GEMM pequeno: o dispositivo de CPU mede e acaba na hora.
    setenv("RODA_MEASURE_GEMM_DIM", "32", 1);
    roda::Registry reg;
    reg.add(roda::make_cpu_backend());
    reg.probe();
    roda::Device *cpu = reg.find("cpu:0");
    CHECK(cpu != nullptr);
    if (cpu != nullptr) {
        const roda::DeviceMeasure m = roda::measure_device(*cpu);
        CHECK(m.gflops > 0.0 && std::isfinite(m.gflops) && m.h2d_bytes_per_s > 0.0);
    }
    // O GEMM que a medição pede tem **a dimensão do ambiente** (um dispositivo falso só conta o gemm): sem a variável, 1024; com ela, o valor dado.
    roda_test::FaultSpec spec;
    spec.has_gemm = true;
    spec.budget = 64ull << 20; // cabe 4 matrizes de 1024^3? não: 4 * 4 MiB = 16 MiB, cabe
    Registry freg;
    freg.add(std::make_unique<roda_test::FaultBackend>(std::vector<roda_test::FaultSpec>{spec}));
    freg.probe();
    auto *fd = static_cast<roda_test::FaultDevice *>(freg.find("fault:0"));
    CHECK(fd != nullptr);
    if (fd != nullptr) {
        setenv("RODA_MEASURE_GEMM_DIM", "48", 1);
        (void)roda::measure_device(*fd);
        CHECK(fd->gemm_dim == 48);
        unsetenv("RODA_MEASURE_GEMM_DIM");
        (void)roda::measure_device(*fd);
        CHECK(fd->gemm_dim == roda::kMeasureGemmDim);
    }
    unsetenv("RODA_MEASURE_GEMM_DIM");
}

int main() {
    test_measure_gemm_dim_env();
    test_owner_scenario();
    test_quantized_encoder_goes_to_ram();
    test_loop_stages_compete();
    test_once_stage_does_not_compete();
    test_gpu_before_cpu();
    test_faster_device_wins();
    test_streamed_seconds();
    test_disk_bound_streaming();
    test_remote_machine_ram_and_disk();
    test_invalid_input();
    return roda_test::finish("plan");
}
