/**
 * @file sock.hpp
 * @brief Camada mínima de socket por sistema (D-036): o que o transporte usa de POSIX, com o equivalente do Winsock no Windows.
 * @details Uso interno do transporte (não é contrato público). No Linux cada função faz exatamente a chamada POSIX que o
 * código fazia antes desta camada; no Windows, a do Winsock 2 (`WSAPoll`, `closesocket`, `ioctlsocket`, `WSAGetLastError`).
 * Os erros saem como um inteiro do sistema (`errno` ou código WSA) e viram texto por ::roda::transport::sock_error_text,
 * ::roda::transport::system_error_text ou ::roda::transport::resolver_error_text: **o único lugar** do projeto que chama `strerror`,
 * `gai_strerror` e `FormatMessage` (o guarda `status_words` falha se aparecerem em outro arquivo; D-059).
 */
#pragma once

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <locale.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstddef>
#include <cstring>
#include <format>
#include <string>

namespace roda::transport {

#if defined(_WIN32)
using sock_t = SOCKET;                          /**< Tipo do socket no sistema (no Windows, um SOCKET). */
inline constexpr sock_t kBadSock = INVALID_SOCKET; /**< Socket inválido ("fechado"). */
#else
using sock_t = int;                             /**< Tipo do socket no sistema (no Linux, um descritor). */
inline constexpr sock_t kBadSock = -1;          /**< Socket inválido ("fechado"). */
#endif

/**
 * @brief Prepara a pilha de rede do sistema, uma vez por processo (no Windows, `WSAStartup` 2.2; no Linux, nada).
 * @return true se a rede pode ser usada; false se o Winsock não abriu (aí nenhuma conexão funciona).
 */
inline bool sock_init() {
#if defined(_WIN32)
    static const bool ok = [] {
        WSADATA wd;
        return WSAStartup(MAKEWORD(2, 2), &wd) == 0;
    }();
    return ok;
#else
    return true;
#endif
}

/** @brief Último erro de rede da thread (`errno` ou `WSAGetLastError`). @return O código do sistema. */
inline int sock_last_error() {
#if defined(_WIN32)
    return WSAGetLastError();
#else
    return errno;
#endif
}

/**
 * @brief Texto em inglês de um `errno` (arquivo, memória, ...), igual em qualquer locale do processo (D-059).
 * @details O `strerror` traduz pelo `LC_MESSAGES` **do processo hospedeiro**: uma aplicação que embute a `libroda` e chama
 * `setlocale(LC_ALL, "")` mudaria o idioma das mensagens do RODA. Aqui, no POSIX, vale o `strerror_l` com um locale "C" criado uma
 * vez, que não depende do `setlocale` de ninguém. No Windows o `strerror` do runtime não traduz (**inferência**, não compilado aqui).
 * @param err Um `errno`; valor desconhecido dá "Unknown error N" (em inglês).
 * @return O texto; se o locale "C" não pôde ser criado (sem memória), "errno N" (nunca em outro idioma).
 */
inline std::string system_error_text(int err) {
#if defined(_WIN32)
    return std::strerror(err);
#else
    static const locale_t c_locale = ::newlocale(LC_MESSAGES_MASK, "C", static_cast<locale_t>(nullptr));
    if (c_locale == static_cast<locale_t>(nullptr))
        return std::format("errno {}", err);
    return ::strerror_l(err, c_locale);
#endif
}

/**
 * @brief Texto em inglês de um erro de rede.
 * @param err Código de ::roda::transport::sock_last_error (ou do `SO_ERROR`).
 * @return No Linux o ::roda::transport::system_error_text; no Windows "WSA error N" seguido do texto do sistema em inglês, quando o sistema o tem.
 */
inline std::string sock_error_text(int err) {
#if defined(_WIN32)
    char buf[256] = {};
    const DWORD n = FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, static_cast<DWORD>(err),
                                   MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), buf, sizeof buf, nullptr);
    std::string text(buf, n);
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ' || text.back() == '.'))
        text.pop_back();
    return text.empty() ? std::format("WSA error {}", err) : std::format("WSA error {}: {}", err, text);
#else
    return system_error_text(err);
#endif
}

/**
 * @brief Texto em inglês de um erro do `getaddrinfo` (o `gai_strerror` traduz pelo locale do processo, como o `strerror`; D-059).
 * @param code O valor que o `getaddrinfo` devolveu (no Windows, um código WSA).
 * @return Texto em inglês; no Linux uma tabela própria; código fora dela: "resolver error N".
 */
inline std::string resolver_error_text(int code) {
#if defined(_WIN32)
    return sock_error_text(code);
#else
    if (code == EAI_AGAIN) return "temporary failure in name resolution";
    if (code == EAI_BADFLAGS) return "invalid resolver flags";
    if (code == EAI_FAIL) return "non-recoverable failure in name resolution";
    if (code == EAI_FAMILY) return "address family not supported";
    if (code == EAI_MEMORY) return "out of memory in the resolver";
    if (code == EAI_NONAME) return "name or service not known";
    if (code == EAI_SERVICE) return "service not supported for the socket type";
    if (code == EAI_SOCKTYPE) return "socket type not supported";
#ifdef EAI_NODATA
    if (code == EAI_NODATA) return "no address associated with the name";
#endif
#ifdef EAI_SYSTEM
    if (code == EAI_SYSTEM) return system_error_text(errno);
#endif
    return std::format("resolver error {}", code);
#endif
}

