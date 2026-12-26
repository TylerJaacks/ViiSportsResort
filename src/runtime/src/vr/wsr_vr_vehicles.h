// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rig of the vehicle sports (Power Cruising, Canoeing, planes, Cycling), as the shared view code in
// wsr_vr_policy.cpp sees it. The code is in wsr_vr_vehicles.cpp.

#pragma once

#include "vr/mkw_vr_first_person.h"
#include "vr/mkw_vr_policy.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace mkw::vr {

constexpr int32_t kSceneJetSki = 5, kSceneCanoe = 10, kScenePlane = 13, kSceneBike = 16;
constexpr bool IsVehScene(int32_t id) noexcept {
    return id == kSceneJetSki || id == kSceneCanoe || id == kScenePlane || id == kSceneBike;
}

struct VehRig {
    bool hasRigPose = false;
    uint64_t frame = 0u;           // guest frame of the last sample
    detail::Vec3 pos{};            // the vehicle in the world, and its axes
    detail::Vec3 right{1.0f, 0.0f, 0.0f}, up{0.0f, 1.0f, 0.0f}, ahead{0.0f, 0.0f, -1.0f};
    detail::Vec3 lastEyePos{};
    detail::Vec3 hip{};            // the own rider's hip bone, last drawn
    uint64_t hipFrame = 0u;
    uint32_t awayFrames = 0u;      // the rider is off the vehicle
    bool away = false;
    float bodyY = 0.0f;
    float risen = 0.0f;            // Power Cruising: how far the rider has stood up, smoothed
    float sideways = 0.0f;         // Cycling: the rider's distance from the body's middle, smoothed
    float heading = 0.0f;          // the vehicle's, smoothed
    float turn = 0.0f;             // the player's own turns (right stick)
    float yaw = 0.0f;
    float upm = 12.0f / 1.65f;
    float playerEyeM = 1.65f;
    bool hasPlayerEye = false;
    bool turnHeld = false;
    bool recenterHeld = false;
    uint32_t logs = 0u;
};
extern VehRig g_veh;
extern std::atomic<bool> g_vehFirstPerson;

// With g_policy_mutex held.
bool VehAnchorLocked(Mtx34& viewFromWorld, float& unitsPerMeter) noexcept;
bool VehOwnHeadLocked(const detail::Vec3& world) noexcept;

// The player elements of the scenes 5 and 13 (their steps are hooked), and the steering result of scene 5.
void VehNotePlayer(int32_t scene, uint32_t element) noexcept;
void VehJetSkiInput(uint32_t controller, uint32_t out) noexcept;
bool VehBikeMapOpen() noexcept;  // Cycling: the game shows its stage map
void VehSceneReset() noexcept;

}  // namespace mkw::vr
