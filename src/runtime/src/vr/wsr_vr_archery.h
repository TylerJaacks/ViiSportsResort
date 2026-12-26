// SPDX-License-Identifier: GPL-3.0-or-later
//
// Archery's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_archery.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <chrono>
#include <cstdint>

namespace mkw::vr {

struct ArcState {
    // The archer's Mii, from its drawn body model.
    bool hasAvatar = false;
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    float avatarScale = 1.0f;
    // World position of the archer's bow wrist, from the held arrow's update: tells the archer from other Miis.
    bool hasWrist = false;
    detail::Vec3 wristPos{};

    bool hasTargetYaw = false;
    float targetYaw = 0.0f;

    bool hasStance = false;
    detail::Vec3 stancePos{};
    float stanceYaw = 0.0f;
    detail::Vec3 stableRef{};
    float stableYawRef = 0.0f;
    uint64_t stableFrame = 0;
    std::chrono::steady_clock::time_point stableSince{};
    uint32_t avatarSerial = 0, stableSerial = 0, placedSerial = 0;

    bool hasPlayerEye = false;
    float playerEyeM = 1.65f;
    bool hasOriginRef = false;
    float originRefM = 1.65f;
    float eyeDropM = 0.0f;
    float upm = 7.3f;
    bool hasRigPose = false;
    detail::Vec3 lastEyePos{};

    // The bow and the arrow in the hands, in the world.
    bool poseValid = false;
    uint64_t poseFrame = 0;
    Mtx34 bowRoot{};              // the bow model's skl_root frame: +Z toward the target, +Y the upper limb
    detail::Vec3 bowX{1.0f, 0.0f, 0.0f};
    detail::Vec3 fwd{0.0f, 0.0f, -1.0f};
    detail::Vec3 nock{};          // the arrow's tail, on the string
    float bowScale = 1.0f;
    float drawM = 0.0f;           // how far the string is pulled back, metres

    // The held arrow, seen by its update (0x80550EC8).
    uint32_t heldArrow = 0u;
    uint64_t heldFrame = 0;

    bool stringHeld = false;      // the string hand has the string
    bool loosing = false;         // let go: the pose is kept until the game has shot the arrow
    std::chrono::steady_clock::time_point loosedAt{};
    bool zDropped = false;
    bool launched = false;        // the game has shot it: the bow follows the hands again
    std::chrono::steady_clock::time_point zDroppedAt{};
    int32_t loggedSeqState = -1;

    // The shot sequence's frame counter: it stands still while the game is paused.
    uint32_t seqTick = 0u;
    uint64_t seqTickFrame = 0;
    bool seqRunning = false;

    bool autoA = false;           // A held for the player, and since when it is held or let go
    uint64_t autoAFrame = 0;

    // Aim steadying, and the last moments of the aim: a shot uses the aim from just before the fingers opened.
    bool aimValid = false;
    std::chrono::steady_clock::time_point aimAt{};
    struct Aim {
        std::chrono::steady_clock::time_point at{};
        Mtx34 root{};
        detail::Vec3 x{}, fwd{}, nock{};
        float drawM = 0.0f;
    };
    Aim aims[32]{};
    uint32_t aimCount = 0u;  // since the string was taken
    Aim shot{};              // the last shot, for its replay
    bool shotValid = false;

    char seenNames[60][48]{};
    uint32_t seenCount = 0u;
};
extern ArcState g_arc;  // guarded by g_policy_mutex

void ArcObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;
// Stands the player at the archer's place, facing the target. False until there is a stance.
bool ArcAnchorLocked(Mtx34& viewFromWorld, float& unitsPerMeter) noexcept;
// The ring that shows where the arrow points.
void ArcPublishAimRingLocked(bool immersive) noexcept;

}  // namespace mkw::vr
