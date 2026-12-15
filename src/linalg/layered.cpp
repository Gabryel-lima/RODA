/**
 * @file layered.cpp
 * @brief Implementação do corte por camadas (modo 3 de D-023); contrato em roda/layered.hpp.
 */
#include "roda/layered.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <format>
#include <functional>
#include <mutex>
#include <numeric>
#include <thread>
#include <utility>

namespace roda {

namespace {

/** @brief Bytes de um float. */
constexpr uint64_t kFloatBytes = sizeof(float);

/** @brief Maior `micro_rows` aceito (16 Mi linhas): com larguras de até 2^31 a conta de bytes cabe em 64 bits. */
constexpr std::size_t kMaxMicroRows = std::size_t{1} << 24;

/** @brief Uma camada copiada para o host. */
struct HostLayer {
    std::size_t inputs = 0;          /**< Largura da entrada (> 0). */
    std::size_t outputs = 0;         /**< Largura da saída (> 0). */
    std::vector<float> weights;      /**< `inputs*outputs` floats, (entradas × saídas). */
    std::vector<float> bias;         /**< `outputs` floats, ou vazio = sem viés. */
    Activation activation = Activation::none; /**< Ativação. */
};

/** @brief Os pesos de um trecho num dispositivo: um buffer de pesos e um de viés (NULL sem viés) por camada. */
struct StageModel {
    std::vector<std::unique_ptr<Buffer>> weights; /**< Um por camada do trecho. */
    std::vector<std::unique_ptr<Buffer>> bias;    /**< Um por camada do trecho; NULL na camada sem viés. */
};

/** @brief Intervalos de floats que se sobrepõem na memória? @param x Primeiro. @param y Segundo. @return true se algum byte é comum. */
bool overlaps(std::span<const float> x, std::span<const float> y) noexcept {
    const auto xb = reinterpret_cast<std::uintptr_t>(x.data());
    const auto yb = reinterpret_cast<std::uintptr_t>(y.data());
    return xb < yb + y.size_bytes() && yb < xb + x.size_bytes();
}

/** @brief Multiplica conferindo estouro de 64 bits. @param x Fator. @param y Fator. @param out Recebe o produto se coube. @return true se coube. */
bool mul_fits(uint64_t x, uint64_t y, uint64_t &out) noexcept { return !__builtin_mul_overflow(x, y, &out); }

/** @brief Ativações vivas ao mesmo tempo num estágio: um micro-lote, entrada e saída da camada mais larga. @param rows Linhas. @param widest Maior `entrada + saída`. @return Bytes. */
uint64_t working_bytes(std::size_t rows, uint64_t widest) { return static_cast<uint64_t>(rows) * widest * kFloatBytes; }

} // namespace

Result<std::vector<LayerRange>> plan_layer_split(std::span<const LayerCost> layers, std::span<const SplitDevice> devices, std::size_t micro_rows) {
    if (layers.empty())
        return Status(Errc::invalid_argument, "layer split: at least one layer is needed");
    if (devices.empty())
        return Status(Errc::invalid_argument, "layer split: at least one device is needed");
    if (micro_rows == 0 || micro_rows > kMaxMicroRows)
        return Status(Errc::invalid_argument, std::format("layer split: micro_rows {} outside 1 to {}", micro_rows, kMaxMicroRows));
    // Do mais rápido ao mais lento; velocidade desconhecida (0) vai depois dos conhecidos, na ordem dada (a ordenação é estável).
    std::vector<std::size_t> order(devices.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) { return devices[a].speed > devices[b].speed; });
    uint64_t largest_free = 0;
    for (const SplitDevice &d : devices)
        largest_free = std::max(largest_free, d.free_bytes);

