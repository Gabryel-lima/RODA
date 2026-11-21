/**
 * @file model.cpp
 * @brief Implementação de ::roda::ResidentModel (D-035): cópia das camadas no host, subida por demanda e tudo-ou-nada a
 * cada dispositivo, e o `forward` em blocos de linhas na fila do runtime, cada um atravessando todas as camadas com
 * ::roda::Device::dense.
 */
#include "roda/model.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <future>
#include <map>
#include <mutex>

namespace roda {

namespace {

/** @brief Uma camada copiada para o host. */
struct HostLayer {
    std::size_t inputs = 0;          /**< Largura da entrada (> 0). */
    std::size_t outputs = 0;         /**< Largura da saída (> 0). */
    std::vector<float> weights;      /**< `inputs*outputs` floats, (entradas × saídas). */
    std::vector<float> bias;         /**< `outputs` floats, ou vazio = sem viés. */
    Activation activation = Activation::none; /**< Ativação. */
};

/** @brief O modelo num dispositivo: um buffer de pesos e, quando a camada tem viés, um de viés, por camada. */
struct DeviceModel {
    std::vector<std::unique_ptr<Buffer>> weights; /**< Um por camada. */
    std::vector<std::unique_ptr<Buffer>> bias;    /**< Um por camada; NULL na camada sem viés. */
};

/**
 * @brief Multiplica dois tamanhos conferindo estouro de 64 bits.
 * @param x Primeiro fator. @param y Segundo fator. @param out Recebe `x*y` quando não estoura.
 * @return true se coube; false se estourou (`out` fica indefinido).
 */
bool mul_fits(uint64_t x, uint64_t y, uint64_t &out) noexcept {
    return !__builtin_mul_overflow(x, y, &out);
}

/**
 * @brief Diz se dois intervalos de floats se sobrepõem na memória.
 * @param x Primeiro intervalo. @param y Segundo intervalo.
 * @return true se algum byte é comum.
 */
bool overlaps(std::span<const float> x, std::span<const float> y) noexcept {
    const auto xb = reinterpret_cast<std::uintptr_t>(x.data());
    const auto yb = reinterpret_cast<std::uintptr_t>(y.data());
    return xb < yb + y.size_bytes() && yb < xb + x.size_bytes();
}

} // namespace

/** @brief O estado de um ::roda::ResidentModel: as camadas no host e o modelo em cada dispositivo que já o usou. */
struct ResidentModel::State {
    std::vector<HostLayer> layers;  /**< As camadas, na ordem; 1 a ::roda::kMaxModelLayers. */
    uint64_t max_layer_macs = 0;    /**< Maior `inputs*outputs` entre as camadas: o custo de uma linha na camada mais larga. */
    uint64_t sum_layer_macs = 0;    /**< Soma de `inputs*outputs`: o custo de uma linha no modelo inteiro. */
    std::size_t max_width = 0;      /**< Maior largura (entrada ou saída) entre as camadas. */
    std::size_t max_pair_width = 0; /**< Maior `inputs + outputs` de uma camada: as ativações vivas ao mesmo tempo, por linha. */
    uint64_t max_weight_bytes = 0;  /**< Maior buffer de pesos, em bytes. */
    uint64_t device_bytes = 0;      /**< Pesos e vieses somados, em bytes. */
    mutable std::mutex mutex;       /**< Protege `on_device` e `uploads`. */
    mutable std::map<Device *, std::unique_ptr<DeviceModel>> on_device; /**< O modelo em cada dispositivo que já o usou. */
    mutable uint64_t uploads = 0;   /**< Envios completos a dispositivos desde a criação. */
};

namespace {

/**
 * @brief Sobe o modelo inteiro a um dispositivo; tudo ou nada.
 * @param d O dispositivo. @param st O modelo no host.
 * @param out Recebe os buffers só se **todas** as camadas subiram; numa falha, o que subiu é solto ao sair.
 * @return ok, ou o erro do dispositivo (`out_of_memory` quando o modelo não cabe nele).
 */
Status upload_model(Device &d, const ResidentModel::State &st, std::unique_ptr<DeviceModel> &out) {
    auto dm = std::make_unique<DeviceModel>();
    for (const HostLayer &l : st.layers) {
        auto w = d.create_buffer(l.weights.size() * sizeof(float));
        if (!w.is_ok())
            return w.status();
        if (Status s = d.write(*w.value(), 0, std::as_bytes(std::span(l.weights))); !s.is_ok())
            return s;
        dm->weights.push_back(std::move(w.value()));
        std::unique_ptr<Buffer> b;
        if (!l.bias.empty()) {
            auto nb = d.create_buffer(l.bias.size() * sizeof(float));
            if (!nb.is_ok())
                return nb.status();
            if (Status s = d.write(*nb.value(), 0, std::as_bytes(std::span(l.bias))); !s.is_ok())
                return s;
            b = std::move(nb.value());
        }
        dm->bias.push_back(std::move(b));
    }
    out = std::move(dm);
    return Status::ok();
}

/** @brief Um bloco do lote: `rows` linhas da entrada que atravessam o modelo e viram `rows` linhas da saída. */
struct Block {
    const float *x = nullptr; /**< Primeira linha do bloco na entrada (`rows*input_width` floats). */
    float *y = nullptr;       /**< Onde vão as `rows*output_width` saídas. */
    std::size_t rows = 0;     /**< Linhas do bloco (> 0). */
};

/**
 * @brief Monta a tarefa de um bloco: garante o modelo no dispositivo, sobe a entrada, passa pelas camadas e desce a saída.
 * @param b O bloco; os ponteiros valem até a tarefa terminar (`forward` espera todas).
 * @param st O modelo; vive mais que a tarefa pelo mesmo motivo.
 * @return A função da tarefa; devolve o erro do dispositivo, se houver.
 */
TaskFn block_task(Block b, const ResidentModel::State *st) {
    return [b, st](Device &d) -> Status {
        const HostLayer &first = st->layers.front();
        // A entrada vai primeiro: num dispositivo remoto a primeira chamada é a que reconecta, e só depois dela se sabe se o modelo de antes ainda vale (D-074).
        auto in = d.create_buffer(b.rows * first.inputs * sizeof(float));
        if (!in.is_ok())
            return in.status();
        if (Status s = d.write(*in.value(), 0, std::as_bytes(std::span(b.x, b.rows * first.inputs))); !s.is_ok())
            return s;
        const DeviceModel *dm = nullptr;
        {
            std::lock_guard lock(st->mutex);
            auto it = st->on_device.find(&d);
            if (it != st->on_device.end() && it->second->weights.front()->lost())
                it = st->on_device.erase(it); // o dispositivo reconectou e o modelo de antes morreu: sobe de novo abaixo
            if (it != st->on_device.end())
                dm = it->second.get();
        }
        if (dm == nullptr) {
            // Cada dispositivo roda uma tarefa por vez no runtime, então dois blocos do mesmo runtime não sobem o modelo em
            // dobro aqui; a trava protege o mapa, mexido pelas threads dos outros dispositivos.
            std::unique_ptr<DeviceModel> fresh;
            if (Status s = upload_model(d, *st, fresh); !s.is_ok())
                return s; // sem memória para o modelo aqui: o bloco vai a outro dispositivo
            std::lock_guard lock(st->mutex);
            ++st->uploads; // conta o envio feito, mesmo que a cópia abaixo acabe descartada
            auto [it, inserted] = st->on_device.try_emplace(&d, std::move(fresh));
            dm = it->second.get(); // se outro runtime o pôs no meio do caminho, vale o que já estava
        }

        std::unique_ptr<Buffer> cur = std::move(in.value());
        for (std::size_t l = 0; l < st->layers.size(); ++l) {
            const HostLayer &hl = st->layers[l];
            auto out = d.create_buffer(b.rows * hl.outputs * sizeof(float));
            if (!out.is_ok())
                return out.status();
            if (Status s = d.dense(b.rows, hl.outputs, hl.inputs, *cur, *dm->weights[l], dm->bias[l].get(), hl.activation,
                                   *out.value());
                !s.is_ok())
                return s;
            cur = std::move(out.value()); // a ativação anterior sai aqui: só duas vivem de cada vez
        }
        const HostLayer &last = st->layers.back();
        return d.read(*cur, 0, std::as_writable_bytes(std::span(b.y, b.rows * last.outputs)));
    };
}

/**
 * @brief Escolhe quem pode receber blocos e devolve os ids dos que não podem (para ::roda::TaskOptions::exclude).
 * @param reg Registro. @param opt Opções da chamada (`only`, `allow_software`).
 * @param biggest_buffer Maior buffer que uma tarefa aloca, em bytes; dispositivo cujo limite é menor fica de fora.
 * @param excluded Recebe os ids recusados.
 * @return Quantos ficaram; `invalid_argument` se `only` cita um id que não existe.
 */
Result<std::size_t> pick_dense_devices(const Registry &reg, const MatmulOptions &opt, uint64_t biggest_buffer,
                                       std::vector<std::string> &excluded) {
    for (const std::string &id : opt.only)
        if (reg.find(id) == nullptr)
            return Status(Errc::invalid_argument, std::format("device '{}' does not exist (see the device list)", id));
    excluded.clear();
    std::size_t eligible = 0;
    for (Device *d : reg.devices()) {
        const DeviceInfo &i = d->info();
        const bool software = i.is_software || i.type == DeviceType::cpu;
        bool ok = i.has_dense && (opt.allow_software || !software);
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

} // namespace

Result<ResidentModel> ResidentModel::create(std::span<const DenseLayerSpec> layers) {
    if (layers.empty())
        return Status(Errc::invalid_argument, "model: at least one layer is needed");
    if (layers.size() > kMaxModelLayers)
        return Status(Errc::invalid_argument, std::format("model: {} layers, maximum {}", layers.size(), kMaxModelLayers));
    auto st = std::make_unique<State>();
    st->layers.reserve(layers.size());
    for (std::size_t l = 0; l < layers.size(); ++l) {
        const DenseLayerSpec &s = layers[l];
        if (s.inputs == 0 || s.outputs == 0)
            return Status(Errc::invalid_argument, std::format("model: layer {} has a zero width ({}x{})", l, s.inputs, s.outputs));
        if (l > 0 && layers[l - 1].outputs != s.inputs)
            return Status(Errc::invalid_argument, std::format("model: layer {} takes {} inputs, but layer {} gives {} outputs", l,
                                                              s.inputs, l - 1, layers[l - 1].outputs));
        uint64_t macs = 0, w_bytes = 0;
        if (!mul_fits(s.inputs, s.outputs, macs) || !mul_fits(macs, sizeof(float), w_bytes))
            return Status(Errc::invalid_argument, std::format("model: layer {} size overflows 64 bits", l));
        if (macs > kMaxGemmMacs)
            return Status(Errc::not_supported, std::format("model: one row of layer {} ({}x{} = {} multiplications) exceeds the "
                                                           "limit of {} per operation",
                                                           l, s.inputs, s.outputs, macs, kMaxGemmMacs));
        if (s.weights.size() != macs)
            return Status(Errc::invalid_argument, std::format("model: layer {} has {} weights, expected {} ({}x{})", l,
                                                              s.weights.size(), macs, s.inputs, s.outputs));
        if (!s.bias.empty() && s.bias.size() != s.outputs)
            return Status(Errc::invalid_argument, std::format("model: layer {} has {} bias values, expected {} or none", l,
                                                              s.bias.size(), s.outputs));
        if (!activation_known(static_cast<uint8_t>(s.activation)))
            return Status(Errc::invalid_argument, std::format("model: layer {} has unknown activation {}", l,
                                                              static_cast<unsigned>(s.activation)));
        HostLayer h;
        h.inputs = s.inputs;
        h.outputs = s.outputs;
        h.weights.assign(s.weights.begin(), s.weights.end());
        h.bias.assign(s.bias.begin(), s.bias.end());
        h.activation = s.activation;
        st->max_layer_macs = std::max(st->max_layer_macs, macs);
        if (__builtin_add_overflow(st->sum_layer_macs, macs, &st->sum_layer_macs) ||
            __builtin_add_overflow(st->device_bytes, w_bytes + s.bias.size() * sizeof(float), &st->device_bytes))
            return Status(Errc::invalid_argument, "model: total size overflows 64 bits");
        st->max_width = std::max({st->max_width, s.inputs, s.outputs});
        st->max_pair_width = std::max(st->max_pair_width, s.inputs + s.outputs);
        st->max_weight_bytes = std::max(st->max_weight_bytes, w_bytes);
        st->layers.push_back(std::move(h));
    }
    return ResidentModel(std::move(st));
}

ResidentModel::ResidentModel(std::unique_ptr<State> s) noexcept : s_(std::move(s)) {}
ResidentModel::ResidentModel(ResidentModel &&) noexcept = default;
ResidentModel &ResidentModel::operator=(ResidentModel &&) noexcept = default;
ResidentModel::~ResidentModel() = default;

std::size_t ResidentModel::layer_count() const noexcept {
    return s_ ? s_->layers.size() : 0;
}
std::size_t ResidentModel::input_width() const noexcept {
    return s_ ? s_->layers.front().inputs : 0;
}
std::size_t ResidentModel::output_width() const noexcept {
    return s_ ? s_->layers.back().outputs : 0;
}
uint64_t ResidentModel::device_bytes() const noexcept {
    return s_ ? s_->device_bytes : 0;
}

uint64_t ResidentModel::uploads() const {
    if (!s_)
        return 0;
    std::lock_guard lock(s_->mutex);
    return s_->uploads;
}

std::vector<std::string> ResidentModel::resident_on() const {
    std::vector<std::string> out;
    if (!s_)
        return out;
    std::lock_guard lock(s_->mutex);
    for (const auto &[d, m] : s_->on_device)
        out.push_back(d->info().id);
    std::sort(out.begin(), out.end());
    return out;
}

void ResidentModel::release() noexcept {
    if (!s_)
        return;
    std::lock_guard lock(s_->mutex);
    s_->on_device.clear();
}

Result<std::vector<MatmulShare>> ResidentModel::forward(Runtime &rt, const Registry &reg, std::size_t m, std::span<const float> x,
                                                        std::span<float> y, const MatmulOptions &opt) const {
    if (!s_)
        return Status(Errc::invalid_argument, "model: the model was moved from");
    const State &st = *s_;
    const std::size_t in_w = st.layers.front().inputs, out_w = st.layers.back().outputs;
    uint64_t x_n = 0, y_n = 0, total_macs = 0;
    if (m == 0)
        return Status(Errc::invalid_argument, "model: the batch must have at least one row");
    if (!mul_fits(m, in_w, x_n) || !mul_fits(m, out_w, y_n) || !mul_fits(m, st.sum_layer_macs, total_macs))
        return Status(Errc::invalid_argument, "model: batch size overflows 64 bits");
    if (x.size() != x_n || y.size() != y_n)
        return Status(Errc::invalid_argument, std::format("model: wrong sizes (x={}, y={} floats; expected {}x{}={} and {}x{}={})",
                                                          x.size(), y.size(), m, in_w, x_n, m, out_w, y_n));
    if (overlaps(x, y))
        return Status(Errc::invalid_argument, "model: the output must not overlap the input");

    // Primeira passada só para contar os elegíveis (o corte depende deles); a segunda, com o maior buffer de um bloco.
    std::vector<std::string> excluded;
    auto first = pick_dense_devices(reg, opt, st.max_weight_bytes, excluded);
    if (!first.is_ok())
        return first.status();
    // O corte obedece ao limite de uma operação na camada mais larga (n = max_layer_macs, k = 1 dá esse custo por linha);
    // a decisão automática de cortar usa o custo do modelo inteiro.
    std::size_t want = opt.parts;
    if (want == 0)
        want = total_macs < kMinSplitMacs ? 1 : std::size_t{kPiecesPerDevice} * std::max<std::size_t>(first.value(), 1);
    auto planned = plan_matmul_pieces(m, static_cast<std::size_t>(st.max_layer_macs), 1, want, first.value());
    if (!planned.is_ok())
        return planned.status();
    const std::size_t count = planned.value();
    const std::size_t base = m / count;
    const std::size_t extra = m % count; // os primeiros `extra` blocos levam uma linha a mais
    const uint64_t max_rows = base + (extra != 0 ? 1 : 0);
    const uint64_t biggest = std::max<uint64_t>(st.max_weight_bytes, max_rows * st.max_width * sizeof(float));
    auto eligible = pick_dense_devices(reg, opt, biggest, excluded);
    if (!eligible.is_ok())
        return eligible.status();
    if (eligible.value() == 0)
        return Status(Errc::unavailable,
                      "model: no eligible device (none advertises dense, all excluded by the options, or unable to hold the buffers)");

    std::vector<std::future<TaskResult>> futures;
    std::vector<std::size_t> rows_of;
    futures.reserve(count);
    rows_of.reserve(count);
    std::size_t row = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t rows = base + (i < extra ? 1 : 0);
        TaskOptions to;
        // Só as ativações: duas vivas de cada vez (a entrada e a saída de uma camada). O modelo pode já estar lá; se não
        // está e não cabe, a tarefa falha com out_of_memory e o bloco vai a outro dispositivo.
        to.memory_bytes = uint64_t{rows} * st.max_pair_width * sizeof(float);
        to.max_attempts = std::clamp(opt.max_attempts, 1u, kMaxTaskAttempts);
        to.allow_software = opt.allow_software;
        to.exclude = excluded; // quem não anuncia o dense já está aqui
        to.name = std::format("model-{}", i);
        futures.push_back(rt.submit(block_task(Block{x.data() + row * in_w, y.data() + row * out_w, rows}, &st), std::move(to)));
        rows_of.push_back(rows);
        row += rows;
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
        MatmulShare &s = by_id[r.device_id];
        s.device_id = r.device_id;
        s.tasks += 1;
        s.rows += rows_of[i];
        s.busy_ms += r.run_ms;
    }
    if (!first_error.is_ok())
        return first_error;
    std::vector<MatmulShare> out;
    for (Device *d : reg.devices())
        if (auto it = by_id.find(d->info().id); it != by_id.end())
            out.push_back(it->second);
    return out;
}

} // namespace roda
