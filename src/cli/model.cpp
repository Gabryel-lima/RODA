/**
 * @file model.cpp
 * @brief `roda model-put`: envia um arquivo de modelo a um servidor remoto (D-044); a regra e o protocolo moram em ::roda::remote_put_model.
 */
#include "cli.hpp"
#include "roda/remote.hpp"

#include <cstdio>
#include <filesystem>
#include <format>

namespace roda::cli {

int cmd_model_put(const Registry &reg, const std::string &file, const std::string &name, bool resume) {
    Device *remote = nullptr;
    for (Device *d : reg.devices())
        if (d->info().backend.starts_with("remote")) {
            remote = d;
            break;
        }
    if (remote == nullptr) {
        std::fprintf(stderr, "roda: model-put needs a --remote server that is up\n");
        std::fprintf(stderr, "roda: hint: start 'roda serve --model-dir DIR' on the other machine first (it only accepts model files when given a directory)\n");
        return 1;
    }
    const std::string remote_name = name.empty() ? std::filesystem::path(file).filename().string() : name;
    int last_pct = -1;
    uint64_t resumed = 0;
    const Status st = remote_put_model(*remote, file, remote_name, [&](uint64_t sent, uint64_t total) {
        const int pct = static_cast<int>(sent * 100 / total);
        if (pct != last_pct && pct % 5 == 0) { // a cada 5%: o suficiente para um arquivo de dezenas de GB sem inundar o terminal
            std::fprintf(stderr, "  sent %s of %s (%d%%)\n", mib(sent).c_str(), mib(total).c_str(), pct);
            last_pct = pct;
        }
    }, resume, &resumed);
    if (!st.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", st.message().c_str());
        if (st.code() == Errc::not_supported)
            std::fprintf(stderr, "roda: hint: start the server with 'roda serve --model-dir DIR' (it refuses model files otherwise)\n");
        return 1;
    }
    if (resumed > 0)
        std::printf("resumed from the %s the server already had\n", mib(resumed).c_str());
    std::printf("sent '%s' as '%s' to %s; the server checked the sha256 and the size before publishing it\n", file.c_str(), remote_name.c_str(), remote->info().id.c_str());
    return 0;
}

} // namespace roda::cli