    std::vector<LayerRange> out;
    std::size_t next = 0;    // próxima camada a colocar
    std::size_t d_pos = 0;   // posição em `order`
    while (next < layers.size()) {
        if (d_pos >= order.size()) {
            const LayerCost &l = layers[next];
            return Status(Errc::out_of_memory,
                          std::format("layer {} needs {} bytes (weights, bias and the activations of {} rows) and fits in no device that is left (largest free space {} bytes)", next,
                                      l.weight_bytes + l.bias_bytes + working_bytes(micro_rows, static_cast<uint64_t>(l.inputs) + l.outputs), micro_rows, largest_free));
        }
        const SplitDevice &dev = devices[order[d_pos]];
        std::size_t count = 0;
        uint64_t resident = 0, widest = 0;
        while (next + count < layers.size()) {
            const LayerCost &l = layers[next + count];
            const uint64_t r2 = resident + l.weight_bytes + l.bias_bytes;
            const uint64_t w2 = std::max<uint64_t>(widest, static_cast<uint64_t>(l.inputs) + l.outputs);
            bool fits = r2 + working_bytes(micro_rows, w2) <= dev.free_bytes;
            if (fits && dev.max_buffer_bytes != 0) {
                const uint64_t biggest_act = working_bytes(micro_rows, std::max<uint64_t>(l.inputs, l.outputs));
                fits = l.weight_bytes <= dev.max_buffer_bytes && biggest_act <= dev.max_buffer_bytes;
            }
            if (!fits)
                break;
            resident = r2;
            widest = w2;
            ++count;
        }
        if (count > 0) {
            out.push_back(LayerRange{order[d_pos], next, count, resident, working_bytes(micro_rows, widest)});
            next += count;
        }
        ++d_pos; // com ou sem camadas, este dispositivo não é revisitado (a ordem das camadas é fixa)
    }
    return out;
}

/** @brief O estado de um ::roda::LayeredModel: as camadas no host, o corte e os pesos de cada trecho no dispositivo dele. */
struct LayeredModel::State {
    std::vector<HostLayer> layers;           /**< As camadas, na ordem. */
    std::vector<LayerCost> costs;            /**< O custo de cada camada, para refazer o corte. */
    std::vector<Device *> eligible;          /**< Os dispositivos candidatos (os que anunciam `dense` e as opções aceitam), na ordem dada. */
    std::vector<SplitDevice> cand;           /**< Um por candidato: id, maior buffer e velocidade (a memória livre é lida de novo a cada corte). */
    std::size_t micro_rows = 0;              /**< Linhas de um micro-lote que a colocação reservou de memória: nenhum micro-lote do `forward` passa disso. */
    mutable std::mutex forward_mutex;        /**< Serializa os `forward` (um modelo roda um lote por vez) e o refazer do corte. */
    mutable std::mutex mutex;                /**< Protege tudo o que muda depois da criação: o corte, `resident`, `excluded`, `uploads` e `replacements`. */
    mutable std::vector<char> excluded;      /**< Um por candidato: 1 = perdido, fora de qualquer corte novo deste modelo. */
    mutable std::vector<Device *> devs;      /**< O dispositivo de cada trecho. */
    mutable std::vector<LayerPlacement> placement; /**< O trecho de cada estágio. */
    mutable std::vector<std::unique_ptr<StageModel>> resident; /**< Os pesos de cada trecho no seu dispositivo; NULL = ainda não subiu. */
    mutable uint64_t uploads = 0;            /**< Envios completos desde a criação. */
    mutable uint64_t replacements = 0;       /**< Vezes que o corte foi refeito depois de uma queda. */
    std::atomic<uint64_t> readmit_every{0};  /**< `LayeredOptions::readmit_every`; ::roda::LayeredModel::set_readmit_every muda (D-073). */
    std::atomic<uint64_t> readmit_interval_ms{0}; /**< `LayeredOptions::readmit_interval_ms` (milissegundos; 0 = nunca por tempo); ::roda::LayeredModel::set_readmit_interval_ms muda (D-074). */
    std::function<uint64_t()> clock_ms;      /**< O relógio em ms (nunca vazio depois de `create`): o das opções ou o `steady_clock`. */
    uint64_t last_readmit_ms = 0;            /**< Instante (de `clock_ms`) da última tentativa de readmissão, ou da criação (só muda com `forward_mutex`). */
    mutable uint64_t resumed_rows = 0;       /**< Linhas que uma queda no meio do lote não obrigou a refazer (D-072), desde a criação. */
    uint64_t forwards = 0;                   /**< `forward` chamados desde a criação (só muda com `forward_mutex`; conta o de agora ao decidir a readmissão). */
};

