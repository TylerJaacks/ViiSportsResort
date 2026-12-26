// SPDX-License-Identifier: GPL-3.0-or-later
//
// Skydiving's rig, as the shared view code in wsr_vr_policy.cpp sees it. The code is in wsr_vr_skydiving.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <atomic>
#include <cstdint>

namespace mkw::vr {

// Skydiving (scene 17, OmkScene): the first-boot opening and Air Sports' skydive. WsrOmkFlow_801d7b7c keeps it.
struct OmkRig {
    int32_t phase = -1;  // flow object +0x30: 0 = in the plane, 1 = falling, 2 = photos
    uint64_t frame = 0u;  // guest frame of the last flow step
    bool hasRigPose = false;
    detail::Vec3 lastEyePos{};
    uint32_t ownBody = 0u;  // the player's Mii: ScnMdl and RFL character model
    uint32_t ownHead = 0u;
    float yaw = 0.0f;
    float upm = 12.0f / 1.65f;
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    bool turnHeld = false;
    bool recenterHeld = false;
    uint32_t hidden[4]{};  // the player's own models, hidden in first person
    detail::Vec3 up{0.0f, 1.0f, 0.0f};  // the falling Mii's head direction, smoothed
    // Steering: the controller's lean (its up axis in the world, from the neutral pose) and the drift it asks for.
    uint32_t fallFrames = 0u;
    bool neutralWanted = false;
    float neutralPitch = 0.0f, neutralRoll = 0.0f;
    float lean[3]{0.0f, 1.0f, 0.0f};
    uint64_t leanFrame = 0u;
    bool steering = false;
    float vx = 0.0f, vz = 0.0f;  // u per substep
    uint32_t steerLogs = 0u;
};
extern OmkRig g_omk;
extern std::atomic<bool> g_omkFirstPerson;

// With g_policy_mutex held: the rig is posed and the scene's flow still runs.
bool OmkRigFreshLocked() noexcept;

// Called from the model posture observer, for every model of scene 17.
void OmkObservePosture(uint32_t scnMdlAddr, uint32_t resMdl) noexcept;
bool OmkHideHead(uint32_t charModelAddr) noexcept;

}  // namespace mkw::vr
