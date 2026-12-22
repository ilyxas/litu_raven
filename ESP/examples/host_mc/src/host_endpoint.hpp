#pragma once
#include "host_owner.hpp"
#include "raven_comms/length_framing.hpp"
#include "raven_comms/tx_component.hpp"
#include <atomic>
#include <thread>

namespace raven::host {
// POSIX counterpart of the firmware TcpChannel: full-duplex descriptor shared
// by RX and its single TX writer. I/O leases on the Session prevent descriptor
// reuse while a syscall is live; success means local transport acceptance,
// never remote semantic completion.
class HostChannel final : public comms::PacketWriter {
  public:
    explicit HostChannel(comms::Session &session, comms::Clock clock)
        : session_(session), clock_(clock) {}
    static constexpr int receive_retry = -1, receive_failed = -2;
    bool attach(int descriptor, uint64_t now);
    comms::Failure write_packet(comms::SessionKey route, const uint8_t *packet,
                                size_t packet_size, uint64_t deadline) override;
    int receive(comms::SessionKey route, uint8_t *bytes, size_t capacity);
    void interrupt();
    bool close_if_quiet();

  private:
    comms::Session &session_;
    comms::Clock clock_;
    std::atomic<int> descriptor_{-1};
    bool interrupted_{}; // listener context only
};

// One session slot: RX thread, TxComponent with its HostOwner, framing reader.
// RX never waits for service execution; it only admits decoded packets.
class HostEndpoint {
  public:
    HostEndpoint(comms::Session &session, comms::CommunicationPort &port, comms::Clock clock);
    HostEndpoint(const HostEndpoint &) = delete;
    HostEndpoint &operator=(const HostEndpoint &) = delete;
    void start();
    void stop();
    bool attach(int descriptor, uint64_t now) { return channel_.attach(descriptor, now); }
    bool reap();
    runtime::Inbox &inbox() { return tx_.inbox; }
    comms::Session &session() { return session_; }

  private:
    void receive_loop();
    static bool packet(void *context, const uint8_t *data, size_t size, uint64_t now);
    comms::Session &session_;
    comms::CommunicationPort &port_;
    comms::Clock clock_;
    HostChannel channel_;
    comms::TxComponent tx_;
    HostOwner owner_;
    std::thread rx_;
    std::atomic<bool> stopping_{};
    std::atomic<bool> rx_idle_{true};
    comms::LengthFrameReader reader_;
    comms::SessionKey reading_{};
    std::array<uint8_t, icd::max_packet + 2> receive_buffer_{};
};
} // namespace raven::host
