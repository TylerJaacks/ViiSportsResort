#include "stereo_recording.hpp"

#include <gtest/gtest.h>

namespace aurora::stereo_recording {
namespace {
// About a Quest 3's left eye: 54 degrees out, 40 in, 44 up, 55 down.
Mat4x4<float> projection() {
  const float l = -1.376f, r = 0.839f, t = 0.966f, b = -1.428f;
  Mat4x4<float> p{};
  p.m0 = {2.f / (r - l), 0.f, (r + l) / (r - l), 0.f};
  p.m1 = {0.f, 2.f / (t - b), (t + b) / (t - b), 0.f};
  p.m3 = {0.f, 0.f, -1.f, 0.f};
  return p;
}
Mat3 yaw(float a) { return {std::cos(a), 0.f, std::sin(a), 0.f, 1.f, 0.f, -std::sin(a), 0.f, std::cos(a)}; }
const Mat3 kIdentity{1.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 1.f};

std::array<float, 2> map(const Mat3& m, float u, float v) {
  const float w = m[6] * u + m[7] * v + m[8];
  return {(m[0] * u + m[1] * v + m[2]) / w, (m[3] * u + m[4] * v + m[5]) / w};
}
} // namespace

TEST(StereoRecording, PictureIsWideAndInsideTheEye) {
  const Rect eye = eye_rect(projection());
  EXPECT_NEAR(eye.centerX - eye.halfWidth, -1.376f, 1e-3f);
  EXPECT_NEAR(eye.centerY + eye.halfHeight, 0.966f, 1e-3f);
  for (const bool steady : {false, true}) {
    for (const float height : {-1.f, -0.5f, 0.f, 0.5f, 1.f}) {
      const Rect picture = picture_rect(eye, height, steady);
      EXPECT_NEAR(picture.halfWidth / picture.halfHeight, kAspect, 1e-4f);
      EXPECT_TRUE(inside_eye(kIdentity, picture, eye));
    }
    EXPECT_NEAR(picture_rect(eye, 0.f, steady).centerY, 0.f, 1e-4f);
    EXPECT_GT(picture_rect(eye, 1.f, steady).centerY, 0.05f);
    EXPECT_LT(picture_rect(eye, -1.f, steady).centerY, -0.05f);
  }
}

TEST(StereoRecording, UnmovedCameraShowsAPlainCrop) {
  const Rect eye = eye_rect(projection());
  const Rect picture = picture_rect(eye, 1.f, false); // as high as it goes
  const Mat3 m = eye_uv_from_picture_uv(kIdentity, picture, eye);
  EXPECT_NEAR(map(m, 0.f, 0.f)[0], 0.f, 1e-3f);
  EXPECT_NEAR(map(m, 0.f, 0.f)[1], 0.f, 1e-3f);
  EXPECT_NEAR(map(m, 1.f, 1.f)[0], 1.f, 1e-3f);
  EXPECT_NEAR(map(m, 1.f, 1.f)[1], picture.halfHeight / eye.halfHeight, 1e-3f);
}

TEST(StereoRecording, AgreesWithTheEyesProjection) {
  // A point of the seat's space, through the eye's own matrices and through the picture's.
  const auto p = projection();
  const Rect eye = eye_rect(p), picture = picture_rect(eye, 0.3f, true);
  const Mat3 eyeFromCenter = yaw(0.2f), cameraFromCenter = yaw(0.15f);
  const float x = 0.2f, y = 0.1f, z = -1.f;
  const auto apply = [&](const Mat3& m) {
    return std::array{m[0] * x + m[1] * y + m[2] * z, m[3] * x + m[4] * y + m[5] * z, m[6] * x + m[7] * y + m[8] * z};
  };
  const auto e = apply(eyeFromCenter), c = apply(cameraFromCenter);
  const float eyeU = 0.5f + 0.5f * (p.m0[0] * e[0] + p.m0[2] * e[2]) / -e[2];
  const float eyeV = 0.5f - 0.5f * (p.m1[1] * e[1] + p.m1[2] * e[2]) / -e[2];
  const float u = 0.5f + 0.5f * (c[0] / -c[2] - picture.centerX) / picture.halfWidth;
  const float v = 0.5f - 0.5f * (c[1] / -c[2] - picture.centerY) / picture.halfHeight;
  const auto got = map(eye_uv_from_picture_uv(multiply(eyeFromCenter, transpose(cameraFromCenter)), picture, eye), u, v);
  EXPECT_NEAR(got[0], eyeU, 1e-4f);
  EXPECT_NEAR(got[1], eyeV, 1e-4f);
}

TEST(StereoRecording, SteadiesShakesAndFollowsTurns) {
  const Rect eye = eye_rect(projection()), picture = picture_rect(eye, 0.f, true);
  const float dt = 1.f / 90.f;
  const auto camera_yaw = [](const Mat3& eyeFromCenter, const Mat3& eyeFromCamera) {
    const Mat3 camera = multiply(transpose(eyeFromCamera), eyeFromCenter);
    return std::atan2(camera[2], camera[0]);
  };
  Steadier shaking;
  float most = 0.f;
  for (int i = 0; i < 270; ++i) { // a 6 Hz shake of 1 degree
    const Mat3 head = yaw(0.0175f * std::sin(6.2832f * 6.f * i * dt));
    most = std::max(most, std::fabs(camera_yaw(head, shaking.Update(head, picture, eye, dt))));
  }
  EXPECT_LT(most, 0.0175f * 0.25f);

  Steadier turning;
  Mat3 head{}, relative{};
  for (int i = 0; i < 180; ++i) { // 90 degrees a second, half a turn
    head = yaw(1.5708f * i * dt);
    relative = turning.Update(head, picture, eye, dt);
    ASSERT_TRUE(inside_eye(relative, picture, eye)) << i;
  }
  for (int i = 0; i < 270; ++i) {
    relative = turning.Update(head, picture, eye, dt);
  }
  EXPECT_NEAR(relative[2], 0.f, 1e-2f); // caught up
}
} // namespace aurora::stereo_recording
