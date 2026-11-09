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
    TaskFn fn;                       /**< A função. */
    TaskOptions opt;                 /**< Opções (nome já preenchido). */
    std::promise<TaskResult> done;   /**< Entregue uma vez, em ::roda::Runtime::finish. */
    double submitted_ms = 0.0;       /**< Hora da submissão. */
    std::vector<std::string> tried;  /**< Dispositivos já tentados (excluídos das próximas tentativas). */
};

/** @brief Uma thread e a fila de um dispositivo. */
struct Runtime::Worker {
    Device *dev = nullptr;                    /**< O dispositivo (do registro). */
    std::deque<std::unique_ptr<Task>> own;    /**< Tarefas com este dispositivo explícito. */
    DeviceMetrics m;                          /**< Contadores; `healthy` e `failure` também moram aqui. */
    double ok_ms = 0.0;                       /**< Soma da duração das tarefas que terminaram com sucesso, em ms (média = ok_ms / tasks_ok). */
    bool running = false;                     /**< Está rodando uma tarefa. */
    double running_since = 0.0;               /**< Início da tarefa atual (relógio de now_ms). */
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
        return ready_error(Status(Errc::invalid_argument, "tarefa vazia"));
    if (opt.max_attempts < 1 || opt.max_attempts > kMaxTaskAttempts)
        return ready_error(Status(Errc::invalid_argument,
                                  std::format("max_attempts {} fora de 1 a {}", opt.max_attempts, kMaxTaskAttempts)));
    auto t = std::make_unique<Task>();
    t->fn = std::move(fn);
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
                return ready_error(Status(Errc::invalid_argument, std::format("dispositivo '{}' não existe", want)));
            if (!(*it)->m.healthy)
                return ready_error(Status(Errc::device_lost,
                                          std::format("{} saiu do runtime: {}", want, (*it)->m.failure)));
            (*it)->own.push_back(std::move(t));
        } else {
            const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                             [&](const auto &w) { return could_run_locked(*w, *t); });
            if (!someone)
                return ready_error(Status(
                    Errc::not_supported,
                    std::format("nenhum dispositivo saudável comporta '{}' ({} bytes{})", t->opt.name,
                                t->opt.memory_bytes, t->opt.allow_software ? "" : ", sem software")));
            shared_.push_back(std::move(t));
        }
        ++outstanding_;
    }
    work_cv_.notify_all();
    return fut;
}

bool Runtime::could_run_locked(const Worker &w, const Task &t) const {
    if (!w.m.healthy)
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

std::unique_ptr<Runtime::Task> Runtime::take_locked(Worker &w) {
    if (!w.m.healthy)
        return nullptr;
    if (!w.own.empty()) {
        auto t = std::move(w.own.front());
        w.own.pop_front();
        return t;
    }
    const uint64_t budget = w.dev->memory_budget();
    const uint64_t used = w.dev->memory_in_use();
    const uint64_t free = budget > used ? budget - used : 0;
    for (auto it = shared_.begin(); it != shared_.end(); ++it) {
        if (could_run_locked(w, **it) && (*it)->opt.memory_bytes <= free) {
            if (opt_.policy == SchedPolicy::cost_aware && defer_locked(w, **it))
                return nullptr; // um dispositivo mais rápido termina isto antes; ele acorda quando houver mudança
            auto t = std::move(*it);
            shared_.erase(it);
            return t;
        }
    }
    return nullptr;
}

void Runtime::finish(std::unique_ptr<Task> t, TaskResult r) {
    r.tried = t->tried;
    t->done.set_value(std::move(r));
    std::lock_guard lock(mutex_);
    if (--outstanding_ == 0)
        idle_cv_.notify_all();
}

void Runtime::fail_impossible_locked(std::vector<std::pair<std::unique_ptr<Task>, TaskResult>> &out) {
    for (auto it = shared_.begin(); it != shared_.end();) {
        const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                         [&](const auto &w) { return could_run_locked(*w, **it); });
        if (someone) {
            ++it;
            continue;
        }
        TaskResult r;
        r.status = Status(Errc::unavailable,
                          std::format("'{}': nenhum dispositivo saudável restante pode rodá-la", (*it)->opt.name));
        out.emplace_back(std::move(*it), std::move(r));
        it = shared_.erase(it);
    }
}

