#include "levels.hpp"
#include "collision_map.hpp"   // ColMapColumn: read the composited column the window already built
#include "../../graphics/metatiles.hpp"
#include "../../banks.hpp"     // ACTORS, level_graphics_tag
#include <pnes/mappers/mmc3.hpp>  // mmc3::CallInBlock
#include <pnes/video.hpp>
#include "types.hpp"

#include <intsh>
#include <pnes/technology.hpp>

#include "../level.hpp"         // cameraX, cameraY
#include "../../types.hpp"
using namespace br0::intsh;

namespace demo::level {
    u16 nColumns;
    u16 maxCameraX;   // derived from nColumns; see levels.hpp
    vec2<u16> levelSpawn[2];
    u8 levelSpawnFlags[2];

    const u8* TileData;   // static plane: flat column-major ROM array, see types.hpp

// Level data and the bank each one lives in. Window 2 is pinned to the current
// level bank for the whole session, so a level read costs what a RAM read costs.
    LEVEL_DATA const u8 TileData_1_1[] = {
        #include "../../../tiled/include/1-1_st"
    };

    LEVEL_DYNAMIC const u8 DynData_1_1[] = {
        #include "../../../tiled/include/1-1_dt"
    };

    LEVEL_DATA const u8 DynLengths_1_1[] = {
        #include "../../../tiled/include/1-1_dl"
    };

    LEVEL_DATA const u16 Spawns_1_1[] = {
        #include "1-1_spawn"   // build dir when two-player, else tiled/include
    };

    constexpr u8 kHeight_1_1 =
        #include "../../../tiled/include/1-1_h"
    ;
    static_assert(kHeight_1_1 == levelHeight,
                  "1-1 was exported at a different height than levelHeight: re-run rle_compress.py");
    static_assert(sizeof(TileData_1_1) % levelHeight == 0, "1-1's static plane is not whole columns");
    static_assert(sizeof(DynLengths_1_1) <= DynRunCapacity,
                  "1-1's dynamic plane has more runs than DynRunCapacity: thin its coins");

    constexpr Level Levels[] = {
        {TileData_1_1, sizeof(TileData_1_1) / levelHeight,
         DynData_1_1, DynLengths_1_1, sizeof(DynLengths_1_1),
         Spawns_1_1, sizeof(Spawns_1_1) / (3 * sizeof(u16))}
    };

    NI LEVEL_CODE bool LoadLevel(const u16 n) {
        TileData = Levels[n].TileData;
        nColumns = Levels[n].nColumns;
        maxCameraX = nColumns > viewport_mx()
                   ? static_cast<u16>((nColumns - viewport_mx()) << 4) : 0;

        mmc3::SwitchBank(mmc3::window2Control, LevelDynamicBank(n));
        LoadDynamicLayer(Levels[n].DynLengths, Levels[n].DynData, Levels[n].DynRuns);

        mmc3::SwitchBank(mmc3::window2Control, LevelGraphicsBank(n));
        LoadMetatilePlanes();

        mmc3::SwitchBank(mmc3::window2Control, LevelDataBank(n));
        const u16* sp = Levels[n].Spawns;   // LEVEL_DATA: readable now window 2 holds it
        for (u8 i = 0; i < 2; ++i) {
            const u8 k = i < Levels[n].nSpawns ? i : 0;   // one-player export: player 2 shares 1's
            levelSpawn[i]      = { sp[k * 3], sp[k * 3 + 1] };
            levelSpawnFlags[i] = static_cast<u8>(sp[k * 3 + 2]);
        }
        return true;
    }

    // --- Nametable geometry -------------------------------------------------
    // NES four-screen and the emulated PPU: a 2x2 grid of pages, so columns stream
    // ahead off-screen. NES two-screen: pages stacked, one 32-tile ring, no lookahead.
#ifdef TARGET_NES
    AI static u16 PageRows()  { return 30; }
#if ALTERNATIVE_NAMETABLE == 1
    AI static u16 RingTiles() { return 64; }
#else
    AI static u16 RingTiles() { return 32; }
#endif
#else
    AI static u16 PageRows()  { return video::viewport_ty() < 30 ? 30 : video::viewport_ty(); }
    AI static u16 RingTiles() {
        cexpr(PNES_FIXED_VIEWPORT) u16 w = video::viewport_tx() < 32 ? 32 : video::viewport_tx();
        return static_cast<u16>(((w + 3) & ~3u) * 2);
    }
#endif

