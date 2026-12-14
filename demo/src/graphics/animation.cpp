#include "animation.hpp"

// Out of zero page: read once a vblank.
#ifdef TARGET_NES
#define anim_cold __attribute__((section(".bss")))
#else
#define anim_cold
#endif

namespace animation {
    anim_cold Window window[kWindows];
    anim_cold u8 bank[kWindows];
    anim_cold u8 frame[kWindows];
    anim_cold u8 ticks[kWindows];
}
