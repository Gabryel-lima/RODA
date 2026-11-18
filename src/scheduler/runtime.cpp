/**
 * @file runtime.cpp
 * @brief Implementação do ::roda::Runtime (D-008): filas, trabalhadores, novas tentativas e saúde.
 * @details Um único mutex protege todas as filas e contadores: as tarefas são grossas (milissegundos
 * de GPU), então disputa pelo mutex não é gargalo, e uma trava só deixa as regras de falha fáceis de
 * conferir. A função da tarefa roda **sem** a trava.
 */
#include "roda/runtime.hpp"

#include "roda/log.hpp"
#include "scheduler/policy.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <exception>
#include <format>

namespace roda {
namespace {

/** @brief Agora, em milissegundos de um relógio monotônico. @return ms. */
double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

/** @brief Erros em que vale tentar outro dispositivo. @param e O código. @return true se é um deles. */
bool retryable(Errc e) { return e == Errc::out_of_memory || e == Errc::device_lost || e == Errc::timeout; }

/** @brief Erros que tiram o dispositivo do runtime. @param e O código. @return true se é um deles. */
bool kills_device(Errc e) { return e == Errc::device_lost || e == Errc::timeout; }

/**
 * @brief Futuro já pronto com um erro.
 * @param s O erro.
 * @return O futuro.
 */
std::future<TaskResult> ready_error(Status s) {
    std::promise<TaskResult> p;
    TaskResult r;
    r.status = std::move(s);
    p.set_value(std::move(r));
    return p.get_future();
}

} // namespace

/** @brief Tarefa na fila. */
struct Runtime::Task {
    HedgedTaskFn fn;                 /**< A função (a de ::roda::TaskFn vem embrulhada, ignorando o índice da tentativa). Chamada sem a trava, possivelmente por duas threads ao mesmo tempo se `hedgeable`. */
    bool hedgeable = false;          /**< Veio de ::roda::Runtime::submit_hedged: pode ganhar uma duplicata (A3). */
    bool hedged = false;             /**< Uma duplicata já foi escolhida nesta rodada de tentativas (no máximo uma por vez). Sob a trava. */
    bool settled = false;            /**< O resultado já foi escolhido e a promessa entregue; tentativas que voltam depois são perdedoras. Sob a trava. */
    unsigned inflight = 0;           /**< Tentativas rodando agora (0 a 2). Sob a trava. */
    TaskOptions opt;                 /**< Opções (nome já preenchido). */
    std::promise<TaskResult> done;   /**< Entregue uma vez, em ::roda::Runtime::finish. */
    double submitted_ms = 0.0;       /**< Hora da submissão. */
    std::vector<std::string> tried;  /**< Dispositivos já tentados (excluídos das próximas tentativas). Sob a trava. */
};

/** @brief A tarefa escolhida por um trabalhador e qual tentativa dela é. */
struct Runtime::Pick {
    std::shared_ptr<Task> task;      /**< A tarefa; NULL = nada a fazer. */
    unsigned attempt = 0;            /**< 0 = tentativa normal, 1 = duplicata (A3). */
};

/** @brief Uma thread e a fila de um dispositivo. */
struct Runtime::Worker {
    Device *dev = nullptr;                    /**< O dispositivo (do registro). */
    std::deque<std::shared_ptr<Task>> own;    /**< Tarefas com este dispositivo explícito. */
    DeviceMetrics m;                          /**< Contadores; `healthy` e `failure` também moram aqui. */
    double ok_ms = 0.0;                       /**< Soma da duração das tarefas que terminaram com sucesso, em ms (média = ok_ms / tasks_ok). */
    bool running = false;                     /**< Está rodando uma tarefa. */
    double running_since = 0.0;               /**< Início da tarefa atual (relógio de now_ms). */
    std::shared_ptr<Task> current;            /**< Tarefa duplicável em tentativa original neste dispositivo agora (candidata a duplicação); NULL nos demais casos. Sob a trava. */
    std::thread thread;                       /**< A thread; juntada no destrutor do runtime. */
};

Runtime::Runtime(const Registry &reg, RuntimeOptions opt) : opt_(opt) {
    for (Device *d : reg.devices()) {
        auto w = std::make_unique<Worker>();
        w->dev = d;
        w->m.id = d->info().id;
        workers_.push_back(std::move(w));
    }
    for (auto &w : workers_)
        w->thread = std::thread([this, wp = w.get()] { worker_loop(*wp); });
}

Runtime::~Runtime() {
    wait_idle();
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    work_cv_.notify_all();
    for (auto &w : workers_)
        if (w->thread.joinable())
            w->thread.join();
}

std::future<TaskResult> Runtime::submit(TaskFn fn, TaskOptions opt) {
    if (!fn)
        return ready_error(Status(Errc::invalid_argument, "empty task"));
    return submit_impl([f = std::move(fn)](Device &d, unsigned) { return f(d); }, std::move(opt), false);
}

std::future<TaskResult> Runtime::submit_hedged(HedgedTaskFn fn, TaskOptions opt) {
    if (!fn)
        return ready_error(Status(Errc::invalid_argument, "empty task"));
    if (!opt.placement.device_id.empty())
        return ready_error(Status(Errc::invalid_argument, "hedged task needs Placement::any() (no other device to copy to)"));
    return submit_impl(std::move(fn), std::move(opt), true);
}

std::future<TaskResult> Runtime::submit_impl(HedgedTaskFn fn, TaskOptions opt, bool hedgeable) {
    if (opt.max_attempts < 1 || opt.max_attempts > kMaxTaskAttempts)
        return ready_error(Status(Errc::invalid_argument,
                                  std::format("max_attempts {} outside 1 to {}", opt.max_attempts, kMaxTaskAttempts)));
    auto t = std::make_shared<Task>();
    t->fn = std::move(fn);
    t->hedgeable = hedgeable;
    t->opt = std::move(opt);
    t->submitted_ms = now_ms();
    auto fut = t->done.get_future();
    {
        std::lock_guard lock(mutex_);
        if (t->opt.name.empty())
            t->opt.name = std::format("task-{}", next_id_);
        ++next_id_;
        const std::string &want = t->opt.placement.device_id;
        if (!want.empty()) {
            auto it = std::find_if(workers_.begin(), workers_.end(), [&](const auto &w) { return w->m.id == want; });
            if (it == workers_.end())
                return ready_error(Status(Errc::invalid_argument, std::format("device '{}' does not exist", want)));
            if (!(*it)->m.healthy && !(*it)->m.suspended)
                return ready_error(Status(Errc::device_lost,
                                          std::format("{} left the runtime: {}", want, (*it)->m.failure)));
            (*it)->own.push_back(std::move(t));
        } else {
            const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                             [&](const auto &w) { return could_run_locked(*w, *t); });
            if (!someone)
                return ready_error(Status(
                    Errc::not_supported,
                    std::format("no healthy device can hold '{}' ({} bytes{})", t->opt.name,
                                t->opt.memory_bytes, t->opt.allow_software ? "" : ", no software")));
            shared_.push_back(std::move(t));
        }
        ++outstanding_;
    }
    work_cv_.notify_all();
    return fut;
}

