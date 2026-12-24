#include "Platform/uart_link.hpp"

namespace raven::pulsar {
using namespace comms;
UartLink::UartLink(Uart &uart, Clock clock, Session &session, CommunicationPort &port, icd::BootId boot)
    : uart_(uart), clock_(clock), session_(session), port_(port), boot_(boot) {}

Failure UartLink::write_packet(SessionKey route, const uint8_t *bytes, size_t size, uint64_t deadline) {
    if (route != key_ || !session_.active(route))
        return Failure::TransportLost;
    uart::Bytes wire;
    const auto count = uart::encode(tag_, bytes, size, wire);
    if (!count)
        return Failure::Protocol;
    if (clock_.now() >= deadline)
        return Failure::SendDeadline;
    const auto result = uart_.write(wire.data(), count);
    if (result == Uart::Write::Full)
        return Failure::LocalFull;
    if (result == Uart::Write::Accepted)
        return Failure::None;
    ++stats_.line_errors;
    return Failure::WriteError;
}

void UartLink::accept(const uart::Frame &frame, uint64_t now) {
    if (frame.tag != tag_) {
        ++stats_.stale;
        return;
    }
    icd::Packet packet;
    if (!frame.size || icd::decode(frame.bytes.data(), frame.size, packet) != icd::Decode::Ok) {
        ++stats_.invalid;
        session_.close(key_, Failure::Protocol);
        return;
    }
    if (packet.type == icd::Type::Diagnostic) {
        // No remote log consumer or control via diagnostics in this image.
        ++stats_.ignored;
        return;
    }
    if (packet.type == icd::Type::HelloRequest) {
        if (packet.body.get<icd::Hello>().device.role != icd::Role::MissionComputer) {
            session_.close(key_, Failure::IdentityConflict);
            return;
        }
        hello_ = true;
    }
    port_.receive(key_, packet, now);
}

void UartLink::poll(uint64_t now) {
    if (!key_) {
        key_ = session_.open(now);
        if (!key_)
            return;
        ++stats_.opened;
        // Distinct across 32-bit generations within this boot, including
        // unsigned overflow. A fresh random boot ID separates board resets.
        tag_ = boot_ + (key_.generation - 1U);
        if (!tag_)
            tag_ = boot_ - 1U;
        next_beacon_ = now;
        hello_ = false;
    }
    if (!session_.active(key_))
        return;
    uint8_t bytes[64];
    size_t count = 0;
    if (!uart_.read(bytes, sizeof(bytes), count) || count > sizeof(bytes)) {
        ++stats_.line_errors;
        session_.close(key_, Failure::TransportLost);
        return;
    }
    if (reader_.expire(now))
        ++stats_.invalid;
    uart::Frame frame;
    for (size_t i = 0; i < count; ++i) {
        const auto result = reader_.feed(bytes[i], now, frame);
        if (result == uart::Result::Invalid)
            ++stats_.invalid;
        if (result == uart::Result::Complete) {
            accept(frame, now);
            if (!session_.active(key_))
                return;
        }
    }
    if (!hello_ && now >= next_beacon_) {
        const auto failure = write_packet(key_, nullptr, 0, now + Session::write_budget_ms);
        if (failure != Failure::None)
            session_.close(key_, failure);
        next_beacon_ = now + 500;
    }
}

// Best effort observation for a bench reader. An ICD Receipt alone can
// never produce this report. Nothing depends on it being transmitted.
void UartLink::report(BenchSnapshot status, uint64_t now) {
    if (status.mode != Mode::Verified || status.link != key_ || reported_ == status.request)
        return;
    constexpr char text[] = "Pulsar F405: link verified";
    icd::Diagnostic diagnostic{now, status.request, 0x405, 1, sizeof(text) - 1};
    static_assert(sizeof(text) <= sizeof(diagnostic.text));
    std::memcpy(diagnostic.text, text, sizeof(text));
    icd::Packet packet{icd::Type::Diagnostic};
    packet.body.set(diagnostic);
    const auto post = port_.send(key_, packet);
    if (post == Post::Accepted || post == Post::Full)
        reported_ = status.request;
}

void UartLink::retire() {
    const auto state = session_.snapshot();
    if (state.phase != Phase::Closing || !state.peer_retired)
        return;
    stats_.last_close = state.failure;
    reader_.reset();
    uart_.discard();
    if (session_.retire())
        key_ = {};
}
} // namespace raven::pulsar
