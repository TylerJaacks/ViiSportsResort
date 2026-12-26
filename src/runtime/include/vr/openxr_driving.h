// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The tracked hands and head in first person.
//
// The OpenXR pacing thread locates the controllers and the headset in the
// seated frame and publishes one DrivingSnapshot per XR frame. The guest thread
// reads the latest one to drive each sport, and the pacing thread hands the
// same state to Aurora's cockpit overlay, which draws the hands. Nothing in
// this header depends on OpenXR, so the rules below are tested headlessly
// (tests/vr_seat_frame_tests.cpp).
//
// The seated frame is the application space re-based on the immersive head
// position and turned by the lean-back angle, in metres: +X right, +Y up, -Z
// forward. It is the frame the first-person anchor places the sport in, so
// hands and eye transforms meet there.

#include "vr/openxr_hand_tracking.h"
#include "vr/openxr_wii_remote.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace mkw::vr {

// One tracked hand in the seated frame.
struct DrivingHand {
    bool tracked = false;
    float squeeze = 0.0f;
    // Row-major 3x4 from the controller's grip space into the seated frame.
    std::array<float, 12> seat_from_grip{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    // Tracked hands ([vr] hand_tracking, openxr_hand_tracking.h). The joints
    // themselves stay with OpenXRInput::HandJoints(), on the pacing thread;
    // this says whether the cockpit draws the hand from them, and carries what
    // the settings panel reads out: where they came from, whether the hand is
    // bare (camera-tracked, no controller), how closed it is and whether it
    // pinches.
    bool joints_valid = false;
    bool bare = false;
    hand_tracking::Source source = hand_tracking::Source::None;
    float grasp = 0.0f;
    bool pinch = false;
    // seat_from_grip is a located controller grip this frame, whether or not
    // the overlay draws the hand.
    // A bare hand with joints has its palm there in the grip's axes
    // (hand_tracking::GripFromPalm); a hand-driven hand without them has none.
    bool grip_valid = false;
    // Row-major 3x4 from the controller's aim space into the seated frame.
    std::array<float, 12> seat_from_aim{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    bool aim_valid = false;
};

struct DrivingSnapshot {
    // When the pacing thread published it (steady clock, ns), so the guest can
    // tell a fresh pose from one left over after the cockpit stopped updating.
    uint64_t published_ns = 0;
    // The XrTime the hand and head poses were located for (0 = none). Speeds must divide by differences of this,
    // not of published_ns, which jitters with the XR thread.
    uint64_t sample_ns = 0;
    // FirstPersonAnchor::vehicle_identity the poses were mapped for.
    uint64_t vehicle_identity = 0;
    // The headset in the seated frame.
    bool head_tracked = false;
    std::array<float, 12> seat_from_head{1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f};
    // The headset's height above the floor in metres (OpenXR STAGE space), when the runtime has one.
    bool head_floor_valid = false;
    float head_floor_height = 0.0f;
    // The first-person cockpit is engaged and the controllers are mapped into it.
    bool cockpit_active = false;
    std::array<DrivingHand, 2> hands{};
};

// Pacing thread publishes; any thread reads the latest. A default snapshot
// is returned before the first publication.
void OpenXRPublishDriving(const DrivingSnapshot& snapshot) noexcept;
DrivingSnapshot OpenXRReadDriving() noexcept;

namespace driving {

inline bool IsFinite(float value) noexcept {
    // Bit test: the runtime may be built with -ffast-math.
    uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    return (bits & 0x7F800000u) != 0x7F800000u;
}

// Where the seated frame is: the immersive head position in the application
// space, turned about +X by the lean-back angle.
struct SeatFrame {
    bool valid = false;
    std::array<float, 3> base{};
    float lean_back_radians = 0.0f;
};

// A pose in the application space (position, then a unit quaternion x, y, z, w)
// as a row-major 3x4 in the seated frame: R_lean^T * (p - base) for the
// position and R_lean^T * R for the orientation. The inverse of how the eye
// transforms place the seated frame (world = base + R_lean * seat).
inline std::array<float, 12> SeatFromApp(const SeatFrame& seat, const std::array<float, 3>& position,
                                         const std::array<float, 4>& orientation) noexcept {
    float x = orientation[0], y = orientation[1], z = orientation[2], w = orientation[3];
    const float length = std::sqrt(x * x + y * y + z * z + w * w);
    if (IsFinite(length) && length > 1e-6f) {
        x /= length;
        y /= length;
        z /= length;
        w /= length;
    } else {
        x = y = z = 0.0f;
        w = 1.0f;
    }
    const float r[9]{1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w),
                     2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                     2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y)};
    const float c = std::cos(seat.lean_back_radians), s = std::sin(seat.lean_back_radians);
    // R_lean about +X is rows (1,0,0), (0,c,-s), (0,s,c); its transpose applied to v:
    const auto unlean = [c, s](float vx, float vy, float vz) {
        return std::array<float, 3>{vx, c * vy + s * vz, -s * vy + c * vz};
    };
    std::array<float, 12> out{};
    for (int col = 0; col < 3; ++col) {
        const auto column = unlean(r[col], r[3 + col], r[6 + col]);
        out[col] = column[0];
        out[4 + col] = column[1];
        out[8 + col] = column[2];
    }
    const auto p = unlean(position[0] - seat.base[0], position[1] - seat.base[1], position[2] - seat.base[2]);
    out[3] = p[0];
    out[7] = p[1];
    out[11] = p[2];
    return out;
}

} // namespace driving

} // namespace mkw::vr