bool Runtime::could_run_locked(const Worker &w, const Task &t) const {
    if (!w.m.healthy && !w.m.suspended) // suspenso conta: pode voltar, e a tarefa espera por ele (D-022)
        return false;
    if (!t.opt.allow_software && w.dev->info().is_software)
        return false;
    if (std::find(t.tried.begin(), t.tried.end(), w.m.id) != t.tried.end())
        return false;
    if (std::find(t.opt.exclude.begin(), t.opt.exclude.end(), w.m.id) != t.opt.exclude.end())
        return false;
    if ((t.opt.needs_gemm && !w.dev->info().has_gemm) || (t.opt.needs_reduce_sum && !w.dev->info().has_reduce_sum))
        return false;
    return t.opt.memory_bytes <= w.dev->memory_budget();
}

bool Runtime::defer_locked(const Worker &w, const Task &t) const {
    const double now = now_ms();
    std::vector<sched::WorkerEstimate> est;
    std::size_t self = 0;
    for (std::size_t i = 0; i < workers_.size(); ++i) {
        const Worker &o = *workers_[i];
        if (&o == &w)
            self = i;
        sched::WorkerEstimate e;
        const uint64_t budget = o.dev->memory_budget();
        const uint64_t used = o.dev->memory_in_use();
        const uint64_t room = budget > used ? budget - used : 0;
        // Elegível só se vai conseguir começar: cabe agora, ou está ocupado (vai liberar memória). Senão
        // adiar para ele poderia esperar para sempre.
        e.eligible = could_run_locked(o, t) && (t.opt.memory_bytes <= room || o.running);
        e.known = o.m.tasks_ok > 0;
        e.avg_ms = e.known ? o.ok_ms / static_cast<double>(o.m.tasks_ok) : 0.0;
        e.running = o.running;
        e.running_since_ms = o.running_since;
        e.queued_own = o.own.size();
        est.push_back(e);
    }
    return sched::should_defer(self, est, shared_.size(), now);
}

