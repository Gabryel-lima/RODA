/**
 * @file matmul.cpp
 * @brief Implementação de ::roda::matmul e ::roda::batch_matmul: corte em blocos de linhas, tarefas na fila
 * compartilhada do runtime e relatório por dispositivo (D-021).
 */
#include "roda/matmul.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <future>
#include <map>
#include <memory>
#include <mutex>

namespace roda {

/** @brief O estado de uma ::roda::ResidentMatrix: a cópia no host e um buffer por dispositivo que já a usou. */
struct ResidentMatrix::State {
    DType dtype = DType::f32;      /**< Tipo dos elementos. */
    std::size_t rows = 0;          /**< Linhas (k). */
    std::size_t cols = 0;          /**< Colunas (n). */
    std::vector<std::byte> bytes;  /**< Cópia dos dados no host: `rows*cols*dtype_size(dtype)` bytes (vazia numa matriz emprestada, D-071). */
    std::span<const std::byte> borrowed; /**< Numa matriz emprestada (::roda::ResidentMatrix::create_view): os bytes do chamador, sem cópia; vazio quando `bytes` é a posse. */

    /** @brief Os dados da matriz, copiados ou emprestados. @return `rows*cols*dtype_size(dtype)` bytes. */
    std::span<const std::byte> data() const noexcept { return borrowed.empty() ? std::span<const std::byte>(bytes) : borrowed; }
    mutable std::mutex mutex;      /**< Protege `on_device` e `uploads`. */
    std::map<Device *, std::unique_ptr<Buffer>> on_device; /**< A matriz em cada dispositivo que já a usou. */
    uint64_t uploads = 0;          /**< Envios a dispositivos desde a criação. */
};

namespace {

/**
 * @brief Multiplica dois tamanhos conferindo estouro de 64 bits.
 * @param x Primeiro fator.
 * @param y Segundo fator.
 * @param out Recebe `x*y` quando não estoura.
 * @return true se coube; false se estourou (`out` fica indefinido).
 */
bool mul_fits(uint64_t x, uint64_t y, uint64_t &out) noexcept {
    return !__builtin_mul_overflow(x, y, &out);
}

/** @brief Um bloco de trabalho: `rows` linhas de A vezes B, escritas em C. */
struct Piece {
    const std::byte *a = nullptr; /**< Primeira linha do bloco em A (`rows*k` elementos do tipo). */
    const std::byte *b = nullptr; /**< B inteira (`k*n` elementos). */
    std::byte *c = nullptr;       /**< Onde vão as `rows*n` saídas. */
    std::size_t rows = 0;         /**< Linhas do bloco (> 0). */
    bool share_b = false;         /**< true: B é a mesma em todos os blocos e fica guardada por dispositivo. */
    ResidentMatrix::State *resident = nullptr; /**< Se não NULL, B é residente (D-033): procurada e guardada aqui, e não solta no fim da chamada. Vive mais que a tarefa (a chamada espera todos os blocos). */
};

/**
 * @brief Diz se um dispositivo tem a operação de multiplicação no tipo pedido.
 * @param i As capacidades do dispositivo. @param t O tipo.
 * @return `has_gemm` (f32), `has_gemm_f16` ou `has_gemm_bf16`.
 */
bool has_gemm_for(const DeviceInfo &i, DType t) noexcept {
    return t == DType::f32 ? i.has_gemm : (t == DType::f16 ? i.has_gemm_f16 : i.has_gemm_bf16);
}

/** @brief Estado dividido pelas tarefas de uma chamada. */
struct Shared {
    std::mutex mutex;                                   /**< Protege `b_cache` (o mapa; cada entrada só é usada pela thread do seu dispositivo). */
    std::map<Device *, std::unique_ptr<Buffer>> b_cache; /**< B já enviada a cada dispositivo nesta chamada. */
};

/**
 * @brief Monta a tarefa de um bloco: sobe o pedaço de A (e B, se ainda não está no dispositivo), roda o gemm e
 * baixa o resultado direto na saída do chamador.
 * @param p O bloco; os ponteiros têm de valer até a tarefa terminar.
 * @param dtype Tipo dos elementos de A, B e C.
 * @param n Colunas de B e de C.
 * @param k Colunas de A e linhas de B.
 * @param sh Estado da chamada (guarda B por dispositivo quando `p.share_b`).
 * @return A função da tarefa; devolve o erro do dispositivo, se houver.
 */
TaskFn piece_task(Piece p, DType dtype, std::size_t n, std::size_t k, std::shared_ptr<Shared> sh) {
    return [p, dtype, n, k, sh = std::move(sh)](Device &d) -> Status {
        const std::size_t elem = dtype_size(dtype);
        const std::size_t a_bytes = p.rows * k * elem;
        const std::size_t b_bytes = k * n * elem;
        const std::size_t c_bytes = p.rows * n * elem;

        auto ba = d.create_buffer(a_bytes);
        if (!ba.is_ok())
            return ba.status();
        if (Status s = d.write(*ba.value(), 0, std::span<const std::byte>(p.a, a_bytes)); !s.is_ok())
            return s;

        const Buffer *bb = nullptr;
        std::unique_ptr<Buffer> own_b; // B só desta tarefa (lote), solta no fim dela
        if (p.resident != nullptr) {
            // B residente: sobe só se este dispositivo ainda não a tem. Cada dispositivo roda uma tarefa por vez, então
            // dois blocos não a sobem em dobro; a trava protege o mapa, mexido pelas threads dos outros dispositivos.
            {
                std::lock_guard lock(p.resident->mutex);
                auto it = p.resident->on_device.find(&d);
                if (it != p.resident->on_device.end() && it->second->lost())
                    it = p.resident->on_device.erase(it); // o dispositivo reconectou e a cópia de antes morreu (D-074): sobe de novo abaixo
                if (it != p.resident->on_device.end())
                    bb = it->second.get();
            }
            if (bb == nullptr) {
                auto nb = d.create_buffer(b_bytes);
                if (!nb.is_ok())
                    return nb.status(); // sem memória para B aqui: o bloco vai a outro dispositivo
                if (Status s = d.write(*nb.value(), 0, std::span<const std::byte>(p.b, b_bytes)); !s.is_ok())
                    return s;
                std::lock_guard lock(p.resident->mutex);
                ++p.resident->uploads; // conta o envio que aconteceu, mesmo que a cópia abaixo acabe descartada
                auto [it, inserted] = p.resident->on_device.try_emplace(&d, std::move(nb.value()));
                bb = it->second.get(); // se outro runtime a pôs no meio do caminho, vale a que já estava
            }
        } else if (p.share_b) {
            std::lock_guard lock(sh->mutex);
            if (auto it = sh->b_cache.find(&d); it != sh->b_cache.end())
                bb = it->second.get();
        }
        if (bb == nullptr) {
            auto nb = d.create_buffer(b_bytes);
            if (!nb.is_ok())
                return nb.status();
            if (Status s = d.write(*nb.value(), 0, std::span<const std::byte>(p.b, b_bytes)); !s.is_ok())
                return s;
            if (p.share_b) {
                std::lock_guard lock(sh->mutex);
                bb = (sh->b_cache[&d] = std::move(nb.value())).get();
            } else {
                own_b = std::move(nb.value());
                bb = own_b.get();
            }
        }

        auto bc = d.create_buffer(c_bytes);
        if (!bc.is_ok())
            return bc.status();
        if (Status s = d.gemm(dtype, p.rows, n, k, *ba.value(), *bb, *bc.value()); !s.is_ok())
            return s;
        return d.read(*bc.value(), 0, std::span<std::byte>(p.c, c_bytes));
    };
}

/**
 * @brief Diz se dois intervalos de bytes se sobrepõem na memória.
 * @param x Primeiro intervalo.
 * @param y Segundo intervalo.
 * @return true se algum byte é comum.
 */
bool overlaps(std::span<const std::byte> x, std::span<const std::byte> y) noexcept {
    const auto xb = reinterpret_cast<std::uintptr_t>(x.data());
    const auto yb = reinterpret_cast<std::uintptr_t>(y.data());
    return xb < yb + y.size_bytes() && yb < xb + x.size_bytes();
}

/**
 * @brief Escolhe quem pode receber tarefas e devolve os ids dos que não podem (para ::roda::TaskOptions::exclude).
 * @param reg Registro com os dispositivos.
 * @param opt Opções da chamada (`only`, `allow_software`).
 * @param dtype Tipo dos elementos: só dispositivos que anunciam a multiplicação nele ficam.
 * @param biggest_buffer Maior buffer que uma tarefa aloca, em bytes; dispositivos cujo limite de alocação ou de
 *        kernel é menor ficam de fora.
 * @param excluded Recebe os ids recusados.
 * @return Quantos dispositivos ficaram; `invalid_argument` se `only` cita um id que não existe.
 */
Result<std::size_t> pick_devices(const Registry &reg, const MatmulOptions &opt, DType dtype, uint64_t biggest_buffer,
                                 std::vector<std::string> &excluded) {
    for (const std::string &id : opt.only)
        if (reg.find(id) == nullptr)
            return Status(Errc::invalid_argument, std::format("device '{}' does not exist (see the device list)", id));
    excluded.clear();
    std::size_t eligible = 0;
    for (Device *d : reg.devices()) {
        const DeviceInfo &i = d->info();
        const bool software = i.is_software || i.type == DeviceType::cpu;
        bool ok = has_gemm_for(i, dtype) && (opt.allow_software || !software);
        if (ok && !opt.only.empty())
            ok = std::find(opt.only.begin(), opt.only.end(), i.id) != opt.only.end();
        if (ok && i.max_kernel_buffer_bytes != 0 && i.max_kernel_buffer_bytes < biggest_buffer)
            ok = false;
        if (ok && i.max_allocation_bytes != 0 && i.max_allocation_bytes < biggest_buffer)
            ok = false;
        if (ok)
            ++eligible;
        else
            excluded.push_back(i.id);
    }
    return eligible;
}

/**
 * @brief Com ::roda::MatmulOptions::skip_slow, junta aos `excluded` os dispositivos elegíveis lentos demais (D-057).
 * @param rt Runtime (dá a vazão medida). @param reg Registro. @param opt Opções. @param excluded Ids já recusados; recebe os lentos.
 * @return Quantos dispositivos foram tirados agora (0 sem a opção, sem medida suficiente ou sem ninguém lento).
 */
std::size_t skip_slow_devices(const Runtime &rt, const Registry &reg, const MatmulOptions &opt, std::vector<std::string> &excluded) {
    if (!opt.skip_slow)
        return 0;
    std::vector<std::pair<std::string, double>> speeds;
    for (Device *d : reg.devices()) {
        const std::string &id = d->info().id;
        if (std::find(excluded.begin(), excluded.end(), id) != excluded.end())
            continue; // já fora por outro motivo: não entra na comparação
        if (auto v = rt.ms_per_gmac(id))
            speeds.emplace_back(id, *v);
    }
    const std::vector<std::string> slow = slow_devices(speeds, kSkipSlowRatio);
    for (const std::string &id : slow)
        excluded.push_back(id);
    return slow.size();
}

/**
 * @brief Submete os blocos, espera todos e monta o relatório por dispositivo.
 * @param rt Runtime que executa.
 * @param reg Registro (dá a ordem do relatório).
 * @param pieces Os blocos.
 * @param dtype Tipo dos elementos.
 * @param n Colunas de B e de C.
 * @param k Colunas de A e linhas de B.
 * @param opt Opções da chamada.
 * @param excluded Ids que não recebem tarefas.
 * @return O relatório, ou o erro do primeiro bloco que falhou (depois de esperar todos).
 */
Result<std::vector<MatmulShare>> run_pieces(Runtime &rt, const Registry &reg, const std::vector<Piece> &pieces,
                                            DType dtype, std::size_t n, std::size_t k, const MatmulOptions &opt,
                                            const std::vector<std::string> &excluded) {
    auto sh = std::make_shared<Shared>();
    std::vector<std::future<TaskResult>> futures;
    futures.reserve(pieces.size());
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        TaskOptions to;
        // Com B residente a reserva conta só A e C: B pode já estar no dispositivo (e, se não está e não cabe, a tarefa
        // falha com out_of_memory e o bloco vai a outro).
        to.memory_bytes = (pieces[i].rows * k + (pieces[i].resident ? 0 : k * n) + pieces[i].rows * n) * dtype_size(dtype);
        to.max_attempts = std::clamp(opt.max_attempts, 1u, kMaxTaskAttempts);
        to.allow_software = opt.allow_software;
        to.needs_gemm = dtype == DType::f32; // nos outros tipos, quem não os tem já está em `excluded`
        to.exclude = excluded;
        to.name = std::format("matmul-{}", i);
        futures.push_back(rt.submit(piece_task(pieces[i], dtype, n, k, sh), std::move(to)));
    }

