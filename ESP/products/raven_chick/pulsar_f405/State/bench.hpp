#pragma once
#include "raven_comms/session.hpp"

namespace raven::pulsar {
enum class Mode { Waiting, Probing, Verified, Failed };

struct BenchSnapshot {
    comms::SessionKey link{};
    Mode mode{Mode::Waiting};
    uint32_t request{};
    uint64_t round_trip_ms{};
    uint64_t verified_at{};
    bool measured{};
};

class BenchState {
  public:
    BenchSnapshot read() const {
        std::lock_guard<Mutex> lock(mutex_);
        return value_;
    }

  private:
    friend class BenchActivity;
    void publish(BenchSnapshot value) {
        std::lock_guard<Mutex> lock(mutex_);
        value_ = value;
    }
    mutable Mutex mutex_;
    BenchSnapshot value_{};
};
} // namespace raven::pulsar
