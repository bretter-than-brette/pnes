#pragma once

#include <intsh>

using namespace br0::intsh;

namespace demo::level {
    struct Level {
        const u8*  ColDict;      // static plane: each distinct column, as tokens (ROM)
        const u16* ColOff;       // static plane: entry i's offset into ColDict
        const u8*  ColIndex;     // static plane: per level column, its entry
        const u8*  ColPatterns;  // static plane: the token patterns, 8 bytes each
        u16        nColumns;     // level width in metatile columns
        u8         height;       // level height in metatile rows
        const u8*  DynData;      // dynamic plane: RLE run-data (ROM, copied to RAM at load)
        const u8*  DynLengths;   // dynamic plane: RLE run-lengths (ROM)
        u16        DynRuns;      // dynamic-plane run count to copy into the RAM pool
        const u16* Spawns;       // per player: x, y (sprite top-left, map px), load flags
        u8         nSpawns;      // 1, or 2 when exported for two players
        const u8*  Metatiles;    // the metatiles this level uses, plane-major (LEVEL_GRAPHICS)
        u16        nMetatiles;   // entries per plane
        const u8*  Chr;          // the four BG CHR windows, 4 bytes each (LEVEL_GRAPHICS)
    };
}
