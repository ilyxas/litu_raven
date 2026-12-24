#include "Bootstrap/node.hpp"

namespace raven::pulsar {
namespace {
icd::DeviceDescriptor identity(icd::DeviceId device, icd::BootId boot) {
    return {device,
            boot,
            icd::peer_exchange_capability,
            icd::version,
            icd::Role::Node,
            icd::Readiness::Ready,
            0,
            icd::Reason::None,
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

} // namespace raven::pulsar
