#pragma once
#include <pnes/pnes.hpp>

// A shadow of palette RAM, so any palette can fade without being known ahead.
namespace palette {
    constexpr u8 kSize      = 32;
    constexpr u8 kFadeSteps = 4;   // one brightness row each; 4 reaches black from white

    // Shadow only: the target a fade heads back to.
    void Set(u8 offset, const u8* src, u8 n);
    // Shadow and PPU now: rendering off or in vblank.
    void Write(u8 offset, const u8* src, u8 n);
    // Queue the shadow at `darkness` (0 full, kFadeSteps black) for Flush.
    void Stage(u8 darkness);
    extern atomic bool pending;   // a staged palette awaits Flush
    // Vblank: write a queued palette, if any.
    void Flush();
}
