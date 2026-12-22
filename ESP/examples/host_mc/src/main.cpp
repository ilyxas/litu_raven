// Host MC: the Raven mission-computer composition running as a process on a
// regular OS. Same portable components and ICD as the firmware MC; only the
// platform seam differs (POSIX listener, std::thread owners, steady_clock,
// identity from the command line, journal to stdout). No Wi-Fi, no BLE, no
// MAC identity: those belong to the board composition, not to the protocol.
#include "host_endpoint.hpp"
#include "host_owner.hpp"
#include "raven_services/diagnostics_service.hpp"
#include "raven_services/peer_service.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>

namespace {
using namespace raven;
constexpr size_t session_count = 6, journal_capacity = 64;
constexpr uint8_t peer_endpoint = session_count, diagnostics_endpoint = session_count + 1,
                  console_endpoint = session_count + 2;
static_assert(console_endpoint < 16, "Profile exceeds local Dispatcher address space");

std::atomic<bool> stop_requested{false};
void on_signal(int) { stop_requested = true; }

uint64_t now_ms() {
    static const auto start = std::chrono::steady_clock::now();
    return uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - start)
                        .count());
}

struct Options {
    uint16_t port = 8080;
    icd::DeviceId device = 0x4d430001;
    icd::BootId boot = 1;
    char name[16] = "host-mc";
};

bool parse_u64(const char *text, uint64_t &value) {
    char *end = nullptr;
    value = std::strtoull(text, &end, 0);
    return end && *end == 0 && end != text;
}

bool parse_options(int argc, char **argv, Options &options) {
    for (int i = 1; i < argc; ++i) {
        uint64_t value = 0;
        if (!std::strcmp(argv[i], "--port") && i + 1 < argc && parse_u64(argv[++i], value) &&
            value && value <= 65535)
            options.port = uint16_t(value);
        else if (!std::strcmp(argv[i], "--device-id") && i + 1 < argc &&
                 parse_u64(argv[++i], options.device))
            ;
        else if (!std::strcmp(argv[i], "--boot-id") && i + 1 < argc &&
                 parse_u64(argv[++i], options.boot))
            ;
        else if (!std::strcmp(argv[i], "--name") && i + 1 < argc)
            std::snprintf(options.name, sizeof(options.name), "%s", argv[++i]);
        else {
            std::fprintf(stderr,
                         "usage: %s [--port N] [--device-id ID] [--boot-id ID] [--name NAME]\n",
                         argv[0]);
            return false;
        }
    }
    return options.device && options.boot;
}

icd::DeviceDescriptor identity(const Options &options) {
    icd::DeviceDescriptor d{};
    d.device = options.device;
    d.boot = options.boot;
    d.role = icd::Role::MissionComputer;
    d.readiness = icd::Readiness::Ready;
    d.reason = icd::Reason::None;
    d.capabilities = 1;
    std::snprintf(d.name, sizeof(d.name), "%s", options.name);
    return d;
}

void journal_event(void *, const diagnostics::Record &r) {
    std::printf("event=%u peer=%012llX boot=%016llX time=%llu %s (x%lu)\n", unsigned(r.code),
                (unsigned long long)r.device, (unsigned long long)r.boot,
                (unsigned long long)r.received_ms, r.text, (unsigned long)r.repeats);
    std::fflush(stdout);
}

// This composition exposes no console connection; the sink only keeps the
// diagnostics console endpoint bound so line delivery cannot fail silently.
struct ConsoleSink final : runtime::Component {
    ConsoleSink() {
        inbox.subscribe(services::console_line_id, sizeof(services::ConsoleLine),
                        runtime::Policy::Ordered);
        inbox.subscribe(services::console_watch_id, sizeof(services::ConsoleWatch),
                        runtime::Policy::Ordered);
    }
    void on_message(const runtime::Message &, uint64_t) override {}
    void on_tick(uint64_t) override {}
};

