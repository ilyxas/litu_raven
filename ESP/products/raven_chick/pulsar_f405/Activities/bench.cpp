#include "Activities/bench.hpp"
#include <cassert>

namespace raven::pulsar {
using namespace services;
BenchActivity::BenchActivity(const PeerState &peers, BenchState &state, runtime::Dispatcher &bus,
                             uint8_t peer_endpoint)
    : peers_(peers), state_(state), bus_(bus), peer_endpoint_(peer_endpoint) {
    const bool ok = inbox.subscribe(probe_result_id, sizeof(ProbeResult), runtime::Policy::Ordered);
    assert(ok);
    (void)ok;
}

bool BenchActivity::ready(PeerRecord &peer) const {
    return peers_.peer(0, peer) && peer.status == PeerStatus::Ready &&
           peer.descriptor.role == icd::Role::MissionComputer;
}

void BenchActivity::on_tick(uint64_t now) {
    PeerRecord peer;
    if (!ready(peer)) {
        state_.publish({});
        return;
    }
    // A lost manual reply may coexist with healthy automatic heartbeats.
    // Retry the scenario after a terminal result, never an active exchange.
    const auto status = state_.read();
    if (status.link == peer.route && (status.mode != Mode::Failed || now < retry_at_))
        return;
    if (sequence_ == UINT32_MAX) {
        state_.publish({peer.route, Mode::Failed});
        return;
    }
    const ProbeRequest request{peer.descriptor.device, peer.route.generation, ++sequence_};
    const auto report = bus_.deliver(runtime::destination(peer_endpoint_),
                                     runtime::Message::make(probe_request_id, sequence_, request));
    retry_at_ = now + 1000;
    state_.publish({peer.route, report.complete() ? Mode::Probing : Mode::Failed, sequence_});
}

void BenchActivity::on_message(const runtime::Message &message, uint64_t now) {
    PeerRecord peer;
    ProbeResult result{};
    auto status = state_.read();
    if (message.id != probe_result_id || !message.read(result) || !ready(peer) ||
        status.mode != Mode::Probing || result.console_generation != status.link.generation ||
        status.link != peer.route || result.device != peer.descriptor.device ||
        result.request != status.request || result.request != message.request)
        return;
    status.mode = result.outcome == Outcome::Succeeded && result.has_elapsed ? Mode::Verified : Mode::Failed;
    if (status.mode == Mode::Verified)
        status.verified_at = now;
    retry_at_ = now + 1000;
    status.measured = result.has_elapsed;
    status.round_trip_ms = result.elapsed_ms;
    state_.publish(status);
}
} // namespace raven::pulsar