void Runtime::worker_loop(Worker &w) {
    std::unique_lock lock(mutex_);
    for (;;) {
        std::unique_ptr<Task> t;
        work_cv_.wait(lock, [&] {
            if (stopping_)
                return true;
            t = take_locked(w);
            return t != nullptr;
        });
        if (!t)
            return; // stopping_ e nada para esta thread

        const double start = now_ms();
        w.running = true;
        w.running_since = start;
        lock.unlock();
        Status s;
        try {
            s = t->fn(*w.dev);
        } catch (const std::exception &e) {
            s = Status(Errc::internal, std::format("tarefa '{}' lançou exceção: {}", t->opt.name, e.what()));
        } catch (...) {
            s = Status(Errc::internal, std::format("tarefa '{}' lançou exceção desconhecida", t->opt.name));
        }
        const double end = now_ms();
        TaskResult r;
        r.status = s;
        r.device_id = w.m.id;
        r.queue_ms = start - t->submitted_ms;
        r.run_ms = end - start;
        t->tried.push_back(w.m.id);

        std::vector<std::pair<std::unique_ptr<Task>, TaskResult>> to_finish;
        lock.lock();
        w.running = false;
        w.m.busy_ms += r.run_ms;
        w.m.memory_peak = w.dev->memory_peak();
        bool requeued = false;
        if (s.is_ok()) {
            ++w.m.tasks_ok;
            w.ok_ms += r.run_ms;
        } else {
            ++w.m.tasks_failed;
            log(LogLevel::warn, "{}: tarefa '{}' falhou: {}", w.m.id, t->opt.name, s.to_string());
            if (kills_device(s.code()) && w.m.healthy) {
                w.m.healthy = false;
                w.m.failure = s.to_string();
                log(LogLevel::error, "{} saiu do runtime: {}", w.m.id, w.m.failure);
                while (!w.own.empty()) {
                    TaskResult dead;
                    dead.status = Status(Errc::device_lost, std::format("{} saiu do runtime: {}", w.m.id, w.m.failure));
                    to_finish.emplace_back(std::move(w.own.front()), std::move(dead));
                    w.own.pop_front();
                }
            }
            const bool shared_task = t->opt.placement.device_id.empty();
            if (shared_task && retryable(s.code()) && t->tried.size() < t->opt.max_attempts) {
                const bool someone = std::any_of(workers_.begin(), workers_.end(),
                                                 [&](const auto &o) { return could_run_locked(*o, *t); });
                if (someone) {
                    log(LogLevel::info, "tarefa '{}' vai para outro dispositivo (tentativa {} de {})", t->opt.name,
                        t->tried.size() + 1, t->opt.max_attempts);
                    shared_.push_front(std::move(t));
                    requeued = true;
                }
            }
            if (!w.m.healthy)
                fail_impossible_locked(to_finish);
        }
        if (!requeued)
            to_finish.emplace_back(std::move(t), std::move(r));
        lock.unlock();
        work_cv_.notify_all(); // memória liberada, tarefa devolvida ou dispositivo a menos
        for (auto &[task, res] : to_finish)
            finish(std::move(task), std::move(res));
        lock.lock();
    }
}

void Runtime::wait_idle() {
    std::unique_lock lock(mutex_);
    idle_cv_.wait(lock, [&] { return outstanding_ == 0; });
}

std::size_t Runtime::cancel_pending() {
    std::vector<std::unique_ptr<Task>> gone;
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
        r.status = Status(Errc::cancelled, std::format("'{}' cancelada antes de rodar", t->opt.name));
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

} // namespace roda
