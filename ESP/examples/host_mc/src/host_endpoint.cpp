#include "host_endpoint.hpp"
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace raven::host {
namespace {
bool retryable() { return errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR; }
void abort_close(int fd) {
    const linger immediate{1, 0};
    setsockopt(fd, SOL_SOCKET, SO_LINGER, &immediate, sizeof(immediate));
    close(fd);
}
} // namespace

bool HostChannel::attach(int fd, uint64_t now) {
    if (descriptor_ != -1 || session_.snapshot().phase != comms::Phase::Vacant)
        return false;
    const timeval receive_timeout{0, 100000};
    const int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &receive_timeout, sizeof(receive_timeout)) ||
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes)))
        return false;
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags & ~O_NONBLOCK))
        return false;
    interrupted_ = false;
    descriptor_ = fd;
    if (!session_.open(now)) {
        descriptor_ = -1;
        return false;
    }
    return true;
}

comms::Failure HostChannel::write_packet(comms::SessionKey route, const uint8_t *packet,
                                         size_t packet_size, uint64_t deadline) {
    uint8_t bytes[icd::max_packet + 2];
    const auto size = comms::length_frame(packet, packet_size, bytes, sizeof(bytes));
    if (!size)
        return comms::Failure::Protocol;
    if (!session_.acquire_io(route))
        return comms::Failure::TransportLost;
    const int fd = descriptor_.load();
    size_t offset = 0;
    comms::Failure failure = comms::Failure::None;
    while (offset < size) {
        const auto now = clock_.now();
        if (fd < 0 || !session_.active(route)) {
            failure = comms::Failure::TransportLost;
            break;
        }
        if (now >= deadline) {
            failure = comms::Failure::SendDeadline;
            break;
        }
        fd_set writable;
        FD_ZERO(&writable);
        FD_SET(fd, &writable);
        const auto remaining = deadline - now;
        timeval timeout{long(remaining / 1000), long((remaining % 1000) * 1000)};
        const int ready = select(fd + 1, nullptr, &writable, nullptr, &timeout);
        if (ready == 0) {
            failure = comms::Failure::SendDeadline;
            break;
        }
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            failure = comms::Failure::WriteError;
            break;
        }
        const ssize_t written = send(fd, bytes + offset, size - offset, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (written > 0)
            offset += size_t(written);
        else if (written < 0 && retryable())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        else {
            failure = comms::Failure::WriteError;
            break;
        }
    }
    session_.release_io();
    return failure;
}

int HostChannel::receive(comms::SessionKey route, uint8_t *bytes, size_t capacity) {
    if (!session_.acquire_io(route))
        return receive_failed;
    const int fd = descriptor_.load();
    const ssize_t count = fd < 0 ? 0 : recv(fd, bytes, capacity, 0);
    const bool again = count < 0 && retryable();
    session_.release_io();
    return count < 0 ? (again ? receive_retry : receive_failed) : int(count);
}

void HostChannel::interrupt() {
    if (interrupted_)
        return;
    const int fd = descriptor_.load();
    if (fd >= 0)
        shutdown(fd, SHUT_RDWR);
    interrupted_ = true;
}

bool HostChannel::close_if_quiet() {
    const auto state = session_.snapshot();
    if (state.phase != comms::Phase::Closing || state.io_users || !state.peer_retired)
        return false;
    const int fd = descriptor_.exchange(-1);
    if (fd >= 0)
        abort_close(fd);
    return session_.retire();
}

HostEndpoint::HostEndpoint(comms::Session &session, comms::CommunicationPort &port, comms::Clock clock)
    : session_(session), port_(port), clock_(clock), channel_(session, clock),
      tx_(session, channel_, clock), owner_(tx_, clock) {}

void HostEndpoint::start() {
    owner_.start();
    rx_ = std::thread([this] { receive_loop(); });
}

void HostEndpoint::stop() {
    stopping_ = true;
    channel_.interrupt();
    if (rx_.joinable())
        rx_.join();
    owner_.stop();
}

bool HostEndpoint::packet(void *ctx, const uint8_t *bytes, size_t size, uint64_t now) {
    auto &self = *static_cast<HostEndpoint *>(ctx);
    icd::Packet value{};
    if (icd::decode(bytes, size, value) != icd::Decode::Ok)
        return false;
    self.port_.receive(self.reading_, value, now);
    return self.session_.active(self.reading_);
}

void HostEndpoint::receive_loop() {
    while (!stopping_) {
        const auto state = session_.snapshot();
        if (state.phase != comms::Phase::Open) {
            reader_.reset();
            reading_ = {};
            rx_idle_ = true;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }
        rx_idle_ = false;
        if (reading_ != state.key) {
            reader_.reset();
            reading_ = state.key;
        }
        const int count = channel_.receive(reading_, receive_buffer_.data(), receive_buffer_.size());
        if (count == HostChannel::receive_retry) {
            if (reader_.expired(clock_.now()))
                session_.close(reading_, comms::Failure::Protocol);
        } else if (count <= 0)
            session_.close(reading_, comms::Failure::TransportLost);
        else if (!reader_.feed(receive_buffer_.data(), size_t(count), clock_.now(), packet, this))
            session_.close(reading_, comms::Failure::Protocol);
        if (count > 0)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    rx_idle_ = true;
}

bool HostEndpoint::reap() {
    if (session_.snapshot().phase != comms::Phase::Closing)
        return false;
    channel_.interrupt();
    return rx_idle_ && !tx_.inbox.pending() && channel_.close_if_quiet();
}
} // namespace raven::host
