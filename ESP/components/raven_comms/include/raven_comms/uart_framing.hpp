#pragma once
#include "raven_icd/device_protocol.hpp"
#include <array>

namespace raven::comms::uart {
// Each logical opening gets a fresh nonzero wire tag. The tag is opaque to
// the MC. A frame containing only a tag is a discovery beacon, never an ICD.
constexpr size_t tag_bytes = 8, crc_bytes = 2;
constexpr size_t max_raw = tag_bytes + icd::max_packet + crc_bytes;
using Bytes = std::array<uint8_t, 2 * max_raw + 2>;
size_t encode(uint64_t tag, const uint8_t *payload, size_t size, Bytes &wire);

struct Frame {
    uint64_t tag{};
    size_t size{};
    std::array<uint8_t, icd::max_packet> bytes{};
};

enum class Result { Waiting, Complete, Invalid };
class Reader {
  public:
    static constexpr uint32_t partial_limit_ms = 50;
    Result feed(uint8_t byte, uint64_t now, Frame &frame);
    bool expire(uint64_t now);
    void reset();

  private:
    bool finish(Frame &frame) const;
    std::array<uint8_t, max_raw> raw_{};
    size_t size_{};
    uint64_t started_{};
    bool aligned_{}, escaped_{};
};
} // namespace raven::comms::uart