namespace {

/** @brief O relógio padrão de ::roda::LayeredOptions::clock_ms. @return Milissegundos do `std::chrono::steady_clock` (monotônico; o zero é arbitrário). */
uint64_t steady_ms() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

/**
 * @brief Sobe os pesos de um trecho a um dispositivo; tudo ou nada.
 * @param d O dispositivo. @param layers Todas as camadas. @param first Primeira camada do trecho. @param count Quantas.
 * @param out Recebe os buffers só se **todos** subiram.
 * @return ok, ou o erro do dispositivo (`out_of_memory` quando o trecho não cabe).
 */
Status upload_stage(Device &d, const std::vector<HostLayer> &layers, std::size_t first, std::size_t count, std::unique_ptr<StageModel> &out) {
    auto sm = std::make_unique<StageModel>();
    for (std::size_t l = first; l < first + count; ++l) {
        const HostLayer &hl = layers[l];
        auto w = d.create_buffer(hl.weights.size() * sizeof(float));
        if (!w.is_ok())
            return w.status();
        if (Status s = d.write(*w.value(), 0, std::as_bytes(std::span(hl.weights))); !s.is_ok())
            return s;
        sm->weights.push_back(std::move(w.value()));
        std::unique_ptr<Buffer> b;
        if (!hl.bias.empty()) {
            auto nb = d.create_buffer(hl.bias.size() * sizeof(float));
            if (!nb.is_ok())
                return nb.status();
            if (Status s = d.write(*nb.value(), 0, std::as_bytes(std::span(hl.bias))); !s.is_ok())
                return s;
            b = std::move(nb.value());
        }
        sm->bias.push_back(std::move(b));
    }
    out = std::move(sm);
    return Status::ok();
}

/**
 * @brief Calcula o trecho de um micro-lote num dispositivo: sobe a entrada, atravessa as camadas do trecho e desce a saída.
 * @param d Dispositivo. @param layers Todas as camadas. @param first Primeira camada. @param count Quantas. @param sm Pesos do trecho (já no dispositivo).
 * @param rows Linhas do micro-lote. @param in Entrada (`rows*layers[first].inputs` floats). @param out Saída (`rows*layers[first+count-1].outputs` floats).
 * @return ok ou o erro do dispositivo.
 */
Status run_stage(Device &d, const std::vector<HostLayer> &layers, std::size_t first, std::size_t count, const StageModel &sm, std::size_t rows, const float *in,
                 float *out) {
    const HostLayer &head = layers[first];
    auto buf = d.create_buffer(rows * head.inputs * sizeof(float));
    if (!buf.is_ok())
        return buf.status();
    if (Status s = d.write(*buf.value(), 0, std::as_bytes(std::span(in, rows * head.inputs))); !s.is_ok())
        return s;
    std::unique_ptr<Buffer> cur = std::move(buf.value());
    for (std::size_t k = 0; k < count; ++k) {
        const HostLayer &hl = layers[first + k];
        auto next = d.create_buffer(rows * hl.outputs * sizeof(float));
        if (!next.is_ok())
            return next.status();
        if (Status s = d.dense(rows, hl.outputs, hl.inputs, *cur, *sm.weights[k], sm.bias[k].get(), hl.activation, *next.value()); !s.is_ok())
            return s;
        cur = std::move(next.value()); // a ativação anterior sai aqui: só duas vivem de cada vez
    }
    const HostLayer &tail = layers[first + count - 1];
    return d.read(*cur, 0, std::as_writable_bytes(std::span(out, rows * tail.outputs)));
}

/** @brief Um corte: o dispositivo e o trecho de cada estágio. */
struct Layout {
    std::vector<Device *> devs;            /**< O dispositivo de cada trecho. */
    std::vector<LayerPlacement> placement; /**< Os trechos, em ordem de camada. */
};

/**
 * @brief Calcula o corte com os candidatos que não estão excluídos, lendo agora a memória livre de cada um.
 * @param st Estado (o chamador segura `st.mutex` se o modelo já está em uso). @param excluded Um por candidato: 1 = fora do corte.
 * @return O corte, ou o erro de ::roda::plan_layer_split; `unavailable` se não sobrou candidato.
 */
Result<Layout> make_layout(const LayeredModel::State &st, const std::vector<char> &excluded) {
    std::vector<std::size_t> pick; // índices dos candidatos que valem
    std::vector<SplitDevice> cand;
    for (std::size_t i = 0; i < st.eligible.size(); ++i) {
        if (excluded[i] != 0)
            continue;
        SplitDevice sd = st.cand[i];
        const uint64_t budget = st.eligible[i]->memory_budget(), used = st.eligible[i]->memory_in_use();
        sd.free_bytes = budget > used ? budget - used : 0;
        pick.push_back(i);
        cand.push_back(std::move(sd));
    }
    if (pick.empty())
        return Status(Errc::unavailable, "layered model: no device is left to hold the model");
    auto split = plan_layer_split(st.costs, cand, st.micro_rows);
    if (!split.is_ok())
        return split.status();
    Layout out;
    for (const LayerRange &r : split.value()) {
        out.devs.push_back(st.eligible[pick[r.device]]);
        out.placement.push_back(LayerPlacement{cand[r.device].id, r.first, r.count, r.resident_bytes, r.working_bytes});
    }
    return out;
}

/** @brief Um erro que indica dispositivo perdido (o mesmo critério do runtime): vale tentar de novo sem ele. @param e Código. @return true se `device_lost` ou `timeout`. */
bool device_gone(Errc e) noexcept { return e == Errc::device_lost || e == Errc::timeout; }

} // namespace

