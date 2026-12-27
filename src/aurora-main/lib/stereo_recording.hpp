#pragma once

#include <aurora/math.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

// The desktop picture of recording mode (aurora_set_stereo_recording): a level 16:9 camera placed at the eye, looking
// into the finished eye image. The arithmetic only; stereo_recording.cpp draws it.
namespace aurora::stereo_recording {

inline constexpr uint32_t kWidth = 1920;
inline constexpr uint32_t kHeight = 1080;
inline constexpr float kAspect = 16.f / 9.f;
// How much of the eye's width a steadied picture keeps. The rest is what it can move in.
inline constexpr float kSteadyZoom = 0.85f;
inline constexpr float kSteadySeconds = 0.35f;

struct Quat {
  float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
};
using Mat3 = std::array<float, 9>; // by rows

// A part of the picture plane one unit ahead of a camera, in tangents: +x right, +y up.
struct Rect {
  float centerX = 0.f, centerY = 0.f, halfWidth = 0.f, halfHeight = 0.f;
};

// What a projection by rows, with clip w = -z, shows.
inline Rect eye_rect(const Mat4x4<float>& projection) noexcept {
  const float a = projection.m0[0], c = projection.m0[2], d = projection.m1[1], e = projection.m1[2];
  if (!(a > 0.f) || !(d > 0.f)) {
    return {};
  }
  return {c / a, e / d, 1.f / a, 1.f / d};
}

// The 16:9 part of the eye's picture that is shown. height: 0 straight ahead, 1 as high as it goes, -1 as low.
inline Rect picture_rect(const Rect& eye, float height, bool steady) noexcept {
  Rect out;
  out.halfWidth = std::min(eye.halfWidth, eye.halfHeight * kAspect) * (steady ? kSteadyZoom : 1.f);
  out.halfHeight = out.halfWidth / kAspect;
  out.centerX = eye.centerX;
  // A steadied picture keeps its room to move above and below too, where the eye is tall enough.
  const float room = eye.halfHeight - out.halfHeight;
  const float travel = std::max(room - (steady ? std::min(room, eye.halfWidth - out.halfWidth) : 0.f), 0.f);
  const float low = eye.centerY - travel, high = eye.centerY + travel;
  const float ahead = std::clamp(0.f, low, high);
  const float h = std::clamp(height, -1.f, 1.f);
  out.centerY = h >= 0.f ? ahead + (high - ahead) * h : ahead + (ahead - low) * h;
  return out;
}

inline Mat3 rotation_of(const Mat3x4<float>& m) noexcept {
  return {m.m0[0], m.m0[1], m.m0[2], m.m1[0], m.m1[1], m.m1[2], m.m2[0], m.m2[1], m.m2[2]};
}

inline Mat3 multiply(const Mat3& a, const Mat3& b) noexcept {
  Mat3 out{};
  for (int r = 0; r < 3; ++r) {
    for (int c = 0; c < 3; ++c) {
      out[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
    }
  }
  return out;
}

inline Mat3 transpose(const Mat3& m) noexcept { return {m[0], m[3], m[6], m[1], m[4], m[7], m[2], m[5], m[8]}; }

inline Mat3 to_matrix(const Quat& q) noexcept {
  return {1.f - 2.f * (q.y * q.y + q.z * q.z), 2.f * (q.x * q.y - q.z * q.w),       2.f * (q.x * q.z + q.y * q.w),
          2.f * (q.x * q.y + q.z * q.w),       1.f - 2.f * (q.x * q.x + q.z * q.z), 2.f * (q.y * q.z - q.x * q.w),
          2.f * (q.x * q.z - q.y * q.w),       2.f * (q.y * q.z + q.x * q.w),       1.f - 2.f * (q.x * q.x + q.y * q.y)};
}

inline Quat to_quat(const Mat3& m) noexcept {
  Quat q;
  if (const float trace = m[0] + m[4] + m[8]; trace > 0.f) {
    const float s = std::sqrt(trace + 1.f) * 2.f;
    q = {(m[7] - m[5]) / s, (m[2] - m[6]) / s, (m[3] - m[1]) / s, 0.25f * s};
  } else if (m[0] > m[4] && m[0] > m[8]) {
    const float s = std::sqrt(1.f + m[0] - m[4] - m[8]) * 2.f;
    q = {0.25f * s, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[7] - m[5]) / s};
  } else if (m[4] > m[8]) {
    const float s = std::sqrt(1.f + m[4] - m[0] - m[8]) * 2.f;
    q = {(m[1] + m[3]) / s, 0.25f * s, (m[5] + m[7]) / s, (m[2] - m[6]) / s};
  } else {
    const float s = std::sqrt(1.f + m[8] - m[0] - m[4]) * 2.f;
    q = {(m[2] + m[6]) / s, (m[5] + m[7]) / s, 0.25f * s, (m[3] - m[1]) / s};
  }
  const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return length > 0.f ? Quat{q.x / length, q.y / length, q.z / length, q.w / length} : Quat{};
}

// Normalized linear blend: the two are never far apart here.
inline Quat blend(const Quat& a, const Quat& b, float t) noexcept {
  const float sign = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w < 0.f ? -1.f : 1.f;
  Quat q{a.x + (b.x * sign - a.x) * t, a.y + (b.y * sign - a.y) * t, a.z + (b.z * sign - a.z) * t,
         a.w + (b.w * sign - a.w) * t};
  const float length = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
  return length > 0.f ? Quat{q.x / length, q.y / length, q.z / length, q.w / length} : b;
}

inline float angle_between(const Quat& a, const Quat& b) noexcept {
  return 2.f * std::acos(std::min(std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w), 1.f));
}

