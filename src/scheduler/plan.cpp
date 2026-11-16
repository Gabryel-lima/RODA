/**
 * @file plan.cpp
 * @brief Planejador por papéis (D-024, D-042); contrato em roda/plan.hpp.
 */
#include "roda/plan.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numeric>

namespace roda {
namespace {

/** @brief MiB de um tamanho em bytes, para as mensagens. @param bytes Bytes. @return MiB inteiros (arredondado para cima). */
uint64_t mib(uint64_t bytes) { return (bytes + (1ull << 20) - 1) >> 20; }

/** @brief Memória que um estágio pede num dispositivo: pesos mais pico. @param s Estágio. @return Bytes (os dois já limitados a ::kMaxPlanBytes). */
uint64_t need(const PlanStage &s) { return s.weights_bytes + s.peak_bytes; }

/**
 * @brief Confere as entradas.
 * @param devices Dispositivos. @param stages Estágios. @param link Largura de banda.
 * @return Ok, ou ::roda::Errc::invalid_argument com o motivo.
 */
Status validate(std::span<const PlanDevice> devices, std::span<const PlanStage> stages, double link) {
    if (devices.empty())
        return Status(Errc::invalid_argument, "plan needs at least one device");
    if (stages.empty() || stages.size() > kMaxPlanStages)
        return Status(Errc::invalid_argument, std::format("plan needs 1 to {} stages", kMaxPlanStages));
    if (!(link >= 0.0) || !std::isfinite(link))
        return Status(Errc::invalid_argument, "link bandwidth must be a finite number >= 0");
    for (size_t i = 0; i < devices.size(); ++i)
        for (size_t j = i + 1; j < devices.size(); ++j)
            if (devices[i].id == devices[j].id)
                return Status(Errc::invalid_argument, std::format("duplicate device id '{}'", devices[i].id));
    for (size_t i = 0; i < stages.size(); ++i) {
        const PlanStage &s = stages[i];
        if (s.name.empty())
            return Status(Errc::invalid_argument, "a stage has an empty name");
        for (size_t j = i + 1; j < stages.size(); ++j)
            if (stages[j].name == s.name)
                return Status(Errc::invalid_argument, std::format("duplicate stage name '{}'", s.name));
        if (s.weights_bytes > kMaxPlanBytes || s.peak_bytes > kMaxPlanBytes || s.out_bytes > kMaxPlanBytes)
            return Status(Errc::invalid_argument, std::format("stage '{}': a size is above {} bytes (1 TiB)", s.name, kMaxPlanBytes));
    }
    return Status::ok();
}

/**
 * @brief Escolhe o dispositivo de um estágio.
 * @details Cabendo: placa antes de CPU, depois o local antes do remoto (sem rede e sem copiar o modelo), depois o mais rápido medido (só quando os dois têm `gflops`), depois o de mais sobra, depois a ordem dada.
 * Não cabendo em nenhum: placa antes de CPU (o cálculo continua numa placa), depois o de mais sobra, depois o local, depois a ordem dada.
 * @param devices Dispositivos. @param room Memória disponível de cada um para este estágio (mesma ordem de `devices`).
 * @param s Estágio. @param[out] fits Recebe true se pesos e pico cabem no escolhido.
 * @return Índice do dispositivo escolhido.
 */
size_t choose(std::span<const PlanDevice> devices, std::span<const uint64_t> room, const PlanStage &s, bool &fits) {
    // a é melhor que b? `room_first` decide se a sobra vem antes do local (só quando nada cabe).
    auto better = [&](size_t a, size_t b, bool room_first) {
        if (devices[a].is_cpu != devices[b].is_cpu)
            return !devices[a].is_cpu;
        if (!room_first && devices[a].remote != devices[b].remote)
            return !devices[a].remote;
        if (!room_first && devices[a].gflops > 0 && devices[b].gflops > 0 && devices[a].gflops != devices[b].gflops)
            return devices[a].gflops > devices[b].gflops;
        if (room[a] != room[b])
            return room[a] > room[b];
        if (devices[a].remote != devices[b].remote)
            return !devices[a].remote;
        return a < b;
    };
    size_t best = devices.size();
    for (size_t i = 0; i < devices.size(); ++i)
        if (room[i] >= need(s) && (best == devices.size() || better(i, best, false)))
            best = i;
    fits = best != devices.size();
    if (fits)
        return best;
    best = 0;
    for (size_t i = 1; i < devices.size(); ++i)
        if (better(i, best, true))
            best = i;
    return best;
}

/**
 * @brief Preenche o resultado de um estágio no dispositivo escolhido.
 * @param s Estágio. @param d Dispositivo. @param room Memória disponível nele. @param fits Se cabe.
 * @return A colocação, com o motivo.
 */
StagePlacement place(const PlanStage &s, const PlanDevice &d, uint64_t room, bool fits, uint64_t ram_bytes, double disk_bytes_per_s) { // ram e disco: os da máquina do dispositivo
    StagePlacement p;
    p.stage = s.name;
    p.device_id = d.id;
    p.fits = fits;
    if (fits) {
        p.streamed_seconds_per_run = 0.0;
        p.resident_bytes = s.weights_bytes;
        p.reason = std::format("{} MiB of weights and {} MiB of working memory fit in the {} MiB left on {}{}", mib(s.weights_bytes),
                               mib(s.peak_bytes), mib(room), d.id, d.is_cpu ? " (CPU and RAM: slower than a GPU)" : "");
        return p;
    }
    const uint64_t avail = room > s.peak_bytes ? room - s.peak_bytes : 0;
    p.resident_bytes = std::min(s.weights_bytes, avail);
    p.streamed_bytes_per_run = s.weights_bytes - p.resident_bytes;
    // Pesos maiores que a RAM local não ficam no cache do sistema: cada execução os lê do disco, e o disco limita junto com a escrita no dispositivo.
    p.from_disk = ram_bytes > 0 && s.weights_bytes > ram_bytes;
    double bw = d.h2d_bytes_per_s;
    if (p.from_disk && disk_bytes_per_s > 0)
        bw = bw > 0 ? std::min(bw, disk_bytes_per_s) : disk_bytes_per_s;
    if (bw > 0)
        p.streamed_seconds_per_run = static_cast<double>(p.streamed_bytes_per_run) / bw;
    p.reason = std::format("does not fit in any device ({} MiB needed, most room {} MiB on {}): {} MiB stay resident, {} MiB are brought in again on every run", mib(need(s)),
                           mib(room), d.id, mib(p.resident_bytes), mib(p.streamed_bytes_per_run));
    return p;
}

} // namespace

Result<Plan> plan_placement(std::span<const PlanDevice> devices, std::span<const PlanStage> stages, double link_bytes_per_s, double disk_bytes_per_s) {
    if (Status v = validate(devices, stages, link_bytes_per_s); !v.is_ok())
        return v;
    if (!(disk_bytes_per_s >= 0.0) || !std::isfinite(disk_bytes_per_s))
        return Status(Errc::invalid_argument, "disk bandwidth must be a finite number >= 0");
    // A RAM de cada lado: o maior orçamento entre os dispositivos de CPU daquele lado (0 = não há um: não se sabe se os pesos cabem na RAM).
    uint64_t ram_local = 0, ram_remote = 0;
    for (const PlanDevice &d : devices)
        if (d.is_cpu)
            (d.remote ? ram_remote : ram_local) = std::max(d.remote ? ram_remote : ram_local, d.memory_bytes);
    // Disco e RAM da máquina de um dispositivo: o do próprio dispositivo se veio medido; senão o padrão local (e "não medido" para um remoto).
    auto ram_of = [&](const PlanDevice &d) { return d.remote ? ram_remote : ram_local; };
    auto disk_of = [&](const PlanDevice &d) { return d.disk_bytes_per_s > 0 ? d.disk_bytes_per_s : (d.remote ? 0.0 : disk_bytes_per_s); };
    Plan plan;
    plan.placements.resize(stages.size());

    // Estágios em laço: pesos residentes, do maior ao menor, disputando a memória de cada dispositivo.
    std::vector<uint64_t> left(devices.size());
    for (size_t i = 0; i < devices.size(); ++i)
        left[i] = devices[i].memory_bytes;
    std::vector<size_t> order(stages.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return stages[a].weights_bytes > stages[b].weights_bytes; });
    for (size_t idx : order) {
        const PlanStage &s = stages[idx];
        if (s.runs != StageRuns::loop)
            continue;
        bool fits = false;
        const size_t d = choose(devices, left, s, fits);
        plan.placements[idx] = place(s, devices[d], left[d], fits, ram_of(devices[d]), disk_of(devices[d]));
        left[d] -= std::min(left[d], plan.placements[idx].resident_bytes);
    }
    // Estágios de uma vez: cada um contra a memória inteira (rodam antes e descarregam).
    std::vector<uint64_t> full(devices.size());
    for (size_t i = 0; i < devices.size(); ++i)
        full[i] = devices[i].memory_bytes;
    for (size_t idx = 0; idx < stages.size(); ++idx) {
        const PlanStage &s = stages[idx];
        if (s.runs != StageRuns::once)
            continue;
        bool fits = false;
        const size_t d = choose(devices, full, s, fits);
        plan.placements[idx] = place(s, devices[d], full[d], fits, ram_of(devices[d]), disk_of(devices[d]));
    }

