#pragma once

#include <pnes/technology.hpp>
#include "../../chr/chr.h"
#include "windows.hpp"
// Default character map: source character -> CHR tile byte. One rule per
// contiguous run; punctuation is one rule each. Being inline constexpr and only ever
// constant-evaluated, any number of TUs can include it and it emits nothing.
//
// '\0' gets its OWN tile rather than sharing the space tile: ui::text::Make
// finds the end of a runtime buffer by scanning for it, which a terminator equal
// to the splitter would break at the first space.
inline constexpr auto charmap_generic = ::tech::nes_str::charmap({
    { '\0',     windows::ui + blob::ui::empty },           // terminator; its own tile, scannable -- see above
    { ' ',      windows::ui + blob::ui::hud_whitespace },   // dedicated blank tile, not part of the font run
    { '0', '9', windows::ui + (blob::ui::font + 0x00) },
    { 'A', 'Z', windows::ui + (blob::ui::font + 0x0a) },
    // Punctuation, in font.chr's order after Z.
    { '!',      windows::ui + (blob::ui::font + 0x24) },
    { '?',      windows::ui + (blob::ui::font + 0x25) },
    { '.',      windows::ui + (blob::ui::font + 0x26) },
    { ':',      windows::ui + (blob::ui::font + 0x27) },
    { ',',      windows::ui + (blob::ui::font + 0x28) },
    { '(',      windows::ui + (blob::ui::font + 0x29) },
    { ')',      windows::ui + (blob::ui::font + 0x2a) },
    { '/',      windows::ui + (blob::ui::font + 0x2b) },
    { '@',      windows::ui + (blob::ui::font + 0x2c) },
    { '"',      windows::ui + (blob::ui::font + 0x2d) },
    { '%',      windows::ui + (blob::ui::font + 0x2e) },
    { '&',      windows::ui + (blob::ui::font + 0x2f) },
    { '\'',     windows::ui + (blob::ui::font + 0x30) },
    { '*',      windows::ui + (blob::ui::font + 0x31) },
    { ';',      windows::ui + (blob::ui::font + 0x32) },
    { '<',      windows::ui + (blob::ui::font + 0x33) },
    { '>',      windows::ui + (blob::ui::font + 0x34) },
    { '[',      windows::ui + (blob::ui::font + 0x35) },
    { ']',      windows::ui + (blob::ui::font + 0x36) },
    { '`',      windows::ui + (blob::ui::font + 0x37) },
    { '-',      windows::ui + (blob::ui::font + 0x3a) },
    // Stand-ins: one char per rule, so generate_about.py writes these for the glyphs below.
    { '~',      windows::ui + (blob::ui::font + 0x38) },   // copyright sign
    { '^',      windows::ui + (blob::ui::font + 0x39) },   // O with diaeresis
    { '$',      windows::ui + (blob::ui::font + 0x3b) },   // section sign
});
