#pragma once
#include "State/bench.hpp"
#include "raven_core/activity.hpp"
#include "raven_services/peer_state.hpp"

namespace raven::pulsar {
// A Ready Hello only establishes a peer. Ask PeerService to prove that the
// return path works too. The service owns timing, correlation and outcome.
class BenchActivity final : public runtime::Activity {
  public:
    BenchActivity(const services::PeerState &peers, BenchState &state, runtime::Dispatcher &bus,
                  uint8_t peer_endpoint);
    void on_tick(uint64_t now) override;
    void on_message(const runtime::Message &message, uint64_t now) override;

  private:
    bool ready(services::PeerRecord &peer) const;
    const services::PeerState &peers_;
    BenchState &state_;
    runtime::Dispatcher &bus_;
    const uint8_t peer_endpoint_;
    uint32_t sequence_{};
    uint64_t retry_at_{};
};
} // namespace raven::pulsar