Result<LayeredModel> LayeredModel::create(std::span<const DenseLayerSpec> layers, std::span<Device *const> devices, const LayeredOptions &opt) {
    if (layers.empty())
        return Status(Errc::invalid_argument, "layered model: at least one layer is needed");
    if (layers.size() > kMaxModelLayers)
        return Status(Errc::invalid_argument, std::format("layered model: {} layers, maximum {}", layers.size(), kMaxModelLayers));
    if (opt.micro_rows == 0 || opt.micro_rows > kMaxMicroRows)
        return Status(Errc::invalid_argument, std::format("layered model: micro_rows {} outside 1 to {}", opt.micro_rows, kMaxMicroRows));
    auto st = std::make_unique<State>();
    std::vector<LayerCost> costs;
    for (std::size_t l = 0; l < layers.size(); ++l) {
        const DenseLayerSpec &s = layers[l];
        if (s.inputs == 0 || s.outputs == 0)
            return Status(Errc::invalid_argument, std::format("layered model: layer {} has a zero width ({}x{})", l, s.inputs, s.outputs));
        if (l > 0 && layers[l - 1].outputs != s.inputs)
            return Status(Errc::invalid_argument, std::format("layered model: layer {} takes {} inputs, but layer {} gives {} outputs", l, s.inputs, l - 1, layers[l - 1].outputs));
        uint64_t macs = 0, w_bytes = 0;
        if (!mul_fits(s.inputs, s.outputs, macs) || !mul_fits(macs, sizeof(float), w_bytes))
            return Status(Errc::invalid_argument, std::format("layered model: layer {} size overflows 64 bits", l));
        if (macs > kMaxGemmMacs)
            return Status(Errc::not_supported, std::format("layered model: one row of layer {} ({} multiplications) exceeds the limit of {} per operation", l, macs, kMaxGemmMacs));
        if (s.weights.size() != macs)
            return Status(Errc::invalid_argument, std::format("layered model: layer {} has {} weights, expected {}", l, s.weights.size(), macs));
        if (!s.bias.empty() && s.bias.size() != s.outputs)
            return Status(Errc::invalid_argument, std::format("layered model: layer {} has {} biases, expected {} (or none)", l, s.bias.size(), s.outputs));
        if (s.activation != Activation::none && s.activation != Activation::relu)
            return Status(Errc::invalid_argument, std::format("layered model: layer {} has an unknown activation", l));
        HostLayer hl;
        hl.inputs = s.inputs;
        hl.outputs = s.outputs;
        hl.weights.assign(s.weights.begin(), s.weights.end());
        hl.bias.assign(s.bias.begin(), s.bias.end());
        hl.activation = s.activation;
        st->layers.push_back(std::move(hl));
        costs.push_back(LayerCost{w_bytes, s.bias.empty() ? 0 : static_cast<uint64_t>(s.outputs) * sizeof(float), s.inputs, s.outputs});
    }
    for (const std::string &id : opt.only) {
        const bool known = std::any_of(devices.begin(), devices.end(), [&](const Device *d) { return d->info().id == id; });
        if (!known)
            return Status(Errc::invalid_argument, std::format("layered model: device '{}' does not exist", id));
    }
    // Candidatos: com `dense`, sem o que as opções excluem. Um por entrada (o mesmo id de dois registros vale como dois dispositivos).
    for (Device *d : devices) {
        const DeviceInfo &i = d->info();
        const bool software = i.is_software || i.type == DeviceType::cpu;
        if (!i.has_dense || (!opt.allow_software && software))
            continue;
        if (!opt.only.empty() && std::find(opt.only.begin(), opt.only.end(), i.id) == opt.only.end())
            continue;
        SplitDevice sd;
        sd.id = i.id;
        uint64_t limit = 0;
        for (const uint64_t v : {i.max_allocation_bytes, i.max_kernel_buffer_bytes})
            if (v != 0)
                limit = limit == 0 ? v : std::min(limit, v);
        sd.max_buffer_bytes = limit;
        for (const auto &[id, speed] : opt.speed)
            if (id == i.id)
                sd.speed = speed;
        st->eligible.push_back(d);
        st->cand.push_back(std::move(sd));
    }
    if (st->eligible.empty())
        return Status(Errc::unavailable, "layered model: no device offers the dense layer (or the options exclude them all)");
    st->costs = std::move(costs);
    st->micro_rows = opt.micro_rows;
    st->readmit_every.store(opt.readmit_every);
    st->readmit_interval_ms.store(opt.readmit_interval_ms);
    st->clock_ms = opt.clock_ms ? opt.clock_ms : steady_ms;
    st->last_readmit_ms = st->clock_ms();
    st->excluded.assign(st->eligible.size(), 0);
    auto layout = make_layout(*st, st->excluded);
    if (!layout.is_ok())
        return layout.status();
    st->devs = std::move(layout.value().devs);
    st->placement = std::move(layout.value().placement);
    st->resident.resize(st->devs.size());
    return LayeredModel(std::move(st));
}

