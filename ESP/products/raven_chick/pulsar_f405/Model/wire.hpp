#pragma once
#include "Bootstrap/node.hpp"
#include <algorithm>
#include <deque>
#include <stdexcept>

namespace raven::pulsar::model {
inline void require(bool ok, const char *reason) {
    if (!ok)
        throw std::runtime_error(reason);
}

struct Wire final : Uart {
    std::deque<uint8_t> to_node, to_mc;
    uint64_t now{};
    size_t chunk{11}; // Deliberate fragmentation. No real-time claim.
    bool fault{};
    Write write_result{Write::Accepted};

    comms::Clock clock() {
        return {[](void *ctx) { return static_cast<Wire *>(ctx)->now; }, this};
    }

    bool read(uint8_t *out, size_t capacity, size_t &count) override {
        count = std::min({chunk, capacity, to_node.size()});
        for (size_t i = 0; i < count; ++i) {
            out[i] = to_node.front();
            to_node.pop_front();
        }
        return !fault;
    }
    Write write(const uint8_t *data, size_t count) override {
        if (write_result == Write::Accepted)
            to_mc.insert(to_mc.end(), data, data + count);
        return write_result;
    }
    void discard() override {
        to_node.clear();
        to_mc.clear();
        fault = false;
    }

    void inject(uint64_t tag, const uint8_t *payload, size_t size) {
        comms::uart::Bytes bytes;
        const auto n = comms::uart::encode(tag, payload, size, bytes);
        require(n > 0, "framing rejected the fixture");
        to_node.insert(to_node.end(), bytes.begin(), bytes.begin() + n);
    }
};
} // namespace raven::pulsar::model
