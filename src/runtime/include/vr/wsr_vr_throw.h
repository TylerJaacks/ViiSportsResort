#pragma once

// Hand speed of a throw from the tracked poses before the release. Standalone, so it can be tested without the runtime.

#include <cmath>
#include <cstdint>

namespace mkw::vr::throwing {

struct Sample {
    float pos[3]{};    // any fixed frame, metres
    float yaw = 0.0f;  // heading of the held object, radians
    uint64_t ns = 0u;  // DrivingSnapshot::sample_ns: the time the pose was located for
};

struct Swing {
    bool valid = false;
    float vel[3]{};        // m/s
    float yawRate = 0.0f;  // rad/s
    uint32_t end = 0u;     // sample at the end of the measured stretch
    float spanMs = 0.0f;
};

// The fastest stretch of the swing in the last 140 ms (samples newest first). Each speed is the movement over at least
// 40 ms of pose time, not one pose step: a guest tick can repeat or skip poses, so single steps read too low or too high,
// and taking the highest of them made equal swings throw differently. Stretches going forward (fwd, horizontal and unit
// length) win over the wind-up. The heading rate covers 80 ms, as only its sign is used.
inline Swing MeasureSwing(const Sample* s, uint32_t count, const float fwd[3]) noexcept {
    constexpr uint64_t kWindowNs = 140'000'000u, kSpanNs = 40'000'000u, kMaxSpanNs = 90'000'000u;
    constexpr uint64_t kMinSpanNs = 15'000'000u, kYawSpanNs = 80'000'000u;
    constexpr float kMinForwardMps = 0.4f, kMaxMps = 25.0f;
    Swing best{};
    float bestScore = 0.0f;
    bool bestForward = false;
    for (uint32_t i = 0u; i + 1u < count && s[0].ns - s[i].ns <= kWindowNs; ++i) {
        uint32_t j = i + 1u;
        while (j + 1u < count && s[i].ns - s[j].ns < kSpanNs) {
            ++j;
        }
        const uint64_t span = s[i].ns - s[j].ns;
        // A shorter stretch only counts when the grip closed too recently for a full one.
        if (span > kMaxSpanNs || span < kMinSpanNs || (span < kSpanNs && best.valid)) {
            continue;
        }
        const float dt = static_cast<float>(span) * 1.0e-9f;
        const float v[3] = {(s[i].pos[0] - s[j].pos[0]) / dt, (s[i].pos[1] - s[j].pos[1]) / dt,
                            (s[i].pos[2] - s[j].pos[2]) / dt};
        const float speed = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
        if (!(speed <= kMaxMps)) {
            continue;  // tracking jump
        }
        const float ahead = v[0] * fwd[0] + v[2] * fwd[2];
        const bool forward = ahead >= kMinForwardMps;
        const float score = forward ? ahead : speed;
        if (best.valid && (bestForward != forward ? bestForward : score <= bestScore)) {
            continue;
        }
        bestScore = score;
        bestForward = forward;
        best = {true, {v[0], v[1], v[2]}, 0.0f, i, static_cast<float>(span) * 1.0e-6f};
    }
    if (best.valid) {
        float turn = 0.0f;
        uint32_t k = best.end;
        while (k + 1u < count && s[best.end].ns - s[k].ns < kYawSpanNs) {
            turn += std::remainder(s[k].yaw - s[k + 1u].yaw, 6.28318531f);
            ++k;
        }
        best.yawRate = turn / (static_cast<float>(s[best.end].ns - s[k].ns) * 1.0e-9f);
    }
    return best;
}

}  // namespace mkw::vr::throwing
