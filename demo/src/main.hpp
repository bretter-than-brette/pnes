#pragma once
// Shared declarations for the demo: the mode enum the main loop dispatches on,
// the parked-sprite Y every mode uses to hide an actor, and the handful of
// cross-mode values that have nowhere better to live.
#include <pnes/pnes.hpp>

#ifdef TARGET_NES
inline const float silentHeapAmount  __attribute__((used, section(".pnes_log"))) = 0.0f;
inline const float silentStackAmount __attribute__((used, section(".pnes_log"))) = 0.0f;

#endif

enum class eGameModes : u8 {
    Title,  // title screen
    World,  // world map, level select
    Level,  // gameplay, platforming in level
    Pregame,
};

constexpr u8 viewport_mx() { return video::viewport_tx() >> 1; }
constexpr u8 viewport_my() { return video::viewport_ty() >> 1; }

constexpr oam::oam_t ParkedSpriteY() {
#ifdef TARGET_NES
    return 0xf0;
#else
    return video::viewport_py();
#endif
}

extern atomic eGameModes gameMode;

extern void (*pNMI)();
extern void (*pIRQ)();

extern u8 scratchpad[];

extern atomic u16 frameCounter;

extern oam::sprite_t OAMBuffer[64];