    AI static u16 PageEnd(const u16 y) {
#ifdef TARGET_NES
        return y < 30 ? 30 : 60;
#else
        const u16 th = PageRows();
        return static_cast<u16>((y / th + 1) * th);
#endif
    }

#ifdef TARGET_NES
    // PPU addresses for tile (x, y): x bit 5 picks the left/right page, y >= 30 the lower.
    AI static u16 Page(const u16 x, const u16 y) {
        return static_cast<u16>(((x & 32) << 5) | (y >= 30 ? 0x800 : 0));
    }
    AI static u16 NtAddr(const u16 x, const u16 y) {
        const u16 prow = y >= 30 ? static_cast<u16>(y - 30) : y;
        return static_cast<u16>(0x2000 + Page(x, y) + (prow << 5) + (x & 31));
    }
    AI static u16 AtAddr(const u16 x, const u16 y) {
        const u16 prow = y >= 30 ? static_cast<u16>(y - 30) : y;
        return static_cast<u16>(0x23C0 + Page(x, y) + ((prow >> 2) << 3) + ((x & 31) >> 2));
    }
#endif

    // A metatile's tile at (right column?, bottom row?).
    AI static u8 MetatileTile(const u8 m, const bool right, const bool bottom) {
        return right ? (bottom ? Metatiles_BR[m] : Metatiles_BL[m])
                     : (bottom ? Metatiles_UR[m] : Metatiles_UL[m]);
    }

    // Palette of the 16px quadrant whose top tile row is y. col points at the
    // metatile drawn at kLevelNtRow; rows outside the nRows drawn are HUD band.
    AI static u8 QuadPal(const u8* col, const u8 nRows, const u16 y) {
        if (y < kLevelNtRow || ((y - kLevelNtRow) >> 1) >= nRows) return 3;
        if (!col) return 0;
        return Metatiles_ATTR[col[(y - kLevelNtRow) >> 1]] & MetatilePaletteMask;
    }

    // The attribute byte for the block topped at tile row y, over two metatile columns.
    NI FIXED static u8 AttrByte(const u8* l, const u8* r, const u8 nRows, const u16 y) {
        u8 v = static_cast<u8>(QuadPal(l, nRows, y) | QuadPal(r, nRows, y) << 2);
        const u16 yb = static_cast<u16>(y + 2);
        if (yb < PageEnd(y))
            v = static_cast<u8>(v | QuadPal(l, nRows, yb) << 4 | QuadPal(r, nRows, yb) << 6);
        else
            v |= 0xF0;   // rows past the page bottom: palette 3, as the HUD
        return v;
    }

    // Top tile row of the attribute block after the one topped at y (blocks never span pages).
    AI static u16 NextAttrRow(const u16 y) {
        const u16 next = static_cast<u16>(y + 4);
        const u16 end  = PageEnd(y);
        return next > end ? end : next;
    }

    // First attribute block that reaches the level; those above are all HUD.
    constexpr u16 kFirstAttrRow = kLevelNtRow & ~3u;

    // --- Immediate fill (rendering off) --------------------------------------
    COLD static void WriteTileRunNow(const u16 x, u16 y, const u8* src, u8 len) {
        while (len) {
            const u16 room = static_cast<u16>(PageEnd(y) - y);
            const u8  n    = len < room ? len : static_cast<u8>(room);
#ifdef TARGET_NES
            ppu::WriteFromBufferToNameTable(NtAddr(x, y), src, n, 1);
#else
            ppu::WriteFromBufferToNameTable({x, y}, src, n, 1);
#endif
            y = static_cast<u16>(y + n); src += n; len = static_cast<u8>(len - n);
        }
    }

