#pragma once
#include "State/bench.hpp"
#include "raven_core/service.hpp"

namespace raven::pulsar {
// In-process bench contracts only. No ICD type, GPIO or ESC binding.
constexpr uint16_t point_id = 0x410, release_id = 0x411;
struct Gesture {
    uint32_t verification{}, id{};
};
struct Point {
    Gesture gesture{};
    uint32_t sequence{};
    uint64_t captured_ms{}; // local monotonic time in the simulator
    int16_t x{}, y{};
};

// Typed admission for the local producer. The cursors protect pending Inbox
// replacements. Only PreviewService can change the displayed state.
class PreviewInput final {
  public:
    PreviewInput(const BenchState &bench, const runtime::Dispatcher &bus, uint8_t endpoint)
        : bench_(bench), bus_(bus), target_(runtime::destination(endpoint)) {}
    bool sample(const Point &point, uint64_t now);
    bool release(Gesture gesture);

  private:
    const BenchState &bench_;
    const runtime::Dispatcher &bus_;
    const runtime::DestinationMask target_;
    Mutex mutex_;
    Point last_{};
    Gesture released_{};
};

struct Preview {
    std::array<uint16_t, 4> lights{}; // NW, NE, SE, SW. No motor numbering.
    Gesture gesture{};
    uint32_t sequence{};
    uint64_t expires{};
};
class PreviewState {
  public:
    Preview read() const {
        std::lock_guard<Mutex> lock(mutex_);
        return value_;
    }

  private:
    friend class PreviewService;
    void publish(Preview value) {
        std::lock_guard<Mutex> lock(mutex_);
        value_ = value;
    }
    mutable Mutex mutex_;
    Preview value_{};
};

class PreviewService final : public runtime::Service {
  public:
    static constexpr uint32_t lifetime_ms = 200;
    PreviewService(const BenchState &bench, PreviewState &state);
    void on_tick(uint64_t now) override;
    void on_message(const runtime::Message &message, uint64_t now) override;

  private:
    BenchSnapshot synchronize(uint64_t now);
    void end(uint32_t id);
    const BenchState &bench_;
    PreviewState &state_;
    uint32_t verification_{}, closed_{};
};
} // namespace raven::pulsar