LayeredModel::LayeredModel(std::unique_ptr<State> s) noexcept : s_(std::move(s)) {}
LayeredModel::LayeredModel(LayeredModel &&) noexcept = default;
LayeredModel &LayeredModel::operator=(LayeredModel &&) noexcept = default;
LayeredModel::~LayeredModel() { release(); }

std::vector<LayerPlacement> LayeredModel::placement() const {
    if (!s_)
        return {};
    std::lock_guard lock(s_->mutex);
    return s_->placement;
}
std::size_t LayeredModel::input_width() const noexcept { return s_ ? s_->layers.front().inputs : 0; }
std::size_t LayeredModel::output_width() const noexcept { return s_ ? s_->layers.back().outputs : 0; }
std::size_t LayeredModel::stage_count() const noexcept {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->devs.size();
}

uint64_t LayeredModel::replacements() const {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->replacements;
}

void LayeredModel::set_readmit_every(uint64_t every) const noexcept {
    if (s_)
        s_->readmit_every.store(every);
}

uint64_t LayeredModel::readmit_every() const noexcept {
    return s_ ? s_->readmit_every.load() : 0;
}

void LayeredModel::set_readmit_interval_ms(uint64_t ms) const noexcept {
    if (s_)
        s_->readmit_interval_ms.store(ms);
}

uint64_t LayeredModel::readmit_interval_ms() const noexcept {
    return s_ ? s_->readmit_interval_ms.load() : 0;
}

uint64_t LayeredModel::resumed_rows() const {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->resumed_rows;
}

uint64_t LayeredModel::uploads() const {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->uploads;
}

void LayeredModel::release() noexcept {
    if (!s_)
        return;
    std::lock_guard lock(s_->mutex);
    for (auto &r : s_->resident)
        r.reset();
}

