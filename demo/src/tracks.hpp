#pragma once

#include <intsh>

// Track indices for audio::TrackPlay. NES: song order in bgm.fms. Elsewhere: ::tracks in tracks.cpp.
namespace track {
#ifdef TARGET_NES
    enum : unsigned char { die = 0, overworld = 1 };
#else
    enum : unsigned char { overworld = 0, die = 1 };
#endif

    // Die exists on NES and PC only so far.
#if defined(TARGET_NES) || defined(TARGET_LINUX) || defined(TARGET_WINDOWS) || defined(TARGET_MACOS)
    inline constexpr bool hasDie = true;
#else
    inline constexpr bool hasDie = false;
#endif
}
