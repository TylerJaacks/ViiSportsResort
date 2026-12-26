// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Which camera an immersive sport shows in VR.

#include <cstdint>

namespace mkw::vr {

enum class CameraMode : uint8_t {
    // The game's own camera.
    Game,
    // The player's own view.
    FirstPerson,
};

inline CameraMode NextCameraMode(CameraMode mode) noexcept {
    return mode == CameraMode::FirstPerson ? CameraMode::Game : CameraMode::FirstPerson;
}

} // namespace mkw::vr
