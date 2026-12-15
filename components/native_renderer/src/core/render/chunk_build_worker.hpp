#pragma once

#include <chrono>
#include <condition_variable>
#include <exception>
#include <functional>
#include <mutex>
#include <thread>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <limits>

namespace mcvr {
// The owner joins outside its publication lock. No input or Vulkan pool may be
// destroyed until stop returns, including when thread creation or a step fails.
class ChunkBuildWorker {
  public:
    enum class State { stop, idle, busy };
    struct Result {
        State state;
        std::chrono::steady_clock::time_point resumeAt = std::chrono::steady_clock::time_point::max();
        Result(State state) : state(state) {}
        Result(State state, std::chrono::steady_clock::time_point resumeAt) : state(state), resumeAt(resumeAt) {}
    };
    using Step = std::function<Result(std::stop_token)>;
    using Factory = std::jthread (*)(std::function<void(std::stop_token)>);

  private:
    std::mutex mutex_;
    std::condition_variable ready_;
    std::jthread thread_;
    bool requested_ = false;
    size_t pauses_ = 0;
    bool stepping_ = false;

  public:
    // Acquire outside publication/pipeline/queue locks: an active step needs those to finish.
    class Pause {
        ChunkBuildWorker *worker_ = nullptr;
        friend class ChunkBuildWorker;
        explicit Pause(ChunkBuildWorker &worker) : worker_(&worker) {
            std::unique_lock lock(worker.mutex_);
            ++worker.pauses_;
            worker.ready_.notify_all();
            worker.ready_.wait(lock, [&] { return !worker.stepping_; });
        }

      public:
        Pause() = default;
        Pause(const Pause &) = delete;
        Pause &operator=(const Pause &) = delete;
        Pause(Pause &&other) noexcept : worker_(std::exchange(other.worker_, nullptr)) {}
        ~Pause() {
            if (!worker_) return;
            {
                std::lock_guard lock(worker_->mutex_);
                --worker_->pauses_;
                worker_->requested_ = true;
            }
            worker_->ready_.notify_all();
        }
    };
    Pause pause() {
        return Pause(*this);
    }

    static std::jthread launch(std::function<void(std::stop_token)> operation) {
        return std::jthread(std::move(operation));
    }
    ~ChunkBuildWorker() {
        stop();
    }
    bool running() const {
        return thread_.joinable();
    }
    template <class Failure>
    void start(Step step, Failure failure, Factory factory = launch) {
        static_assert(std::is_nothrow_invocable_v<Failure, std::exception_ptr>);
        if (running()) return;
        if (!step || !factory) throw std::invalid_argument("Empty chunk worker callback");
        {
            std::lock_guard lock(mutex_);
            requested_ = false;
        }
        thread_ = factory([this, step = std::move(step), failure = std::move(failure)](std::stop_token stop) {
            try {
                while (!stop.stop_requested()) {
                    {
                        std::unique_lock lock(mutex_);
                        ready_.wait(lock, [&] { return stop.stop_requested() || pauses_ == 0; });
                        if (stop.stop_requested()) return;
                        stepping_ = true;
                    }
                    Result result{State::stop};
                    try {
                        result = step(stop);
                    } catch (...) {
                        {
                            std::lock_guard lock(mutex_);
                            stepping_ = false;
                        }
                        ready_.notify_all();
                        throw;
                    }
                    std::unique_lock lock(mutex_);
                    stepping_ = false;
                    ready_.notify_all();
                    if (result.state == State::stop) return;
                    auto wake = [&] { return stop.stop_requested() || requested_ || pauses_ != 0; };
                    // Busy steps await a submitted GPU timeline themselves. Only an actual
                    // CPU admission deadline may use a timed wait; idle work is notification driven.
                    if (result.state == State::busy) {
                        requested_ = false;
                        continue;
                    } else if (result.resumeAt != std::chrono::steady_clock::time_point::max())
                        ready_.wait_until(lock, result.resumeAt, wake);
                    else
                        ready_.wait(lock, wake);
                    requested_ = false;
                }
            } catch (...) { failure(std::current_exception()); }
        });
    }
    void notify() {
        {
            std::lock_guard lock(mutex_);
            requested_ = true;
        }
        ready_.notify_one();
    }
    void stop() {
        if (!running()) return;
        {
            // Pair the stop predicate with the idle wait mutex. Otherwise stop
            // can notify between its predicate check and the actual wait.
            std::lock_guard lock(mutex_);
            thread_.request_stop();
            requested_ = true;
        }
        ready_.notify_all();
        thread_.join();
    }
};
} // namespace mcvr