namespace {

/**
 * @brief Uma passada do lote pelo corte que está valendo: uma thread por estágio, micro-lotes em pipeline. Não refaz nada: devolve o primeiro erro.
 * @param st Estado (o chamador segura `forward_mutex`). @param m Linhas. @param x Entrada. @param y Saída. @param micro_batches Como em ::roda::LayeredModel::forward.
 * @param[out] failed_stage Recebe o índice do estágio que falhou primeiro (só vale se o retorno não é ok).
 * @param[out] rows_completed Recebe quantas linhas, **do começo** do lote, já passaram por todos os estágios e estão em `y` (o último estágio vai em ordem; só vale se o retorno não é ok).
 * @return ok ou o erro do primeiro estágio que falhou (os outros param, sem travar).
 */
Status run_pipeline(const LayeredModel::State &st, std::size_t m, std::span<const float> x, std::span<float> y, std::size_t micro_batches, std::size_t &failed_stage,
                    std::size_t &rows_completed) {
    const std::size_t in_w = st.layers.front().inputs, out_w = st.layers.back().outputs;
    const std::size_t stages = st.devs.size();
    std::size_t mb = micro_batches != 0 ? micro_batches : (stages == 1 ? 1 : 2 * stages);
    // A colocação reservou memória para `micro_rows` linhas de ativação por estágio: nenhum micro-lote pode passar disso, qualquer que seja o pedido.
    mb = std::max(mb, (m + st.micro_rows - 1) / st.micro_rows);
    mb = std::min(mb, m);
    const std::size_t rows_per = (m + mb - 1) / mb;
    mb = (m + rows_per - 1) / rows_per; // sem micro-lote vazio no fim

    // Estado do pipeline: quantos micro-lotes cada estágio terminou, e o primeiro erro (que para todos).
    std::mutex pm;
    std::condition_variable cv;
    std::vector<std::size_t> done(stages, 0);
    bool failed = false;
    Status first_error;
    failed_stage = 0;
    auto fail = [&](Status s, std::size_t at) {
        {
            std::lock_guard lock(pm);
            if (!failed) {
                failed = true;
                first_error = std::move(s);
                failed_stage = at;
            }
        }
        cv.notify_all();
    };
    // Saída de cada estágio (menos o último, que escreve em `y`), um vetor por micro-lote; o consumidor o libera.
    std::vector<std::vector<std::vector<float>>> inter(stages > 0 ? stages - 1 : 0, std::vector<std::vector<float>>(mb));

    auto stage_fn = [&](std::size_t s) {
        try {
            Device &dev = *st.devs[s];
            const LayerPlacement &pl = st.placement[s];
            const StageModel *sm = nullptr;
            {
                std::lock_guard lock(st.mutex);
                sm = st.resident[s].get();
            }
            if (sm == nullptr) {
                std::unique_ptr<StageModel> fresh;
                if (Status sx = upload_stage(dev, st.layers, pl.first, pl.count, fresh); !sx.is_ok()) {
                    fail(std::move(sx), s);
                    return;
                }
                std::lock_guard lock(st.mutex);
                ++st.uploads;
                st.resident[s] = std::move(fresh);
                sm = st.resident[s].get();
            }
            const std::size_t stage_out = st.layers[pl.first + pl.count - 1].outputs;
            for (std::size_t i = 0; i < mb; ++i) {
                {
                    std::unique_lock lock(pm);
                    if (s > 0)
                        cv.wait(lock, [&] { return failed || done[s - 1] > i; });
                    if (failed)
                        return;
                }
                const std::size_t row0 = i * rows_per, rows = std::min(rows_per, m - row0);
                const float *src = s == 0 ? x.data() + row0 * in_w : inter[s - 1][i].data();
                float *dst;
                if (s + 1 == stages) {
                    dst = y.data() + row0 * out_w;
                } else {
                    inter[s][i].resize(rows * stage_out);
                    dst = inter[s][i].data();
                }
                Status sx = run_stage(dev, st.layers, pl.first, pl.count, *sm, rows, src, dst);
                if (s > 0) {
                    inter[s - 1][i].clear(); // consumido: a memória do host não cresce com o lote inteiro
                    inter[s - 1][i].shrink_to_fit();
                }
                if (!sx.is_ok()) {
                    fail(std::move(sx), s);
                    return;
                }
                {
                    std::lock_guard lock(pm);
                    ++done[s];
                }
                cv.notify_all();
            }
        } catch (const std::exception &e) {
            fail(Status(Errc::internal, std::format("layered model: stage {} threw an exception: {}", s, e.what())), s);
        } catch (...) {
            fail(Status(Errc::internal, std::format("layered model: stage {} threw an unknown exception", s)), s);
        }
    };

    if (stages == 1) {
        stage_fn(0);
    } else {
        std::vector<std::thread> threads;
        for (std::size_t s = 0; s < stages; ++s)
            threads.emplace_back([&, s] { stage_fn(s); });
        for (auto &t : threads)
            t.join();
    }
    std::lock_guard lock(pm);
    rows_completed = std::min(done[stages - 1] * rows_per, m);
    return failed ? first_error : Status::ok();
}

/**
 * @brief Depois de uma queda, decide o que fazer: esperar o dispositivo voltar (e subir os pesos de novo no mesmo corte) ou tirá-lo e refazer o corte com o que sobrou.
 * @details Um dispositivo que anuncia ::roda::Device::recoverable e responde a ::roda::Device::try_recover voltou **sem os buffers de antes**: o corte fica igual e os pesos sobem de novo.
 * Cada dispositivo ganha esta segunda chance **uma vez por `forward`** (`recovered`); se cai de novo, é excluído. Os que não voltam são excluídos **deste modelo** para sempre.
 * @param st Estado (o chamador segura `forward_mutex`). @param stage Estágio que falhou. @param cause O erro que ele deu. @param recovered Um por candidato: já foi recuperado neste `forward`.
 * @return ok se o próximo `forward` já pode tentar; senão `device_lost` explicando a perda e por que o resto não serve (o corte antigo fica como estava e nada fica excluído).
 */
Status replace_after_loss(LayeredModel::State &st, std::size_t stage, const Status &cause, std::vector<char> &recovered) {
    Device *bad = st.devs[stage]; // só `forward` (serializado) muda o corte: ler aqui sem a trava é seguro
    std::size_t idx = st.eligible.size();
    for (std::size_t i = 0; i < st.eligible.size(); ++i)
        if (st.eligible[i] == bad)
            idx = i;
    // `try_recover` pode esperar a reconexão: fica fora da trava, para `placement()` e os outros leitores não esperarem junto.
    const bool back = idx < st.eligible.size() && recovered[idx] == 0 && bad->recoverable() && bad->try_recover().is_ok();
    std::lock_guard lock(st.mutex);
    for (auto &r : st.resident) // os pesos de todos os estágios saem: o corte novo sobe tudo de novo (e a memória volta antes de ler a livre)
        r.reset();
    if (back) {
        recovered[idx] = 1;
        ++st.replacements;
        return Status::ok();
    }
    std::vector<char> next = st.excluded; // só vale se o corte novo existir: se não, nada fica excluído e o corte antigo continua valendo
    if (idx < next.size())
        next[idx] = 1;
    auto layout = make_layout(st, next);
    if (!layout.is_ok()) {
        return Status(Errc::device_lost, std::format("layered model: {} was lost ({}) and the devices that are left cannot hold the model: {}", st.placement[stage].device_id, cause.message(),
                                                     layout.status().message()));
    }
    st.excluded = std::move(next);
    st.devs = std::move(layout.value().devs);
    st.placement = std::move(layout.value().placement);
    st.resident.clear();
    st.resident.resize(st.devs.size());
    ++st.replacements;
    return Status::ok();
}

/**
 * @brief Tenta trazer de volta os candidatos excluídos e refaz o corte se algum voltou (o miolo de ::roda::LayeredModel::readmit e da readmissão automática).
 * @param st Estado (o chamador segura `forward_mutex`).
 * @return Quantos voltaram (0 = nada mudou), ou o erro do corte novo (o antigo vale e ninguém é readmitido).
 */
Result<std::size_t> readmit_locked(LayeredModel::State &st) {
    st.last_readmit_ms = st.clock_ms(); // toda tentativa, automática ou não, reinicia a contagem do tempo (D-074)
    std::vector<char> next;
    {
        std::lock_guard lock(st.mutex);
        next = st.excluded;
    }
    // `try_recover` pode esperar a reconexão: fica fora da trava, como em `replace_after_loss`.
    std::size_t back = 0;
    for (std::size_t i = 0; i < next.size(); ++i) {
        if (next[i] == 0)
            continue;
        Device *d = st.eligible[i];
        if (d->recoverable() && d->try_recover().is_ok()) {
            next[i] = 0;
            ++back;
        }
    }
    if (back == 0)
        return std::size_t{0};
    std::lock_guard lock(st.mutex);
    for (auto &r : st.resident) // os pesos saem antes: o corte lê a memória livre de cada dispositivo
        r.reset();
    auto layout = make_layout(st, next);
    if (!layout.is_ok()) // o corte antigo continua valendo (e os pesos sobem de novo no próximo `forward`)
        return layout.status();
    st.excluded = std::move(next);
    st.devs = std::move(layout.value().devs);
    st.placement = std::move(layout.value().placement);
    st.resident.clear();
    st.resident.resize(st.devs.size());
    ++st.replacements;
    return back;
}

} // namespace

