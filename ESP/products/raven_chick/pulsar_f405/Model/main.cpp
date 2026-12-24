#include "Model/mission_computer.hpp"
#include <cstdio>

namespace raven::pulsar::model {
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
    std::printf("%.*s\n", int(mc.report.size), mc.report.text);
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