    std::map<std::string, MatmulShare> by_id;
    Status first_error;
    for (std::size_t i = 0; i < futures.size(); ++i) {
        TaskResult r = futures[i].get(); // espera todas, mesmo depois de um erro: as tarefas usam a memória do chamador
        if (!r.status.is_ok()) {
            if (first_error.is_ok())
                first_error = Status(r.status.code(), std::format("block {} of {} ({}): {}", i + 1, futures.size(),
                                                                  r.device_id.empty() ? "no device" : r.device_id,
                                                                  r.status.message()));
            continue;
        }
        rt.note_throughput(r.device_id, static_cast<double>(pieces[i].rows) * static_cast<double>(n) * static_cast<double>(k), r.run_ms);
        MatmulShare &s = by_id[r.device_id];
        s.device_id = r.device_id;
        s.tasks += 1;
        s.rows += pieces[i].rows;
        s.busy_ms += r.run_ms;
    }
    {
        // As B guardadas saem aqui, com o runtime sem tarefas desta chamada: nenhum dispositivo está em uso por elas.
        std::lock_guard lock(sh->mutex);
        sh->b_cache.clear();
    }
    if (!first_error.is_ok())
        return first_error;

    std::vector<MatmulShare> out;
    for (Device *d : reg.devices())
        if (auto it = by_id.find(d->info().id); it != by_id.end())
            out.push_back(it->second);
    return out;
}

} // namespace

