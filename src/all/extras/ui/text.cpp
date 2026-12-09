#include <pnes/extras/ui/text.hpp>

#include "pnes/video.hpp"
#include "pnes/technology.hpp"   // CREATE_SEGMENT_KEYWORD / MODULE_PLACEMENT

// Compulsory, like audio's: no default, so the placement decision is never a
// silent guess. Guarded as MODULE_PLACEMENT itself is -- this file is compiled
// for every backend, not just NES-banked ones.
#if defined(TARGET_NES) && defined(NES_MAPPER_BANKSWITCHED)
#ifndef PNES_UI_SECTION
#error "PNES_UI_SECTION is not set. It names the ELF section \
src/all/extras/ui/*.cpp is placed into. Set it from CMake -- \
local.cmake.example has a worked example."
#endif
#endif
#define UI_BANK MODULE_PLACEMENT(PNES_UI_SECTION) MINSIZE

namespace ui::text::detail {
    UI_BANK textBuffer* Make(const u8* buff, const vec2<u8> &box, const u8 splitter, const u8 terminator) {
        const auto rows = new textBuffer[box.y]();

        // The length the caller used to pass, measured here instead by scanning
        // for the charmap's terminator tile -- which the charmap has to give a
        // tile of its own, or the first splitter would end the string.
        //
        // Capped at one nametable's tiles, so an unterminated buffer can't scan
        // on through $2000-$401f and change PPU/APU state. Constant on NES.
        cexpr(PNES_FIXED_VIEWPORT) u16 cap =
            static_cast<u16>((video::viewport_tx() < 32 ? 32 : video::viewport_tx()) *
                             (video::viewport_ty() < 30 ? 30 : video::viewport_ty()));
        u16 sBuff = 0;
        while (sBuff != cap && *(buff + sBuff) != terminator) sBuff++;

        // Never yields an empty row, so Draw/Clear can stop at the first size-0 one.
        u16 last = 0;
        u8  row  = 0;
        while (last < sBuff && row < box.y) {
            u16 end = static_cast<u16>(last + box.x);   // one past the row's last column
            u16 next;
            if (end >= sBuff) {
                end = next = sBuff;                     // the rest fits
            } else if (*(buff + end) == splitter) {
                next = static_cast<u16>(end + 1);       // a word ends exactly at the edge
            } else {
                u16 brk = end;
                while (brk > last && *(buff + brk) != splitter) brk--;
                if (brk > last) {
                    end  = brk;                         // break at the last splitter
                    next = static_cast<u16>(brk + 1);
                } else {
                    next = end;                         // word wider than the box: hard cut, nothing dropped
                }
            }

            rows[row].addr = const_cast<u8*>(buff + last);
            rows[row].size = static_cast<u8>(end - last);
            row++;
            last = next;
        }

        return rows;
    }
}

namespace ui::text {
    UI_BANK void Draw(const textBuffer* rows, const u16 address, const vec2<u8> &box, const Alignment align) {
        cexpr(PNES_FIXED_VIEWPORT) u16 rowWidth = video::viewport_tx() < 32 ? 32 : video::viewport_tx();
        u16 rowAddr = address;
        for (u8 i = 0; i < box.y && rows[i].size; i++, rowAddr += rowWidth) {
            u16 useAddr;
            switch (align) {
                case Left:
                default:
                    useAddr = rowAddr;
                    break;

                case Right:
                    useAddr = rowAddr + (box.x - rows[i].size);
                    break;

                case Centre:
                    useAddr = rowAddr + (box.x - rows[i].size) / 2;
                    break;
            }

            ppu::WriteFromBufferToNameTable(useAddr, rows[i].addr, rows[i].size, 0);
        }
    }

    UI_BANK void Clear(
        const textBuffer* rows, const u16 address, const vec2<u8> &box, const Alignment align, const u8 clear
    ) {
        cexpr(PNES_FIXED_VIEWPORT) u16 rowWidth = video::viewport_tx() < 32 ? 32 : video::viewport_tx();
        u16 rowAddr = address;
        for (u8 i = 0; i < box.y && rows[i].size; i++, rowAddr += rowWidth) {
            u16 useAddr;
            switch (align) {
                case Left:
                default:
                    useAddr = rowAddr;
                    break;

                case Right:
                    useAddr = rowAddr + (box.x - rows[i].size);
                    break;

                case Centre:
                    useAddr = rowAddr + (box.x - rows[i].size) / 2;
                    break;
            }

            ppu::WriteRepeatedToNameTable(useAddr, clear, rows[i].size, 0);
        }
    }
}
