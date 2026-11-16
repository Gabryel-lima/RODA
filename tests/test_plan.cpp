/**
 * @file test_plan.cpp
 * @brief Testes do planejador por papéis (::roda::plan_placement, D-042): função pura, sem hardware.
 * @details O cenário principal é o do dono (H-049): LTX-2.5 no ComfyUI com 6 GB (RTX 4050 local), 8 GB (RX 5700 remota), 8 GB de RAM no notebook e 16 GB no
 * desktop; as contas usam os tamanhos do log (modelo de difusão 20 484 MB, codificador de texto 14 612 MB, VAE 1 404 MB).
 */
#include "check.hpp"
#include "roda/plan.hpp"

#include <algorithm>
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
    CHECK(warns(p, "model file must already be there"));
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

int main() {
    test_owner_scenario();
    test_quantized_encoder_goes_to_ram();
    test_loop_stages_compete();
    test_once_stage_does_not_compete();
    test_gpu_before_cpu();
    test_invalid_input();
    return roda_test::finish("plan");
}
