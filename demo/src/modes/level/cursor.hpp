#pragma once

#include <pnes/technology.hpp>   // AI
#include <intsh>

using namespace br0::intsh;

namespace demo::level {
    extern const u8*  ColDict;       // levels.cpp: the loaded level's
    extern const u16* ColOff;
    extern const u8*  ColPatterns;

    // Static-plane cursor: a column, as a pointer into the level's ColIndex.
    class Cursor {
    public:
        const u8* ip;   // -> ColIndex at this column

        // The column's tokens: walk them with StaticRuns.
        [[nodiscard]] const u8* Column() const { return ColDict + ColOff[*ip]; }
    };

    // Walks a static column's tokens a run at a time (format: rle_compress.py).
    // Inline so each caller keeps it in its own bank.
    struct StaticRuns {
        const u8* tp;        // next token
        const u8* pp;        // next pattern pair
        u8        pleft;     // pattern pairs left
        u8        stretch;   // the pattern's stretch run length

        AI explicit StaticRuns(const u8* tokens) : tp(tokens), pp(nullptr), pleft(0), stretch(0) {}

        // The next run's length; its tile goes in tile.
        AI u8 Next(u8& tile) {
            #pragma clang loop unroll(disable)
            for (;;) {
                if (pleft) {
                    --pleft;
                    const u8 n = pp[1];
                    if (n) {
                        tile = pp[0];
                        pp += 2;
                        return n == 0xFF ? stretch : n;
                    }
                    pleft = 0;   // a short pattern's end
                }
                const u8 t = *tp++;
                const u8 l = static_cast<u8>(t & 15);
                if (!(t >> 4)) {
                    const u8 n = l == 15 ? *tp++ : static_cast<u8>(l + 1);
                    tile = *tp++;
                    return n;
                }
                pp      = ColPatterns + static_cast<u8>(((t >> 4) - 1) * 8);
                pleft   = 4;
                stretch = static_cast<u8>(l + 1);
            }
        }
    };

    // The static tile at row of a column.
    AI inline u8 StaticCell(const u8* tokens, u8 row) {
        StaticRuns runs(tokens);
        u8 tile;
        #pragma clang loop unroll(disable)
        for (;;) {
            const u8 n = runs.Next(tile);
            if (row < n) return tile;
            row = static_cast<u8>(row - n);
        }
    }
}
