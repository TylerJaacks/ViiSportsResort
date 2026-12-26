#pragma once

#include "gx/frame_interpolation.hpp"
#include "gfx/stereo_replay.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace aurora::stereo {

// Matrix products and inverses in double precision: a game camera can stand thousands of units from the
// world origin, where a float product already moves the scene visibly at headset scale.
using AffineD = std::array<std::array<double, 4>, 3>;

inline AffineD to_double(const Mat3x4<float>& matrix) noexcept {
  const Vec4<float>* rows[] = {&matrix.m0, &matrix.m1, &matrix.m2};
  AffineD out{};
  for (unsigned i = 0; i < 3; ++i)
    for (unsigned j = 0; j < 4; ++j) out[i][j] = (*rows[i])[j];
  return out;
}

inline Mat3x4<float> to_float(const AffineD& matrix) noexcept {
  Mat3x4<float> out{};
  Vec4<float>* rows[] = {&out.m0, &out.m1, &out.m2};
  for (unsigned i = 0; i < 3; ++i)
    for (unsigned j = 0; j < 4; ++j) (*rows[i])[j] = static_cast<float>(matrix[i][j]);
  return out;
}

inline AffineD multiply(const AffineD& a, const AffineD& b) noexcept {
  AffineD out{};
  for (unsigned i = 0; i < 3; ++i) {
    for (unsigned j = 0; j < 4; ++j)
      out[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
    out[i][3] += a[i][3];
  }
  return out;
}

// The matrix must be close to a rotation and a translation (inverse_rigid_view checks), so the
// determinant is near one.
inline AffineD inverse(const AffineD& m) noexcept {
  AffineD out{};
  const auto cofactor = [&m](unsigned r, unsigned c) noexcept {
    const unsigned r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
    return m[r1][c1] * m[r2][c2] - m[r1][c2] * m[r2][c1];
  };
  const double determinant = m[0][0] * cofactor(0, 0) + m[0][1] * cofactor(0, 1) + m[0][2] * cofactor(0, 2);
  for (unsigned i = 0; i < 3; ++i) {
    for (unsigned j = 0; j < 3; ++j) out[i][j] = cofactor(j, i) / determinant;
    out[i][3] = -(out[i][0] * m[0][3] + out[i][1] * m[1][3] + out[i][2] * m[2][3]);
  }
  return out;
}

// Accepts a view that is a rotation and a translation up to the game's rounding, and inverts it exactly.
// The Wii builds its views with an estimated reciprocal square root, so their axes can be 1e-4 off unit
// length. The transpose is then not the inverse: 2000 units from the origin it moved Golf's whole scene
// by centimetres, differently for each blend weight.
inline bool inverse_rigid_view(const Mat3x4<float>& view, Mat3x4<float>& inverse) noexcept {
  const Vec4<float>* rows[] = {&view.m0, &view.m1, &view.m2};
  for (unsigned i = 0; i < 3; ++i) {
    for (unsigned j = 0; j < 4; ++j) {
      // Hosts may build Aurora with finite-math-only.
      uint32_t bits;
      std::memcpy(&bits, reinterpret_cast<const uint8_t*>(rows[i]) + j * sizeof(float), sizeof(bits));
      if ((bits & 0x7f800000u) == 0x7f800000u) return false;
    }
    for (unsigned j = 0; j < 3; ++j) {
      float dot = 0;
      for (unsigned k = 0; k < 3; ++k) dot += (*rows[i])[k] * (*rows[j])[k];
      if (std::abs(dot - (i == j ? 1.f : 0.f)) > 0.002f) return false;
    }
  }
  const float determinant = view.m0[0] * (view.m1[1] * view.m2[2] - view.m1[2] * view.m2[1]) -
                            view.m0[1] * (view.m1[0] * view.m2[2] - view.m1[2] * view.m2[0]) +
                            view.m0[2] * (view.m1[0] * view.m2[1] - view.m1[1] * view.m2[0]);
  if (determinant < 0.99f) return false;
  inverse = to_float(stereo::inverse(to_double(view)));
  return true;
}

// Keep both object endpoints in the current recorded camera's coordinates.
// Sample the actual camera pose separately, so held vertices, unmatched draws
// and rejected object animations still follow smooth game-camera movement.
struct SceneCameraMotion {
  Mat3x4<float> currentFromPrevious{};
  Mat3x4<float> previousFromCurrent{};
  Mat3x4<float> worldFromCurrentScene{};
  Mat3x4<float> previousPose{}, currentPose{};
  Mat3x4<float> anchorFromScene{}; // The current frame's own anchor.
  bool active = false;

  bool prepare(const Mat3x4<float>& previousView, const Mat3x4<float>& currentView,
               const Mat3x4<float>& previousAnchor, const Mat3x4<float>& currentAnchor) noexcept {
    active = false;
    Mat3x4<float> previousCameraPose{}, sample{};
    if (!inverse_rigid_view(previousView, previousCameraPose) ||
        !inverse_rigid_view(currentView, worldFromCurrentScene) ||
        !gx::interpolate_transform(previousCameraPose, worldFromCurrentScene, 0.5f, sample) ||
        !inverse_rigid_view(gfx::stereo_replay::compose_affine(previousAnchor, previousView), previousPose) ||
        !inverse_rigid_view(gfx::stereo_replay::compose_affine(currentAnchor, currentView), currentPose) ||
        !gx::interpolate_transform(previousPose, currentPose, 0.5f, sample)) return false;
    const AffineD previous = to_double(previousView), current = to_double(currentView);
    currentFromPrevious = to_float(multiply(current, stereo::inverse(previous)));
    previousFromCurrent = to_float(multiply(previous, stereo::inverse(current)));
    anchorFromScene = currentAnchor;
    active = true;
    return true;
  }

  bool sample(float weight, Mat3x4<float>& anchorFromCurrentScene) const noexcept {
    Mat3x4<float> pose{};
    if (!active || !gx::interpolate_transform(previousPose, currentPose, weight, pose)) return false;
    // The eye's movement since the sampled pose, on top of the current anchor: a still eye gives exactly the
    // anchor that an image without blending uses, so nothing shifts between the two.
    const AffineD movement = multiply(stereo::inverse(to_double(pose)), to_double(currentPose));
    anchorFromCurrentScene = to_float(multiply(movement, to_double(anchorFromScene)));
    return true;
  }
};
} // namespace aurora::stereo