std::vector<std::string> slow_devices(const std::vector<std::pair<std::string, double>> &ms_per_gmac, double ratio) {
    std::vector<std::string> out;
    if (!(ratio > 1.0))
        return out;
    double best = 0.0;
    std::size_t valid = 0;
    for (const auto &[id, v] : ms_per_gmac) {
        if (!std::isfinite(v) || !(v > 0.0))
            continue;
        best = valid == 0 ? v : std::min(best, v);
        ++valid;
    }
    if (valid < 2)
        return out;
    for (const auto &[id, v] : ms_per_gmac)
        if (std::isfinite(v) && v > 0.0 && v > ratio * best)
            out.push_back(id);
    return out;
}

std::vector<std::size_t> split_matmul_rows(std::size_t m, std::size_t count, bool decreasing, std::size_t max_rows) {
    if (m == 0 || count == 0 || count > m || max_rows == 0)
        return {};
    const std::size_t base = m / count;
    const std::size_t extra = m % count; // os primeiros `extra` blocos levam uma linha a mais
    std::vector<std::size_t> equal(count, base);
    for (std::size_t i = 0; i < extra; ++i)
        ++equal[i];
    if (equal[0] > max_rows)
        return {}; // nem o corte igual cabe
    if (!decreasing || count == 1)
        return equal;
    // Pesos inteiros do primeiro ao último, razão kDecreasingRatio:1: w_i = (r - 1) * (count - 1 - i) + (count - 1) (o último pesa count - 1).
    // Com count == 2: pesos {r, 1}.
    const uint64_t r = kDecreasingRatio;
    std::vector<uint64_t> w(count);
    uint64_t total = 0;
    for (std::size_t i = 0; i < count; ++i) {
        w[i] = (r - 1) * (count - 1 - i) + (count - 1);
        total += w[i];
    }
    std::vector<std::size_t> out(count);
    std::size_t sum = 0;
    for (std::size_t i = 0; i < count; ++i) {
        out[i] = std::max<std::size_t>(1, static_cast<std::size_t>(uint64_t{m} * w[i] / total));
        sum += out[i];
    }
    // Acerta a soma sem quebrar a ordem: sobra vai um a um para os primeiros; excesso (por causa do mínimo de 1) sai do último dos maiores.
    for (std::size_t i = 0; sum < m; i = (i + 1) % count, ++sum)
        ++out[i];
    while (sum > m) {
        std::size_t at = count;
        for (std::size_t i = 0; i < count; ++i)
            if (out[i] > 1 && (at == count || out[i] >= out[at]))
                at = i;
        if (at == count)
            return equal; // inalcançável com count <= m; por segurança, nunca devolve soma errada
        --out[at];
        --sum;
    }
    if (out[0] > max_rows)
        return equal; // o primeiro (o maior) passaria do limite do gemm
    return out;
}

