#pragma once
#include "Activities/bench.hpp"
#include "Platform/uart_link.hpp"
#include "Services/preview.hpp"
#include "raven_core/executor.hpp"
#include "raven_services/peer_service.hpp"

namespace raven::pulsar {
// One statically owned composition per board. step() and stats() belong to
// the owner task. Other contexts can only observe snapshots or post copies.
class Node final {
  public:
    Node(Uart &uart, comms::Clock clock, icd::DeviceId device, icd::BootId boot);
    bool valid() const { return configured_; }
    void step();
    BenchSnapshot bench() const { return bench_state_.read(); }
    Preview preview() const { return preview_state_.read(); }
    LinkStats stats() const { return link_.stats(); }
    const diagnostics::Journal &journal() const { return journal_; }

    // A local, ordered bench producer. No wire-level command bindings.
    bool sample(Point point) { return configured_ && input_.sample(point, clock_.now()); }
    bool release(Gesture gesture) { return configured_ && input_.release(gesture); }

  private:
    enum Endpoint : uint8_t { Peer, Tx, Bench, Lights };
    static void failed_reply(void *context, uint32_t generation);
    comms::Clock clock_;
    runtime::Dispatcher bus_;
    comms::Session session_;
    comms::CommunicationPort port_{bus_, &session_, 1, Peer, Bench};
    UartLink link_;
    diagnostics::Record records_[16]{};
    diagnostics::Journal journal_{records_, 16};
    services::PeerRecord record_{};
    services::PeerSlot slot_{};
    services::PeerState peers_;
    BenchState bench_state_;
    PreviewState preview_state_;
    services::PeerService peer_{port_, bus_, peers_, clock_, &slot_, journal_, Bench, {failed_reply, this}};
    comms::TxComponent tx_{session_, link_, clock_};
    BenchActivity bench_{peers_, bench_state_, bus_, Peer};
    PreviewService preview_{bench_state_, preview_state_};
    runtime::Executor peer_exec_{peer_, 1}, tx_exec_{tx_, 1}, bench_exec_{bench_, 1},
        preview_exec_{preview_, 1};
    PreviewInput input_{bench_state_, bus_, Lights};
    bool configured_{};
};
} // namespace raven::pulsar