Runtime::Pick Runtime::take_locked(Worker &w) {
    if (!w.m.healthy)
        return {};
    if (!w.own.empty()) {
        Pick p{std::move(w.own.front()), 0};
        w.own.pop_front();
        return p;
    }
    const uint64_t budget = w.dev->memory_budget();
    const uint64_t used = w.dev->memory_in_use();
    const uint64_t free = budget > used ? budget - used : 0;
    for (auto it = shared_.begin(); it != shared_.end(); ++it) {
        if (could_run_locked(w, **it) && (*it)->opt.memory_bytes <= free) {
            if (opt_.policy == SchedPolicy::cost_aware && defer_locked(w, **it))
                return {}; // um dispositivo mais rápido termina isto antes; ele acorda quando houver mudança
            Pick p{std::move(*it), 0};
            shared_.erase(it);
            return p;
        }
    }
    // Nada novo para este dispositivo: ocioso e sem fila. Só aqui entra a duplicação (A3), nunca no lugar de trabalho novo.
    if (opt_.hedge && shared_.empty())
        return hedge_locked(w);
    return {};
}

Runtime::Pick Runtime::hedge_locked(Worker &w) {
    const uint64_t budget = w.dev->memory_budget();
    const uint64_t used = w.dev->memory_in_use();
    const uint64_t free = budget > used ? budget - used : 0;
    const double now = now_ms();
    auto estimate = [&](const Worker &o) {
        sched::WorkerEstimate e;
        e.known = o.m.tasks_ok > 0;
        e.avg_ms = e.known ? o.ok_ms / static_cast<double>(o.m.tasks_ok) : 0.0;
        e.running = o.running;
        e.running_since_ms = o.running_since;
        return e;
    };
    const sched::WorkerEstimate self = estimate(w);
    for (auto &o : workers_) {
        if (o.get() == &w || !o->current)
            continue;
        Task &t = *o->current;
        // Uma duplicata por vez, só de uma tarefa ainda sem resultado e com uma única tentativa em curso.
        if (t.settled || t.hedged || t.inflight != 1 || !could_run_locked(w, t) || t.opt.memory_bytes > free)
            continue;
        if (!sched::should_hedge(self, estimate(*o), now))
            continue;
        t.hedged = true;
        ++w.m.hedges_started;
        log(LogLevel::info, "{}: duplicating '{}' that {} is still running", w.m.id, t.opt.name, o->m.id);
        return Pick{o->current, 1};
    }
    return {};
}

void Runtime::finish(std::shared_ptr<Task> t, TaskResult r) {
    if (r.tried.empty())
        r.tried = t->tried; // tarefa que nunca rodou (cancelada): ninguém mais a segura; as que rodaram trazem o `tried` copiado sob a trava
    t->done.set_value(std::move(r));
    std::lock_guard lock(mutex_);
    if (--outstanding_ == 0)
        idle_cv_.notify_all();
}

void Runtime::fail_impossible_locked(std::vector<std::pair<std::shared_ptr<Task>, TaskResult>> &out) {
    for (auto it = shared_.begin(); it != shared_.end();) {
        const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                         [&](const auto &w) { return could_run_locked(*w, **it); });
        if (someone) {
            ++it;
            continue;
        }
        TaskResult r;
        r.status = Status(Errc::unavailable,
                          std::format("'{}': no healthy device left can run it", (*it)->opt.name));
        out.emplace_back(std::move(*it), std::move(r));
        it = shared_.erase(it);
    }
}

