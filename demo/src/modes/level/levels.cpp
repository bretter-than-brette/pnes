#include "levels.hpp"
#include "collision_map.hpp"   // SlotCol: read the composited columns the window already built
#include "../../graphics/metatiles.hpp"
#include "../../graphics/animation.hpp"
#include "../../graphics/windows.hpp"   // the title preview's HUD band
#include "../../banks.hpp"     // ACTORS, LEVEL_CODE
#include <pnes/mappers/mmc3.hpp>  // mmc3::CallInBlock
#include <pnes/video.hpp>
#include "types.hpp"

#include <intsh>
#include <pnes/technology.hpp>

#include "../level.hpp"         // cameraX, cameraY
#include <pnes/logger.hpp>      // profile(): zero-cost labels for pnes.lua
#include "../../types.hpp"
using namespace br0::intsh;

namespace demo::level {
    u16 nColumns;
    u16 maxCameraX;   // derived from nColumns; see levels.hpp
    vec2<u16> levelSpawn[2];
    u8 levelSpawnFlags[2];

    const u8*  ColDict;   // static plane: the loaded level's, see types.hpp
    const u16* ColOff;
    const u8*  ColIndex;
    const u8*  ColPatterns;

// Level data and the bank each one lives in. Window 2 is pinned to the current
// level bank for the whole session, so a level read costs what a RAM read costs.
    LEVEL_DATA const u8 ColDict_map_1[] = {
        #include "../../../levels/gen/map_1_st"
    };

    LEVEL_DATA const u16 ColOff_map_1[] = {
        #include "../../../levels/gen/map_1_so"
    };

    LEVEL_DATA const u8 ColIndex_map_1[] = {
        #include "../../../levels/gen/map_1_sc"
    };

    LEVEL_DATA const u8 ColPatterns_map_1[] = {
        #include "../../../levels/gen/map_1_sp"
    };

    LEVEL_DYNAMIC const u8 DynData_map_1[] = {
        #include "../../../levels/gen/map_1_dt"
    };

    LEVEL_DATA const u8 DynLengths_map_1[] = {
        #include "../../../levels/gen/map_1_dl"
    };

    // Read while LoadLevel runs from the level-code bank.
    LEVEL_GRAPHICS const u8 Metatiles_map_1[] = {
        #include "../../../levels/gen/map_1_mt"
    };

    LEVEL_GRAPHICS const u8 Chr_map_1[] = {
        #include "../../../levels/gen/map_1_chr"
    };

    LEVEL_DATA const u16 Spawns_map_1[] = {
        #include "map_1_spawn"   // build dir when two-player, else levels/gen
    };

    static_assert(sizeof(ColOff_map_1) / sizeof(u16) <= 256, "map_1 has more distinct columns than a u8 index names");
    static_assert(sizeof(Chr_map_1) == 4 * animation::kWindows, "map_1's CHR table isn't four windows");
    static_assert(sizeof(Metatiles_map_1) % 5 == 0, "map_1's metatile table isn't five whole planes");
    static_assert(sizeof(DynLengths_map_1) <= DynRunCapacity,
                  "map_1's dynamic plane has more runs than DYN_RUN_CAPACITY: thin its coins or raise it");

    constexpr Level Levels[] = {
        {ColDict_map_1, ColOff_map_1, ColIndex_map_1, ColPatterns_map_1, sizeof(ColIndex_map_1), kHeight_map_1,
         DynData_map_1, DynLengths_map_1, sizeof(DynLengths_map_1),
         Spawns_map_1, sizeof(Spawns_map_1) / (3 * sizeof(u16)),
         Metatiles_map_1, sizeof(Metatiles_map_1) / 5, Chr_map_1}
    };

    u8 levelHeight = kMaxLevelHeight;   // LoadLevel's; these only cover reads before it
    u8 ringSlots   = kRingSlotsMax < kMaxLevelHeight ? kRingSlotsMax : kMaxLevelHeight;

