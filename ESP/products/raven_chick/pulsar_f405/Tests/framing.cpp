#include "Model/wire.hpp"
#include <cstring>

using namespace raven;
using namespace comms::uart;
using pulsar::model::require;

int main() {
    constexpr uint64_t tag = 0x7e7d060504030201ULL;
    constexpr uint8_t payload[] = {0x7e, 0x7d, 0x42};
    // Independent vector generated with binascii.crc_hqx(body, 0xffff).
    constexpr uint8_t expected[] = {0x7e, 0x7d, 0x5e, 0x7d, 0x5d, 6,    5,    4,    3,   2,
                                    1,    0x7d, 0x5e, 0x7d, 0x5d, 0x42, 0x91, 0xf0, 0x7e};
    Bytes wire;
    const auto n = encode(tag, payload, sizeof(payload), wire);
    require(n == sizeof(expected) && !std::memcmp(wire.data(), expected, n), "UART golden vector");
    require(!encode(0, payload, 3, wire) && !encode(tag, nullptr, 1, wire) &&
                !encode(tag, payload, icd::max_packet + 1, wire),
            "invalid input");
    Reader reader;
    Frame frame;
    auto feed = [&](const uint8_t *bytes, size_t count, uint64_t now) {
        size_t completed = 0;
        for (size_t i = 0; i < count; ++i)
            completed += reader.feed(bytes[i], now, frame) == Result::Complete;
        return completed;
    };
    // Every single-bit mutation must be discarded. The next frame resynchronizes.
    for (size_t bit = 0; bit < 8 * n; ++bit) {
        reader.reset();
        Bytes damaged = wire;
        damaged[bit / 8] ^= 1U << (bit % 8);
        require(!feed(damaged.data(), n, 0), "corrupted frame accepted");
        require(feed(expected, n, 1) == 1 && frame.tag == tag && frame.size == sizeof(payload) &&
                    !std::memcmp(frame.bytes.data(), payload, sizeof(payload)),
                "recovery after corruption");
    }
    for (size_t i = 2; i < n; ++i) {
        reader.reset();
        require(!feed(expected, i, 0) && !reader.expire(49) && reader.expire(50), "partial deadline");
        require(!feed(expected + i, n - i, 51), "late suffix");
        require(feed(expected, n, 52) == 1, "recovery after timeout");
    }
    reader.reset();
    reader.feed(0x7e, 0, frame);
    for (size_t i = 0; i < max_raw; ++i)
        reader.feed(0x13, 1, frame);
    require(reader.feed(0x13, 1, frame) == Result::Invalid, "overlong frame");
    std::array<uint8_t, icd::max_packet> max{};
    max.fill(0x7d);
    const auto length = encode(UINT64_MAX, max.data(), max.size(), wire);
    require(length <= wire.size() && feed(wire.data(), length, 2) == 1 && frame.bytes == max &&
                frame.size == max.size(),
            "maximum stuffing");
}