struct Runtime {
    explicit Runtime(const Options &options) : local(identity(options)) {}
    icd::DeviceDescriptor local;
    comms::Clock clock{[](void *) { return now_ms(); }, nullptr};
    std::array<comms::Session, session_count> sessions;
    runtime::Dispatcher dispatcher;
    comms::CommunicationPort port{dispatcher, sessions.data(), session_count, peer_endpoint,
                                  diagnostics_endpoint};
    std::array<diagnostics::Record, journal_capacity> records{};
    diagnostics::Journal journal{records.data(), records.size()};
    std::array<services::PeerSlot, session_count> slots{};
    std::array<services::PeerRecord, session_count * 2> peer_records{};
    services::PeerState peer_state{local, peer_records.data(), peer_records.size(), sessions.data(),
                                   sessions.size()};
    services::PeerService peers{port,         dispatcher, peer_state,           clock,
                                slots.data(), journal,    diagnostics_endpoint, {[](void *, uint32_t) {}, nullptr}};
    services::DiagnosticsService diagnostics{
        port, peer_state, dispatcher, journal, clock,
        {[](void *ctx) {
             auto &self = *static_cast<Runtime *>(ctx);
             services::Metrics m{};
             for (auto &session : self.sessions)
                 if (session.snapshot().phase == comms::Phase::Open)
                     ++m.sessions;
             m.stale = self.peer_state.stale_messages();
             m.diagnostic_drops = self.diagnostics.drops();
             return m;
         },
         this},
        {journal_event, nullptr},
        peer_endpoint,
        console_endpoint,
        true,
        {[](void *, uint32_t) {}, nullptr}};
    ConsoleSink console_sink;
    host::HostOwner peer_owner{peers, clock};
    host::HostOwner diagnostic_owner{diagnostics, clock};
    host::HostOwner console_owner{console_sink, clock};
    std::array<std::unique_ptr<host::HostEndpoint>, session_count> endpoints;
};

int listen_socket(uint16_t port) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    const int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) ||
        listen(fd, int(session_count))) {
        close(fd);
        return -1;
    }
    return fd;
}
} // namespace

int main(int argc, char **argv) {
    Options options;
    if (!parse_options(argc, argv, options))
        return 2;
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::signal(SIGPIPE, SIG_IGN);

    Runtime runtime(options);
    auto &r = runtime;
    bool bound = r.dispatcher.bind(peer_endpoint, r.peers.inbox) &&
                 r.dispatcher.bind(diagnostics_endpoint, r.diagnostics.inbox) &&
                 r.dispatcher.bind(console_endpoint, r.console_sink.inbox);
    for (size_t i = 0; i < session_count; ++i) {
        r.sessions[i].configure(uint32_t(i), uint8_t(i));
        r.endpoints[i] = std::make_unique<host::HostEndpoint>(r.sessions[i], r.port, r.clock);
        bound = bound && r.dispatcher.bind(uint8_t(i), r.endpoints[i]->inbox());
    }
    if (!bound) {
        std::fprintf(stderr, "host_mc: dispatcher bind failed\n");
        return 1;
    }
    const int listener = listen_socket(options.port);
    if (listener < 0) {
        std::perror("host_mc: listen");
        return 1;
    }
    r.peer_owner.start();
    r.diagnostic_owner.start();
    r.console_owner.start();
    for (auto &endpoint : r.endpoints)
        endpoint->start();
    r.journal.append(diagnostics::Event::Boot, now_ms(), r.local.device, r.local.boot,
                     "host MC ready");
    std::printf("host_mc listening port=%u device=%012llX boot=%016llX name=%s sessions=%zu\n",
                unsigned(options.port), (unsigned long long)r.local.device,
                (unsigned long long)r.local.boot, r.local.name, session_count);
    std::fflush(stdout);

    while (!stop_requested) {
        for (auto &endpoint : r.endpoints)
            endpoint->reap();
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(listener, &readable);
        timeval timeout{0, 100000};
        const int ready = select(listener + 1, &readable, nullptr, nullptr, &timeout);
        if (ready <= 0)
            continue;
        const int fd = accept(listener, nullptr, nullptr);
        if (fd < 0)
            continue;
        bool attached = false;
        for (auto &endpoint : r.endpoints) {
            endpoint->reap();
            if (!attached)
                attached = endpoint->attach(fd, now_ms());
        }
        if (!attached) {
            std::printf("host_mc: no free session slot, connection refused\n");
            std::fflush(stdout);
            close(fd);
        }
    }

    std::printf("host_mc stopping\n");
    std::fflush(stdout);
    close(listener);
    for (auto &endpoint : r.endpoints) {
        const auto state = endpoint->session().snapshot();
        if (state.phase == comms::Phase::Open)
            endpoint->session().close(state.key, comms::Failure::TransportLost);
    }
    // Let PeerService retire peers and TX drain before owners stop.
    for (int i = 0; i < 200; ++i) {
        bool quiet = true;
        for (auto &endpoint : r.endpoints) {
            endpoint->reap();
            if (endpoint->session().snapshot().phase != comms::Phase::Vacant)
                quiet = false;
        }
        if (quiet)
            break;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    for (auto &endpoint : r.endpoints)
        endpoint->stop();
    r.peer_owner.stop();
    r.diagnostic_owner.stop();
    r.console_owner.stop();
    std::printf("host_mc stopped\n");
    return 0;
}
