#include "Services/preview.hpp"
#include <cassert>

namespace raven::pulsar {
PreviewService::PreviewService(const BenchState &bench, PreviewState &state) : bench_(bench), state_(state) {
    const bool ok = inbox.subscribe(point_id, sizeof(Point), runtime::Policy::Latest) &&
                    inbox.subscribe(release_id, sizeof(Gesture), runtime::Policy::Critical);
    assert(ok);
    (void)ok;
}

void PreviewService::end(uint32_t id) {
    if (id > closed_)
        closed_ = id;
    if (state_.read().gesture.id <= closed_)
        state_.publish({});
}

void PreviewService::on_tick(uint64_t now) {
    synchronize(now);
}

void PreviewService::synchronize(uint64_t now) {
    const auto bench = bench_.read();
    const uint32_t current = bench.mode == Mode::Verified ? bench.request : 0;
    if (current != verification_) {
        verification_ = current;
        verified_since_ = now;
        closed_ = 0;
        state_.publish({});
    }
    const auto value = state_.read();
    if (value.gesture.id && now >= value.expires)
        end(value.gesture.id);
}

void PreviewService::on_message(const runtime::Message &message, uint64_t now) {
    synchronize(now);
    if (!verification_)
        return;
    if (message.id == release_id) {
        Gesture release{};
        if (message.read(release) && release.verification == verification_ && release.id)
            end(release.id);
        return;
    }
    Point point{};
    if (message.id != point_id || !message.read(point) || point.gesture.verification != verification_ ||
        point.gesture.id <= closed_ || !point.sequence || point.captured_ms < verified_since_ ||
        point.captured_ms > now || now - point.captured_ms >= lifetime_ms || point.x < -1000 ||
        point.x > 1000 || point.y < -1000 || point.y > 1000)
        return;
    const auto previous = state_.read();
    if (point.gesture.id < previous.gesture.id ||
        (point.gesture.id == previous.gesture.id && point.sequence <= previous.sequence))
        return;
    // Demonstration only. The two adjacent quadrants share an axis-aligned point.
    const auto light = [](int value) { return uint16_t(value > 0 ? value / 2 : 0); };
    const int x = point.x, y = point.y;
    state_.publish({{light(y - x), light(y + x), light(x - y), light(-x - y)},
                    point.gesture,
                    point.sequence,
                    point.captured_ms + lifetime_ms});
}
} // namespace raven::pulsar
