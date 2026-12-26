// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime_config.h"
#include <cstdlib>
#include <sstream>
#include <string>
#include <string_view>

static void Require(bool condition) {
    if (!condition) std::abort();
}

static RuntimeUserConfig Parse(const std::string& text) {
    std::istringstream input(text);
    return RuntimeConfigFile::ParseConfig(input);
}

int main() {
    // [vr] foveation: the Quest's foveated rendering level, index-matched to
    // aurora_set_stereo_foveation.
    for (std::string_view level : RuntimeConfigFile::kVrFoveationLevels) {
        Require(Parse("[vr]\nfoveation = \"" + std::string(level) + "\"\n").vrFoveation == std::string(level));
    }
    Require(!Parse("[vr]\nfoveation = \"ultra\"\n").vrFoveation.has_value());
    Require(!Parse("[vr]\nfoveation = 2\n").vrFoveation.has_value());
    Require(!Parse("[vr]\n").vrFoveation.has_value());
    // Off on the PC and the Quest since the Quest's defaults became its tester's settings
    // (2026-10-22); on, at any level, on the Vision Pro.
#if defined(MKW_PLATFORM_VISIONOS)
    Require(std::string_view(RuntimeConfigFile::kVrFoveationDefault) == "medium");
#else
    Require(std::string_view(RuntimeConfigFile::kVrFoveationDefault) == "off");
#endif
    Require(RuntimeConfigFile::VrFoveationLevelIndex("off") == 0);
    Require(RuntimeConfigFile::VrFoveationLevelIndex("low") == 1);
    Require(RuntimeConfigFile::VrFoveationLevelIndex("medium") == 2);
    Require(RuntimeConfigFile::VrFoveationLevelIndex("high") == 3);
    Require(RuntimeConfigFile::VrFoveationLevelIndex("ultra") == 0);

    // [vr] hand_tracking: the cockpit hands follow the headset's hand tracking.
    Require(Parse("[vr]\nhand_tracking = true\n").vrHandTracking == true);
    Require(Parse("[vr]\nhand_tracking = false\n").vrHandTracking == false);
    Require(!Parse("[vr]\n").vrHandTracking.has_value());
    Require(!Parse("[vr]\nhand_tracking = 1\n").vrHandTracking.has_value());
#if defined(__ANDROID__)
    Require(RuntimeConfigFile::kVrHandTrackingDefault);
#else
    Require(!RuntimeConfigFile::kVrHandTrackingDefault);
#endif

    // An absent [vr] frame_interpolation_fps reads as Auto on the desktop and the Quest 3, and
    // Off on the Quest 1 and 2, whose render scale also starts lower.
#if defined(__ANDROID__)
    Require(RuntimeConfigFile::VrFrameInterpolationFpsDefault() == (RuntimeConfigFile::IsEarlierQuest() ? 0u : 1u));
    Require(RuntimeConfigFile::VrRenderScaleDefault() == (RuntimeConfigFile::IsEarlierQuest() ? 0.8f : 1.0f));
#else
    Require(RuntimeConfigFile::VrFrameInterpolationFpsDefault() == 1);
    Require(RuntimeConfigFile::VrRenderScaleDefault() == 1.0f);
#endif

    // [vr] object_culling: false draws what the game camera culls. The PC
    // defaults to that; the Quest keeps the game's culling.
    Require(Parse("[vr]\nobject_culling = true\n").vrObjectCulling == true);
    Require(Parse("[vr]\nobject_culling = false\n").vrObjectCulling == false);
    Require(!Parse("[vr]\n").vrObjectCulling.has_value());
    Require(!Parse("[vr]\nobject_culling = 0\n").vrObjectCulling.has_value());
#if defined(__ANDROID__)
    Require(RuntimeConfigFile::kVrObjectCullingDefault);
    Require(std::string_view(MKW_VR_OBJECT_CULLING_DEFAULT_TOML) == "true");
#else
    Require(!RuntimeConfigFile::kVrObjectCullingDefault);
    Require(std::string_view(MKW_VR_OBJECT_CULLING_DEFAULT_TOML) == "false");
#endif

    // [vr] immersive_window and flat_screen: one race view in two keys, Flat
    // Screen mode winning, so a file that predates the window reads as before.
    using RuntimeConfigFile::VrRaceView;
    using RuntimeConfigFile::VrRaceViewOf;
    Require(Parse("[vr]\nimmersive_window = true\n").vrImmersiveWindow == true);
    Require(!Parse("[vr]\n").vrImmersiveWindow.has_value());
    Require(VrRaceViewOf(Parse("[vr]\n")) == VrRaceView::Immersive);
    Require(VrRaceViewOf(Parse("[vr]\nflat_screen = false\n")) == VrRaceView::Immersive);
    Require(VrRaceViewOf(Parse("[vr]\nflat_screen = true\n")) == VrRaceView::FlatScreen);
    Require(VrRaceViewOf(Parse("[vr]\nimmersive_window = true\n")) == VrRaceView::ImmersiveWindow);
    Require(VrRaceViewOf(Parse("[vr]\nflat_screen = true\nimmersive_window = true\n")) == VrRaceView::FlatScreen);
    Require(VrRaceViewOf(Parse("[vr]\nflat_screen = false\nimmersive_window = false\n")) == VrRaceView::Immersive);

    // [vr] real_arms: the Vision Pro shows the wearer's own arms. Only that
    // headset can, so on the hosts these tests build for it is never in effect.
    Require(RuntimeConfigFile::kVrRealArmsDefault);
    Require(Parse("[vr]\nreal_arms = true\n").vrRealArms == true);
    Require(Parse("[vr]\nreal_arms = false\n").vrRealArms == false);
    Require(!Parse("[vr]\n").vrRealArms.has_value());
    Require(!Parse("[vr]\nreal_arms = \"on\"\n").vrRealArms.has_value());
    Require(Parse("[vr]\n").vrRealArms.value_or(RuntimeConfigFile::kVrRealArmsDefault));
    Require(!RuntimeConfigFile::VrRealArmsShown());

    // Keys of removed settings are ignored, and the rest of the file still reads.
    Require(Parse("[vr]\nhand_steering = false\nfirst_person_seat = \"custom\"\nhand_tracking = true\n")
                .vrHandTracking == true);
    return 0;
}