Status LayeredModel::forward(std::size_t m, std::span<const float> x, std::span<float> y, std::size_t micro_batches) const {
    if (!s_)
        return Status(Errc::invalid_argument, "layered model: this model was moved from");
    const std::size_t in_w = s_->layers.front().inputs, out_w = s_->layers.back().outputs;
    if (m == 0)
        return Status(Errc::invalid_argument, "layered model: m (rows) must be at least 1");
    uint64_t want_in = 0, want_out = 0;
    if (!mul_fits(m, in_w, want_in) || !mul_fits(m, out_w, want_out) || x.size() != want_in || y.size() != want_out)
        return Status(Errc::invalid_argument, std::format("layered model: x must have {}x{} floats and y {}x{}", m, in_w, m, out_w));
    if (overlaps(x, y))
        return Status(Errc::invalid_argument, "layered model: y overlaps x");

    std::lock_guard serial(s_->forward_mutex);
    // Readmissão automática (D-069): no começo de todo N-ésimo `forward`; erro do corte novo é ignorado (o corte antigo vale).
    const uint64_t every = s_->readmit_every.load();
    bool due = every > 0 && ++s_->forwards % every == 0;
    // Readmissão por tempo (D-074): passaram `readmit_interval_ms` ou mais desde a última tentativa. Sem thread de fundo: só quem chama `forward` a dispara.
    if (const uint64_t interval = s_->readmit_interval_ms.load(); interval > 0 && !due) {
        const uint64_t now = s_->clock_ms();
        if (now < s_->last_readmit_ms) // relógio que andou para trás: recomeça a contar daqui
            s_->last_readmit_ms = now;
        else
            due = now - s_->last_readmit_ms >= interval;
    }
    if (due)
        (void)readmit_locked(*s_);
    std::vector<char> recovered(s_->eligible.size(), 0);
    std::size_t resume_row = 0; // linhas do começo do lote que já estão prontas em `y`
    // Cada volta que refaz o corte tira um dispositivo ou gasta a segunda chance de um (uma vez por dispositivo): termina em no máximo 2 vezes o número de candidatos.
    for (std::size_t round = 0; round <= 2 * s_->eligible.size(); ++round) {
        std::size_t failed_stage = 0, completed = 0;
        // Retomada (D-072): as linhas que já saíram do último estágio ficam em `y`; depois de uma queda só o resto é refeito.
        Status st = run_pipeline(*s_, m - resume_row, x.subspan(resume_row * in_w), y.subspan(resume_row * out_w), micro_batches, failed_stage, completed);
        if (st.is_ok() || !device_gone(st.code()))
            return st;
        if (completed > 0) {
            resume_row += completed;
            std::lock_guard lock(s_->mutex);
            s_->resumed_rows += completed;
        }
        if (Status r = replace_after_loss(*s_, failed_stage, st, recovered); !r.is_ok())
            return r;
    }
    return Status(Errc::device_lost, "layered model: devices kept dropping and no cut was found that held");
}

Result<std::size_t> LayeredModel::readmit() const {
    if (!s_)
        return Status(Errc::invalid_argument, "layered model: this model was moved from");
    std::lock_guard serial(s_->forward_mutex); // sem `forward` em curso: o corte só muda aqui e lá
    return readmit_locked(*s_);
}

} // namespace roda
