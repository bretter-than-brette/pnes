#pragma once
#include <pnes/pnes.hpp>

// A shadow of palette RAM, so any palette can fade without being known ahead.
// The PPU only takes it in vblank, via Flush.
namespace palette {
    constexpr u8 kSize      = 32;
    constexpr u8 kFadeSteps = 4;      // one brightness row each; 4 reaches black from white
    constexpr u8 kBlack     = 0x0C;   // unused by rendering, held at $0F for PPUADDR to rest on

    // Reset: all black, staged for the first NMI to flush.
    void Init();
    // Shadow only.
    void Set(u8 offset, const u8* src, u8 n);
    // Queue the shadow at `darkness` (0 full, kFadeSteps black) for Flush.
    void Stage(u8 darkness);
    extern atomic bool pending;   // a staged palette awaits Flush
    // Vblank only: write a queued palette, then park PPUADDR on kBlack.
    void Flush();
}
