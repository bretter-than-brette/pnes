#pragma once

#include <intsh>

// Shared demo types.
#include <pnes/video.hpp>

using namespace br0::intsh;

namespace demo {

    constexpr u8 viewport_mx() { return video::viewport_tx() >> 1; }
    constexpr u8 viewport_my() { return video::viewport_ty() >> 1; }

    constexpr oam::oam_t ParkedSpriteY() {
#ifdef TARGET_NES
        return 0xf0;
#else
        return video::viewport_py();
#endif
    }

// 60 -> 50Hz: per-frame rates grow, frame counts shrink. Brace-init the
// result so a value that no longer fits is a compile error.
constexpr int PalSpeed(const int x)  { return x * 6 / 5; }
constexpr int PalAccel(const int x)  { return x * 36 / 25; }
constexpr int PalFrames(const int x) { return x * 5 / 6; }

// 60 -> 30fps, the same rule at half rate.
constexpr int Fps30Speed(const int x)  { return x * 2; }
constexpr int Fps30Accel(const int x)  { return x * 4; }
constexpr int Fps30Frames(const int x) { return x / 2; }

// GBA and PSP run at 30fps whatever the region: they take the 30fps value,
// and base where there isn't one.
#if defined(TARGET_GBA) || defined(TARGET_PSP)
#  define DEMO_30FPS
#endif

// A plain select: split timings are tuned against this codegen, so keep it.
template <typename T>
AI constexpr T ByRegion(const T base, const T pal) {
#ifdef DEMO_30FPS
    (void)pal;
    return base;
#else
    return ::video::Is50Hz() ? pal : base;
#endif
}

template <typename T>
AI constexpr T ByRegion(const T base, const T pal, const T fps30) {
#ifdef DEMO_30FPS
    (void)base; (void)pal;
    return fps30;
#else
    (void)fps30;
    return ByRegion(base, pal);
#endif
}

}