Result<std::size_t> plan_matmul_pieces(std::size_t m, std::size_t n, std::size_t k, std::size_t parts,
                                       std::size_t eligible) {
    if (m == 0 || n == 0 || k == 0)
        return Status(Errc::invalid_argument, "matmul: m, n and k must be greater than zero");
    uint64_t row_macs = 0;
    uint64_t macs = 0;
    if (!mul_fits(n, k, row_macs) || !mul_fits(row_macs, m, macs))
        return Status(Errc::invalid_argument, "matmul: m*n*k overflows 64 bits");
    if (row_macs > kMaxGemmMacs)
        return Status(Errc::not_supported,
                      std::format("matmul: a single row (n*k = {}) exceeds the limit of {} multiplications per gemm", row_macs,
                                  kMaxGemmMacs));
    const uint64_t max_rows = kMaxGemmMacs / row_macs; // >= 1
    const uint64_t needed = (m + max_rows - 1) / max_rows;
    if (needed > kMaxMatmulPieces)
        return Status(Errc::not_supported, std::format("matmul: would need {} pieces (maximum {})", needed, kMaxMatmulPieces));
    uint64_t want = parts;
    if (want == 0)
        want = macs < kMinSplitMacs ? 1 : uint64_t{kPiecesPerDevice} * std::max<std::size_t>(eligible, 1);
    want = std::min<uint64_t>({want, m, kMaxMatmulPieces});
    return static_cast<std::size_t>(std::max(want, needed)); // needed <= m e <= kMaxMatmulPieces (conferido acima)
}

Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, std::size_t m, std::size_t n, std::size_t k,
                                        std::span<const float> a, std::span<const float> b, std::span<float> c,
                                        const MatmulOptions &opt) {
    return matmul(rt, reg, DType::f32, m, n, k, std::as_bytes(a), std::as_bytes(b), std::as_writable_bytes(c), opt);
}

