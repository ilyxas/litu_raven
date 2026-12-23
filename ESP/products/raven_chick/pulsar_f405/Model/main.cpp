#include "Model/wire.hpp"
#include <cstdio>

// A single connection on the host. Both ends run the production PeerService.
// This peer is a fixture, not an ESP-IDF product or a BLE bridge.
namespace raven::pulsar::model {
class MissionComputer final : public comms::PacketWriter {
  public:
    explicit MissionComputer(Wire &wire) : wire_(wire) {
        session_.configure(0, 1);
        require(bus_.bind(0, peer_.inbox) && bus_.bind(1, tx_.inbox), "MC bindings");
    }

    comms::Failure write_packet(comms::SessionKey key, const uint8_t *bytes, size_t size,
                                uint64_t deadline) override {
        require(key == route_ && wire_.now < deadline, "MC route");
        wire_.inject(tag_, bytes, size);
        return comms::Failure::None;
    }

    void step() {
        for (size_t i = 0; i < wire_.chunk && !wire_.to_mc.empty(); ++i) {
            comms::uart::Frame frame;
            const auto status = reader_.feed(wire_.to_mc.front(), wire_.now, frame);
            wire_.to_mc.pop_front();
            require(status != comms::uart::Result::Invalid, "invalid UART frame");
            if (status != comms::uart::Result::Complete)
                continue;
            if (!route_) {
                require(!frame.size, "expected discovery beacon");
                tag_ = frame.tag;
                route_ = session_.open(wire_.now);
            }
            require(tag_ == frame.tag, "unexpected session change");
            if (!frame.size)
                continue;
            icd::Packet packet;
            require(icd::decode(frame.bytes.data(), frame.size, packet) == icd::Decode::Ok, "invalid ICD");
            if (packet.type == icd::Type::Diagnostic) {
                const auto log = packet.body.get<icd::Diagnostic>();
                require(log.code == 0x405, "unexpected diagnostic");
                std::printf("%.*s\n", int(log.size), log.text);
                verified = true;
            } else {
                require(port_.receive(route_, packet, wire_.now) == comms::Post::Accepted, "MC delivery");
            }
        }
        peer_exec_.step(wire_.now);
        tx_exec_.step(wire_.now);
        if (route_)
            require(session_.active(route_), "MC disconnected");
    }

    bool verified{};

  private:
    Wire &wire_;
    uint64_t tag_{};
    comms::uart::Reader reader_;
    runtime::Dispatcher bus_;
    comms::Session session_;
    comms::SessionKey route_{};
    comms::CommunicationPort port_{bus_, &session_, 1, 0, 2};
    diagnostics::Record events_[4]{};
    diagnostics::Journal journal_{events_, 4};
    services::PeerRecord record_{};
    services::PeerSlot slot_{};
    services::PeerState state_{{42, 99, 0, icd::version, icd::Role::MissionComputer, icd::Readiness::Ready, 0,
                                icd::Reason::None, "Bench MC"},
                               &record_,
                               1,
                               &session_,
                               1};
    services::PeerService peer_{
        port_,  bus_,     state_, wire_.clock(),
        &slot_, journal_, 2,      {[](void *, uint32_t) { require(false, "unexpected MC probe"); }, nullptr}};
    comms::TxComponent tx_{session_, *this, wire_.clock()};
    runtime::Executor peer_exec_{peer_, 1}, tx_exec_{tx_, 1};
};

void demo() {
    Wire wire;
    Node node(wire, wire.clock(), 405, 0x7e7d112233445566ULL);
    MissionComputer mc(wire);
    const auto advance = [&](unsigned ms) {
        while (ms--) {
            node.step();
            mc.step();
            ++wire.now;
        }
    };
    advance(100);
    const auto status = node.bench();
    require(mc.verified && status.mode == Mode::Verified && status.measured, "no verified link");
    std::printf("Local gesture fixture | virtual light levels only\n"
                "   X     Y   |   NW    NE    SE    SW\n");
    const int16_t circle[][2] = {{0, 1000},  {707, 707},   {1000, 0},  {707, -707},
                                 {0, -1000}, {-707, -707}, {-1000, 0}, {-707, 707}};
    uint32_t sequence = 0;
    const Gesture gesture{status.request, 1};
    for (auto &xy : circle) {
        require(node.sample({gesture, ++sequence, wire.now, xy[0], xy[1]}), "sample admission");
        advance(100);
        const auto preview = node.preview();
        require(preview.sequence == sequence, "sample was not processed");
        std::printf("%5d %5d  |", int(xy[0]), int(xy[1]));
        for (auto value : preview.lights)
            std::printf(" %5d", int(value));
        std::puts("");
    }
    require(node.release(gesture), "release admission");
    advance(1);
    require(!node.preview().gesture.id, "release ignored");
    advance(5000);
    require(node.bench().mode == Mode::Verified && node.stats().opened == 1, "lost the heartbeat");
    std::puts("Released. Virtual lights off. Both Raven peers still connected.");
}
} // namespace raven::pulsar::model

int main() {
    raven::pulsar::model::demo();
}
