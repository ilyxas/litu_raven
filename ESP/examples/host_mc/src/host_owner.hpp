#pragma once
#include "raven_comms/tx_component.hpp"
#include "raven_core/executor.hpp"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace raven::host {
// Host counterpart of the FreeRTOS OwnerTask: one thread owns one Component
// through its Executor. Same contract: wake hook on the Inbox, periodic tick,
// finite batches under sustained ingress, serialized handlers. Unlike the
// firmware owner it can stop cleanly, because a host process must exit.
class HostOwner {
  public:
    HostOwner(runtime::Component &component, comms::Clock clock, uint32_t period_ms = 50)
        : component_(component), executor_(component, period_ms), clock_(clock),
          period_(period_ms ? period_ms : 1) {}
    HostOwner(const HostOwner &) = delete;
    HostOwner &operator=(const HostOwner &) = delete;
    ~HostOwner() { stop(); }

    void start() {
        component_.inbox.set_wake(
            [](void *ctx) { static_cast<HostOwner *>(ctx)->wake(); }, this);
        thread_ = std::thread([this] { run(); });
    }
    void stop() {
        if (!thread_.joinable())
            return;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
        }
        cv_.notify_all();
        thread_.join();
        component_.inbox.set_wake(nullptr, nullptr);
    }

  private:
    void wake() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            woken_ = true;
        }
        cv_.notify_one();
    }
    void run() {
        unsigned batch = 0;
        for (;;) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (stopping_)
                    return;
            }
            executor_.step(clock_.now());
            if (component_.inbox.pending() && ++batch < 8)
                continue;
            batch = 0;
            std::unique_lock<std::mutex> lock(mutex_);
            if (component_.inbox.pending()) {
                // Give other owners CPU under sustained ingress.
                cv_.wait_for(lock, std::chrono::milliseconds(1),
                             [this] { return stopping_; });
            } else {
                cv_.wait_for(lock, std::chrono::milliseconds(period_),
                             [this] { return stopping_ || woken_; });
            }
            woken_ = false;
            if (stopping_)
                return;
        }
    }
    runtime::Component &component_;
    runtime::Executor executor_;
    comms::Clock clock_;
    uint32_t period_;
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable cv_;
    bool woken_{};
    bool stopping_{};
};
} // namespace raven::host
