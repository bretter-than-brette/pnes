#include "palette.hpp"
#include <pnes/mappers/mmc3.hpp>

namespace palette {
    static u8 shadow[kSize];
    static u8 staged[kSize];
    atomic bool pending;

    // Off the palette: rendering off shows the colour PPUADDR points at there.
    // $2000 keeps A12 low and leaves t a sane scroll; callers still set their own.
    static void Park() {
#ifdef TARGET_NES
        (void)tech::peek(ppu::raw::PPUSTATUS);
        tech::poke(ppu::raw::PPUADDR, 0x20);
        tech::poke(ppu::raw::PPUADDR, 0x00);
#endif
    }

    NI FIXED void Init() {
        for (u8 i = 0; i < kSize; ++i) shadow[i] = 0x0F;
        Stage(0);   // the first NMI flushes it
    }

    NI FIXED void Set(const u8 offset, const u8* src, const u8 n) {
        for (u8 i = 0; i < n; ++i) shadow[offset + i] = src[i];
    }

    NI FIXED void Stage(const u8 darkness) {
        pending = false;   // vblank mustn't flush a half-built copy
        const u8 drop = static_cast<u8>(darkness << 4);
        for (u8 i = 0; i < kSize; ++i) {
            const u8 c = shadow[i];
            // Columns D-F are black already; $0D is "blacker than black".
            staged[i] = !drop ? c : (c & 0x0F) < 0x0D && c >= drop ? static_cast<u8>(c - drop) : 0x0F;
        }
        // $3F10/14/18/1C mirror the BG entries: keep ours.
        for (u8 i = 0; i < kSize / 2; i += 4) staged[kSize / 2 + i] = staged[i];
        pending = true;
    }

    NI FIXED void Flush() {
        if (!pending) return;
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // at +32 all 32 bytes land on $3F00
        ppu::pal::WriteFromBuffer(0, staged, kSize);
        Park();
        pending = false;
    }
}