    NI LEVEL_CODE bool LoadLevel(const u16 n) {
        ColDict  = Levels[n].ColDict;
        ColOff   = Levels[n].ColOff;
        ColPatterns = Levels[n].ColPatterns;
        ColIndex = Levels[n].ColIndex;
        nColumns = Levels[n].nColumns;
        levelHeight = Levels[n].height;
        ringSlots   = kRingSlotsMax < levelHeight ? kRingSlotsMax : levelHeight;
        maxCameraX = nColumns > viewport_mx()
                   ? static_cast<u16>((nColumns - viewport_mx()) << 4) : 0;

        mmc3::SwitchBank(mmc3::window2Control, LevelDynamicBank(n));
        LoadDynamicLayer(Levels[n].DynLengths, Levels[n].DynData, Levels[n].DynRuns);

        LoadMetatilePlanes(Levels[n].Metatiles, Levels[n].nMetatiles);   // LEVEL_GRAPHICS: this bank
        animation::Load(Levels[n].Chr);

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
    // Page and ring sizes live in levels.hpp. PageEnd serves the title preview's
    // immediate fill, which still lays the level out under a page-0 HUD.
    AI static u16 PageEnd(const u16 y) {
#ifdef TARGET_NES
        return y < 30 ? 30 : 60;
#else
        const u16 th = PageRows();
        return static_cast<u16>((y / th + 1) * th);
#endif
    }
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
    NI COLD static u8 AttrByte(const u8* l, const u8* r, const u8 nRows, const u16 y) {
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
        u8 colA[kRingSlotsMax], colB[kRingSlotsMax];   // the shown rows only: [firstRow, firstRow + nRows)
        u8* prev = colA;   // even column of the current pair
        u8* col  = colB;
        u8 tiles[kRingSlotsMax * 2];
        DynamicCursor dyn{ DynLengths, DynData, 0 };
        const u8* statIdx = ColIndex + firstCol;
        for (u16 c = 0; c < firstCol; ++c) dyn.Seek(levelHeight);   // Move's i8 stops at 127 rows
        const u16 nMt  = static_cast<u16>((nTileCols + 1) >> 1);

        for (u16 c = 0; c < nMt; ++c) {
            { u8* t = prev; prev = col; col = t; }   // col: this column; prev: the one before
            StaticRuns stat(ColDict + ColOff[*statIdx++]);
            u8 sTile = 0, sLeft = 0;
            for (u8 r = 0; r < levelHeight; ++r) {
                if (!sLeft) sLeft = stat.Next(sTile);
                --sLeft;
                const u8 d = dyn.Fetch();
                if (const u8 i = static_cast<u8>(r - firstRow); i < nRows) col[i] = d ? d : sTile;
                dyn.Move(1);
            }

            for (u8 h = 0; h < 2; ++h) {
                const u16 x = static_cast<u16>(c * 2 + h);
                if (x >= nTileCols) break;
                for (u8 t = 0; t < nRows * 2; ++t)
                    tiles[t] = MetatileTile(col[t >> 1], h, t & 1);
                WriteTileRunNow(x, kLevelNtRow, tiles, static_cast<u8>(nRows * 2));
            }

            if ((c & 1) || c + 1 == nMt) {   // pair complete (or the lone last column)
                const u8* l = (c & 1) ? prev : col;
                const u8* r = (c & 1) ? col : nullptr;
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
    // One unit, built whole by the main loop and uploaded by the vblank IRQ: a
    // ring row (both tile rows and its attribute row, across the draw window)
    // or a metatile column (the ring's height, its attribute bytes and the slot
    // copies). Fixed shapes, so the NES upload is straight stores.

    constexpr u8 kNoRow = 0xFF;
    constexpr u8 kNoRowPals = 0x0F;   // a half attribute byte off the ring: palette 3 both sides, as the HUD

    // Palette of metatile mt; of level row of col, kNoRow (off the ring) 3, as the HUD.
    AI static u8 Pal(const u8 mt) { return static_cast<u8>(Metatiles_ATTR[mt] & MetatilePaletteMask); }
    AI static u8 PalI(const u8* col, const u8 row) { return row == kNoRow ? u8{3} : Pal(col[row]); }

    // Walks the collision window's columns from m, never null: the camera never
    // shows past its right end, so the last column repeats there, unseen.
    struct WindowWalk {
        u8 d, slot;   // place in the window, and its slot
        AI explicit WindowWalk(const u16 m) {
            u16 dd = static_cast<u16>(m - ColMapBaseCol);
            if (dd >= ColMapWidth()) dd = static_cast<u16>(ColMapWidth() - 1);
            d    = static_cast<u8>(dd);
            slot = static_cast<u8>(ColMapOrigin + d);
            if (slot >= ColMapWidth()) slot = static_cast<u8>(slot - ColMapWidth());
        }
        AI const u8* Take() {   // this column, then on to the next
            const u8* col = SlotCol[slot];
            if (static_cast<u8>(d + 1) < ColMapWidth()) { ++d; if (++slot == ColMapWidth()) slot = 0; }
            return col;
        }
#if PNES_LAYERS > 1
        AI const u8* Take(const u8*& stat) { stat = ColMapStaticColumn(slot); return Take(); }
#endif
    };
    AI static const u8* WindowColumn(const u16 m) { return WindowWalk(m).Take(); }
#if PNES_LAYERS > 1
    AI static const u8* WindowStatic(const u16 m) { return ColMapStaticColumn(WindowWalk(m).slot); }
    // The coin layer's metatile: the composite where a coin sits, else air.
    AI static u8 CoinOnly(const u8 composite, const u8 stat) { return composite != stat ? composite : u8{0}; }
#endif
    // An attribute byte: quadrant rows rt (top) and rb (bottom), halves from l and r.
    AI static u8 AttrValueI(const u8* l, const u8* r, const u8 rt, const u8 rb) {
        return static_cast<u8>(PalI(l, rt) | PalI(r, rt) << 2 | PalI(l, rb) << 4 | PalI(r, rb) << 6);
    }

    // --- Vertical ring ---------------------------------------------------------
    u8 ringTop, ringTopSlot;
    u8 ringColOff;

    AI static u8 RowOfSlotI(const u8 s) {
        const u8 d = s >= ringTopSlot ? static_cast<u8>(s - ringTopSlot)
                                      : static_cast<u8>(s + RingSlots() - ringTopSlot);
        return static_cast<u8>(ringTop + d);
    }
    // Level rows of attribute block b's quadrants; copy: those its bottom-page copy shows.
    AI static void BlockRowsI(const u8 b, const bool copy, u8& rt, u8& rb) {
        const u8 s0 = static_cast<u8>(b * 2), s1 = static_cast<u8>(s0 + 1);
        rt = s0 < RingSlots() && (!copy || HasCopy(s0)) ? RowOfSlotI(s0) : kNoRow;
        rb = s1 < RingSlots() && (!copy || HasCopy(s1)) ? RowOfSlotI(s1) : kNoRow;
    }
    AI static u16 CopyRows(const bool copy) { return copy ? PageRows() : 0; }

    // Ring metatile positions across: RingTiles() / 2 (NES 32).
#ifdef TARGET_NES
    constexpr u16 kRingTilesMax = 64;
    AI static u16 RingPos(const u16 m) { return static_cast<u16>((m + ringColOff) & 31); }
#else
#ifdef PNES_FIXED_VIEWPORT
    // Exactly RingTiles(): the GBA's IWRAM has no room for the runtime cap.
    constexpr u16 kRingTilesMax = static_cast<u16>((((video::viewport_tx() < 32 ? 32u : video::viewport_tx()) + 3u) & ~3u) * 2);
#else
    constexpr u16 kRingTilesMax = 512;   // runtime viewports: ColMapWidth's cap
#endif
    AI static u16 RingPos(const u16 m) { return static_cast<u16>((m + ringColOff) % (RingTiles() >> 1)); }
#endif
    constexpr u8 kColRows   = static_cast<u8>(PageRows());   // a column covers the page
    constexpr u8 kColBlocks = static_cast<u8>((PageRows() + 3) >> 2);

    // --- Unit buffers ----------------------------------------------------------
    // Row: two halves of RingTiles(), its top tile row then its bottom.
    static u8 rowTiles[2 * kRingTilesMax];
    static u8 rowAttr[kRingTilesMax / 4];
    // Column: the left tile column top down, then the right; slot 0's copy (L, R)
    // then the last slot's; attribute blocks top down, then the two copies'.
    static u8 colTiles[2 * kColRows];
    static u8 colCopy[8];
    static u8 colAttr[kColBlocks + 2];
#if PNES_LAYERS > 1
    // Layered: the buffers above are the coin layer; these are the statics under it.
    static u8 rowTiles0[2 * kRingTilesMax];
    static u8 rowAttr0[kRingTilesMax / 4];
    static u8 colTiles0[2 * kColRows];
    static u8 colAttr0[kColBlocks];
#endif
#ifdef TARGET_NES
    static u16 rowAddr[6];                    // top tile row UL, UR; attributes UL, UR; bottom tile row UL, UR (copies: BL, BR)
    static u16 colAddr[6 + kColBlocks + 2];   // tiles L, R; copies; attributes
#else
    static u16 rowY;     // the unit's top tile row
    static u16 colX;     // the unit's left tile column (ring)
    static u8  colCopyY[2];
#endif
    // A ring tile x, and the bottom tile row's offset in rowTiles.
#ifdef TARGET_NES
    using RingX = u8;
    constexpr u8 RowHalf() { return 64; }
    AI static RingX WrapX(const RingX x) { return static_cast<RingX>(x & 63); }
#else
    using RingX = u16;
    AI static u16 RowHalf() { return RingTiles(); }
    AI static RingX WrapX(const RingX x) { return x >= RingTiles() ? static_cast<RingX>(x - RingTiles()) : x; }
#endif

    enum : u8 { kUnitRow = 1, kUnitCol = 2 };
    static u8  unitKind, unitEntry, unitSeq;
    static u16 unitCol;
    static atomic bool unitReady;   // built: the next vblank uploads it
    static atomic bool unitDone;    // uploaded: the next pass retires it

    // --- Pending rows ----------------------------------------------------------
    // Entry e: slot e, or past the ring the copy of slot 0, then of the last slot.
    constexpr u8 kEntryCap = kRingSlotsMax + 2;
    constexpr u8 kNoEntry  = 0xFF;
    static bool pend[kEntryCap];
    static u8   markSeq[kEntryCap];   // bumped per mark: an upload retires only what it wrote

    AI static u8 EntrySlot(const u8 e) {
        return e < RingSlots() ? e : (e == RingSlots() ? 0 : static_cast<u8>(RingSlots() - 1));
    }
    AI static void MarkEntry(const u8 e) { pend[e] = true; ++markSeq[e]; }
    // Slot s now holds another row: it, and its copy if it has one, rewrite.
    AI static void MarkSlot(const u8 s) {
        MarkEntry(s);
        if (HasCopy(s)) MarkEntry(s ? static_cast<u8>(RingSlots() + 1) : RingSlots());
    }

    // --- Draw window -----------------------------------------------------------
    // Metatile columns kept drawn: the collision window less a column either
    // side, pair-aligned, so its data is always there. [drawnL, drawnR) are written.
    // A column is drawn whole (every slot, its attributes, the copies) before it
    // counts: rows write only the window, and their fixed-size upload leaves
    // stale bytes past it, which this rewrites before they can show.
    static u16 drawnL, drawnR;
    static u16 lastCamX;
    static bool scrollRight = true;
    bool ringSpareBelow = true;

    AI static u16 DrawLeft() {
        const u16 cm = static_cast<u16>(cameraX >> 4);
        return cm > 2 ? static_cast<u16>((cm - 2) & ~1u) : 0;
    }
    AI static u16 DrawWidth() { return static_cast<u16>(ColMapWidth() - 2); }

    // Moves the resident rows with the camera, the spare slot on ringSpareBelow's side.
    AI static void UpdateRing() {
        const u8 S = RingSlots();
        if (S >= levelHeight) return;   // the whole level is resident
        const u16 cy = cameraY;
        const i16 v0 = static_cast<i16>(cy >> 4);
        const i16 v1 = static_cast<i16>((cy + PlayfieldPx() - 1) >> 4);
        i16 t = ringTop;
        if (ringSpareBelow) { if (t < v1 + 2 - S) t = static_cast<i16>(v1 + 2 - S); }
        else                { if (t > v0 - 1)     t = static_cast<i16>(v0 - 1); }
        if (t > v0)         t = v0;
        if (t < v1 - S + 1) t = static_cast<i16>(v1 - S + 1);
        if (t > levelHeight - S) t = levelHeight - S;
        if (t < 0) t = 0;
        while (ringTop < t) {
            const u8 s = ringTopSlot;
            ++ringTop;
            ringTopSlot = s + 1 == S ? 0 : static_cast<u8>(s + 1);
            MarkSlot(s);
        }
        while (ringTop > t) {
            --ringTop;
            ringTopSlot = ringTopSlot ? static_cast<u8>(ringTopSlot - 1) : static_cast<u8>(S - 1);
            MarkSlot(ringTopSlot);
        }
    }

    // The pending entry the view needs soonest (ties: lower entry); kNoEntry if none.
    // A copied slot's copy shows at its edge a row before the slot itself does.
    AI static u8 PickRow(u8& best) {
        const u8 v0 = static_cast<u8>(cameraY >> 4);
        const u8 v1 = static_cast<u8>((cameraY + PlayfieldPx() - 1) >> 4);
        u8 pick = kNoEntry;
        best = 0xFF;
        for (u8 e = 0; e < kEntryCap; ++e) {
            if (!pend[e]) continue;
            const u8 s   = EntrySlot(e);
            const u8 row = RowOfSlotI(s);
            u8 dist = row < v0 ? static_cast<u8>(v0 - row) : (row > v1 ? static_cast<u8>(row - v1) : 0);
            if (HasCopy(s)) {
                const u8 edge = s ? v0 : v1;
                if (e >= RingSlots()) dist = row > edge ? static_cast<u8>(row - edge) : static_cast<u8>(edge - row);
                else if (s ? row <= edge : row >= edge) ++dist;
            }
            if (dist < best) { best = dist; pick = e; }
        }
        return pick;
    }

    // Builds entry e's row across the draw window. The buffer's other ring
    // positions keep old bytes: they upload unseen (see the draw window).
    NI STREAM static void BuildRow(const u8 e) {
        profile(SRow);
        const u8 s = EntrySlot(e);
        const bool copy = e >= RingSlots();
        const u8 row = RowOfSlotI(s);
        const u8 b = static_cast<u8>(s >> 1);
        u8 rt, rb;
        BlockRowsI(b, copy, rt, rb);
        const u16 dl = DrawLeft();
        RingX x = static_cast<RingX>(RingPos(dl) * 2);   // the pair's left tile; dl is even
        WindowWalk walk(dl);
        // The attribute byte: this row's palettes, and its block partner's.
        const bool low = s & 1;                          // this row is the block's lower half
        const u8 partner = low ? rt : rb;                // kNoRow: palette 3, as the HUD
        // Pairs rounded up: an odd window (3DS 31, GBA 21) still gets its last column.
#if PNES_LAYERS > 1
        // Metatile quadrants: UL, BL across the top, UR, BR across the bottom.
        const auto put = [](u8* t, const RingX px, const u8 ml, const u8 mr) {
            t[px]                  = Metatiles_UL[ml];
            t[px + 1]              = Metatiles_BL[ml];
            t[px + 2]              = Metatiles_UL[mr];
            t[px + 3]              = Metatiles_BL[mr];
            t[px + RowHalf()]      = Metatiles_UR[ml];
            t[px + RowHalf() + 1]  = Metatiles_BR[ml];
            t[px + RowHalf() + 2]  = Metatiles_UR[mr];
            t[px + RowHalf() + 3]  = Metatiles_BR[mr];
        };
        const auto attr = [=](const u8* l, const u8* r) {
            const u8 own = static_cast<u8>(Pal(l[row]) | Pal(r[row]) << 2);
            const u8 oth = partner == kNoRow ? kNoRowPals : static_cast<u8>(Pal(l[partner]) | Pal(r[partner]) << 2);
            return low ? static_cast<u8>(oth | own << 4) : static_cast<u8>(own | oth << 4);
        };
        #pragma clang loop unroll(disable)
        for (u8 n = static_cast<u8>((DrawWidth() + 1) >> 1); n; --n) {   // a pair: one attribute byte
            const u8 *ls, *rs;
            const u8* l = walk.Take(ls);
            const u8* r = walk.Take(rs);
            put(rowTiles, x, CoinOnly(l[row], ls[row]), CoinOnly(r[row], rs[row]));
            put(rowTiles0, x, ls[row], rs[row]);
            rowAttr[x >> 2]  = attr(l, r);
            rowAttr0[x >> 2] = attr(ls, rs);
            x = WrapX(static_cast<RingX>(x + 4));
        }
#else
        #pragma clang loop unroll(disable)
        for (u8 n = static_cast<u8>((DrawWidth() + 1) >> 1); n; --n) {   // a pair: one attribute byte
            const u8* l = walk.Take();
            const u8* r = walk.Take();
            const u8 ml = l[row], mr = r[row];
            rowTiles[x]                  = Metatiles_UL[ml];   // metatile quadrants: UL, BL across the top
            rowTiles[x + 1]              = Metatiles_BL[ml];
            rowTiles[x + 2]              = Metatiles_UL[mr];
            rowTiles[x + 3]              = Metatiles_BL[mr];
            rowTiles[x + RowHalf()]      = Metatiles_UR[ml];   // UR, BR across the bottom
            rowTiles[x + RowHalf() + 1]  = Metatiles_BR[ml];
            rowTiles[x + RowHalf() + 2]  = Metatiles_UR[mr];
            rowTiles[x + RowHalf() + 3]  = Metatiles_BR[mr];
            const u8 own = static_cast<u8>(Pal(ml) | Pal(mr) << 2);
            const u8 oth = partner == kNoRow ? kNoRowPals : static_cast<u8>(Pal(l[partner]) | Pal(r[partner]) << 2);
            rowAttr[x >> 2] = low ? static_cast<u8>(oth | own << 4) : static_cast<u8>(own | oth << 4);
            x = WrapX(static_cast<RingX>(x + 4));
        }
#endif
        const u16 y = static_cast<u16>(s * 2 + CopyRows(copy));
#ifdef TARGET_NES
        const u16 y1 = static_cast<u16>(y + 1);
        rowAddr[0] = NtAddr(0, y);  rowAddr[1] = NtAddr(32, y);
        rowAddr[2] = AtAddr(0, y);  rowAddr[3] = AtAddr(32, y);
        rowAddr[4] = NtAddr(0, y1); rowAddr[5] = NtAddr(32, y1);
#else
        rowY = y;
#endif
        unitKind  = kUnitRow;
        unitEntry = e;
        unitSeq   = markSeq[e];
    }

    // Builds metatile column m at its ring position: every slot's current row,
    // the pair's attribute bytes, and both slot copies.
    NI STREAM static void BuildCol(const u16 m) {
        profile(SCol);
        const u8 S = RingSlots();
        const u8* col = WindowColumn(m);
        const bool odd = m & 1;
        const u8* l = odd ? WindowColumn(static_cast<u16>(m - 1)) : col;   // the attribute pair
        const u8* r = odd ? col : WindowColumn(static_cast<u16>(m + 1));
        const u16 x = static_cast<u16>(RingPos(m) * 2);
        // Down the ring from its top slot: each slot's tiles, and the pair's
        // palettes for it (low 2 bits left, next 2 right); slots past the ring
        // show metatile 0 under palette 3, as the HUD.
        static u8 pal[kColRows / 2 + 1];   // static: indexed directly, not through the soft stack
        const auto put = [](const u8 k, const u8 mt) {
            const u8 t = static_cast<u8>(k * 2);
            colTiles[t]                                    = Metatiles_UL[mt];   // metatile quadrants: UL, UR down the left
            colTiles[static_cast<u8>(t + 1)]               = Metatiles_UR[mt];
            colTiles[static_cast<u8>(kColRows + t)]        = Metatiles_BL[mt];   // BL, BR down the right
            colTiles[static_cast<u8>(kColRows + t + 1)]    = Metatiles_BR[mt];
        };
#if PNES_LAYERS > 1
        const auto put0 = [](const u8 k, const u8 mt) {   // as put, for the statics
            const u8 t = static_cast<u8>(k * 2);
            colTiles0[t]                          = Metatiles_UL[mt];
            colTiles0[t + 1]                      = Metatiles_UR[mt];
            colTiles0[kColRows + t]               = Metatiles_BL[mt];
            colTiles0[kColRows + t + 1]           = Metatiles_BR[mt];
        };
        static u8 pal0[kColRows / 2 + 1];
        const u8* scol = WindowStatic(m);
        const u8* ls = odd ? WindowStatic(static_cast<u16>(m - 1)) : scol;
        const u8* rs = odd ? scol : WindowStatic(static_cast<u16>(m + 1));
#endif
        u8 row = ringTop, k = ringTopSlot;
        #pragma clang loop unroll(disable)
        for (u8 n = S; n; --n) {
#if PNES_LAYERS > 1
            put(k, CoinOnly(col[row], scol[row]));
            put0(k, scol[row]);
            pal0[k] = static_cast<u8>(Pal(ls[row]) | Pal(rs[row]) << 2);
#else
            put(k, col[row]);
#endif
            pal[k] = static_cast<u8>(Pal(l[row]) | Pal(r[row]) << 2);
            ++row;
            if (++k == S) k = 0;
        }
        #pragma clang loop unroll(disable)
        for (k = S; k < kColRows / 2; ++k) { put(k, 0); pal[k] = kNoRowPals; }
#if PNES_LAYERS > 1
        for (k = S; k < kColRows / 2; ++k) { put0(k, 0); pal0[k] = kNoRowPals; }
#endif
        pal[kColRows / 2] = kNoRowPals;                       // the last block's missing half
        #pragma clang loop unroll(disable)
        for (u8 b = 0; b < kColBlocks; ++b)
            colAttr[b] = static_cast<u8>(pal[b * 2] | pal[b * 2 + 1] << 4);
#if PNES_LAYERS > 1
        pal0[kColRows / 2] = kNoRowPals;
        for (u8 b = 0; b < kColBlocks; ++b)
            colAttr0[b] = static_cast<u8>(pal0[b * 2] | pal0[b * 2 + 1] << 4);
#endif
        const u8 last = static_cast<u8>(S - 1);
        for (u8 c = 0; c < 2; ++c) {   // the copies: slot 0's, then the last slot's
            const u8 cs = c ? last : 0;
            colCopy[c * 4]     = colTiles[cs * 2];   // a copy shows its slot's tiles
            colCopy[c * 4 + 1] = colTiles[cs * 2 + 1];
            colCopy[c * 4 + 2] = colTiles[kColRows + cs * 2];
            colCopy[c * 4 + 3] = colTiles[kColRows + cs * 2 + 1];
            const u8 s0 = static_cast<u8>(cs & ~1u), s1 = static_cast<u8>(s0 + 1);   // its block's slots
            const u8 p0 = HasCopy(s0) ? pal[s0] : kNoRowPals;   // only copied slots show there
            const u8 p1 = s1 < S && HasCopy(s1) ? pal[s1] : kNoRowPals;
            colAttr[kColBlocks + c] = static_cast<u8>(p0 | p1 << 4);
        }
#ifdef TARGET_NES
        const u16 cy = static_cast<u16>(PageRows() + last * 2);
        colAddr[0] = NtAddr(x, 0);          colAddr[1] = NtAddr(x + 1, 0);
        colAddr[2] = NtAddr(x, PageRows()); colAddr[3] = NtAddr(x + 1, PageRows());
        colAddr[4] = NtAddr(x, cy);         colAddr[5] = NtAddr(x + 1, cy);
        for (u8 b = 0; b < kColBlocks; ++b) colAddr[6 + b] = AtAddr(x, static_cast<u16>(b * 4));
        colAddr[6 + kColBlocks]     = AtAddr(x, PageRows());
        colAddr[6 + kColBlocks + 1] = AtAddr(x, cy);
#else
        colX = x;
        colCopyY[0] = 0;
        colCopyY[1] = last;
#endif
        unitKind = kUnitCol;
        unitCol  = m;
    }

    // Retires the unit the last vblank uploaded.
    AI static void Retire() {
        if (!unitDone) return;
        unitDone = false;
        if (unitKind == kUnitRow) {
            if (markSeq[unitEntry] == unitSeq) pend[unitEntry] = false;   // not re-marked since
        } else if (unitKind == kUnitCol) {
            if (unitCol == drawnR)          drawnR = static_cast<u16>(drawnR + 1);
            else if (unitCol + 1 == drawnL) drawnL = unitCol;
        }
    }

    NI STREAM void StreamFrame() {
        // A built unit not yet up is kept: it goes next vblank, never rebuilt.
        // The IRQ only clears unitReady, so a false here holds until we build.
        const bool waiting = unitReady;
        if (!waiting) Retire();
        if (cameraX != lastCamX) { scrollRight = cameraX > lastCamX; lastCamX = cameraX; }
        UpdateRing();

        const u16 dl = DrawLeft();
        const u16 dr = static_cast<u16>(dl + DrawWidth());
        if (drawnR <= dl || drawnL >= dr) { drawnL = drawnR = dl; }   // no overlap: start over
        else { if (drawnL < dl) drawnL = dl; if (drawnR > dr) drawnR = dr; }

        if (waiting) return;
        u8 dist;
        const u8 e = PickRow(dist);
        const bool needR = drawnR < dr, needL = drawnL > dl;
        // A column about to enter the view beats an off-screen row: a row the
        // ring keeps re-marking (rocking spare slot) would starve it otherwise.
        const u16 cm = static_cast<u16>(cameraX >> 4);
        const bool urgent = (needR && drawnR <= static_cast<u16>(((cameraX + video::viewport_px() - 1) >> 4) + 1))
                         || (needL && drawnL >= cm);
        if (e != kNoEntry && (dist == 0 || (!urgent && dist <= 2) || (!needR && !needL))) BuildRow(e);
        else if (needR || needL) BuildCol(needR && (scrollRight || !needL) ? drawnR : static_cast<u16>(drawnL - 1));
        else return;   // nothing to write
        unitReady = true;
    }

    NI LEVEL_CODE void StreamSeed(const u8 viewSlot) {   // setup only: lives with the level code
        const u8 S = RingSlots();
        const i16 v0 = static_cast<i16>(cameraY >> 4);
        const i16 v1 = static_cast<i16>((cameraY + PlayfieldPx() - 1) >> 4);
        i16 t = static_cast<i16>(v0 - ((S - (v1 - v0 + 1)) >> 1));   // spare slots either side of the view
        if (t > levelHeight - S) t = levelHeight - S;
        if (t < 0) t = 0;
        // t <= v0 < t + S, so the view's top row lands in viewSlot.
        u8 k = viewSlot == kNotResident ? static_cast<u8>(t) : static_cast<u8>(viewSlot + S - (v0 - t));
        while (k >= S) k = static_cast<u8>(k - S);
        ringTop     = static_cast<u8>(t);
        ringTopSlot = k;
        for (bool& p : pend) p = false;
        drawnL = drawnR = DrawLeft();
        lastCamX = cameraX;
        unitReady = false;
        unitDone  = false;
        unitKind = 0;
    }

    bool StreamUnitReady() { return unitReady; }

#ifdef TARGET_NES
    // The title's ring preview (rendering off), framed by PreviewPlacePlayers:
    // the camera's column at UL's left edge, its top row under the HUD band.
    u8 previewBelow[40];

    NI LEVEL_CODE void PreviewSeed() {
        const u16 firstCol = static_cast<u16>(cameraX >> 4);
        ringColOff = static_cast<u8>(-firstCol & 31);
        ColMapSeedAt(firstCol);
        StreamSeed(static_cast<u8>(kHudRows));
    }

    // UL's columns, as setup draws them. Then the HUD band over the slots above
    // the view, blank as play's. The copies, under OPTIONS, blank: play rewrites
    // them (StreamRestale).
    NI MINSIZE STREAM void StreamPreview() {   // setup, rendering off: size over speed
        const u16 firstCol = static_cast<u16>(cameraX >> 4);
        constexpr u8 kCols = 16;
        for (u8 i = 0; i < kCols; ++i) {
            BuildCol(static_cast<u16>(firstCol + i));
            unitReady = true;
            UploadStreamUnit();
        }
        unitDone = false;   // counted here, not by Retire
        drawnL = firstCol;
        drawnR = static_cast<u16>(firstCol + kCols);

        constexpr u8 kBlank = windows::ui + blob::ui::hud_whitespace;
        for (u8 y = 0; y < kHudRows * 2; ++y)
            ppu::WriteRepeatedToNameTable(NtAddr(0, y), kBlank, 32, 0);
        constexpr u8 kCopyRows[] = {0, 1, 28, 29};
        for (const u8 r : kCopyRows)
            ppu::WriteRepeatedToNameTable(NtAddr(0, static_cast<u16>(PageRows() + r)), kBlank, 32, 0);

        // The row under the view, which the title's slide shows under the band.
        const u16 next = static_cast<u16>((cameraY + PlayfieldPx()) >> 4);
        const u8  row  = static_cast<u8>(next < levelHeight ? next : levelHeight - 1);
        for (u8 c = 0; c < kCols; c += 2) {
            const u8* l = WindowColumn(static_cast<u16>(firstCol + c));
            const u8* r = WindowColumn(static_cast<u16>(firstCol + c + 1));
            u8* t = previewBelow + c * 2;
            t[0] = Metatiles_UL[l[row]]; t[1] = Metatiles_BL[l[row]];
            t[2] = Metatiles_UL[r[row]]; t[3] = Metatiles_BL[r[row]];
            previewBelow[32 + (c >> 1)] = static_cast<u8>(Pal(l[row]) | Pal(r[row]) << 2 | 0xF0);
        }
        for (u8 x = 0; x < 32; x += 4) {
            ppu::WriteSingleToAttributeTable(AtAddr(x, 0), 0xff);
            ppu::WriteSingleToAttributeTable(AtAddr(x, PageRows()), 0xff);
            ppu::WriteSingleToAttributeTable(AtAddr(x, static_cast<u16>(PageRows() + 28)), 0xff);
        }
    }

    // Slots something else drew over (the title's HUD band), and the copies.
    NI COLD void StreamRestale(const u8 slots) {
        const u8 S = RingSlots();
        for (u8 s = 0; s < slots && s < S; ++s) MarkSlot(s);
        if (HasCopy(0))     MarkEntry(S);
        if (HasCopy(S - 1)) MarkEntry(static_cast<u8>(S + 1));
    }

    NI LEVEL_CODE bool StreamIdle() {
        if (unitReady) return false;
        for (const bool p : pend) if (p) return false;
        const u16 dl = DrawLeft();
        return drawnL <= dl && drawnR >= static_cast<u16>(dl + DrawWidth());
    }
#endif

    // --- Upload (vblank, or setup with rendering off) -------------------------
    FIXED void UploadStreamUnit() {
        if (!unitReady) return;
        SHADOW(ppu::PPUMASK) {
            ppu::PPUMASK = 0;
#ifdef TARGET_NES
            // Each write inlined whole: straight stores.
            if (unitKind == kUnitRow) {
                ppu::WriteFromBufferToNameTable<32>(rowAddr[0], rowTiles,      32, 0);   // top tile row
                ppu::WriteFromBufferToNameTable<32>(rowAddr[1], rowTiles + 32, 32, 0);
                ppu::WriteFromBufferToNameTable<32>(rowAddr[4], rowTiles + 64, 32, 0);   // bottom tile row
                ppu::WriteFromBufferToNameTable<32>(rowAddr[5], rowTiles + 96, 32, 0);
                ppu::WriteFromBufferToAttributeTable<8>(rowAddr[2], rowAttr,     8, 0);
                ppu::WriteFromBufferToAttributeTable<8>(rowAddr[3], rowAttr + 8, 8, 0);
            } else {
                ppu::WriteFromBufferToNameTable<kColRows>(colAddr[0], colTiles,            kColRows, 1);
                ppu::WriteFromBufferToNameTable<kColRows>(colAddr[1], colTiles + kColRows, kColRows, 1);
                for (u8 c = 0; c < 4; ++c)   // the slot copies, L then R
                    ppu::WriteFromBufferToNameTable<2>(colAddr[2 + c], colCopy + c * 2, 2, 1);
                for (u8 b = 0; b < kColBlocks + 2; ++b)
                    ppu::WriteSingleToAttributeTable(colAddr[6 + b], colAttr[b]);
                ppu::PPUCTRL = ppu::PPUCTRL & ~ppu::ctrl::POLARITY;   // back to +1
            }
#else
            // The unit's buffers are the coin layer's; one layer folds it onto 0.
            const auto upRow = [](const u8* tiles, const u8* attr, const u8 layer) {
                const u16 RT = RingTiles(), page = static_cast<u16>(RT >> 1);
                for (u8 h = 0; h < 2; ++h) {
                    const u16 x0 = static_cast<u16>(h * page);
                    ppu::WriteFromBufferToNameTable({x0, rowY}, tiles + x0, static_cast<u8>(page), 0, layer);
                    ppu::WriteFromBufferToNameTable({x0, static_cast<u16>(rowY + 1)}, tiles + RT + x0, static_cast<u8>(page), 0, layer);
                }
                for (u16 q = 0; q < (RT >> 2); ++q)
                    ppu::WriteSingleToAttributeTable({static_cast<u16>(q * 4), rowY}, attr[q], layer);
            };
            const auto upCol = [](const u8* tiles, const u8* attr, const u8 layer) {
                ppu::WriteFromBufferToNameTable({colX, 0}, tiles, kColRows, 1, layer);
                ppu::WriteFromBufferToNameTable({static_cast<u16>(colX + 1), 0}, tiles + kColRows, kColRows, 1, layer);
                for (u8 b = 0; b < kColBlocks; ++b)
                    ppu::WriteSingleToAttributeTable({colX, static_cast<u16>(b * 4)}, attr[b], layer);
            };
            if (unitKind == kUnitRow) {
                upRow(rowTiles, rowAttr, kCoinLayer);
#if PNES_LAYERS > 1
                upRow(rowTiles0, rowAttr0, 0);
#endif
            } else {
                upCol(colTiles, colAttr, kCoinLayer);
#if PNES_LAYERS > 1
                upCol(colTiles0, colAttr0, 0);
#endif
                if (kWrapCopies) {
                    for (u8 c = 0; c < 2; ++c) {
                        const u16 y = static_cast<u16>(PageRows() + colCopyY[c] * 2);
                        ppu::WriteFromBufferToNameTable({colX, y}, colCopy + c * 4, 2, 1);
                        ppu::WriteFromBufferToNameTable({static_cast<u16>(colX + 1), y}, colCopy + c * 4 + 2, 2, 1);
                        ppu::WriteSingleToAttributeTable({colX, y}, colAttr[kColBlocks + c]);
                    }
                }
            }
#endif
        }
        unitReady = false;
        unitDone = true;
    }

    NI COLD AttrWrite AttrAt(const u16 col, const u8 slot, const bool copy) {   // once a coin: cold
        const u8 b = static_cast<u8>(slot >> 1);
        u8 rt, rb;
        BlockRowsI(b, copy, rt, rb);
        const u16 pm = static_cast<u16>(col & ~1u);
        const u8 v = AttrValueI(WindowColumn(pm), WindowColumn(static_cast<u16>(pm + 1)), rt, rb);
        const u16 y = static_cast<u16>(b * 4 + CopyRows(copy));
#ifdef TARGET_NES
        return { AtAddr(static_cast<u16>(RingPos(pm) * 2), y), v };
#else
        return { { static_cast<u16>(RingPos(pm) * 2), y }, v };
#endif
    }
}