    NI COLD void PopulateNameTableColumns(const u16 firstCol, const u16 nTileCols, const u8 firstRow, const u8 nRows) {
        u8 colA[levelHeight], colB[levelHeight];
        u8* prev = colA;   // even column of the current pair
        u8* col  = colB;
        u8 tiles[kLevelTileRows];
        DynamicCursor dyn{ DynLengths, DynData, 0 };
        const u8* stat = TileData + firstCol * levelHeight;
        for (u16 c = 0; c < firstCol; ++c) dyn.Move(levelHeight);
        const u16 nMt  = static_cast<u16>((nTileCols + 1) >> 1);

        for (u16 c = 0; c < nMt; ++c) {
            { u8* t = prev; prev = col; col = t; }   // col: this column; prev: the one before
            for (u8 r = 0; r < levelHeight; ++r) {
                const u8 d = dyn.Fetch();
                col[r] = d ? d : stat[r];
                dyn.Move(1);
            }
            stat += levelHeight;

            for (u8 h = 0; h < 2; ++h) {
                const u16 x = static_cast<u16>(c * 2 + h);
                if (x >= nTileCols) break;
                for (u8 t = 0; t < nRows * 2; ++t)
                    tiles[t] = MetatileTile(col[firstRow + (t >> 1)], h, t & 1);
                WriteTileRunNow(x, kLevelNtRow, tiles, static_cast<u8>(nRows * 2));
            }

            if ((c & 1) || c + 1 == nMt) {   // pair complete (or the lone last column)
                const u8* l = (c & 1) ? prev + firstRow : col + firstRow;
                const u8* r = (c & 1) ? col + firstRow : nullptr;
                const u16 x = static_cast<u16>((c & ~1u) * 2);
                for (u16 y = kFirstAttrRow; y < kLevelNtRow + nRows * 2; y = NextAttrRow(y)) {
#ifdef TARGET_NES
                    ppu::WriteSingleToAttributeTable(AtAddr(x, y), AttrByte(l, r, nRows, y));
#else
                    ppu::WriteSingleToAttributeTable({x, y}, AttrByte(l, r, nRows, y));
#endif
                }
            }
        }
        ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // back to +1: callers' palette writes need it
    }

    // --- Streaming -----------------------------------------------------------
#ifdef TARGET_NES
    u8 VRAMOpHi[kVRAMOps], VRAMOpLo[kVRAMOps];
#else
    u16 VRAMOpX[kVRAMOps], VRAMOpY[kVRAMOps];
#endif
    u8 VRAMOpLen[kVRAMOps], VRAMOpVal[kVRAMOps];
    u8 VRAMData[kVRAMData];

