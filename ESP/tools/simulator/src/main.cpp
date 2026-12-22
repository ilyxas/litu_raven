// External simulator client: a separate process speaking the real ICD over a
// real TCP connection to a Raven MC (host process or firmware). It reuses the
// same raven_icd codec and length framing as the device, so the wire format
// cannot drift from the implementation under test.
//
// The simulator plays a Node. The MC initiates its own Hello; the simulator
// answers it and also initiates one Hello of its own, so both directions of
// Hello/Receipt and KeepAlive are exercised in the happy scenario.
#include "raven_comms/length_framing.hpp"
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <netdb.h>
#include <string>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
#include <vector>

namespace {
using namespace raven;
uint64_t now_ms() {
    static const auto start = std::chrono::steady_clock::now();
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count());
}

struct Options {
    std::string host = "127.0.0.1";
    uint16_t port = 8080;
    icd::DeviceId device = 0x53494d01;
    icd::BootId boot = 1;
    char name[16] = "simulator";
    std::string scenario = "happy";
    uint32_t timeout_ms = 6000;
};

bool parse_u64(const char *text, uint64_t &value) {
    char *end = nullptr;
    value = std::strtoull(text, &end, 0);
    return end && *end == 0 && end != text;
}

bool parse_options(int argc, char **argv, Options &o) {
    for (int i = 1; i < argc; ++i) {
        uint64_t value = 0;
        if (!std::strcmp(argv[i], "--host") && i + 1 < argc)
            o.host = argv[++i];
        else if (!std::strcmp(argv[i], "--port") && i + 1 < argc && parse_u64(argv[++i], value) &&
                 value && value <= 65535)
            o.port = uint16_t(value);
        else if (!std::strcmp(argv[i], "--device-id") && i + 1 < argc &&
                 parse_u64(argv[++i], o.device))
            ;
        else if (!std::strcmp(argv[i], "--boot-id") && i + 1 < argc && parse_u64(argv[++i], o.boot))
            ;
        else if (!std::strcmp(argv[i], "--name") && i + 1 < argc)
            std::snprintf(o.name, sizeof(o.name), "%s", argv[++i]);
        else if (!std::strcmp(argv[i], "--scenario") && i + 1 < argc)
            o.scenario = argv[++i];
        else if (!std::strcmp(argv[i], "--timeout-ms") && i + 1 < argc &&
                 parse_u64(argv[++i], value))
            o.timeout_ms = uint32_t(value);
        else {
            std::fprintf(stderr,
                         "usage: %s [--host H] [--port N] [--device-id ID] [--boot-id ID] "
                         "[--name NAME] [--timeout-ms N] [--scenario NAME]\n"
                         "scenarios: happy, repeat-hello, second-client, bad-framing, "
                         "unknown-type, mid-packet-drop\n",
                         argv[0]);
            return false;
        }
    }
    return o.device && o.boot;
}

const char *type_name(icd::Type type) {
    switch (type) {
    case icd::Type::HelloRequest: return "HelloRequest";
    case icd::Type::HelloResponse: return "HelloResponse";
    case icd::Type::KeepAliveRequest: return "KeepAliveRequest";
    case icd::Type::KeepAliveResponse: return "KeepAliveResponse";
    case icd::Type::Receipt: return "Receipt";
    case icd::Type::Diagnostic: return "Diagnostic";
    }
    return "Unknown";
}

struct Client {
    Options options;
    int fd = -1;
    comms::LengthFrameReader reader;
    std::vector<icd::Packet> received;
    bool closed_by_peer = false;
    bool framing_failed = false;
    uint32_t next_exchange = 1;

