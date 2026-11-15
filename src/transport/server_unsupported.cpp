/**
 * @file server_unsupported.cpp
 * @brief ::roda::Server onde o servidor ainda não foi portado (Windows; D-036, par 7 de PENDENCIAS.md): compila e responde
 * `not_supported` com o motivo, em vez de não existir. O cliente remoto funciona normalmente nesses sistemas.
 */
#include "roda/remote.hpp"

#include <memory>

namespace roda {

/** @brief Estado vazio: aqui o servidor não abre socket nem thread. */
struct Server::Impl {};

Server::Server(const Registry &, ServerOptions) : impl_(std::make_unique<Impl>()) {}

Server::~Server() = default;

Status Server::start() {
    return Status(Errc::not_supported, "roda serve is not available on this system yet (Linux only; the client side works)");
}

void Server::stop() {}

ServerStats Server::stats() const { return {}; }

} // namespace roda
