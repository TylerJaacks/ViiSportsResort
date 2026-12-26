// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frisbee Dog's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_frisbee_dog.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"
#include "vr/openxr_driving.h"
#include "vr/wsr_vr_throw.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>

namespace mkw::vr {

// Frisbee Dog (scene 7, FldScene): Mii-anchored VR stance + TEMP census/disc tracking.
struct FldRig {
    bool hasAvatar = false;
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    detail::Vec3 avatarFwd{0.0f, 0.0f, -1.0f};
    float avatarScale = 1.0f;

    bool hasStance = false;
    detail::Vec3 stancePos{};
    float stanceYaw = 0.0f;
    detail::Vec3 stableRef{};
    std::chrono::steady_clock::time_point stableSince{};

    bool hasPlayerEye = false;
    float playerEyeM = 1.65f;
    bool hasOriginRef = false;
    float originRefM = 0.0f;
    float eyeDropM = 0.0f;
    float upm = 10.0f;

    bool hasRigPose = false;
    detail::Vec3 lastEyePos{};

    bool hasDisc = false;
    uint32_t discMdl = 0u;
    detail::Vec3 discPos{};

    bool diskHeld = false;
    uint64_t diskHeldFrame = 0u;
    Mtx34 handDiscWorld{};
    struct HandSample {
        detail::Vec3 pos{};
        detail::Vec3 vel{};  // guest u/s
        Mtx34 basis{};
        float yawRate = 0.0f;  // rad/s
        std::chrono::steady_clock::time_point time{};
    };
    // Hand poses for the release, newest first: metres from the eye along the world axes, and the disc's basis then.
    static constexpr uint32_t kThrowHist = 24u;
    throwing::Sample throwHist[kThrowHist]{};
    Mtx34 throwBasis[kThrowHist]{};
    uint32_t throwHistCount = 0u;
    bool prevGripHeld = false;
    bool releasePending = false;
    uint64_t releaseFrame = 0u;
    detail::Vec3 releasePos{};
    detail::Vec3 releaseVel{};
    Mtx34 releaseBasis{};
    float releaseSpinY = 0.0f;
    float releaseSwingMps = 0.0f;
    uint32_t flightTraceThrows = 0u;
    uint32_t flightTraceTicks = 0u;

    bool hasDog = false;
    detail::Vec3 dogPos{};
    detail::Vec3 pickupTargetPos{};
    bool waitingPickup = false;
    bool handNearDog = false;
    uint64_t waitingPickupFrame = 0u;
    // FldPlayer State 2 (waiting for the pick-up) as the game runs it; the disc's held tick runs in it too.
    uint64_t state2Frame = 0u;
    uint32_t state2Ticks = 0u;
    uint64_t aimFrame = 0u;  // FldPlayer State 3 (Aim) ran: the disc is in the player's hand

    uint32_t seenCount = 0u;
    char seenNames[64][48]{};
};
extern FldRig g_fld;  // guarded by g_policy_mutex
extern std::atomic<bool> g_fldBlockPickupB;
extern std::atomic<bool> g_fldForceCenterPtr;
extern std::atomic<int> g_fldHidePointer;
extern std::atomic<bool> g_fldMenuPointer;

void FldPublishDogCalloutLocked(bool immersive) noexcept;
void FldObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;

// The pose of a disc held in the right hand; Frisbee Golf uses it too.
bool FldComputeHandDiscWorld(const DrivingSnapshot& driving, const detail::Vec3& eyePos, float yaw, float upm,
                             Mtx34& outDiscWorld, detail::Vec3* outHandPos = nullptr) noexcept;

}  // namespace mkw::vr
