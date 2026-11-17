/**
 * @file apply.cpp
 * @brief `roda apply`: executa o plano inteiro de uma vez (D-048): mede e planeja, leva a cada máquina escolhida o modelo de que o estágio dela precisa, e planeja de novo com o disco do servidor medido de lá.
 */
#include "cli.hpp"
#include "roda/remote.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <format>

namespace roda::cli {
namespace {

/** @brief O dispositivo (da lista do plano) com este id. @param run O plano. @param id Id. @return O dispositivo, ou NULL se não está na lista. */
Device *source_of(const PlanRun &run, const std::string &id) {
    for (std::size_t i = 0; i < run.devs.size(); ++i)
        if (run.devs[i].id == id)
            return run.sources[i];
    return nullptr;
}

} // namespace

int cmd_apply(const Registry &reg, const ApplyOptions &opt) {
    namespace fs = std::filesystem;
    // Confere os arquivos locais ANTES de medir qualquer coisa (medir leva segundos; um erro de digitação deve falhar na hora e não deixar nada copiado).
    struct LocalFile {
        uint64_t size = 0;  // tamanho, em bytes
        std::string name;   // nome na pasta de modelos do servidor
    };
    std::vector<LocalFile> locals;
    for (const ApplyModel &m : opt.models) {
        LocalFile lf;
        std::error_code ec;
        if (!fs::is_regular_file(m.path, ec) || (lf.size = fs::file_size(m.path, ec), ec || lf.size == 0)) {
            std::fprintf(stderr, "roda: '%s' (the model of stage '%s') is not a non-empty regular file\n", m.path.c_str(), m.stage.c_str());
            return 1;
        }
        lf.name = fs::path(m.path).filename().string();
        if (!is_valid_model_name(lf.name)) {
            std::fprintf(stderr, "roda: the file name '%s' is not valid on the server (1 to %zu characters of A-Z a-z 0-9 . _ - not starting with a dot)\n", lf.name.c_str(), kMaxModelNameBytes);
            std::fprintf(stderr, "roda: hint: rename the file, or send it by hand with 'roda model-put --file PATH --name NAME'\n");
            return 1;
        }
        locals.push_back(std::move(lf));
    }
    std::printf("Apply: 1) plan with the devices measured, 2) bring each model to the machine its stage runs on, 3) plan again with that server's disk measured\n\n");
    PlanOptions first = opt.plan;
    first.measure = true;
    first.remote_model.clear(); // o arquivo ainda pode não estar lá: o disco do servidor só entra depois da cópia
    PlanRun run;
    if (const int rc = compute_plan(reg, first, run); rc != 0)
        return rc;
    std::printf("Step 1 of 3, the plan before copying:\n");
    for (std::size_t i = 0; i < run.plan.placements.size(); ++i) {
        const StagePlacement &s = run.plan.placements[i];
        std::printf("  %-14s -> %-10s %s\n", s.stage.c_str(), s.device_id.c_str(), s.fits ? "fits" : "DOES NOT FIT");
    }
    // Junta cada modelo com o dispositivo do estágio dele (os arquivos locais já foram conferidos acima).
    struct Job {
        const ApplyModel *model = nullptr; // o pedido
        std::string name;                  // nome na pasta de modelos do servidor
        uint64_t size = 0;                 // tamanho local, em bytes
        Device *remote = nullptr;          // o dispositivo remoto do estágio; NULL = local
        std::string device_id;             // dispositivo do estágio
    };
    std::vector<Job> jobs;
    for (std::size_t mi = 0; mi < opt.models.size(); ++mi) {
        const ApplyModel &m = opt.models[mi];
        Job j;
        j.model = &m;
        j.size = locals[mi].size;
        j.name = locals[mi].name;
        const auto it = std::find_if(run.plan.placements.begin(), run.plan.placements.end(), [&](const StagePlacement &s) { return s.stage == m.stage; });
        if (it == run.plan.placements.end()) {
            std::fprintf(stderr, "roda: --model names stage '%s', which is not among the --stage\n", m.stage.c_str());
            return 1;
        }
        j.device_id = it->device_id;
        Device *d = source_of(run, j.device_id);
        j.remote = (d != nullptr && d->info().backend == "remote") ? d : nullptr;
        jobs.push_back(std::move(j));
    }
    std::printf("\nStep 2 of 3, the models:\n");
    if (jobs.empty())
        std::printf("  no --model given: nothing to copy\n");
    std::vector<std::string> delivered; // estágios cujo arquivo está no servidor (enviado agora ou já lá): a nota "copie o modelo" deixa de valer para eles
    std::string disk_probe; // o maior modelo que ficou num servidor: o disco dele é medido nesse arquivo
    uint64_t disk_probe_size = 0;
    for (const Job &j : jobs) {
        const char *stage = j.model->stage.c_str();
        if (j.remote == nullptr) {
            std::printf("  %-14s %s (%s) stays here: stage runs on %s, nothing to copy\n", stage, j.model->path.c_str(), mib(j.size).c_str(), j.device_id.c_str());
            continue;
        }
        auto stat = remote_model_stat(*j.remote, j.name);
        if (!stat.is_ok()) {
            std::fprintf(stderr, "roda: %s: %s\n", j.device_id.c_str(), stat.status().message().c_str());
            if (stat.status().code() == Errc::not_supported)
                std::fprintf(stderr, "roda: hint: start the server with 'roda serve --model-dir DIR' (it refuses model files otherwise)\n");
            return 1;
        }
        if (stat.value().exists && stat.value().size == j.size && !opt.force) {
            std::printf("  %-14s '%s' is already on %s with the same size (%s); the content was NOT compared (use --force to send it again)\n", stage, j.name.c_str(), j.device_id.c_str(),
                        mib(j.size).c_str());
        } else if (opt.dry_run) {
            std::printf("  %-14s would send '%s' (%s) to %s%s (--dry-run: nothing was sent)\n", stage, j.name.c_str(), mib(j.size).c_str(), j.device_id.c_str(),
                        stat.value().exists ? ", replacing the file there" : "");
            continue; // sem cópia, o arquivo pode não estar lá: não mede o disco dele
        } else {
            uint64_t resumed = 0;
            int last_pct = -1;
            const Status st = remote_put_model(*j.remote, j.model->path, j.name, [&](uint64_t sent, uint64_t total) {
                const int pct = static_cast<int>(sent * 100 / total);
                if (pct != last_pct && pct % 10 == 0) {
                    std::fprintf(stderr, "    %s: sent %s of %s (%d%%)\n", stage, mib(sent).c_str(), mib(total).c_str(), pct);
                    last_pct = pct;
                }
            }, !opt.force, &resumed);
            if (!st.is_ok()) {
                std::fprintf(stderr, "roda: sending '%s' to %s failed: %s\n", j.name.c_str(), j.device_id.c_str(), st.message().c_str());
                std::fprintf(stderr, "roda: hint: run the same command again: the server keeps the part it received and the next run resumes from it\n");
                return 1;
            }
            std::printf("  %-14s sent '%s' (%s) to %s%s; the server checked the sha256 and the size\n", stage, j.name.c_str(), mib(j.size).c_str(), j.device_id.c_str(),
                        resumed > 0 ? std::format(", resuming from the {} it already had", mib(resumed)).c_str() : "");
        }
        delivered.push_back(j.model->stage);
        if (j.size > disk_probe_size) {
            disk_probe = j.name;
            disk_probe_size = j.size;
        }
    }
    std::printf("\nStep 3 of 3, the plan with the servers' disks measured:\n");
    PlanOptions second = opt.plan;
    second.measure = false; // as medidas vêm da primeira passada
    second.remote_model = disk_probe;
    PlanRun final_run;
    if (const int rc = compute_plan(reg, second, final_run, &run); rc != 0)
        return rc;
    auto &warn = final_run.plan.warnings;
    warn.erase(std::remove_if(warn.begin(), warn.end(), [&](const std::string &w) {
                   return w.find("the model file must already be there") != std::string::npos &&
                          std::any_of(delivered.begin(), delivered.end(), [&](const std::string &s) { return w.starts_with(std::format("stage '{}' runs on", s)); });
               }), warn.end());
    return print_plan(second, final_run);
}

} // namespace roda::cli