    static u8 budget;
    static u8 nOps, nData;

#ifdef TARGET_NES
    AI static void PutOp(const u16 a, const u8 len, const u8 val) {
        VRAMOpHi[nOps] = static_cast<u8>(a >> 8);
        VRAMOpLo[nOps] = static_cast<u8>(a);
#else
    AI static void PutOp(const u16 x, const u16 y, const u8 len, const u8 val) {
        VRAMOpX[nOps] = x; VRAMOpY[nOps] = y;
#endif
        VRAMOpLen[nOps] = len;
        VRAMOpVal[nOps] = val;
        ++nOps;
    }
    atomic u8 vramOpCount;

    // Estimated NMI cost of one batch, in units of one tile byte (~15 cycles).
    // 40 streams ~3.3 px/frame of columns, above the 2.5 px/frame run speed.
    constexpr u8 kBatchBudget = 40;
    constexpr u8 kRunCost     = 4;     // address setup + loop entry per tile run
    constexpr u8 kAttrCost    = 4;     // per attribute byte, its own address included

    static u16 drawnL, drawnR;   // tile columns claimed in the nametable

    // The column being streamed, top to bottom: tile rows [jobRow, kLevelTileRows), then for
    // an odd column (a metatile's second) attribute blocks [jobAttr, nAttrRows).
    // Lookahead keeps it off-screen, so no part of it is more urgent than another.
    static bool jobActive;
    static u16  jobCol;
    static u8   jobRow, jobAttr;
    static u16  jobAttrL, jobAttrR;   // metatile columns owning the pair's halves
    static const u8* jobSrc;          // this frame's column data, and the pair's (nullptr: air)
    static const u8* jobPalL;
    static const u8* jobPalR;

    // Per attribute block: top tile row, metatile rows of its top and bottom
    // quadrants (kNoRow: HUD or past the page bottom), and on NES its address
    // less the column part.
    constexpr u8 kMaxAttrRows = 20;
    constexpr u8 kNoRow = 0xFF;
    static u8 AttrRows[kMaxAttrRows], AttrTop[kMaxAttrRows], AttrBot[kMaxAttrRows];
#ifdef TARGET_NES
    static u16 AttrAddrY[kMaxAttrRows];
    static u16 jobAttrX;
#endif
    static u8 nAttrRows;

    static u16  lastCamX;
    static bool scrollRight = true;

    constexpr u16 kNoCol = 0xFFFF;
    static_assert(kLevelNtRow < 30, "the HUD must leave the level a start in page 0");

    NI LEVEL_CODE void StreamSeed(const u16 drawnTileCols) {
        drawnL = 0;
        drawnR = drawnTileCols;
        jobActive = false;
        lastCamX = cameraX;
        nAttrRows = 0;
        for (u16 y = kFirstAttrRow; y < kLevelNtRow + kLevelTileRows; y = NextAttrRow(y)) {
            const u16 yb = static_cast<u16>(y + 2);
            AttrRows[nAttrRows] = static_cast<u8>(y);
            AttrTop[nAttrRows]  = y < kLevelNtRow ? kNoRow : static_cast<u8>((y - kLevelNtRow) >> 1);
            AttrBot[nAttrRows]  = (yb >= kLevelNtRow && yb < PageEnd(y) && yb < kLevelNtRow + kLevelTileRows)
                                ? static_cast<u8>((yb - kLevelNtRow) >> 1) : kNoRow;
#ifdef TARGET_NES
            AttrAddrY[nAttrRows] = AtAddr(0, y);
#endif
            ++nAttrRows;
        }
        vramOpCount = 0;
    }

    NI LEVEL_CODE static const u8* ColPtr(const u16 m) {
        return m == kNoCol ? nullptr : ColMapColumn(m);
    }
    // Resolves the job's column pointers; the collision window can slide between frames.
    NI LEVEL_CODE static void Bind() {
        jobSrc  = ColPtr(jobCol >> 1);
        jobPalL = ColPtr(jobAttrL);
        jobPalR = ColPtr(jobAttrR);
    }

    // Which world metatile column the nametable shows for half h of column c's
    // pair: the one whose second tile column is claimed, kNoCol if none is.
    NI LEVEL_CODE static u16 HalfOwner(const u16 c, const u16 h) {
        if (h == c >> 1) return h;
        const u16 ring = static_cast<u16>(RingTiles() >> 1);
        const u16 cands[2] = { h, static_cast<u16>(h > c >> 1 ? h - ring : h + ring) };
        for (const u16 m : cands) {
            const u16 t = static_cast<u16>(m * 2 + 1);
            if (t >= drawnL && t < drawnR) return m;
        }
        return kNoCol;
    }

    // The next tile column the camera wants claimed, if any.
    NI LEVEL_CODE static bool PickColumn(u16& col, bool& right) {
        const u16 c  = static_cast<u16>((cameraX + 7) >> 3);   // first unclipped tile
        u16 dL = c > kLookTiles ? static_cast<u16>(c - kLookTiles) : 0;
        u16 dR = static_cast<u16>(c + video::viewport_tx() + kLookTiles);
        const u16 wL = static_cast<u16>(ColMapBaseCol * 2);        // data the window holds
        u16 wR = static_cast<u16>((ColMapBaseCol + ColMapWidth()) * 2);
        if (wR > nColumns * 2) wR = static_cast<u16>(nColumns * 2);
        if (dL < wL) dL = wL;
        if (dR > wR) dR = wR;

        if (drawnR <= dL || drawnL >= dR) {   // no overlap: start over
            drawnL = drawnR = dL;
            jobActive = false;
        }

        const bool needR = drawnR < dR;
        const bool needL = drawnL > dL;
        if (!needR && !needL) return false;
        right = needR && (scrollRight || !needL);
        col   = right ? drawnR : static_cast<u16>(drawnL - 1);
        return true;
    }

    // Claims col as the job, evicting the slot's old column.
    NI LEVEL_CODE static void BeginColumn(const u16 col, const bool right) {
        const u16 ring = RingTiles();
        if (right) {
            if (col + 1 > ring && drawnL < col + 1 - ring) drawnL = static_cast<u16>(col + 1 - ring);
            drawnR = static_cast<u16>(col + 1);
        } else {
            if (drawnR > col + ring) drawnR = static_cast<u16>(col + ring);
            drawnL = col;
        }

        jobCol   = col;
        jobRow   = 0;
        jobAttr  = nAttrRows;
        jobAttrL = jobAttrR = kNoCol;
        if (col & 1) {
            const u16 pm = static_cast<u16>((col >> 1) & ~1u);
            jobAttrL = HalfOwner(col, pm);
            jobAttrR = HalfOwner(col, static_cast<u16>(pm + 1));
            jobAttr  = 0;
#ifdef TARGET_NES
            jobAttrX = static_cast<u16>(AtAddr(col & ~3u, 0) - AtAddr(0, 0));
#endif
        }
        jobActive = true;
        Bind();
    }

    NI LEVEL_CODE static u8 FitTiles() {
        if (nOps >= kVRAMOps || budget <= kRunCost) return 0;
        const u8 fit  = static_cast<u8>(budget - kRunCost);
        const u8 room = static_cast<u8>(kVRAMData - nData);
        return fit < room ? fit : room;
    }

    // Tiles of rows [row, row + n) into VRAMData[d...], a metatile (two rows) per step.
    template<const auto& Top, const auto& Bot>
    AI static void FillRun(const u8* src, u8 row, u8 d, u8 n) {
        u8 mt = static_cast<u8>(row >> 1);
        if (row & 1) { VRAMData[d++] = Bot[src[mt++]]; --n; }
        for (; n >= 2; n = static_cast<u8>(n - 2), d = static_cast<u8>(d + 2)) {
            const u8 m = src[mt++];
            VRAMData[d] = Top[m];
            VRAMData[d + 1] = Bot[m];
        }
        if (n) VRAMData[d] = Top[src[mt]];
    }

    // Queues level tile rows [r, r + n) of the job's column; must not span a page.
    NI LEVEL_CODE static void EmitRun(const u8 r, const u8 n) {
        const u16 y = static_cast<u16>(kLevelNtRow + r);
#ifdef TARGET_NES
        PutOp(NtAddr(jobCol, y), n, 0);
#else
        PutOp(jobCol, y, n, 0);
#endif
        const u8* src = jobSrc;
        const u8 d = nData;
        if (!src) {
            for (u8 i = 0; i < n; ++i) VRAMData[d + i] = 0;
        } else if (jobCol & 1) {
            FillRun<Metatiles_BL, Metatiles_BR>(src, r, d, n);
        } else {
            FillRun<Metatiles_UL, Metatiles_UR>(src, r, d, n);
        }
        nData = static_cast<u8>(d + n);
        budget = static_cast<u8>(budget - kRunCost - n);
    }

    // Palette of metatile row mt of col.
    AI static u8 Pal(const u8* col, const u8 mt) {
        if (mt == kNoRow) return 3;
        return col ? static_cast<u8>(Metatiles_ATTR[col[mt]] & MetatilePaletteMask) : 0;
    }

    // Queues attribute block i of the job's pair.
    NI LEVEL_CODE static void EmitAttr(const u8 i) {
        const u8 t = AttrTop[i], b = AttrBot[i];
        const u8* l = jobPalL;
        const u8* r = jobPalR;
        const u8 v = static_cast<u8>(Pal(l, t) | Pal(r, t) << 2 | Pal(l, b) << 4 | Pal(r, b) << 6);
#ifdef TARGET_NES
        PutOp(static_cast<u16>(AttrAddrY[i] + jobAttrX), 0, v);
#else
        PutOp(static_cast<u16>(jobCol & ~3u), AttrRows[i], 0, v);
#endif
        budget = static_cast<u8>(budget - kAttrCost);
    }

    NI ACTORS AttrWrite AttrAt(const u16 col, const u8 row) {
        const u8 y = static_cast<u8>(kLevelNtRow + row * 2);
        u8 i = 0;
        while (i + 1 < nAttrRows && AttrRows[i + 1] <= y) ++i;
        const u16 pm = static_cast<u16>(col & ~1u);
        const u8* l = ColMapColumn(pm);
        const u8* r = ColMapColumn(static_cast<u16>(pm + 1));
        const u8 t = AttrTop[i], b = AttrBot[i];
        const u8 v = static_cast<u8>(Pal(l, t) | Pal(r, t) << 2 | Pal(l, b) << 4 | Pal(r, b) << 6);
#ifdef TARGET_NES
        return { static_cast<u16>(AttrAddrY[i] + AtAddr(pm * 2, 0) - AtAddr(0, 0)), v };
#else
        return { { static_cast<u16>(pm * 2), AttrRows[i] }, v };
#endif
    }

    NI LEVEL_CODE void StreamColumns() {
        if (cameraX != lastCamX) { scrollRight = cameraX > lastCamX; lastCamX = cameraX; }
        if (vramOpCount) return;   // last batch not uploaded yet

        budget = kBatchBudget;
        nOps = nData = 0;
        if (jobActive) Bind();
        for (;;) {
            if (!jobActive) {
                u16 col; bool right;
                if (!PickColumn(col, right)) break;
                BeginColumn(col, right);
            }
            if (jobRow < kLevelTileRows) {
                const u8 fit = FitTiles();
                if (!fit) break;
                const u16 y = static_cast<u16>(kLevelNtRow + jobRow);
                u16 n = static_cast<u16>(PageEnd(y) - y);   // runs never span a page
                if (n > kLevelTileRows - jobRow) n = static_cast<u16>(kLevelTileRows - jobRow);
                if (n > fit) n = fit;
                EmitRun(jobRow, static_cast<u8>(n));
                jobRow = static_cast<u8>(jobRow + n);
            } else if (jobAttr < nAttrRows) {
                if (nOps >= kVRAMOps || budget < kAttrCost) break;
                EmitAttr(jobAttr++);
            } else {
                jobActive = false;
            }
        }
        vramOpCount = nOps;
    }
}
