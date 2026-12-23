#include "Services/preview.hpp"
#include <cassert>

namespace raven::pulsar {
namespace {
bool verified(Gesture gesture, const BenchSnapshot &bench) {
    return bench.mode == Mode::Verified && gesture.verification == bench.request && gesture.id;
}

bool valid(const Point &point, const BenchSnapshot &bench, uint64_t now) {
    return verified(point.gesture, bench) && point.sequence && point.captured_ms >= bench.verified_at &&
           point.captured_ms <= now && point.x >= -1000 && point.x <= 1000 && point.y >= -1000 &&
           point.y <= 1000;
}

bool expired(const Point &point, uint64_t now) {
    return now - point.captured_ms >= PreviewService::lifetime_ms;
}
} // namespace

bool PreviewInput::sample(const Point &point, uint64_t now) {
    std::lock_guard<Mutex> lock(mutex_);
    const auto bench = bench_.read();
    if (!valid(point, bench, now) || expired(point, now) ||
        (released_.verification == bench.request && point.gesture.id <= released_.id))
        return false;
    // Latest may already hold a newer point than the one visible in PreviewState.
    if (last_.gesture.verification == bench.request) {
        if (point.gesture.id < last_.gesture.id || point.captured_ms < last_.captured_ms)
            return false;
        if (point.gesture.id == last_.gesture.id && (point.sequence <= last_.sequence || expired(last_, now)))
            return false;
    }
    if (!bus_.deliver(target_, runtime::Message::make(point_id, point.sequence, point)).complete())
        return false;
    last_ = point;
    return true;
}

bool PreviewInput::release(Gesture gesture) {
    std::lock_guard<Mutex> lock(mutex_);
    if (!verified(gesture, bench_.read()) ||
        (released_.verification == gesture.verification && gesture.id <= released_.id))
        return false;
    if (!bus_.deliver(target_, runtime::Message::make(release_id, gesture.id, gesture)).complete())
        return false;
    released_ = gesture;
    return true;
}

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

BenchSnapshot PreviewService::synchronize(uint64_t now) {
    const auto bench = bench_.read();
    const uint32_t current = bench.mode == Mode::Verified ? bench.request : 0;
    if (current != verification_) {
        verification_ = current;
        closed_ = 0;
        state_.publish({});
    }
    const auto value = state_.read();
    if (value.gesture.id && now >= value.expires)
        end(value.gesture.id);
    return bench;
}

void PreviewService::on_message(const runtime::Message &message, uint64_t now) {
    const auto bench = synchronize(now);
    if (!verification_)
        return;
    if (message.id == release_id) {
        Gesture release{};
        if (message.read(release) && verified(release, bench))
            end(release.id);
        return;
    }
    Point point{};
    if (message.id != point_id || !message.read(point) || !valid(point, bench, now) ||
        point.gesture.id <= closed_)
        return;
    const auto previous = state_.read();
    if (point.gesture.id < previous.gesture.id ||
        (point.gesture.id == previous.gesture.id && point.sequence <= previous.sequence))
        return;
    if (expired(point, now)) {
        // A first point can expire in the Inbox before it is ever published.
        end(point.gesture.id);
        return;
    }
    // Demonstration only. The two adjacent quadrants share an axis-aligned point.
    const auto light = [](int value) { return uint16_t(value > 0 ? value / 2 : 0); };
    const int x = point.x, y = point.y;
    state_.publish({{light(y - x), light(y + x), light(x - y), light(-x - y)},
                    point.gesture,
                    point.sequence,
                    point.captured_ms + lifetime_ms});
}
} // namespace raven::pulsar