    icd::DeviceDescriptor identity() const {
        icd::DeviceDescriptor d{};
        d.device = options.device;
        d.boot = options.boot;
        d.role = icd::Role::Node;
        d.readiness = icd::Readiness::Ready;
        d.reason = icd::Reason::None;
        d.capabilities = 1;
        std::snprintf(d.name, sizeof(d.name), "%s", options.name);
        return d;
    }
    bool connect_tcp() {
        addrinfo hints{};
        hints.ai_socktype = SOCK_STREAM;
        hints.ai_family = AF_UNSPEC;
        addrinfo *result = nullptr;
        const auto port = std::to_string(options.port);
        if (getaddrinfo(options.host.c_str(), port.c_str(), &hints, &result) != 0)
            return false;
        for (auto *ai = result; ai; ai = ai->ai_next) {
            fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
            if (fd >= 0 && connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
                break;
            if (fd >= 0)
                close(fd);
            fd = -1;
        }
        freeaddrinfo(result);
        return fd >= 0;
    }
    void disconnect() {
        if (fd >= 0)
            close(fd);
        fd = -1;
    }
    bool send_raw(const uint8_t *bytes, size_t size) {
        size_t offset = 0;
        while (offset < size) {
            const ssize_t written = send(fd, bytes + offset, size - offset, MSG_NOSIGNAL);
            if (written <= 0)
                return false;
            offset += size_t(written);
        }
        return true;
    }
    bool send_packet(const icd::Packet &packet) {
        uint8_t encoded[icd::max_packet];
        const auto size = icd::encode(packet, encoded, sizeof(encoded));
        uint8_t framed[icd::max_packet + 2];
        const auto framed_size = comms::length_frame(encoded, size, framed, sizeof(framed));
        if (!framed_size || !send_raw(framed, framed_size))
            return false;
        std::printf("simulator -> %s exchange=%u\n", type_name(packet.type), packet.exchange);
        std::fflush(stdout);
        return true;
    }
    static bool sink(void *ctx, const uint8_t *bytes, size_t size, uint64_t) {
        auto &self = *static_cast<Client *>(ctx);
        icd::Packet packet{};
        if (icd::decode(bytes, size, packet) != icd::Decode::Ok) {
            self.framing_failed = true;
            return false;
        }
        std::printf("simulator <- %s exchange=%u\n", type_name(packet.type), packet.exchange);
        std::fflush(stdout);
        self.received.push_back(packet);
        return true;
    }
    // Reads for up to wait_ms. Returns false on EOF/framing failure.
    bool pump(uint32_t wait_ms) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(fd, &readable);
        timeval timeout{long(wait_ms / 1000), long((wait_ms % 1000) * 1000)};
        const int ready = select(fd + 1, &readable, nullptr, nullptr, &timeout);
        if (ready == 0)
            return true;
        if (ready < 0)
            return errno == EINTR;
        uint8_t buffer[icd::max_packet + 2];
        const ssize_t count = recv(fd, buffer, sizeof(buffer), 0);
        if (count == 0) {
            closed_by_peer = true;
            return false;
        }
        if (count < 0)
            return errno == EINTR || errno == EAGAIN;
        return reader.feed(buffer, size_t(count), now_ms(), sink, this);
    }
    bool seen(icd::Type type, uint32_t exchange) const {
        for (const auto &packet : received)
            if (packet.type == type && packet.exchange == exchange)
                return true;
        return false;
    }
    bool receipt_accepted(uint32_t exchange, icd::Type request_type) const {
        for (const auto &packet : received)
            if (packet.type == icd::Type::Receipt && packet.exchange == exchange &&
                packet.body.get<icd::Receipt>().request_type == request_type &&
                packet.body.get<icd::Receipt>().admission == icd::Admission::Accepted)
                return true;
        return false;
    }
    // Answers MC-initiated Hello/KeepAlive requests exactly once each.
    size_t answered = 0;
    bool answer_requests() {
        while (answered < received.size()) {
            const auto packet = received[answered++];
            if (packet.type == icd::Type::HelloRequest) {
                if (packet.requires_ack) {
                    icd::Packet receipt{};
                    receipt.type = icd::Type::Receipt;
                    receipt.exchange = packet.exchange;
                    receipt.body.set(icd::Receipt{icd::Type::HelloRequest,
                                                  icd::Admission::Accepted, 0});
                    if (!send_packet(receipt))
                        return false;
                }
                icd::Packet response{};
                response.type = icd::Type::HelloResponse;
                response.exchange = packet.exchange;
                response.body.set(icd::Hello{identity(), now_ms()});
                if (!send_packet(response))
                    return false;
            } else if (packet.type == icd::Type::KeepAliveRequest) {
                icd::Packet response{};
                response.type = icd::Type::KeepAliveResponse;
                response.exchange = packet.exchange;
                response.body.set(icd::Heartbeat{packet.body.get<icd::Heartbeat>().origin_ms,
                                                 now_ms(), icd::Reason::None,
                                                 icd::Readiness::Ready, 0});
                if (!send_packet(response))
                    return false;
            }
        }
        return true;
    }
    template <class Done> bool run_until(uint64_t deadline, Done done) {
        while (now_ms() < deadline) {
            if (!answer_requests())
                return false;
            if (done())
                return true;
            if (!pump(50))
                return false;
        }
        return answer_requests() && done();
    }
    bool hello_exchange(uint32_t &exchange) {
        exchange = next_exchange++;
        icd::Packet hello{};
        hello.type = icd::Type::HelloRequest;
        hello.exchange = exchange;
        hello.requires_ack = true;
        hello.body.set(icd::Hello{identity(), now_ms()});
        return send_packet(hello);
    }
    bool keepalive_exchange(uint32_t &exchange, uint64_t &origin) {
        exchange = next_exchange++;
        origin = now_ms();
        icd::Packet keepalive{};
        keepalive.type = icd::Type::KeepAliveRequest;
        keepalive.exchange = exchange;
        keepalive.body.set(
            icd::Heartbeat{origin, origin, icd::Reason::None, icd::Readiness::Ready, 0});
        return send_packet(keepalive);
    }
    bool keepalive_echoed(uint32_t exchange, uint64_t origin) const {
        for (const auto &packet : received)
            if (packet.type == icd::Type::KeepAliveResponse && packet.exchange == exchange &&
                packet.body.get<icd::Heartbeat>().origin_ms == origin)
                return true;
        return false;
    }
    bool mc_hello_answered() const {
        for (const auto &packet : received)
            if (packet.type == icd::Type::HelloRequest)
                return true;
        return false;
    }
    bool mc_keepalive_seen() const {
        for (const auto &packet : received)
            if (packet.type == icd::Type::KeepAliveRequest)
                return true;
        return false;
    }
};

