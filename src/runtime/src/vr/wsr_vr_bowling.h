// SPDX-License-Identifier: GPL-3.0-or-later
//
// Bowling's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_bowling.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace mkw::vr {

// Bowling (scene 9) first-person approach stance. Guarded by g_policy_mutex.
// The world is life-size (10 u/m, disc assets, NOTES "Phase 3 · Bowling"). The player's lane is
// centred on x = 0 and runs toward -Z (run base_1797482211: the player's ball rolled from z ~ +18 at
// address, released around z = 0..9, to the pit at z = -197.9 with x within +-7; neighbour-lane balls
// at x = +-17, +-33, +-49). The bowler = a WS2_ava* root ScnMdl on that lane (|x| < 10).
struct BowlRig {
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    uint64_t avatarFrame = 0u;
    bool hasAvatar = false;
    uint32_t ballMdl = 0u;
    detail::Vec3 ballPos{};
    detail::Vec3 ballPrev{};
    uint64_t ballFrame = 0u;
    bool ballRolling = false;  // the player's-lane ball is down-lane of z = +10 and moving
    std::chrono::steady_clock::time_point ballMovedAt{};
    // Locked stance: the eye stays here whatever the game camera does (cuts to the pins, replays).
    bool hasStance = false;
    detail::Vec3 stableRef{};
    std::chrono::steady_clock::time_point stableSince{};
    detail::Vec3 stancePos{};
    detail::Vec3 lastEyePos{};
    bool hasRigPose = false;
    // Real eye height (STAGE floor), as Golf: first plausible reading, then only re-latch differences.
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    float originRefM = 0.0f;
    bool hasOriginRef = false;
    float eyeDropM = 0.0f;
    float upm = 10.0f;
};
extern BowlRig g_bowl;
extern std::atomic<bool> g_bowlFirstPerson;
extern std::atomic<float> g_bowlWideHalf;
extern std::atomic<float> g_bowlLineAngle;

// Called from the model posture observer, for every model of scene 9.
void BowlingPostureCensus(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;
void BowlObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;
void BowlDriveBall(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;

// Called every frame with g_policy_mutex held.
void BowlThrowSampleLocked() noexcept;
void BowlPublishHallWallsLocked(bool immersive) noexcept;

}  // namespace mkw::vr
