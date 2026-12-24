#pragma once
#include "State/bench.hpp"
#include "raven_comms/tx_component.hpp"
#include "raven_comms/uart_framing.hpp"

namespace raven::pulsar {
// One task owns this boundary. A driver reports any overrun or line error
// before handing out further bytes. A write admits a whole frame or nothing.
class Uart {
  public:
    enum class Write { Accepted, Full, Fault };
    virtual ~Uart() = default;
    virtual bool read(uint8_t *data, size_t capacity, size_t &count) = 0;
    virtual Write write(const uint8_t *data, size_t count) = 0;
    virtual void discard() = 0;
};

struct LinkStats {
    uint32_t invalid{}, stale{}, ignored{}, line_errors{}, opened{}, diagnostic_drops{};
    comms::Failure last_close{};
};

class UartLink final : public comms::PacketWriter {
  public:
    UartLink(Uart &uart, comms::Clock clock, comms::Session &session, comms::CommunicationPort &port,
             icd::BootId boot);
    void poll(uint64_t now);
    void report(BenchSnapshot status, uint64_t now);
    void retire();
    LinkStats stats() const {
        auto result = stats_;
        result.diagnostic_drops = session_.snapshot().diagnostic_drops;
        return result;
    }
    comms::Failure write_packet(comms::SessionKey route, const uint8_t *bytes, size_t size,
                                uint64_t deadline) override;

  private:
    void accept(const comms::uart::Frame &frame, uint64_t now);
    Uart &uart_;
    comms::Clock clock_;
    comms::Session &session_;
    comms::CommunicationPort &port_;
    const icd::BootId boot_;
    comms::SessionKey key_{};
    comms::uart::Reader reader_;
    LinkStats stats_{};
    uint64_t tag_{}, next_beacon_{};
    uint32_t reported_{};
    bool hello_{};
};
} // namespace raven::pulsar
