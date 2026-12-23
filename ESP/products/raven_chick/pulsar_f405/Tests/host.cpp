#include "Model/wire.hpp"
#include <cstring>

namespace raven::pulsar::model {
using icd::Packet;
using icd::Type;

struct Fixture {
    Wire wire;
    Node node{wire, wire.clock(), 405, 0x7d7e};
    uint64_t tag{};

    void advance(unsigned count = 1) {
        while (count--) {
            node.step();
            ++wire.now;
        }
    }
    comms::uart::Frame frame() {
        comms::uart::Reader reader;
        comms::uart::Frame result;
        while (!wire.to_mc.empty()) {
            const auto b = wire.to_mc.front();
            wire.to_mc.pop_front();
            if (reader.feed(b, wire.now, result) == comms::uart::Result::Complete)
                return result;
        }
        throw std::runtime_error("missing response");
    }
    Packet expect(Type type) {
        const auto input = frame();
        Packet packet;
        require(tag == input.tag && icd::decode(input.bytes.data(), input.size, packet) == icd::Decode::Ok &&
                    packet.type == type,
                "unexpected packet");
        return packet;
    }
    void beacon() {
        advance();
        const auto f = frame();
        require(!f.size && f.tag && f.tag != tag, "fresh discovery tag");
        tag = f.tag;
    }
    void send(Packet packet) {
        uint8_t data[icd::max_packet];
        const auto n = icd::encode(packet, data, sizeof(data));
        require(n != 0, "encoding fixture");
        wire.inject(tag, data, n);
        while (!wire.to_node.empty())
            advance();
    }
    void hello(icd::Role role = icd::Role::MissionComputer) {
        Packet hello{Type::HelloRequest, true, 19};
        hello.body.set(icd::Hello{
            {202, 101, 0, icd::version, role, icd::Readiness::Ready, 0, icd::Reason::None, "test"}, 20});
        send(hello);
    }
    Packet begin() {
        beacon();
        hello();
        const auto receipt = expect(Type::Receipt);
        require(receipt.exchange == 19 &&
                    receipt.body.get<icd::Receipt>().admission == icd::Admission::Accepted,
                "missing admission");
        advance(2);
        const auto id = expect(Type::HelloResponse).body.get<icd::Hello>().device;
        require(id.device == 405 && id.role == icd::Role::Node && id.boot == 0x7d7e, "wrong identity");
        require(id.capabilities & icd::peer_exchange_capability, "missing peer exchange");
        require(node.bench().mode == Mode::Probing, "Hello cannot prove the return path");
        const auto probe = expect(Type::KeepAliveRequest);
        Packet reply{Type::KeepAliveResponse, false, probe.exchange};
        reply.body.set(icd::Heartbeat{probe.body.get<icd::Heartbeat>().origin_ms, wire.now, icd::Reason::None,
                                      icd::Readiness::Ready, 0});
        return reply;
    }
    Gesture verify(Packet reply) {
        send(reply);
        advance();
        const auto state = node.bench();
        require(state.mode == Mode::Verified && state.measured && state.round_trip_ms > 0, "failed proof");
        require(expect(Type::Diagnostic).body.get<icd::Diagnostic>().code == 0x405, "missing report");
        return {state.request, 1};
    }
    void sample(Gesture gesture, uint32_t seq, int16_t x = 700, int16_t y = 700) {
        require(node.sample({gesture, seq, wire.now, x, y}), "local sample admission");
    }
    void off() {
        const auto p = node.preview();
        require(!p.gesture.id && p.lights == std::array<uint16_t, 4>{}, "lights should be off");
    }
};

void handshake() {
    Fixture f;
    f.wire.chunk = 1;
    f.beacon();
    f.hello();
    require(f.node.stats().invalid && f.node.bench().mode == Mode::Waiting, "slow partial frame");
    f.wire.chunk = 11;
    f.hello(icd::Role::Node);
    require(f.node.stats().last_close == comms::Failure::IdentityConflict, "wrong role");
    auto reply = f.begin();
    Packet receipt{Type::Receipt, false, reply.exchange};
    receipt.body.set(icd::Receipt{Type::KeepAliveRequest, icd::Admission::Accepted});
    f.send(receipt);
    Packet mismatch = reply;
    mismatch.exchange++;
    f.send(mismatch);
    auto heartbeat = reply.body.get<icd::Heartbeat>();
    ++heartbeat.origin_ms;
    mismatch.exchange = reply.exchange;
    mismatch.body.set(heartbeat);
    f.send(mismatch);
    require(!f.node.sample({{f.node.bench().request, 1}, 1, f.wire.now, 0, 0}), "unverified admission");
    f.advance();
    f.off();
    require(f.node.bench().mode == Mode::Probing && f.wire.to_mc.empty(), "false success");
    f.verify(reply);
    Packet noise{Type::Diagnostic};
    noise.body.set(icd::Diagnostic{1, 1, 0x410, 1, 3, "tap"});
    f.send(noise);
    f.off();
    require(f.node.stats().ignored == 1, "diagnostic treated as input");
}

void proof_boundary() {
    Fixture f;
    const auto reply = f.begin();
    const Gesture g{f.node.bench().request, 1};
    f.wire.chunk = 64;
    const auto captured = f.wire.now;
    const auto admitted = f.node.sample({g, 1, captured, 700, 700});
    const auto released = f.node.release(g);
    f.send(reply);
    require(f.node.bench().mode == Mode::Verified && f.wire.now == captured + 1, "proof timing");
    f.off();
    require(!admitted && !released, "contact admitted while probing");
    // The same timestamp is legitimate after the proof. A stricter timestamp
    // comparison alone would break this case.
    Gesture next{g.verification, 2};
    require(f.node.sample({next, 1, captured, 700, 700}), "same-tick verified contact lost");
    f.advance();
    require(f.node.preview().lights[1] == 700, "valid post-proof contact rejected");
}

void latest_admission() {
    Fixture f;
    const auto g = f.verify(f.begin());
    f.sample(g, 1);
    f.advance();
    f.sample(g, 3, 0, 0);
    const auto now = f.wire.now;
    require(!f.node.sample({g, 2, now, 700, -700}) && !f.node.sample({g, 3, now, 700, 700}) &&
                !f.node.sample({g, 4, now, 1001, 0}) && !f.node.sample({g, 4, now, 0, -1001}) &&
                !f.node.sample({g, 4, now + 1, 1, 1}) && !f.node.sample({g, 4, now - 1, 1, 1}) &&
                !f.node.sample({{g.verification, 2}, 0, now, 0, 0}),
            "invalid update displaced the pending center");
    f.advance();
    require(f.node.preview().sequence == 3 && f.node.preview().lights == std::array<uint16_t, 4>{},
            "lost latest point");
    const Gesture next{g.verification, 2};
    f.sample(next, 1, -700, 700);
    require(!f.node.sample({g, 5, f.wire.now, 700, 700}) && f.node.release(g), "stale gesture ordering");
    f.advance();
    require(f.node.preview().lights[0] == 700, "earlier release erased the new gesture");
}

void preview() {
    Fixture f;
    const auto g = f.verify(f.begin());
    require(!f.node.sample({g, 1, 0, 400, 0}), "pre-verification capture");
    f.advance();
    f.off();
    f.sample(g, 1);
    f.sample(g, 2, -500, 500);
    f.advance();
    require(f.node.preview().lights == std::array<uint16_t, 4>{500, 0, 0, 0}, "Latest or NW");
    require(!f.node.sample({g, 1, f.wire.now, 700, 700}), "out-of-order admission");
    f.advance();
    require(f.node.preview().sequence == 2, "out-of-order point");
    f.sample(g, 3);
    require(f.node.release(g), "release admission");
    f.advance();
    f.off();
    require(!f.node.sample({g, 4, f.wire.now, 700, 700}), "released gesture readmitted");
    f.advance();
    f.off();
    Gesture next{g.verification, 2};
    require(!f.node.sample({next, 1, f.wire.now, 1001, 0}), "out-of-range coordinate");
    f.advance();
    f.off();
    f.sample(next, 2, 0, -800);
    f.advance(200);
    require(f.node.preview().lights == std::array<uint16_t, 4>{0, 0, 400, 400}, "lease too short");
    f.advance();
    f.off();
    require(!f.node.sample({next, 3, f.wire.now, 400, 0}), "expired active gesture");
    f.advance();
    f.off();
    ++next.id;
    f.sample(next, 1);
    f.wire.now += 200;
    f.advance();
    f.off();
    require(!f.node.sample({next, 2, f.wire.now, 400, 0}), "expired pending gesture");
    f.advance();
    f.off();
    ++next.id;
    f.sample(next, 1);
    f.wire.now += 200;
    require(!f.node.sample({next, 2, f.wire.now, 400, 0}), "replaced expired point before owner turn");
    f.advance();
    f.off();
    ++next.id;
    f.sample(next, 1);
    require(f.node.release(next) && !f.node.release(g), "release regressed before dispatch");
    f.advance();
    f.off();
}

void reconnect() {
    Fixture f;
    const auto g = f.verify(f.begin());
    f.sample(g, 1);
    f.advance();
    require(f.node.preview().gesture.id, "expected first point");
    f.wire.fault = true;
    f.advance();
    f.off();
    require(f.node.bench().mode == Mode::Waiting && f.node.stats().line_errors == 1, "line error");
    const auto old = f.tag;
    const auto next = f.verify(f.begin());
    require(f.tag != old && next.verification != g.verification, "reused verification");
    const uint8_t invalid[] = {1, 2};
    f.wire.inject(old, invalid, 2);
    f.sample(next, 1);
    require(!f.node.sample({g, 2, f.wire.now, 20, 30}), "old verification readmitted");
    f.advance(2);
    require(f.node.stats().stale == 1 && f.node.bench().mode == Mode::Verified, "old session data");
    require(f.node.preview().gesture.verification == next.verification, "new verification rejected");
    f.wire.inject(f.tag, invalid, 2);
    f.advance(2);
    f.off();
    require(f.node.stats().last_close == comms::Failure::Protocol, "malformed ICD");
}

void dropped_proof() {
    Fixture f;
    const auto lost = f.begin();
    for (int i = 0; i < 3; ++i) {
        f.advance(1100);
        auto heartbeat = f.expect(Type::KeepAliveRequest);
        heartbeat.type = Type::KeepAliveResponse;
        f.send(heartbeat);
    }
    require(f.node.bench().mode == Mode::Failed, "a different exchange cannot prove the link");
    f.advance(800);
    auto fresh = f.expect(Type::KeepAliveRequest);
    require(fresh.exchange != lost.exchange, "probe retry needs a new exchange");
    f.send(lost);
    require(f.node.bench().mode == Mode::Probing, "late proof accepted");
    fresh.type = Type::KeepAliveResponse;
    f.verify(fresh);
    require(f.node.stats().opened == 1, "healthy session torn down");
}

void readiness_loss() {
    Fixture f;
    const auto g = f.verify(f.begin());
    f.sample(g, 1);
    f.advance();
    require(f.node.preview().gesture.id == g.id, "no point before readiness loss");
    Packet request{Type::KeepAliveRequest, false, 99};
    request.body.set(icd::Heartbeat{10, 10, icd::Reason::Initializing, icd::Readiness::NotReady, 0});
    f.send(request);
    f.expect(Type::KeepAliveResponse);
    f.off();
    require(f.node.bench().mode == Mode::Waiting && f.node.stats().opened == 1,
            "NotReady must revoke verification without closing the link");
    ++request.exchange;
    request.body.set(icd::Heartbeat{11, 11, icd::Reason::None, icd::Readiness::Ready, 0});
    f.send(request);
    f.expect(Type::KeepAliveResponse);
    require(f.node.bench().mode == Mode::Waiting, "unsolicited Ready restored verification");
    f.advance(1000);
    auto recovery = f.expect(Type::KeepAliveRequest);
    recovery.type = Type::KeepAliveResponse;
    f.send(recovery);
    f.advance(2);
    require(f.node.bench().mode == Mode::Probing, "fresh proof missing");
    auto proof = f.expect(Type::KeepAliveRequest);
    proof.type = Type::KeepAliveResponse;
    const auto fresh = f.verify(proof);
    require(fresh.verification != g.verification && !f.node.sample({g, 2, f.wire.now, 1, 1}),
            "old gesture survived loss of readiness");
    f.sample(fresh, 1);
    f.advance();
    require(f.node.preview().lights[1] == 700 && f.node.stats().opened == 1, "recovery failed");
}

void diagnostic_pressure() {
    for (auto result : {Uart::Write::Full, Uart::Write::Fault}) {
        Fixture f;
        f.send(f.begin());
        require(f.node.bench().mode == Mode::Verified, "report before verification");
        f.wire.write_result = result;
        f.advance();
        f.wire.write_result = Uart::Write::Accepted;
        if (result == Uart::Write::Full) {
            f.advance(3);
            const auto stats = f.node.stats();
            require(stats.diagnostic_drops == 1 && stats.line_errors == 0 && stats.opened == 1 &&
                        f.node.bench().mode == Mode::Verified && f.wire.to_mc.empty(),
                    "optional report retried or session closed");
        } else {
            f.advance();
            require(f.node.stats().last_close == comms::Failure::WriteError &&
                        f.node.stats().diagnostic_drops == 0 && f.node.bench().mode == Mode::Waiting,
                    "line fault mistaken for optional congestion");
        }
    }
}

void timeouts() {
    Fixture f;
    f.wire.now = UINT32_MAX - 200;
    f.begin();
    f.advance(3010);
    require(f.node.bench().mode == Mode::Failed, "lost manual probe");
    f.advance(1010);
    require(f.node.bench().mode == Mode::Waiting &&
                f.node.stats().last_close == comms::Failure::ResponseTimeout,
            "lost automatic probe");
    f.advance(5100);
    require(f.node.stats().opened == 3, "passive handshake deadline");
    Fixture stalled;
    stalled.wire.write_result = Uart::Write::Fault;
    stalled.advance();
    require(stalled.node.stats().last_close == comms::Failure::WriteError, "blocked TX");
    stalled.wire.write_result = Uart::Write::Accepted;
    stalled.verify(stalled.begin());
    diagnostics::Record record;
    require(stalled.node.journal().read(3, record) &&
                std::strcmp(record.text, "open slot=0 generation=2") == 0,
            "link journal");
}
} // namespace raven::pulsar::model

int main() {
    using namespace raven::pulsar::model;
    proof_boundary();
    latest_admission();
    handshake();
    preview();
    reconnect();
    dropped_proof();
    readiness_loss();
    diagnostic_pressure();
    timeouts();
}
