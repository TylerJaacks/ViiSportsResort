// SPDX-License-Identifier: GPL-3.0-or-later
//
// Wakeboarding's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_wakeboarding.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace mkw::vr {

// Wakeboarding (scene 12, WkbScene). WsrWkbPlayer_80589984 keeps it.
struct WkbRig {
    bool hasRigPose = false;
    int32_t state = -1;           // player element +0x18: 0 = not started, 1 = in the water, 3 = riding, 5 = finished
    detail::Vec3 lastEyePos{};
    detail::Vec3 bodyPos{};       // the rider's physics body, in the world
    // The view of the frame being drawn: the game draws, then steps the riders for the next frame, then presents.
    bool hasDrawn = false;
    detail::Vec3 drawnEye{};
    float drawnYaw = 0.0f;
    float bodyY = 0.0f;           // its height, smoothed
    float eyeUp = 4.5f;           // the eyes above it
    float heading = 0.0f;         // the boat's, smoothed
    float turn = 0.0f;            // the player's own turns (right stick)
    float yaw = 0.0f;
    float upm = 12.0f / 1.65f;
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    bool turnHeld = false;
    bool recenterHeld = false;
    // The handle in the player's hands, in the world.
    uint64_t handleFrame = 0u;
    detail::Vec3 handlePos{};
    detail::Vec3 handleRight{1.0f, 0.0f, 0.0f};
    // The upward flick of both hands (a trick jump).
    uint64_t handSample = 0u;
    std::array<float, 2> handY{};
    std::array<float, 2> handUp{};  // m/s, smoothed
    bool flickArmed = true;
    uint32_t flickFrames = 0u;
    // Jumps.
    bool airborne = false;
    float airSteer = 0.0f;        // 0 on the water .. 1 in the air
    uint32_t jumpFlags = 0u;
    uint32_t jumpLogs = 0u;
    uint32_t logs = 0u;
};
extern WkbRig g_wkb;
extern std::atomic<bool> g_wkbFirstPerson;

// With g_policy_mutex held.
bool WkbAnchorLocked(Mtx34& viewFromWorld, float& unitsPerMeter) noexcept;
// Whether a Mii head drawn at this place in the world is the rider's own.
bool WkbOwnHeadLocked(const detail::Vec3& world) noexcept;

}  // namespace mkw::vr