namespace {

/**
 * @brief Corpo comum de ::roda::matmul com B do chamador e com B residente.
 * @param rt Runtime. @param reg Registro. @param dtype Tipo dos elementos.
 * @param m Linhas de A e C. @param n Colunas de B e C. @param k Colunas de A e linhas de B.
 * @param a A em bytes. @param b B em bytes (com `resident`, a cópia que a matriz guarda no host). @param c Saída em bytes.
 * @param opt Opções. @param resident Estado da matriz residente, ou NULL quando B é só desta chamada.
 * @return O que cada dispositivo fez, ou o erro.
 */
Result<std::vector<MatmulShare>> matmul_impl(Runtime &rt, const Registry &reg, DType dtype, std::size_t m, std::size_t n,
                                             std::size_t k, std::span<const std::byte> a, std::span<const std::byte> b,
                                             std::span<std::byte> c, const MatmulOptions &opt,
                                             ResidentMatrix::State *resident) {
    if (!dtype_known(static_cast<uint8_t>(dtype)))
        return Status(Errc::invalid_argument, std::format("matmul: unknown data type {}", static_cast<unsigned>(dtype)));
    const std::size_t elem = dtype_size(dtype);
    // A decisão dos blocos valida as dimensões e o estouro; a contagem de elegíveis entra depois.
    auto probe = plan_matmul_pieces(m, n, k, opt.parts, 1);
    if (!probe.is_ok())
        return probe.status();
    if (a.size() != m * k * elem || b.size() != k * n * elem || c.size() != m * n * elem)
        return Status(Errc::invalid_argument,
                      std::format("matmul: wrong sizes (a={}, b={}, c={} bytes of {}; expected {}, {}, {})", a.size(), b.size(),
                                  c.size(), dtype_name(dtype), m * k * elem, k * n * elem, m * n * elem));
    if (overlaps(c, a) || overlaps(c, b))
        return Status(Errc::invalid_argument, "matmul: the output must not overlap an input");

    std::vector<std::string> excluded;
    auto first = pick_devices(reg, opt, dtype, uint64_t{k} * n * elem, excluded);
    if (!first.is_ok())
        return first.status();
    const std::size_t first_count = first.value() - skip_slow_devices(rt, reg, opt, excluded);
    auto planned = plan_matmul_pieces(m, n, k, opt.parts, first_count);
    if (!planned.is_ok())
        return planned.status();
    const std::size_t count = planned.value();
    // O plano já garantiu que uma linha cabe num gemm (n*k <= kMaxGemmMacs) e que `count` blocos iguais cabem.
    const std::size_t gemm_rows = static_cast<std::size_t>(kMaxGemmMacs / (uint64_t{n} * k));
    const std::vector<std::size_t> sizes = split_matmul_rows(m, count, opt.decreasing, gemm_rows);
    if (sizes.size() != count)
        return Status(Errc::internal, "matmul: could not split the rows into blocks");
    const uint64_t max_rows = *std::max_element(sizes.begin(), sizes.end());
    const uint64_t biggest = std::max({max_rows * k, uint64_t{k} * n, max_rows * n}) * elem;
    auto eligible = pick_devices(reg, opt, dtype, biggest, excluded);
    if (!eligible.is_ok())
        return eligible.status();
    const std::size_t eligible_count = eligible.value() - skip_slow_devices(rt, reg, opt, excluded);
    if (eligible_count == 0)
        return Status(Errc::unavailable, std::format("matmul: no eligible device (no gemm in {}, excluded by the options, or unable to hold the buffers)", dtype_name(dtype)));

    std::vector<Piece> pieces;
    pieces.reserve(count);
    std::size_t row = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t rows = sizes[i];
        pieces.push_back(Piece{a.data() + row * k * elem, b.data(), c.data() + row * n * elem, rows, true, resident});
        row += rows;
    }
    return run_pieces(rt, reg, pieces, dtype, n, k, opt, excluded);
}

} // namespace

Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, DType dtype, std::size_t m, std::size_t n,
                                        std::size_t k, std::span<const std::byte> a, std::span<const std::byte> b,
                                        std::span<std::byte> c, const MatmulOptions &opt) {
    return matmul_impl(rt, reg, dtype, m, n, k, a, b, c, opt, nullptr);
}