bool fail(const char *scenario, const char *what) {
    std::printf("FAIL %s: %s\n", scenario, what);
    return false;
}

// Full handshake in both directions plus KeepAlive in both directions.
bool handshake(Client &client, const char *scenario) {
    const uint64_t deadline = now_ms() + client.options.timeout_ms;
    uint32_t hello = 0;
    if (!client.hello_exchange(hello))
        return fail(scenario, "cannot send HelloRequest");
    // Whichever Hello lands first registers the peer; if ours wins, the MC
    // skips its own Hello and goes straight to heartbeat. Either observation
    // proves the MC side established the session.
    if (!client.run_until(deadline, [&] {
            return client.receipt_accepted(hello, icd::Type::HelloRequest) &&
                   client.seen(icd::Type::HelloResponse, hello) &&
                   (client.mc_hello_answered() || client.mc_keepalive_seen());
        }))
        return fail(scenario, "Hello/Receipt exchange did not complete");
    uint32_t keepalive = 0;
    uint64_t origin = 0;
    if (!client.keepalive_exchange(keepalive, origin))
        return fail(scenario, "cannot send KeepAliveRequest");
    if (!client.run_until(deadline, [&] {
            return client.keepalive_echoed(keepalive, origin) && client.mc_keepalive_seen();
        }))
        return fail(scenario, "KeepAlive exchange did not complete");
    return true;
}

bool scenario_happy(Client &client) {
    if (!handshake(client, "happy"))
        return false;
    std::printf("PASS happy: Hello+Receipt and KeepAlive completed in both directions\n");
    return true;
}

bool scenario_repeat_hello(Client &client) {
    if (!handshake(client, "repeat-hello"))
        return false;
    const uint64_t deadline = now_ms() + client.options.timeout_ms;
    uint32_t hello = 0;
    if (!client.hello_exchange(hello))
        return fail("repeat-hello", "cannot resend HelloRequest");
    if (!client.run_until(deadline, [&] {
            return client.receipt_accepted(hello, icd::Type::HelloRequest) &&
                   client.seen(icd::Type::HelloResponse, hello);
        }))
        return fail("repeat-hello", "repeated Hello was not answered");
    uint32_t keepalive = 0;
    uint64_t origin = 0;
    if (!client.keepalive_exchange(keepalive, origin) ||
        !client.run_until(deadline, [&] { return client.keepalive_echoed(keepalive, origin); }))
        return fail("repeat-hello", "session unusable after repeated Hello");
    std::printf("PASS repeat-hello: repeated Hello answered, session stayed usable\n");
    return true;
}