// Where a direction of the picture's camera lands in the eye's tangents. False behind the eye.
inline bool to_eye(const Mat3& eyeFromCamera, float x, float y, float& outX, float& outY) noexcept {
  const auto& m = eyeFromCamera;
  const float z = -(m[6] * x + m[7] * y - m[8]);
  if (!(z > 1e-4f)) {
    return false;
  }
  outX = (m[0] * x + m[1] * y - m[2]) / z;
  outY = (m[3] * x + m[4] * y - m[5]) / z;
  return true;
}

inline bool inside_eye(const Mat3& eyeFromCamera, const Rect& picture, const Rect& eye) noexcept {
  for (const float sx : {-1.f, 1.f}) {
    for (const float sy : {-1.f, 1.f}) {
      float x = 0.f, y = 0.f;
      if (!to_eye(eyeFromCamera, picture.centerX + sx * picture.halfWidth, picture.centerY + sy * picture.halfHeight, x,
                  y) ||
          std::fabs(x - eye.centerX) > eye.halfWidth + 1e-4f || std::fabs(y - eye.centerY) > eye.halfHeight + 1e-4f) {
        return false;
      }
    }
  }
  return true;
}

// Follows the head slowly, but never so far behind that the picture would leave the eye's.
class Steadier {
public:
  // Returns the rotation from the picture's camera to the eye.
  Mat3 Update(const Mat3& eyeFromCenter, const Rect& picture, const Rect& eye, float seconds) noexcept {
    const Quat now = to_quat(eyeFromCenter);
    // A pause, a recentre or a new scene: start again from here.
    if (!m_valid || !(seconds >= 0.f) || seconds > 0.5f || angle_between(m_camera, now) > 0.6f) {
      m_camera = now;
      m_valid = true;
      return multiply(eyeFromCenter, transpose(to_matrix(m_camera)));
    }
    const Quat wanted = blend(m_camera, now, 1.f - std::exp(-seconds / kSteadySeconds));
    const auto relative = [&](const Quat& camera) { return multiply(eyeFromCenter, transpose(to_matrix(camera))); };
    m_camera = wanted;
    if (!inside_eye(relative(wanted), picture, eye)) {
      float low = 0.f, high = 1.f; // from the head itself to the wanted view
      for (int i = 0; i < 12; ++i) {
        const float middle = 0.5f * (low + high);
        (inside_eye(relative(blend(now, wanted, middle)), picture, eye) ? low : high) = middle;
      }
      m_camera = blend(now, wanted, low);
    }
    return relative(m_camera);
  }
  void Reset() noexcept { m_valid = false; }

private:
  Quat m_camera;
  bool m_valid = false;
};

// Takes (u, v, 1) of the picture to (u * w, v * w, w) of the eye's image; both have v down.
inline Mat3 eye_uv_from_picture_uv(const Mat3& eyeFromCamera, const Rect& picture, const Rect& eye) noexcept {
  const Mat3 cameraFromUv{2.f * picture.halfWidth, 0.f, picture.centerX - picture.halfWidth,
                          0.f, -2.f * picture.halfHeight, picture.centerY + picture.halfHeight,
                          0.f, 0.f, -1.f};
  // With w = -z: u = ((x / w - centerX) / halfWidth + 1) / 2, and v the same way, flipped.
  const float su = 0.5f / eye.halfWidth, sv = 0.5f / eye.halfHeight;
  const Mat3 uvFromEye{su, 0.f, eye.centerX * su - 0.5f, 0.f, -sv, -(0.5f + eye.centerY * sv), 0.f, 0.f, -1.f};
  return multiply(uvFromEye, multiply(eyeFromCamera, cameraFromUv));
}

} // namespace aurora::stereo_recording