    auto remote_of = [&](const std::string &id) {
        for (const PlanDevice &d : devices)
            if (d.id == id)
                return d.remote;
        return false;
    };
    // O disco que vale para o dispositivo em que o estágio ficou (o dele, se medido; senão o padrão local).
    auto disk_for = [&](const std::string &id) {
        for (const PlanDevice &d : devices)
            if (d.id == id)
                return disk_of(d);
        return 0.0;
    };
    for (size_t i = 0; i < stages.size(); ++i) {
        const StagePlacement &p = plan.placements[i];
        if (!p.fits)
            plan.warnings.push_back(std::format(
                "stage '{}' does not fit: {} MiB are brought in again on every run (the weights move, not only the results){}", p.stage, mib(p.streamed_bytes_per_run),
                p.streamed_seconds_per_run < 0
                    ? std::string()
                    : p.from_disk && disk_for(p.device_id) > 0
                          ? std::format("; reading them from disk and writing them to the device takes {:.1f} s per run", p.streamed_seconds_per_run)
                          : p.from_disk ? std::format("; at least {:.1f} s per run, because the weights exceed the RAM of the machine that has this device and come from its disk, whose speed was not given", p.streamed_seconds_per_run)
                                        : std::format("; at the measured RAM-to-device bandwidth that is {:.1f} s per run", p.streamed_seconds_per_run)));
        if (remote_of(p.device_id))
            plan.warnings.push_back(std::format("stage '{}' runs on {}, a device on another machine: the model file must already be there (copy it with 'roda model-put')",
                                                p.stage, p.device_id));
        if (i + 1 < stages.size() && remote_of(p.device_id) != remote_of(plan.placements[i + 1].device_id)) {
            StageTransfer t;
            t.from = stages[i].name;
            t.to = stages[i + 1].name;
            t.bytes = stages[i].out_bytes;
            t.seconds = link_bytes_per_s > 0 ? static_cast<double>(t.bytes) / link_bytes_per_s : -1.0;
            plan.transfers.push_back(t);
        }
    }
    if (!plan.transfers.empty() && link_bytes_per_s <= 0)
        plan.warnings.push_back("the network bandwidth was not given: transfer times are unknown (use --link-mib-s)");
    plan.warnings.push_back("this plan checks memory and counts bytes moved; it does not estimate compute time");
    return plan;
}

} // namespace roda