Result<std::vector<MatmulShare>> matmul(Runtime &rt, const Registry &reg, std::size_t m, std::span<const std::byte> a,
                                        const ResidentMatrix &b, std::span<std::byte> c, const MatmulOptions &opt) {
    ResidentMatrix::State *st = b.s_.get();
    if (st == nullptr)
        return Status(Errc::invalid_argument, "matmul: the resident matrix was moved from");
    return matmul_impl(rt, reg, st->dtype, m, st->cols, st->rows, a, st->data(), c, opt, st);
}

Result<ResidentMatrix> ResidentMatrix::create(DType dtype, std::size_t rows, std::size_t cols,
                                              std::span<const std::byte> data) {
    return make_matrix(dtype, rows, cols, data, true);
}

Result<ResidentMatrix> ResidentMatrix::create_view(DType dtype, std::size_t rows, std::size_t cols,
                                                   std::span<const std::byte> data) {
    return make_matrix(dtype, rows, cols, data, false);
}

Result<ResidentMatrix> ResidentMatrix::make_matrix(DType dtype, std::size_t rows, std::size_t cols,
                                                   std::span<const std::byte> data, bool copy) {
    if (!dtype_known(static_cast<uint8_t>(dtype)))
        return Status(Errc::invalid_argument, std::format("resident matrix: unknown data type {}", static_cast<unsigned>(dtype)));
    if (rows == 0 || cols == 0)
        return Status(Errc::invalid_argument, "resident matrix: rows and cols must be greater than zero");
    uint64_t bytes = 0;
    if (!mul_fits(rows, cols, bytes) || !mul_fits(bytes, dtype_size(dtype), bytes))
        return Status(Errc::invalid_argument, "resident matrix: rows*cols overflows 64 bits");
    if (data.size() != bytes)
        return Status(Errc::invalid_argument, std::format("resident matrix: wrong size ({} bytes of {}; expected {} for {}x{})",
                                                          data.size(), dtype_name(dtype), bytes, rows, cols));
    auto st = std::make_unique<State>();
    st->dtype = dtype;
    st->rows = rows;
    st->cols = cols;
    if (copy)
        st->bytes.assign(data.begin(), data.end());
    else
        st->borrowed = data;
    return ResidentMatrix(std::move(st));
}

ResidentMatrix::ResidentMatrix(std::unique_ptr<State> s) noexcept : s_(std::move(s)) {}
ResidentMatrix::ResidentMatrix(ResidentMatrix &&) noexcept = default;
ResidentMatrix &ResidentMatrix::operator=(ResidentMatrix &&) noexcept = default;
ResidentMatrix::~ResidentMatrix() = default; // o estado leva os buffers junto: tem de ser antes do registro