bool scenario_second_client(Client &first) {
    Client second;
    second.options = first.options;
    second.options.device += 1;
    second.options.boot += 1;
    std::snprintf(second.options.name, sizeof(second.options.name), "simulator-2");
    if (!handshake(first, "second-client"))
        return false;
    if (!second.connect_tcp())
        return fail("second-client", "second connection refused");
    const bool ok = handshake(second, "second-client");
    second.disconnect();
    if (!ok)
        return false;
    // The first session must still be alive after the second client leaves.
    const uint64_t deadline = now_ms() + first.options.timeout_ms;
    uint32_t keepalive = 0;
    uint64_t origin = 0;
    if (!first.keepalive_exchange(keepalive, origin) ||
        !first.run_until(deadline, [&] { return first.keepalive_echoed(keepalive, origin); }))
        return fail("second-client", "first session died with the second client");
    std::printf("PASS second-client: two sessions served, first survived the second\n");
    return true;
}

bool expect_mc_closes(Client &client, const char *scenario) {
    const uint64_t deadline = now_ms() + client.options.timeout_ms;
    while (now_ms() < deadline) {
        if (!client.pump(100)) {
            std::printf("PASS %s: MC closed the session\n", scenario);
            return true;
        }
    }
    return fail(scenario, "MC kept a broken session open");
}

bool scenario_bad_framing(Client &client) {
    const uint8_t garbage[] = {0xff, 0xff, 0x01, 0x02};
    if (!client.send_raw(garbage, sizeof(garbage)))
        return fail("bad-framing", "cannot send garbage");
    return expect_mc_closes(client, "bad-framing");
}

bool scenario_unknown_type(Client &client) {
    // Well-framed packet, unknown ICD type 99: decode must reject the session.
    const uint8_t packet[] = {icd::version, 0, 0, 99, 0, 0, 0, 1};
    uint8_t framed[sizeof(packet) + 2];
    const auto size = comms::length_frame(packet, sizeof(packet), framed, sizeof(framed));
    if (!size || !client.send_raw(framed, size))
        return fail("unknown-type", "cannot send unknown-type packet");
    return expect_mc_closes(client, "unknown-type");
}

bool scenario_mid_packet_drop(Client &client) {
    icd::Packet hello{};
    hello.type = icd::Type::HelloRequest;
    hello.exchange = 1;
    hello.requires_ack = true;
    hello.body.set(icd::Hello{client.identity(), now_ms()});
    uint8_t encoded[icd::max_packet];
    const auto size = icd::encode(hello, encoded, sizeof(encoded));
    uint8_t framed[icd::max_packet + 2];
    const auto framed_size = comms::length_frame(encoded, size, framed, sizeof(framed));
    if (!framed_size || !client.send_raw(framed, framed_size / 2))
        return fail("mid-packet-drop", "cannot send partial frame");
    client.disconnect();
    std::printf("PASS mid-packet-drop: partial frame sent, connection dropped\n");
    return true;
}
} // namespace

int main(int argc, char **argv) {
    Options options;
    if (!parse_options(argc, argv, options))
        return 2;
    Client client;
    client.options = options;
    if (!client.connect_tcp()) {
        std::fprintf(stderr, "simulator: cannot connect to %s:%u\n", options.host.c_str(),
                     unsigned(options.port));
        return 1;
    }
    bool ok = false;
    if (options.scenario == "happy")
        ok = scenario_happy(client);
    else if (options.scenario == "repeat-hello")
        ok = scenario_repeat_hello(client);
    else if (options.scenario == "second-client")
        ok = scenario_second_client(client);
    else if (options.scenario == "bad-framing")
        ok = scenario_bad_framing(client);
    else if (options.scenario == "unknown-type")
        ok = scenario_unknown_type(client);
    else if (options.scenario == "mid-packet-drop")
        ok = scenario_mid_packet_drop(client);
    else {
        std::fprintf(stderr, "simulator: unknown scenario %s\n", options.scenario.c_str());
        client.disconnect();
        return 2;
    }
    client.disconnect();
    return ok ? 0 : 1;
}
