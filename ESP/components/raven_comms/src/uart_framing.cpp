#include "raven_comms/uart_framing.hpp"
#include <algorithm>

namespace raven::comms::uart {
namespace {
constexpr uint8_t flag = 0x7e, escape = 0x7d, mask = 0x20;

// CRC-16/CCITT-FALSE: link error detection, no authentication.
uint16_t update(uint16_t crc, uint8_t byte) {
    crc ^= uint16_t(byte) << 8;
    for (int i = 0; i < 8; ++i)
        crc = uint16_t((crc << 1) ^ ((crc & 0x8000) ? 0x1021 : 0));
    return crc;
}
} // namespace

size_t encode(uint64_t tag, const uint8_t *payload, size_t size, Bytes &wire) {
    if (!tag || size > icd::max_packet || (!payload && size))
        return 0;
    size_t n = 0;
    auto stuff = [&](uint8_t b) {
        if (b == flag || b == escape) {
            wire[n++] = escape;
            b ^= mask;
        }
        wire[n++] = b;
    };
    uint16_t crc = 0xffff;
    auto append = [&](uint8_t b) {
        stuff(b);
        crc = update(crc, b);
    };
    wire[n++] = flag;
    for (int shift = 56; shift >= 0; shift -= 8)
        append(uint8_t(tag >> shift));
    for (size_t i = 0; i < size; ++i)
        append(payload[i]);
    stuff(uint8_t(crc >> 8));
    stuff(uint8_t(crc));
    wire[n++] = flag;
    return n;
}

void Reader::reset() {
    size_ = 0;
    aligned_ = escaped_ = false;
}

bool Reader::expire(uint64_t now) {
    if ((!size_ && !escaped_) || now - started_ < partial_limit_ms)
        return false;
    reset();
    return true;
}

Result Reader::feed(uint8_t byte, uint64_t now, Frame &frame) {
    const bool timed_out = expire(now);
    if (byte == flag) {
        Result result = timed_out ? Result::Invalid : Result::Waiting;
        if (size_ || escaped_)
            result = !escaped_ && finish(frame) ? Result::Complete : Result::Invalid;
        reset();
        aligned_ = true;
        return result;
    }
    if (!aligned_)
        return timed_out ? Result::Invalid : Result::Waiting;
    if (!size_ && !escaped_)
        started_ = now;
    if (escaped_) {
        byte ^= mask;
        if (byte != flag && byte != escape) {
            reset();
            return Result::Invalid;
        }
        escaped_ = false;
    } else if (byte == escape) {
        escaped_ = true;
        return Result::Waiting;
    }
    if (size_ == raw_.size()) {
        reset();
        return Result::Invalid;
    }
    raw_[size_++] = byte;
    return Result::Waiting;
}

bool Reader::finish(Frame &frame) const {
    if (size_ < tag_bytes + crc_bytes)
        return false;
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < size_; ++i)
        crc = update(crc, raw_[i]);
    if (crc)
        return false;
    uint64_t tag = 0;
    for (size_t i = 0; i < tag_bytes; ++i)
        tag = (tag << 8) | raw_[i];
    if (!tag)
        return false;
    frame.tag = tag;
    frame.size = size_ - tag_bytes - crc_bytes;
    std::copy_n(raw_.data() + tag_bytes, frame.size, frame.bytes.data());
    return true;
}
} // namespace raven::comms::uart