/** @brief O erro diz "tente de novo depois" (socket não bloqueante sem dados ou sem espaço; ou chamada interrompida)? @param err Código. @return true se sim. */
inline bool sock_would_block(int err) {
#if defined(_WIN32)
    return err == WSAEWOULDBLOCK || err == WSAEINTR;
#else
    return err == EAGAIN || err == EWOULDBLOCK || err == EINTR;
#endif
}

/** @brief O `connect` não bloqueante começou e termina depois (EINPROGRESS no Linux, WSAEWOULDBLOCK no Windows)? @param err Código. @return true se sim. */
inline bool sock_connect_pending(int err) {
#if defined(_WIN32)
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
    return err == EINPROGRESS;
#endif
}

/** @brief A outra ponta recusou a conexão (nada escutando na porta)? @param err Código. @return true se sim. */
inline bool sock_refused(int err) {
#if defined(_WIN32)
    return err == WSAECONNREFUSED;
#else
    return err == ECONNREFUSED;
#endif
}

/**
 * @brief Cria um socket que não passa para processos filhos.
 * @param family Família (AF_INET...). @param type Tipo (SOCK_STREAM). @param protocol Protocolo.
 * @return O socket, ou ::roda::transport::kBadSock (erro em ::roda::transport::sock_last_error).
 */
inline sock_t sock_open(int family, int type, int protocol) {
#if defined(_WIN32)
    return WSASocketW(family, type, protocol, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
#else
    return ::socket(family, type | SOCK_CLOEXEC, protocol);
#endif
}

/** @brief Fecha o socket. @param s O socket (::roda::transport::kBadSock é ignorado). */
inline void sock_close(sock_t s) {
    if (s == kBadSock)
        return;
#if defined(_WIN32)
    ::closesocket(s);
#else
    ::close(s);
#endif
}

/** @brief Desliga leitura e escrita sem liberar o socket (acorda quem espera nele). @param s O socket. */
inline void sock_shutdown(sock_t s) {
#if defined(_WIN32)
    ::shutdown(s, SD_BOTH);
#else
    ::shutdown(s, SHUT_RDWR);
#endif
}

/** @brief Põe o socket em modo não bloqueante. @param s O socket. @return true se conseguiu. */
inline bool sock_set_nonblocking(sock_t s) {
#if defined(_WIN32)
    u_long on = 1;
    return ::ioctlsocket(s, FIONBIO, &on) == 0;
#else
    const int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

/**
 * @brief Espera um evento num socket.
 * @param s O socket. @param want_write true espera poder escrever (POLLOUT); false, poder ler (POLLIN).
 * @param timeout_ms Prazo em ms; negativo = sem prazo.
 * @return 1 pronto; 0 prazo esgotado; -1 erro do sistema (em ::roda::transport::sock_last_error); -2 erro no próprio socket
 *         (POLLERR/POLLNVAL; o motivo, se houver, sai do `SO_ERROR`).
 */
inline int sock_wait(sock_t s, bool want_write, int timeout_ms) {
#if defined(_WIN32)
    WSAPOLLFD p{s, static_cast<SHORT>(want_write ? POLLWRNORM : POLLRDNORM), 0};
    const int r = ::WSAPoll(&p, 1, timeout_ms);
#else
    pollfd p{s, static_cast<short>(want_write ? POLLOUT : POLLIN), 0};
    const int r = ::poll(&p, 1, timeout_ms);
#endif
    if (r < 0)
        return -1;
    if (r == 0)
        return 0;
    return (p.revents & (POLLERR | POLLNVAL)) ? -2 : 1;
}

/**
 * @brief Envia até `n` bytes sem gerar sinal se a outra ponta fechou (MSG_NOSIGNAL no Linux; o Windows não tem o sinal).
 * @param s O socket. @param p Bytes. @param n Quantidade (no Windows, no máximo 2^31-1 por chamada; acima disso envia em partes).
 * @return Bytes enviados (> 0), ou -1 com o erro em ::roda::transport::sock_last_error.
 */
inline long long sock_send(sock_t s, const void *p, std::size_t n) {
#if defined(_WIN32)
    const int chunk = n > 0x7fffffff ? 0x7fffffff : static_cast<int>(n);
    const int w = ::send(s, static_cast<const char *>(p), chunk, 0);
    return w == SOCKET_ERROR ? -1 : w;
#else
    return ::send(s, p, n, MSG_NOSIGNAL);
#endif
}

/**
 * @brief Recebe até `n` bytes.
 * @param s O socket. @param p Destino. @param n Tamanho do destino (no Windows, lido em partes de até 2^31-1).
 * @return Bytes lidos (> 0); 0 se a outra ponta fechou; -1 com o erro em ::roda::transport::sock_last_error.
 */
inline long long sock_recv(sock_t s, void *p, std::size_t n) {
#if defined(_WIN32)
    const int chunk = n > 0x7fffffff ? 0x7fffffff : static_cast<int>(n);
    const int r = ::recv(s, static_cast<char *>(p), chunk, 0);
    return r == SOCKET_ERROR ? -1 : r;
#else
    return ::recv(s, p, n, 0);
#endif
}

} // namespace roda::transport
