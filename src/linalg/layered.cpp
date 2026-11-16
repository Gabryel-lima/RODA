/**
 * @file layered.cpp
 * @brief Implementação do corte por camadas (modo 3 de D-023); contrato em roda/layered.hpp.
 */
#include "roda/layered.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <format>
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
    std::vector<Device *> devs;              /**< O dispositivo de cada trecho. */
    std::vector<LayerPlacement> placement;   /**< O trecho de cada estágio. */
    std::size_t micro_rows = 0;              /**< Linhas de um micro-lote que a colocação reservou de memória: nenhum micro-lote do `forward` passa disso. */
    mutable std::mutex mutex;                /**< Protege `resident` e `uploads`. */
    mutable std::vector<std::unique_ptr<StageModel>> resident; /**< Os pesos de cada trecho no seu dispositivo; NULL = ainda não subiu. */
    mutable uint64_t uploads = 0;            /**< Envios completos desde a criação. */
};

namespace {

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
    std::vector<Device *> eligible;
    std::vector<SplitDevice> cand;
    for (Device *d : devices) {
        const DeviceInfo &i = d->info();
        const bool software = i.is_software || i.type == DeviceType::cpu;
        if (!i.has_dense || (!opt.allow_software && software))
            continue;
        if (!opt.only.empty() && std::find(opt.only.begin(), opt.only.end(), i.id) == opt.only.end())
            continue;
        SplitDevice sd;
        sd.id = i.id;
        const uint64_t budget = d->memory_budget(), used = d->memory_in_use();
        sd.free_bytes = budget > used ? budget - used : 0;
        uint64_t limit = 0;
        for (const uint64_t v : {i.max_allocation_bytes, i.max_kernel_buffer_bytes})
            if (v != 0)
                limit = limit == 0 ? v : std::min(limit, v);
        sd.max_buffer_bytes = limit;
        for (const auto &[id, speed] : opt.speed)
            if (id == i.id)
                sd.speed = speed;
        eligible.push_back(d);
        cand.push_back(std::move(sd));
    }
    if (eligible.empty())
        return Status(Errc::unavailable, "layered model: no device offers the dense layer (or the options exclude them all)");
    auto split = plan_layer_split(costs, cand, opt.micro_rows);
    if (!split.is_ok())
        return split.status();
    for (const LayerRange &r : split.value()) {
        st->devs.push_back(eligible[r.device]);
        st->placement.push_back(LayerPlacement{cand[r.device].id, r.first, r.count, r.resident_bytes, r.working_bytes});
    }
    st->resident.resize(st->devs.size());
    st->micro_rows = opt.micro_rows;
    return LayeredModel(std::move(st));
}

LayeredModel::LayeredModel(std::unique_ptr<State> s) noexcept : s_(std::move(s)) {}
LayeredModel::LayeredModel(LayeredModel &&) noexcept = default;
LayeredModel &LayeredModel::operator=(LayeredModel &&) noexcept = default;
LayeredModel::~LayeredModel() { release(); }

std::vector<LayerPlacement> LayeredModel::placement() const { return s_ ? s_->placement : std::vector<LayerPlacement>{}; }
std::size_t LayeredModel::input_width() const noexcept { return s_ ? s_->layers.front().inputs : 0; }
std::size_t LayeredModel::output_width() const noexcept { return s_ ? s_->layers.back().outputs : 0; }
std::size_t LayeredModel::stage_count() const noexcept { return s_ ? s_->devs.size() : 0; }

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

    const std::size_t stages = s_->devs.size();
    std::size_t mb = micro_batches != 0 ? micro_batches : (stages == 1 ? 1 : 2 * stages);
    // A colocação reservou memória para `micro_rows` linhas de ativação por estágio: nenhum micro-lote pode passar disso, qualquer que seja o pedido.
    mb = std::max(mb, (m + s_->micro_rows - 1) / s_->micro_rows);
    mb = std::min(mb, m);
    const std::size_t rows_per = (m + mb - 1) / mb;
    mb = (m + rows_per - 1) / rows_per; // sem micro-lote vazio no fim

    // Estado do pipeline: quantos micro-lotes cada estágio terminou, e o primeiro erro (que para todos).
    std::mutex pm;
    std::condition_variable cv;
    std::vector<std::size_t> done(stages, 0);
    bool failed = false;
    Status first_error;
    auto fail = [&](Status s) {
        {
            std::lock_guard lock(pm);
            if (!failed) {
                failed = true;
                first_error = std::move(s);
            }
        }
        cv.notify_all();
    };
    // Saída de cada estágio (menos o último, que escreve em `y`), um vetor por micro-lote; o consumidor o libera.
    std::vector<std::vector<std::vector<float>>> inter(stages > 0 ? stages - 1 : 0, std::vector<std::vector<float>>(mb));

    auto stage_fn = [&](std::size_t s) {
        try {
            Device &dev = *s_->devs[s];
            const LayerPlacement &pl = s_->placement[s];
            const StageModel *sm = nullptr;
            {
                std::lock_guard lock(s_->mutex);
                sm = s_->resident[s].get();
            }
            if (sm == nullptr) {
                std::unique_ptr<StageModel> fresh;
                if (Status st = upload_stage(dev, s_->layers, pl.first, pl.count, fresh); !st.is_ok()) {
                    fail(std::move(st));
                    return;
                }
                std::lock_guard lock(s_->mutex);
                ++s_->uploads;
                s_->resident[s] = std::move(fresh);
                sm = s_->resident[s].get();
            }
            const std::size_t stage_out = s_->layers[pl.first + pl.count - 1].outputs;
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
                Status st = run_stage(dev, s_->layers, pl.first, pl.count, *sm, rows, src, dst);
                if (s > 0) {
                    inter[s - 1][i].clear(); // consumido: a memória do host não cresce com o lote inteiro
                    inter[s - 1][i].shrink_to_fit();
                }
                if (!st.is_ok()) {
                    fail(std::move(st));
                    return;
                }
                {
                    std::lock_guard lock(pm);
                    ++done[s];
                }
                cv.notify_all();
            }
        } catch (const std::exception &e) {
            fail(Status(Errc::internal, std::format("layered model: stage {} threw an exception: {}", s, e.what())));
        } catch (...) {
            fail(Status(Errc::internal, std::format("layered model: stage {} threw an unknown exception", s)));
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
    return failed ? first_error : Status::ok();
}

} // namespace roda
