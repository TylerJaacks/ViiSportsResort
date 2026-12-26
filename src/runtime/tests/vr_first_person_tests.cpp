// SPDX-License-Identifier: GPL-3.0-or-later
//
// The rigid transforms the first-person sports build their anchors with
// (vr/mkw_vr_first_person.h), tested without a guest.

#include "vr/mkw_vr_first_person.h"

#include <cmath>
#include <iostream>
#include <limits>

namespace {

using namespace mkw::vr;

int g_failures = 0;

void Check(bool condition, const char* what) {
    if (!condition) {
        ++g_failures;
        std::cerr << "FAILED: " << what << '\n';
    }
}

void CheckNear(float actual, float expected, const char* what, float tolerance = 1.0e-3f) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        ++g_failures;
        std::cerr << "FAILED: " << what << " (expected " << expected << ", got " << actual << ")\n";
    }
}

// Turned about +Y by `radians`, scaled and moved.
Mtx34 Pose(float radians, float scale, float x, float y, float z) {
    const float c = std::cos(radians) * scale, s = std::sin(radians) * scale;
    return {c, 0.0f, s, x, 0.0f, scale, 0.0f, y, -s, 0.0f, c, z};
}

void TestCompose() {
    const Mtx34 turn = Pose(1.5707963f, 1.0f, 1.0f, 2.0f, 3.0f);
    const auto once = detail::TransformPoint(Pose(0.0f, 1.0f, 0.0f, 0.0f, -1.0f), 0.0f, 0.0f, 0.0f);
    const auto expected = detail::TransformPoint(turn, once.x, once.y, once.z);
    const auto actual =
        detail::TransformPoint(ComposeMtx(turn, Pose(0.0f, 1.0f, 0.0f, 0.0f, -1.0f)), 0.0f, 0.0f, 0.0f);
    CheckNear(actual.x, expected.x, "a composition applies the right-hand transform first (x)");
    CheckNear(actual.y, expected.y, "a composition applies the right-hand transform first (y)");
    CheckNear(actual.z, expected.z, "a composition applies the right-hand transform first (z)");
}

void TestInvert() {
    const Mtx34 pose = Pose(0.7f, 2.5f, 10.0f, -4.0f, 6.0f);
    Mtx34 inverse{};
    Check(InvertMtx(pose, inverse), "a scaled pose inverts");
    const Mtx34 identity = ComposeMtx(inverse, pose);
    for (size_t i = 0; i < identity.size(); ++i) {
        CheckNear(identity[i], kIdentityMtx34[i], "a pose times its inverse is the identity");
    }
    Check(!InvertMtx(Mtx34{}, inverse), "a singular matrix is refused");
    Mtx34 bad = pose;
    bad[3] = std::numeric_limits<float>::quiet_NaN();
    Check(!InvertMtx(bad, inverse), "a non-finite matrix is refused");
}

void TestBasis() {
    detail::Vec3 rows[3];
    Check(detail::BasisFromForwardUp({0.0f, 0.0f, -2.0f}, {0.1f, 1.0f, 0.0f}, rows), "a forward and an up give a basis");
    CheckNear(detail::Dot(rows[0], rows[1]), 0.0f, "right and up are perpendicular");
    CheckNear(detail::Dot(rows[1], rows[1]), 1.0f, "the axes have unit length");
    CheckNear(rows[2].z, 1.0f, "forward is -Z");
    Check(!detail::BasisFromForwardUp({0.0f, 1.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, rows), "a forward along up is refused");
}

} // namespace

int main() {
    TestCompose();
    TestInvert();
    TestBasis();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "mkw_vr_first_person_tests passed\n";
    return 0;
}
