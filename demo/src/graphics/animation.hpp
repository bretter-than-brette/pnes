#pragma once

#include <pnes/mappers/mmc3.hpp>
#include "../types.hpp"          // DEMO_30FPS / DEMO_HALF_RATE

// The level's four BG CHR windows, PPU $0000/$0400/$0800/$0C00 (R2-R5), as
// its layout sets them (aetool's <map>_chr). An animated window steps through
// its frames' banks every `rate` vblanks; a fixed one has one frame.
namespace animation {
    constexpr u8 kWindows = 4;

    struct Window {
        u8 bank;     // first frame's bank
        u8 frames;
        u8 rate;     // vblanks a frame
        u8 step;     // banks from one frame to the next
    };

    extern Window window[kWindows];
    extern u8 bank[kWindows];    // each window's bank this frame
    extern u8 frame[kWindows];
    extern u8 ticks[kWindows];   // vblanks into the frame

    // Each call stands for this many vblanks: 2 at half rate, so animation keeps its speed.
#if defined(DEMO_30FPS) || defined(DEMO_HALF_RATE)
    constexpr u8 kVblanksPerTick = 2;
#else
    constexpr u8 kVblanksPerTick = 1;
#endif

    // A level's table, 4 bytes a window; every window back to its first frame.
    AI inline void Load(const u8* table) {
        for (u8 w = 0; w < kWindows; ++w, table += 4) {
            window[w] = {table[0], table[1], table[2], table[3]};
            bank[w]   = table[0];
            frame[w]  = 0;
            ticks[w]  = 0;
        }
    }

    // Once a vblank.
    AI inline void Tick() {
        #pragma clang loop unroll(disable)
        for (u8 w = 0; w < kWindows; ++w) {
            const Window& c = window[w];
            if (c.frames < 2 || !c.rate) continue;
            ticks[w] = static_cast<u8>(ticks[w] + kVblanksPerTick);
            while (ticks[w] >= c.rate) {
                ticks[w] = static_cast<u8>(ticks[w] - c.rate);
                if (++frame[w] == c.frames) {
                    frame[w] = 0;
                    bank[w]  = c.bank;
                } else {
                    bank[w] = static_cast<u8>(bank[w] + c.step);
                }
            }
        }
    }

    // R2 and R5: the windows no HUD or menu shares.
    AI inline void BankOuter() {
        mmc3::SwitchCHRBank(mmc3::chr2Control, bank[0]);   // PPU $0000
        mmc3::SwitchCHRBank(mmc3::chr5Control, bank[3]);   // PPU $0C00
    }

    // R3 and R4 as the playfield wants them.
    AI inline void BankInner() {
        mmc3::SwitchCHRBank(mmc3::chr3Control, bank[1]);   // PPU $0400
        mmc3::SwitchCHRBank(mmc3::chr4Control, bank[2]);   // PPU $0800
    }
}
