/**
 * @file info.cpp
 * @brief `roda info`: backends (com o motivo quando indisponíveis) e dispositivos com as capacidades.
 */
#include "cli.hpp"

#include "roda/build_info.hpp"
#include "roda/version.hpp"

#include <cstdio>

namespace roda::cli {
namespace {

/** @brief "unknown" para 0, senão MiB. @param bytes Bytes. @return Texto. */
/** @brief Acima disto (1 TiB) o valor é o "sem limite" que alguns drivers devolvem (a NVIDIA diz 16 EiB), em bytes. */
constexpr uint64_t kNoRealLimitBytes = 1ull << 40;

std::string mib_or_unknown(uint64_t bytes) { return bytes ? mib(bytes) : "unknown"; }

/** @brief Como mib_or_unknown, mas um valor irreal ("sem limite" do driver) vira "no limit reported". @param bytes Bytes; 0 = desconhecido. @return Texto. */
std::string limit_text(uint64_t bytes) {
    return bytes > kNoRealLimitBytes ? "no limit reported by the driver" : mib_or_unknown(bytes);
}

/** @brief "yes"/"no". @param b Valor. @return Texto estático. */
const char *yn(bool b) { return b ? "yes" : "no"; }

/** @brief Saída JSON do `info`. @param reg Registro. */
void info_json(const Registry &reg) {
    JsonWriter j;
    j.begin_object().field("version", kVersion).field("commit", kGitCommit).key("backends").begin_array();
    for (const auto &r : reg.reports()) {
        j.begin_object()
            .field("name", r.name)
            .field("state", backend_state_name(r.state))
            .field("detail", r.detail)
            .field("devices", r.device_count)
            .key("skipped")
            .begin_array();
        for (const auto &s : r.skipped)
            j.value(s);
        j.end_array().end_object();
    }
    j.end_array().key("devices").begin_array();
    for (const Device *d : reg.devices()) {
        const auto &i = d->info();
        j.begin_object()
            .field("id", i.id)
            .field("backend", i.backend)
            .field("name", i.name)
            .field("type", device_type_name(i.type))
            .field("vendor_id", i.vendor_id)
            .field("device_id", i.device_id)
            .field("pci_address", i.pci_address)
            .field("driver", i.driver)
            .field("api_version", i.api_version)
            .field("device_local_bytes", i.device_local_bytes)
            .field("budget_bytes", d->memory_budget())
            .field("free_bytes_at_probe", i.free_bytes_at_probe)
            .field("is_software", i.is_software)
            .field("max_workgroup_size", i.max_workgroup_size)
            .field("subgroup_size", i.subgroup_size)
            .field("max_allocation_bytes", i.max_allocation_bytes)
            .field("max_kernel_buffer_bytes", i.max_kernel_buffer_bytes)
            .field("fp64", i.supports_fp64)
            .field("fp16", i.supports_fp16)
            .field("int8", i.supports_int8)
            .field("device_timer", i.has_device_timer)
            .field("reduce_sum", i.has_reduce_sum)
            .field("gemm", i.has_gemm)
            .field("gemm_f16", i.has_gemm_f16)
            .field("gemm_bf16", i.has_gemm_bf16)
            .field("dense", i.has_dense)
            .field("dense_f16", i.has_dense_f16)
            .field("dense_bf16", i.has_dense_bf16)
            .end_object();
    }
    j.end_array().key("power").begin_array();
    for (const PowerFinding &f : analyze_power(read_power_inputs()))
        j.begin_object().field("device", f.device).field("state", f.state).field("at_max", at_max_name(f.at_max)).field("raise", f.raise).field("undo", f.undo).field("basis", f.basis).end_object();
    j.end_array().end_object();
    std::printf("%s\n", j.str().c_str());
}

} // namespace

int cmd_info(const Registry &reg, bool json) {
    if (json) {
        info_json(reg);
        return 0;
    }
    std::printf("%s\n\nBackends:\n", version_line().c_str());
    for (const auto &r : reg.reports()) {
        std::printf("  %-8s %-12s devices=%zu%s%s\n", r.name.c_str(), std::string(backend_state_name(r.state)).c_str(),
                    r.device_count, r.detail.empty() ? "" : "  ", r.detail.c_str());
        for (const auto &s : r.skipped)
            std::printf("           skipped: %s\n", s.c_str());
    }
    std::printf("\nDevices:\n");
    for (const Device *d : reg.devices()) {
        const auto &i = d->info();
        std::printf("  %-10s %s\n", i.id.c_str(), i.name.c_str());
        std::printf("             what: %s\n", device_detail(i).c_str());
        if (i.vendor_id != 0)
            std::printf("             type=%s%s vendor=%s (PCI 0x%04x) device=0x%04x\n", std::string(device_type_name(i.type)).c_str(),
                        i.is_software ? " (software)" : "", vendor_name(i.vendor_id).c_str(), i.vendor_id, i.device_id);
        if (!i.pci_address.empty())
            std::printf("             pci address=%s\n", i.pci_address.c_str());
        else
            std::printf("             type=%s%s (no PCI ids: not a PCI device)\n", std::string(device_type_name(i.type)).c_str(),
                        i.is_software && i.backend != "cpu" ? " (software)" : "");
        std::printf("             driver=%s%s%s\n", i.driver.empty() ? "unknown" : i.driver.c_str(),
                    i.api_version.empty() ? "" : (i.backend == "vulkan" ? "  vulkan_api=" : "  api="), i.api_version.c_str());
        std::printf("             memory=%s budget=%s free_at_probe=%s\n", mib(i.device_local_bytes).c_str(),
                    mib(d->memory_budget()).c_str(), mib_or_unknown(i.free_bytes_at_probe).c_str());
        std::printf("             limits: max_alloc=%s max_kernel_buffer=%s workgroup=%u subgroup=%u\n",
                    limit_text(i.max_allocation_bytes).c_str(), limit_text(i.max_kernel_buffer_bytes).c_str(),
                    i.max_workgroup_size, i.subgroup_size);
        std::printf("             features: fp64=%s fp16=%s int8=%s device_timer=%s\n", yn(i.supports_fp64),
                    yn(i.supports_fp16), yn(i.supports_int8), yn(i.has_device_timer));
        std::printf("             operations: saxpy=yes reduce_sum=%s gemm=%s gemm_f16=%s gemm_bf16=%s dense=%s dense_f16=%s dense_bf16=%s\n",
                    yn(i.has_reduce_sum), yn(i.has_gemm), yn(i.has_gemm_f16), yn(i.has_gemm_bf16), yn(i.has_dense), yn(i.has_dense_f16),
                    yn(i.has_dense_bf16));
    }
    // Energia (D-040, D-050): só leitura; os comandos são MOSTRADOS, nunca executados.
    const std::vector<PowerFinding> power = analyze_power(read_power_inputs());
    if (!power.empty()) {
        std::printf("\nPower (read only; RODA never changes it: the commands below are for you to run, with the way back):\n");
        for (const PowerFinding &f : power) {
            std::printf("  %s\n             state: %s\n             at maximum: %s\n", f.device.c_str(), f.state.c_str(), std::string(at_max_name(f.at_max)).c_str());
            if (!f.raise.empty())
                std::printf("             raise: %s\n             undo:  %s\n", f.raise.c_str(), f.undo.c_str());
            std::printf("             basis: %s\n", f.basis.c_str());
        }
    }
    return 0;
}

} // namespace roda::cli
