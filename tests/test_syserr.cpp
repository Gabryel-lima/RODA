/**
 * @file test_syserr.cpp
 * @brief O texto de erro do sistema sai em inglês mesmo quando o processo hospedeiro está num locale traduzido (D-059).
 * @details Não roda sozinho: o invólucro `tools_syserr_locale` (tests/tools_test.sh) monta, em pasta temporária e sem root, o locale
 * `pt_BR` (`localedef`) e um catálogo `libc.mo` que traduz algumas mensagens, e passa a pasta em `RODA_TEST_CATALOG`. Aqui o
 * programa ativa esse locale (como faria uma aplicação que chama `setlocale(LC_ALL, "")`) e confere que o `strerror` cru **virou
 * português** (a premissa: sem isso o teste não provaria nada, e então sai pulado, 77) e que `system_error_text` e
 * `resolver_error_text` continuam em inglês. Sai 0 se passou, 1 se falhou, 77 se o locale ou o catálogo não ficaram de pé.
 */
#include "check.hpp"
#include "transport/sock.hpp"

#include <cerrno>
#include <clocale>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <libintl.h>
#include <string>

using namespace roda;
namespace tp = roda::transport;

int main() {
    const char *catalog = std::getenv("RODA_TEST_CATALOG");
    if (catalog == nullptr || std::setlocale(LC_ALL, "pt_BR.UTF-8") == nullptr) {
        std::fprintf(stderr, "syserr: sem RODA_TEST_CATALOG ou sem o locale pt_BR.UTF-8 (LOCPATH): pulado\n");
        return RODA_TEST_SKIP;
    }
    bindtextdomain("libc", catalog);
    // Premissa do teste: com este locale e este catálogo o strerror cru NÃO é inglês. Se for, nada aqui provaria a defesa.
    if (std::string(std::strerror(ENOENT)) == "No such file or directory") {
        std::fprintf(stderr, "syserr: o catálogo de teste não fez efeito (strerror seguiu em inglês): pulado\n");
        return RODA_TEST_SKIP;
    }
    CHECK(tp::system_error_text(ENOENT) == "No such file or directory");
    CHECK(tp::system_error_text(ECONNREFUSED) == "Connection refused");
    CHECK(tp::sock_error_text(ENOENT) == "No such file or directory");
    CHECK(tp::system_error_text(99999).rfind("Unknown error", 0) == 0);
    CHECK(tp::resolver_error_text(EAI_NONAME) == "name or service not known");
    CHECK(tp::resolver_error_text(EAI_AGAIN) == "temporary failure in name resolution");
    CHECK(tp::resolver_error_text(12345) == "resolver error 12345");
    return roda_test::finish("syserr");
}
