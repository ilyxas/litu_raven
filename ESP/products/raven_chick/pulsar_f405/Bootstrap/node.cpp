#include "Bootstrap/node.hpp"

namespace raven::pulsar {
namespace {
icd::DeviceDescriptor identity(icd::DeviceId device, icd::BootId boot) {
    return {device,       boot, 0, icd::version, icd::Role::Node, icd::Readiness::Ready, 0, icd::Reason::None,
            "Pulsar F405"};
}
} // namespace

Node::Node(Uart &uart, comms::Clock clock, icd::DeviceId device, icd::BootId boot)
    : clock_(clock), link_(uart, clock, session_, port_, boot),
      peers_(identity(device, boot), &record_, 1, &session_, 1) {
    session_.configure(0, Tx);
    configured_ = device && boot && clock.read && bus_.bind(Peer, peer_.inbox) && bus_.bind(Tx, tx_.inbox) &&
                  bus_.bind(Bench, bench_.inbox) && bus_.bind(Lights, preview_.inbox);
    if (configured_)
        journal_.append(diagnostics::Event::Boot, clock_.now(), device, boot, "Pulsar F405 bench");
}

void Node::failed_reply(void *context, uint32_t generation) {
    static_cast<Node *>(context)->session_.close({0, generation}, comms::Failure::LocalFull);
}

void Node::step() {
    if (!configured_)
        return;
    const auto now = clock_.now();
    link_.poll(now);
    peer_exec_.step(now);
    tx_exec_.step(now);
    bench_exec_.step(now);
    preview_exec_.step(now);
    link_.report(bench_state_.read(), now);
    // A closing generation remains visible until every admitted frame or
    // local request has been serviced. The following step may open a new one.
    if (!tx_.inbox.pending() && !peer_.inbox.pending() && !bench_.inbox.pending())
        link_.retire();
}

bool Node::sample(Point point) {
    return configured_ &&
           bus_.deliver(runtime::destination(Lights), runtime::Message::make(point_id, point.sequence, point))
               .complete();
}

bool Node::release(Gesture gesture) {
    // The critical slot coalesces. Never replace a pending cumulative release
    // with an earlier gesture or an obsolete verification.
    std::lock_guard<Mutex> guard(release_mutex_);
    const auto state = bench_state_.read();
    if (!configured_ || !gesture.id || state.mode != Mode::Verified ||
        gesture.verification != state.request ||
        (last_release_.verification == gesture.verification && last_release_.id >= gesture.id))
        return false;
    const auto report =
        bus_.deliver(runtime::destination(Lights), runtime::Message::make(release_id, gesture.id, gesture));
    if (report.complete())
        last_release_ = gesture;
    return report.complete();
}
} // namespace raven::pulsar
