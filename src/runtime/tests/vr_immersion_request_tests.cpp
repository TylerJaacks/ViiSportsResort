// SPDX-License-Identifier: GPL-3.0-or-later
// When the Apple Vision Pro's immersive space is released: at once when a race is over, after a
// grace inside a course preview shown immersively, whose scene restarts once.
#include "vr/immersion_request.h"

#include <iostream>

using mkw::vr::ImmersionRequest;
using mkw::vr::kImmersionReleaseNanos;

int main() {
    int failures = 0;
    const auto check = [&](bool condition, const char* message) {
        if (!condition) {
            std::cerr << message << '\n';
            ++failures;
        }
    };
    ImmersionRequest request;
    check(!request.Update(false, false, 0), "nothing wanted, nothing open");
    check(request.Update(true, true, 1'000'000), "a race opens the space at once");
    check(!request.Update(false, false, 1'000'001), "the race over gives the window back at once");
    const int64_t intro = 2'000'000'000;
    check(request.Update(true, false, intro), "a course preview shown immersively opens it too");
    check(request.Update(false, false, intro + 33'000'000), "the preview's scene restart keeps it");
    check(request.Update(true, false, intro + 50'000'000), "the race back keeps it");
    check(request.Update(true, true, intro + 2'000'000'000), "the countdown keeps it");
    check(!request.Update(false, false, intro + 2'000'000'001), "and its race over gives the window back at once");
    const int64_t left = intro + 4'000'000'000;
    check(request.Update(true, false, left), "another immersive preview");
    check(request.Update(false, false, left + kImmersionReleaseNanos - 1'000'000),
          "left during its preview: held through the grace");
    check(!request.Update(false, false, left + kImmersionReleaseNanos), "then let go");
    return failures == 0 ? 0 : 1;
}
