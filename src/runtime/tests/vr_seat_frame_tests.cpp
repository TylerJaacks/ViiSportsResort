// SPDX-License-Identifier: GPL-3.0-or-later
//
// The seated frame the hands and head are placed in (vr/openxr_driving.h),
// tested without a headset.

#include "vr/openxr_driving.h"

#include <cmath>
#include <iostream>

namespace {

using namespace mkw::vr;

int g_failures = 0;

void CheckNear(float actual, float expected, const char* what, float tolerance = 1.0e-3f) {
    if (!(std::fabs(actual - expected) <= tolerance)) {
        ++g_failures;
        std::cerr << "FAILED: " << what << " (expected " << expected << ", got " << actual << ")\n";
    }
}

void TestSeatFrame() {
    driving::SeatFrame seat;
    seat.valid = true;
    seat.base = {1.0f, 1.5f, -0.5f};
    auto m = driving::SeatFromApp(seat, {1.2f, 1.2f, -0.9f}, {0, 0, 0, 1});
    CheckNear(m[3], 0.2f, "seat x is relative to the head");
    CheckNear(m[7], -0.3f, "seat y is relative to the head");
    CheckNear(m[11], -0.4f, "seat z is relative to the head");
    CheckNear(m[0], 1.0f, "unrotated grip keeps its axes");

    // Leaning back by 90 degrees: the eye transforms place seat point P at
    // base + R_lean * P, so an app-space point straight up from the head is
    // straight ahead (-Z) in the seat.
    seat.lean_back_radians = 1.5707963f;
    m = driving::SeatFromApp(seat, {1.0f, 2.5f, -0.5f}, {0, 0, 0, 1});
    CheckNear(m[3], 0.0f, "lean keeps x");
    CheckNear(m[7], 0.0f, "lean moves up out of y", 1e-5f);
    CheckNear(m[11], -1.0f, "lean turns up into forward", 1e-5f);
}

} // namespace

int main() {
    TestSeatFrame();
    if (g_failures != 0) {
        std::cerr << g_failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "mkw_vr_seat_frame_tests passed\n";
    return 0;
}
