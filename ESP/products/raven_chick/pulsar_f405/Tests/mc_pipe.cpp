#include "Model/mission_computer.hpp"
#include <iostream>
#include <string>

// Test pipe only. One turn per line, using decimal bytes so text-mode pipes
// also work. Input begins with a count, output with the observed proof flag.
// All bytes after the prefix are the actual UART stream, including stuffing.
int main(int argc, char **argv) {
    using namespace raven::pulsar::model;
    Wire wire;
    wire.chunk = 12;
    MissionComputer mc(wire, argc > 1 ? std::stoull(argv[1]) : 99);
    unsigned count;
    while (std::cin >> count) {
        require(count <= wire.chunk, "oversize test input");
        for (unsigned i = 0; i < count; ++i) {
            unsigned byte;
            require((std::cin >> byte) && byte <= 255, "invalid test byte");
            wire.to_mc.push_back(static_cast<uint8_t>(byte));
        }
        mc.step();
        std::cout << int(mc.verified);
        for (const auto byte : wire.to_node)
            std::cout << ' ' << unsigned(byte);
        wire.to_node.clear();
        std::cout << std::endl;
        ++wire.now;
    }
    return std::cin.eof() ? 0 : 1;
}
