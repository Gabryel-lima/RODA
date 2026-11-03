/**
 * @file check.hpp
 * @brief Mini-arcabouço de teste sem dependências: ::CHECK, ::CHECK_OK, ::CHECK_ERRC e
 * o código de saída padrão do CTest para "pulado".
 * @details Cada teste é um executável: conta as falhas, imprime cada uma com arquivo e
 * linha e devolve 1 se houve alguma. ::RODA_TEST_SKIP (77) é lido como "pulado" pelo
 * CTest (`SKIP_RETURN_CODE`): usado quando o hardware do teste não existe na máquina,
 * para nunca transformar "não testado" em "passou".
 */
#pragma once

#include "roda/status.hpp"

#include <cstdio>
#include <string>

/** @brief Código de saída que o CTest lê como "pulado" (`SKIP_RETURN_CODE 77`). */
#define RODA_TEST_SKIP 77

/** @brief Falhas acumuladas no executável de teste. */
inline int g_failures = 0;

/** @brief Confere uma condição; falha imprime a expressão e continua. */
#define CHECK(cond)                                                                                              \
    do {                                                                                                         \
        if (!(cond)) {                                                                                           \
            std::fprintf(stderr, "%s:%d: FALHOU: %s\n", __FILE__, __LINE__, #cond);                              \
            ++g_failures;                                                                                        \
        }                                                                                                        \
    } while (0)

/** @brief Confere que um ::roda::Status (ou Result) é sucesso; falha imprime a mensagem. */
#define CHECK_OK(expr)                                                                                           \
    do {                                                                                                         \
        ::roda::Status check_s_ = ::roda_test::as_status(expr);                                                       \
        if (!check_s_.is_ok()) {                                                                                 \
            std::fprintf(stderr, "%s:%d: FALHOU: %s -> %s\n", __FILE__, __LINE__, #expr,                         \
                         check_s_.to_string().c_str());                                                          \
            ++g_failures;                                                                                        \
        }                                                                                                        \
    } while (0)

/** @brief Confere o ::roda::Errc de um Status (ou Result). */
#define CHECK_ERRC(expr, errc)                                                                                   \
    do {                                                                                                         \
        ::roda::Status check_s_ = ::roda_test::as_status(expr);                                                  \
        if (check_s_.code() != (errc)) {                                                                         \
            std::fprintf(stderr, "%s:%d: FALHOU: %s deu %s, esperado %s\n", __FILE__, __LINE__, #expr,           \
                         check_s_.to_string().c_str(), std::string(::roda::errc_name(errc)).c_str());             \
            ++g_failures;                                                                                        \
        }                                                                                                        \
    } while (0)

namespace roda_test {

/** @brief Status de um Status. @param s O status. @return Cópia. */
inline roda::Status as_status(const roda::Status &s) { return s; }

/** @brief Status de um Result. @param r O resultado. @return ok ou o erro. */
template <class T>
inline roda::Status as_status(const roda::Result<T> &r) {
    return r.status();
}

/** @brief Fim do teste: imprime o resumo. @param name Nome do teste. @return Código de saída (0 ou 1). */
inline int finish(const char *name) {
    if (g_failures)
        std::fprintf(stderr, "%s: %d falha(s)\n", name, g_failures);
    else
        std::printf("%s: ok\n", name);
    return g_failures ? 1 : 0;
}

} // namespace roda_test
