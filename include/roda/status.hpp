/**
 * @file status.hpp
 * @brief Erros padronizados do RODA: ::roda::Errc, ::roda::Status e ::roda::Result.
 * @details Nenhuma função pública do RODA lança exceção por erro de dispositivo ou de
 * argumento: todas devolvem um ::roda::Status (ou um ::roda::Result com o valor). O
 * código (::roda::Errc) é estável e serve para decisão automática; a mensagem é para
 * gente e pode mudar. Uma falha nunca é convertida em sucesso no caminho (regra 7 do
 * plano: não mascarar incompatibilidades).
 */
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <variant>

namespace roda {

/** @brief Categoria de um erro. Estável: scripts e testes podem depender do nome. */
enum class Errc {
    ok,               /**< Sem erro. */
    invalid_argument, /**< O chamador passou algo inválido (tamanho 0, buffer de outro dispositivo...). */
    unavailable,      /**< O backend ou o dispositivo não existe nesta máquina (sem driver, sem loader). */
    not_supported,    /**< Existe, mas não oferece o recurso pedido (ex.: sem fila de computação). */
    out_of_memory,    /**< Passaria do orçamento de memória do dispositivo, ou o driver recusou a alocação. */
    timeout,          /**< A operação não terminou dentro do prazo; o dispositivo pode estar travado. */
    device_lost,      /**< O driver declarou o dispositivo perdido; ele não aceita mais trabalho. */
    backend_error,    /**< Erro do driver ou da API sem categoria melhor; a mensagem traz o código original. */
    cancelled,        /**< A tarefa foi cancelada antes de rodar (runtime encerrado ou cancel_pending). */
    internal,         /**< Defeito do próprio RODA (invariante quebrada). */
};

/**
 * @brief Nome curto e estável do código ("out_of_memory").
 * @param code O código; valor fora do enum devolve "unknown".
 * @return Texto estático, nunca NULL.
 */
[[nodiscard]] std::string_view errc_name(Errc code) noexcept;

/**
 * @brief Resultado de uma operação sem valor: um ::roda::Errc mais uma mensagem.
 * @details `Status{}` é sucesso. Um Status de erro sempre tem mensagem não vazia.
 */
class [[nodiscard]] Status {
public:
    /** @brief Sucesso. */
    Status() = default;

    /**
     * @brief Erro com mensagem.
     * @param code Código do erro; ::roda::Errc::ok aqui vira ::roda::Errc::internal
     *        (sucesso não tem mensagem: chamar assim é defeito do chamador).
     * @param message Explicação para gente; vazia recebe o nome do código.
     */
    Status(Errc code, std::string message);

    /** @brief Atalho para sucesso. @return Um Status ok. */
    static Status ok() { return Status{}; }

    /** @brief Diz se é sucesso. @return true se o código é ::roda::Errc::ok. */
    bool is_ok() const noexcept { return code_ == Errc::ok; }

    /** @brief O código. @return ::roda::Errc::ok em caso de sucesso. */
    Errc code() const noexcept { return code_; }

    /** @brief A mensagem. @return Vazia em caso de sucesso. */
    const std::string &message() const noexcept { return message_; }

    /** @brief "codigo: mensagem", ou "ok". @return Texto para log. */
    std::string to_string() const;

private:
    Errc code_ = Errc::ok;    /**< Categoria; ok quando é sucesso. */
    std::string message_;     /**< Explicação; vazia só quando é sucesso. */
};

/**
 * @brief Um valor do tipo T ou um ::roda::Status de erro (como o `std::expected` do C++23).
 * @details Construído com um Status ok vira erro ::roda::Errc::internal: sucesso sem valor
 * não existe. Ler `value()` de um erro é defeito do chamador (aborta em build de depuração).
 */
template <class T>
class [[nodiscard]] Result {
public:
    /** @brief Sucesso com valor. @param value O valor (movido). */
    Result(T value) : data_(std::move(value)) {}

    /** @brief Erro. @param status O erro; se for ok, vira ::roda::Errc::internal. */
    Result(Status status)
        : data_(status.is_ok() ? Status(Errc::internal, "Result built from an ok Status and no value")
                               : std::move(status)) {}

    /** @brief Diz se tem valor. @return true em caso de sucesso. */
    bool is_ok() const noexcept { return std::holds_alternative<T>(data_); }

    /** @brief O valor. @return Referência ao valor; só chame se is_ok(). */
    T &value() & { return std::get<T>(data_); }
    /** @brief O valor (const). @return Referência ao valor; só chame se is_ok(). */
    const T &value() const & { return std::get<T>(data_); }
    /** @brief O valor, movido para fora. @return O valor; só chame se is_ok(). */
    T &&value() && { return std::get<T>(std::move(data_)); }

    /** @brief O erro, ou ok quando há valor. @return Cópia do Status. */
    Status status() const { return is_ok() ? Status::ok() : std::get<Status>(data_); }

private:
    std::variant<T, Status> data_; /**< Ou o valor, ou o erro (nunca um Status ok). */
};

} // namespace roda
