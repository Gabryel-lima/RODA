/**
 * @file serve.cpp
 * @brief `roda serve` e `roda keygen` (Fase 4, D-009).
 * @details O `serve` bloqueia SIGINT e SIGTERM em todas as threads e espera por eles com
 * `sigwait`: Ctrl+C encerra limpo (derruba as conexões, libera os buffers dos clientes).
 */
#include "cli.hpp"

#include "roda/remote.hpp"

#include <cstdio>
#if !defined(_WIN32) // sinais só no servidor, que só existe no Linux (D-036)
#include <csignal>
#include <pthread.h>
#endif

namespace roda::cli {

int cmd_keygen(const std::string &out) {
    if (Status s = create_key_file(out); !s.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", s.to_string().c_str());
        return 1;
    }
    std::printf("key written to %s (mode 0600). Copy it to the other machine over a trusted channel.\n",
                out.c_str());
    return 0;
}

int cmd_serve(const Registry &reg, const ServeOptions &opt) {
    auto key = load_key(opt.key_file);
    if (!key.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", key.status().to_string().c_str());
        return 1;
    }
#if defined(_WIN32)
    // Servidor ainda não portado (D-036): diz isso com o motivo em vez de abrir e não servir.
    (void)reg;
    std::fprintf(stderr, "roda: serve is not available on Windows yet (Linux only for now); the client side works: --remote HOST:PORT\n");
    return 1;
#else
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    sigaddset(&set, SIGTERM);
    pthread_sigmask(SIG_BLOCK, &set, nullptr); // antes de criar threads: elas herdam a máscara

    ServerOptions so;
    so.bind = opt.host;
    so.port = opt.port;
    so.key = std::move(key).value();
    so.max_payload = opt.max_payload;
    so.max_connections = opt.max_connections;
    so.idle_timeout_ms = opt.idle_timeout_s == 0 ? -1 : static_cast<int>(opt.idle_timeout_s) * 1000;
    so.model_dir = opt.model_dir;
    so.max_model_bytes = static_cast<uint64_t>(opt.max_model_gib) << 30;
    so.max_model_total_bytes = static_cast<uint64_t>(opt.model_quota_gib) << 30;
    Server srv(reg, so);
    if (Status s = srv.start(); !s.is_ok()) {
        std::fprintf(stderr, "roda: %s\n", s.to_string().c_str());
        return 1;
    }
    std::printf("%s\nlistening on %s:%u with %zu device(s); Ctrl+C to stop\n", version_line().c_str(),
                opt.host.c_str(), static_cast<unsigned>(srv.port()), reg.devices().size());
    for (const Device *d : reg.devices())
        std::printf("  %s  %s\n    (%s)\n", d->info().id.c_str(), d->info().name.c_str(), device_detail(d->info()).c_str());
    if (opt.host != "127.0.0.1" && opt.host != "::1")
        std::printf("warning: listening beyond this machine; traffic is authenticated but NOT encrypted\n");
    std::fflush(stdout);
    int sig = 0;
    sigwait(&set, &sig);
    srv.stop();
    const ServerStats st = srv.stats();
    std::printf("stopped (signal %d): %llu connection(s), %llu request(s), %llu auth failure(s), %llu rejected\n", sig,
                static_cast<unsigned long long>(st.connections), static_cast<unsigned long long>(st.requests),
                static_cast<unsigned long long>(st.auth_failures), static_cast<unsigned long long>(st.rejected));
    return 0;
#endif
}

bool parse_host_port(std::string_view text, std::string &host, uint16_t &port) {
    std::string_view h, p;
    if (!text.empty() && text.front() == '[') { // [::1]:7700
        const auto close = text.find(']');
        if (close == std::string_view::npos || close + 1 >= text.size() || text[close + 1] != ':')
            return false;
        h = text.substr(1, close - 1);
        p = text.substr(close + 2);
    } else {
        const auto colon = text.rfind(':');
        if (colon == std::string_view::npos)
            return false;
        h = text.substr(0, colon);
        p = text.substr(colon + 1);
        if (h.find(':') != std::string_view::npos)
            return false; // IPv6 sem colchetes é ambíguo
    }
    if (h.empty() || p.empty() || p.size() > 5)
        return false;
    unsigned v = 0;
    for (char c : p) {
        if (c < '0' || c > '9')
            return false;
        v = v * 10 + static_cast<unsigned>(c - '0');
    }
    if (v > 65535)
        return false;
    host = std::string(h);
    port = static_cast<uint16_t>(v);
    return true;
}

} // namespace roda::cli