DType ResidentMatrix::dtype() const noexcept {
    return s_ ? s_->dtype : DType::f32;
}
std::size_t ResidentMatrix::rows() const noexcept {
    return s_ ? s_->rows : 0;
}
std::size_t ResidentMatrix::cols() const noexcept {
    return s_ ? s_->cols : 0;
}
std::size_t ResidentMatrix::size_bytes() const noexcept {
    return s_ ? s_->data().size() : 0;
}

uint64_t ResidentMatrix::uploads() const {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->uploads;
}

std::vector<std::string> ResidentMatrix::resident_on() const {
    std::vector<std::string> ids;
    if (!s_)
        return ids;
    std::lock_guard lock(s_->mutex);
    for (const auto &[dev, buf] : s_->on_device)
        ids.push_back(dev->info().id);
    std::sort(ids.begin(), ids.end());
    return ids;
}

void ResidentMatrix::release() noexcept {
    if (!s_)
        return;
    std::lock_guard lock(s_->mutex);
    s_->on_device.clear();
}

Result<std::vector<MatmulShare>> batch_matmul(Runtime &rt, const Registry &reg, std::size_t count, std::size_t m,
                                              std::size_t n, std::size_t k, std::span<const float> a,
                                              std::span<const float> b, std::span<float> c, const MatmulOptions &opt) {
    return batch_matmul(rt, reg, DType::f32, count, m, n, k, std::as_bytes(a), std::as_bytes(b), std::as_writable_bytes(c), opt);
}

Result<std::vector<MatmulShare>> batch_matmul(Runtime &rt, const Registry &reg, DType dtype, std::size_t count, std::size_t m,
                                              std::size_t n, std::size_t k, std::span<const std::byte> a,
                                              std::span<const std::byte> b, std::span<std::byte> c, const MatmulOptions &opt) {
    if (!dtype_known(static_cast<uint8_t>(dtype)))
        return Status(Errc::invalid_argument, std::format("batch_matmul: unknown data type {}", static_cast<unsigned>(dtype)));
    const std::size_t elem = dtype_size(dtype);
    if (count == 0 || count > kMaxMatmulPieces)
        return Status(Errc::invalid_argument, std::format("batch_matmul: the batch must have 1 to {} matrices", kMaxMatmulPieces));
    auto one = plan_matmul_pieces(m, n, k, 1, 1);
    if (!one.is_ok())
        return one.status();
    if (one.value() != 1)
        return Status(Errc::not_supported,
                      std::format("batch_matmul: each matrix (m*n*k) must fit in {} multiplications; use matmul for large ones",
                                  kMaxGemmMacs));
    uint64_t an = 0, bn = 0, cn = 0;
    if (!mul_fits(uint64_t{m} * k, count, an) || !mul_fits(uint64_t{k} * n, count, bn) || !mul_fits(uint64_t{m} * n, count, cn))
        return Status(Errc::invalid_argument, "batch_matmul: the batch size overflows 64 bits");
    if (a.size() != an * elem || b.size() != bn * elem || c.size() != cn * elem)
        return Status(Errc::invalid_argument,
                      std::format("batch_matmul: wrong sizes (a={}, b={}, c={} bytes of {}; expected {}, {}, {})", a.size(),
                                  b.size(), c.size(), dtype_name(dtype), an * elem, bn * elem, cn * elem));
    if (overlaps(c, a) || overlaps(c, b))
        return Status(Errc::invalid_argument, "batch_matmul: the output must not overlap an input");

    std::vector<std::string> excluded;
    const uint64_t biggest = std::max({uint64_t{m} * k, uint64_t{k} * n, uint64_t{m} * n}) * elem;
    auto eligible = pick_devices(reg, opt, dtype, biggest, excluded);
    if (!eligible.is_ok())
        return eligible.status();
    if (eligible.value() == 0)
        return Status(Errc::unavailable, std::format("batch_matmul: no eligible device (no gemm in {}, excluded by the options, or unable to hold the buffers)", dtype_name(dtype)));

    std::vector<Piece> pieces;
    pieces.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
        pieces.push_back(Piece{a.data() + i * m * k * elem, b.data() + i * k * n * elem, c.data() + i * m * n * elem, m, false});
    return run_pieces(rt, reg, pieces, dtype, n, k, opt, excluded);
}

} // namespace roda
