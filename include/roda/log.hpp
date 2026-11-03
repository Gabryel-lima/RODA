/**
 * @file log.hpp
 * @brief Log do RODA: níveis, destino trocável e leitura de `RODA_LOG`.
 * @details O nível inicial vem da variável de ambiente `RODA_LOG` (`error`, `warn`,
 * `info`, `debug`; ausente ou inválida = `warn`). As linhas vão para o stderr, no
 * formato `roda[nivel] mensagem`, a menos que um destino seja instalado com
 * ::roda::log_set_sink (os testes fazem isso para conferir o que foi registrado).
 * Thread-safe: uma linha nunca se mistura com outra.
 */
#pragma once

#include <format>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace roda {

/** @brief Gravidade de uma linha de log; só sai o que for igual ou mais grave que o nível atual. */
enum class LogLevel {
    error = 0, /**< Falha que o usuário precisa ver. */
    warn = 1,  /**< Algo suspeito ou um backend indisponível. Nível padrão. */
    info = 2,  /**< Passos normais (dispositivo achado, pipeline criado). */
    debug = 3, /**< Detalhe para investigar (cada alocação, cada submissão). */
};

/** @brief Destino das linhas: recebe o nível e o texto já formatado (sem quebra de linha). */
using LogSink = std::function<void(LogLevel, std::string_view)>;

/** @brief Nível atual. @return O nível; o primeiro uso lê `RODA_LOG`. */
LogLevel log_level() noexcept;

/** @brief Troca o nível. @param level Novo nível; vale para todas as threads. */
void log_set_level(LogLevel level) noexcept;

/**
 * @brief Converte texto em nível.
 * @param text "error", "warn", "info" ou "debug" (minúsculas).
 * @param out Recebe o nível quando o texto é válido; intocado se não for.
 * @return true se o texto era um nível válido.
 */
bool log_parse_level(std::string_view text, LogLevel &out) noexcept;

/**
 * @brief Instala um destino no lugar do stderr.
 * @param sink O destino; vazio (`{}`) volta para o stderr.
 */
void log_set_sink(LogSink sink);

/**
 * @brief Registra uma linha já formatada.
 * @param level Gravidade; abaixo do nível atual, a linha é descartada.
 * @param text O texto, sem quebra de linha no fim.
 */
void log_write(LogLevel level, std::string_view text);

/**
 * @brief Registra uma linha com formatação do `std::format`.
 * @param level Gravidade; abaixo do nível atual, nada é formatado.
 * @param fmt Formato do `std::format`.
 * @param args Argumentos do formato.
 */
template <class... Args>
void log(LogLevel level, std::format_string<Args...> fmt, Args &&...args) {
    if (static_cast<int>(level) > static_cast<int>(log_level()))
        return;
    log_write(level, std::format(fmt, std::forward<Args>(args)...));
}

} // namespace roda
