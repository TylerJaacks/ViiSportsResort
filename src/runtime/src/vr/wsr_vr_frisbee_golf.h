// SPDX-License-Identifier: GPL-3.0-or-later
//
// Frisbee Golf's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_frisbee_golf.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"
#include "wsr_vr_frisbee_dog.h"

#include <chrono>
#include <cstdint>

namespace mkw::vr {

struct DglState {
    bool hasAvatar = false;
    uint32_t avatarMdl = 0u;
    detail::Vec3 avatarPos{};
    detail::Vec3 avatarFwd{0.0f, 0.0f, 1.0f};
    float avatarScale = 1.0f;

    bool hasStance = false;
    detail::Vec3 stancePos{};
    float stanceYaw = 0.0f;
    float aimYaw = 0.0f;
    bool inFlight = false;
    detail::Vec3 stableRef{};
    float stableYawRef = 0.0f;
    uint64_t stableFrame = 0;
    // g_blinkSceneSerial of the scene the Mii was last seen in, stood still in, and the player was placed in.
    uint32_t avatarSerial = 0, stableSerial = 0, placedSerial = 0;
    // World velocity of the last throw, for the shot window's placement.
    detail::Vec3 flightDir{0.0f, 0.0f, 0.0f};
    uint32_t flightDisk = 0u;  // TEMP dgl-camtrace: the thrown DglDisk
    std::chrono::steady_clock::time_point stableSince{};

    struct GroundCorridor {
        static constexpr int kSamples = 29;
        static constexpr float kS0 = 1.0f;
        static constexpr float kStepM = 0.5f;
        static constexpr float kHalfAngleRad = 0.34906585f;  // 20 deg
        bool valid = false;
        detail::Vec3 origin{};
        float aimYaw = 0.0f;
        float upm = 10.0f;
        float leftY[kSamples]{};
        float rightY[kSamples]{};
    };
    GroundCorridor groundCache{};

    bool hasPlayerEye = false;
    float playerEyeM = 1.65f;
    bool hasOriginRef = false;
    float originRefM = 1.65f;
    float eyeDropM = 0.0f;
    float upm = 10.0f;

    bool hasRigPose = false;
    detail::Vec3 lastEyePos{};

    bool diskHeld = false;
    uint64_t diskHeldFrame = 0u;
    Mtx34 handDiscWorld{};
    FldRig::HandSample handHist[12]{};
    uint32_t handHistCount = 0u;
    detail::Vec3 handVelWorld{};
    float handYawPrev = 0.0f;
    bool hasHandYawPrev = false;
    float handYawRate = 0.0f;
    bool prevGripHeld = false;
    bool releasePending = false;
    uint32_t releaseFramesLeft = 0u;
    detail::Vec3 releasePos{};
    detail::Vec3 releaseVel{};
    Mtx34 releaseBasis{};
    float releaseSpinY = 1.0f;
    float releaseSwingMps = 0.0f;

    char seenNames[60][48]{};
    uint32_t seenCount = 0u;
};
extern DglState g_dgl;  // guarded by g_policy_mutex

void DglUpdateGroundProfile() noexcept;
void DglPublishAimCorridorLocked(bool immersive) noexcept;
void DglPublishHudYawLocked() noexcept;
void DglObservePosture(uint32_t scnMdlAddr, uint32_t resMdl, uint32_t parentMtxAddr) noexcept;

}  // namespace mkw::vr
