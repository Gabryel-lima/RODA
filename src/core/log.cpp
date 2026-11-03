/**
 * @file log.cpp
 * @brief Implementação do log: nível global atômico, destino protegido por mutex.
 */
#include "roda/log.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace roda {
namespace {

/** @brief Nível atual; -1 = ainda não leu `RODA_LOG`. Escrito por log_set_level e pelo primeiro uso. */
std::atomic<int> g_level{-1};

/** @brief Protege ::roda::g_sink e a escrita no stderr (uma linha inteira por vez). */
std::mutex g_sink_mutex;

/** @brief Destino instalado por ::roda::log_set_sink; vazio = stderr. */
LogSink g_sink;

/**
 * @brief Nome do nível como aparece na linha.
 * @param level O nível.
 * @return Texto estático.
 */
const char *level_name(LogLevel level) {
    switch (level) {
    case LogLevel::error: return "error";
    case LogLevel::warn: return "warn";
    case LogLevel::info: return "info";
    case LogLevel::debug: return "debug";
    }
    return "?";
}

} // namespace

bool log_parse_level(std::string_view text, LogLevel &out) noexcept {
    for (LogLevel l : {LogLevel::error, LogLevel::warn, LogLevel::info, LogLevel::debug}) {
        if (text == level_name(l)) {
            out = l;
            return true;
        }
    }
    return false;
}

LogLevel log_level() noexcept {
    int v = g_level.load(std::memory_order_relaxed);
    if (v < 0) {
        LogLevel l = LogLevel::warn;
        if (const char *env = std::getenv("RODA_LOG"))
            log_parse_level(env, l);
        v = static_cast<int>(l);
        int expected = -1;
        g_level.compare_exchange_strong(expected, v);
        v = g_level.load(std::memory_order_relaxed);
    }
    return static_cast<LogLevel>(v);
}

void log_set_level(LogLevel level) noexcept { g_level.store(static_cast<int>(level)); }

void log_set_sink(LogSink sink) {
    std::lock_guard lock(g_sink_mutex);
    g_sink = std::move(sink);
}

void log_write(LogLevel level, std::string_view text) {
    if (static_cast<int>(level) > static_cast<int>(log_level()))
        return;
    std::lock_guard lock(g_sink_mutex);
    if (g_sink) {
        g_sink(level, text);
        return;
    }
    std::fprintf(stderr, "roda[%s] %.*s\n", level_name(level), static_cast<int>(text.size()), text.data());
}

} // namespace roda