void Runtime::worker_loop(Worker &w) {
    std::unique_lock lock(mutex_);
    for (;;) {
        Pick p;
        for (;;) {
            if (stopping_)
                break;
            p = take_locked(w);
            if (p.task)
                break;
            // Com tarefa duplicável rodando, o tempo muda a decisão sem ninguém acordar este dispositivo: reavalia a cada kHedgePollMs.
            if (opt_.hedge && hedgeable_running_ > 0)
                work_cv_.wait_for(lock, std::chrono::milliseconds(kHedgePollMs));
            else
                work_cv_.wait(lock);
        }
        if (!p.task)
            return; // stopping_ e nada para esta thread
        const std::shared_ptr<Task> t = p.task;

        const double start = now_ms();
        w.running = true;
        w.running_since = start;
        ++running_attempts_;
        ++t->inflight;
        const bool watch = opt_.hedge && t->hedgeable && p.attempt == 0;
        if (watch) {
            w.current = t;
            ++hedgeable_running_;
            work_cv_.notify_all(); // os ociosos passam a reavaliar a duplicação com relógio
        }
        lock.unlock();
        Status s;
        try {
            s = t->fn(*w.dev, p.attempt);
        } catch (const std::exception &e) {
            s = Status(Errc::internal, std::format("task '{}' threw an exception: {}", t->opt.name, e.what()));
        } catch (...) {
            s = Status(Errc::internal, std::format("task '{}' threw an unknown exception", t->opt.name));
        }
        const double end = now_ms();
        TaskResult r;
        r.status = s;
        r.device_id = w.m.id;
        r.queue_ms = start - t->submitted_ms;
        r.run_ms = end - start;
        r.winner_attempt = p.attempt;

        std::vector<std::pair<std::shared_ptr<Task>, TaskResult>> to_finish;
        lock.lock();
        w.running = false;
        if (watch) {
            w.current.reset();
            --hedgeable_running_;
        }
        --running_attempts_;
        --t->inflight;
        t->tried.push_back(w.m.id);
        w.m.busy_ms += r.run_ms;
        w.m.memory_peak = w.dev->memory_peak();
        r.hedged = t->hedged;
        bool requeued = false;
        bool won = false; // esta tentativa trouxe o resultado que vale
        if (t->settled) {
            // Perdedora: a outra tentativa já entregou o resultado. O que esta fez é descartado, mas um dispositivo
            // perdido continua perdido (abaixo), senão o runtime daria trabalho a quem já morreu.
            ++w.m.hedges_lost;
        } else if (s.is_ok()) {
            ++w.m.tasks_ok;
            w.ok_ms += r.run_ms;
            t->settled = true;
            won = true;
        }
        if (!s.is_ok()) {
            ++w.m.tasks_failed;
            log(LogLevel::warn, "{}: task '{}' failed: {}", w.m.id, t->opt.name, s.to_string());
            if (kills_device(s.code()) && w.m.healthy) {
                w.m.healthy = false;
                w.m.failure = s.to_string();
                if (w.dev->recoverable()) {
                    // Suspenso (D-022): a fila dele espera; a recuperação roda abaixo, nesta mesma thread, sem a trava.
                    w.m.suspended = true;
                    log(LogLevel::warn, "{} suspended, waiting for it to come back: {}", w.m.id, w.m.failure);
                } else {
                    log(LogLevel::error, "{} left the runtime: {}", w.m.id, w.m.failure);
                    while (!w.own.empty()) {
                        TaskResult dead;
                        dead.status = Status(Errc::device_lost, std::format("{} left the runtime: {}", w.m.id, w.m.failure));
                        to_finish.emplace_back(std::move(w.own.front()), std::move(dead));
                        w.own.pop_front();
                    }
                }
            }
            // Falhou e a tarefa ainda não tem resultado: se a outra tentativa segue rodando, é ela que decide (quando voltar);
            // senão, é o fim desta rodada: tenta outro dispositivo ou entrega o erro.
            if (!t->settled && t->inflight == 0) {
                const bool shared_task = t->opt.placement.device_id.empty();
                if (shared_task && retryable(s.code()) && t->tried.size() < t->opt.max_attempts) {
                    const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                                     [&](const auto &o) { return could_run_locked(*o, *t); });
                    if (someone) {
                        log(LogLevel::info, "task '{}' goes to another device (attempt {} of {})", t->opt.name,
                            t->tried.size() + 1, t->opt.max_attempts);
                        t->hedged = false; // a nova rodada pode ter a sua duplicata
                        shared_.push_front(t);
                        requeued = true;
                    }
                }
                if (!requeued) {
                    t->settled = true;
                    r.tried = t->tried;
                    to_finish.emplace_back(t, std::move(r));
                }
            }
            if (!w.m.healthy)
                fail_impossible_locked(to_finish);
        } else if (won) {
            r.tried = t->tried;
            to_finish.emplace_back(t, std::move(r));
        }
        if (running_attempts_ == 0)
            idle_cv_.notify_all(); // wait_idle também espera as tentativas perdedoras
        lock.unlock();
        work_cv_.notify_all(); // memória liberada, tarefa devolvida ou dispositivo a menos
        for (auto &[task, res] : to_finish)
            finish(std::move(task), std::move(res));
        lock.lock();
        if (w.m.suspended) {
            // Recuperação (D-022): sem a trava, porque try_recover pode esperar a janela de reconexão inteira.
            lock.unlock();
            const Status rs = w.dev->try_recover();
            std::vector<std::pair<std::shared_ptr<Task>, TaskResult>> gone;
            lock.lock();
            w.m.suspended = false;
            if (rs.is_ok()) {
                w.m.healthy = true;
                w.m.failure.clear();
                ++w.m.recoveries;
                log(LogLevel::warn, "{} is back; what lived only on it (buffers, resident weights) was lost", w.m.id);
            } else {
                w.m.failure = std::format("{} (did not come back: {})", w.m.failure, rs.message());
                log(LogLevel::error, "{} left the runtime: {}", w.m.id, w.m.failure);
                while (!w.own.empty()) {
                    TaskResult dead;
                    dead.status = Status(Errc::device_lost, std::format("{} left the runtime: {}", w.m.id, w.m.failure));
                    gone.emplace_back(std::move(w.own.front()), std::move(dead));
                    w.own.pop_front();
                }
                fail_impossible_locked(gone); // o que só ele poderia rodar não vai mais rodar
            }
            lock.unlock();
            work_cv_.notify_all();
            for (auto &[task, res] : gone)
                finish(std::move(task), std::move(res));
            lock.lock();
        }
    }
}

