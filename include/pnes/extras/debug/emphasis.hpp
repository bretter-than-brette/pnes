#pragma once
#include <consh>

#include "pnes/video.hpp"

using namespace br0::consh;

// Colour-priority profiler: tints scanlines while a phase runs. Only active on
// nes-debug (NES without NDEBUG); elsewhere every call compiles to nothing.
namespace debug {
    namespace colour {
        enum : u8 {
            NONE    = 0,
            RED     = ppu::mask::RED,     // PAL swaps red and green
            GREEN   = ppu::mask::GREEN,
            BLUE    = ppu::mask::BLUE,
            YELLOW  = RED | GREEN,
            MAGENTA = RED | BLUE,
            CYAN    = GREEN | BLUE,
            DARK    = RED | GREEN | BLUE,
            GREY    = 0x01,               // greyscale; OR with a tint for more
        };
        inline constexpr u8 kBits = DARK | GREY;
    }

    AI inline void SetColour(const u8 c) {
#if defined(TARGET_NES) && !defined(NDEBUG)
        ppu::PPUMASK = ppu::PPUMASK & ~colour::kBits | c & colour::kBits;
#else
        (void)c;
#endif
    }

    // Tints for its lifetime, then restores the enclosing zone's colour.
    struct Zone {
#if defined(TARGET_NES) && !defined(NDEBUG)
        u8 saved;
        AI explicit Zone(const u8 c) : saved(ppu::PPUMASK & colour::kBits) { SetColour(c); }
        AI ~Zone() { SetColour(saved); }
#else
        AI explicit Zone(u8) {}
#endif
        Zone(const Zone&) = delete;
        Zone& operator=(const Zone&) = delete;
    };
}