void Runtime::wait_idle() {
    std::unique_lock lock(mutex_);
    idle_cv_.wait(lock, [&] { return outstanding_ == 0 && running_attempts_ == 0; });
}

std::size_t Runtime::cancel_pending() {
    std::vector<std::shared_ptr<Task>> gone;
    {
        std::lock_guard lock(mutex_);
        for (auto &w : workers_) {
            w->m.tasks_cancelled += w->own.size();
            for (auto &t : w->own)
                gone.push_back(std::move(t));
            w->own.clear();
        }
        for (auto &t : shared_)
            gone.push_back(std::move(t));
        shared_.clear();
    }
    const std::size_t n = gone.size();
    for (auto &t : gone) {
        TaskResult r;
        r.status = Status(Errc::cancelled, std::format("'{}' cancelled before running", t->opt.name));
        finish(std::move(t), std::move(r));
    }
    return n;
}

std::vector<DeviceMetrics> Runtime::metrics() const {
    std::lock_guard lock(mutex_);
    std::vector<DeviceMetrics> out;
    for (const auto &w : workers_) {
        DeviceMetrics m = w->m;
        m.queued = w->own.size();
        m.memory_peak = w->dev->memory_peak();
        out.push_back(std::move(m));
    }
    return out;
}

void Runtime::note_throughput(const std::string &device_id, double macs, double ms) {
    if (device_id.empty() || !(macs > 0.0) || !(ms > 0.0)) // `!(x > 0)` também recusa NaN
        return;
    const double sample = ms / (macs / 1e9);
    if (!std::isfinite(sample) || sample <= 0.0)
        return;
    std::lock_guard lock(throughput_mutex_);
    Throughput &t = throughput_[device_id];
    t.ms_per_gmac = t.ms_per_gmac > 0.0 ? (1.0 - kThroughputSmoothing) * t.ms_per_gmac + kThroughputSmoothing * sample : sample;
    t.at = std::chrono::steady_clock::now();
}

std::optional<double> Runtime::ms_per_gmac(const std::string &device_id, std::chrono::milliseconds max_age) const {
    std::lock_guard lock(throughput_mutex_);
    const auto it = throughput_.find(device_id);
    if (it == throughput_.end())
        return std::nullopt;
    if (std::chrono::steady_clock::now() - it->second.at >= max_age)
        return std::nullopt;
    return it->second.ms_per_gmac;
}


} // namespace roda
