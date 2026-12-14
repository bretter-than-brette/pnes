#include "collision_map.hpp"

#include "levels.hpp"                  // levelHeight, kHudRows
#include "../../graphics/metatiles.hpp"   // GetMetatileCollisions, MetatileCollision
#include "../../banks.hpp"             // LEVEL_CODE
#include <pnes/logger.hpp>             // profile

#include <array>

using namespace br0::intsh;

namespace demo::level {

// Composite-metatile window: ViewMap[slot*levelHeight + row] holds the metatile
// for that cell (dynamic over static). Queries read the cells directly.
#ifdef TARGET_NES
#define colmap_cold __attribute__((section(".bss")))
#else
#define colmap_cold
#endif

colmap_cold u8  ViewMap[kColMapWidth * kMaxLevelHeight];
colmap_cold u16 ColMapBaseCol;
colmap_cold u8  ColMapOrigin;
colmap_cold u8* SlotCol[kColMapWidth];   // ViewMap + slot * levelHeight; ColMapSeed sets them

#if PNES_LAYERS > 1
// The window's static columns, decoded: the layer under the coins reads any row.
u8 StatMap[kColMapWidth * kMaxLevelHeight];
#endif


namespace {
    colmap_cold Cursor        colLeftStat;
    colmap_cold Cursor        colRightStat;
    colmap_cold DynamicCursor colLeftDyn;
    colmap_cold DynamicCursor colRightDyn;

    colmap_cold const u8* ColStatBase[kColMapWidth];

    colmap_cold const u8* ColRunLen[kColMapWidth];    // -> DynLengths
    colmap_cold u8*       ColRunData[kColMapWidth];   // -> DynData
    colmap_cold u8        ColRunProg[kColMapWidth];

    colmap_cold u16 ColMapMaxBase;

    colmap_cold u16 ColMapBasePx;                   // ColMapBaseCol * 16

    constexpr u8 kNoSlot = 0xFF;
}

colmap_cold CoinPick coinPick;

// Per player: the cells last scanned held no coin, so skip until they change.
// Arrays per field, not per player: who indexes them directly.
colmap_cold static u8   gateA[2], gateB[2], gateT[2], gateBot[2];   // keyed by slot: reset on slides
colmap_cold static bool gateDry[2];

colmap_cold CellBox cells;

// Static runs decode into the slot, then the dynamic runs lay coins over them.
// Both go a run at a time: air merges into long runs, a coin is a run of one.
NI LEVEL_CODE void ColMapStamp(const u8 slot, Cursor& stat, DynamicCursor& dyn) {
    u8* col = SlotCol[slot];

    const u8* stok = stat.Column();
    ColStatBase[slot] = stok;
    ColRunLen[slot]   = dyn.lp;
    ColRunData[slot]  = dyn.dp;
    ColRunProg[slot]  = dyn.progress;

    {
        StaticRuns runs(stok);
        u8 tile;
        #pragma clang loop unroll(disable)
        for (u8 r = 0; r < levelHeight;) {
            const u8 end = static_cast<u8>(r + runs.Next(tile));
            #pragma clang loop unroll(disable)
            for (; r != end; r++) col[r] = tile;
        }
    }
#if PNES_LAYERS > 1
    {
        u8* scol = StatMap + (col - ViewMap);
        #pragma clang loop unroll(disable)
        for (u8 r = 0; r < levelHeight; r++) scol[r] = col[r];
    }
#endif

    const u8* dlen = dyn.lp;
    u8*       ddat = dyn.dp;
    u8        dp   = dyn.progress;

    #pragma clang loop unroll(disable)
    for (u8 r = 0; r < levelHeight;) {
        u8 n = static_cast<u8>(*dlen - dp);   // cells left in this run (runs are >= 1)
        if (n > levelHeight - r) n = static_cast<u8>(levelHeight - r);
        const u8 end = static_cast<u8>(r + n);
        if (const u8 d = *ddat) {             // dynamic-over-static
            #pragma clang loop unroll(disable)
            for (; r != end; r++) col[r] = d;
        } else {
            r = end;
        }
        dp = static_cast<u8>(dp + n);
        if (dp >= *dlen) { ++dlen; ++ddat; dp = 0; }
    }

    ++stat.ip;
    dyn.lp       = dlen;
    dyn.dp       = ddat;
    dyn.progress = dp;
}

// Moves a dynamic cursor k cells forward, a run at a time.
AI static void DynSkip(DynamicCursor& c, u8 k) {
    #pragma clang loop unroll(disable)
    while (k) {
        const u8 left = static_cast<u8>(*c.lp - c.progress);
        if (k < left) { c.progress = static_cast<u8>(c.progress + k); return; }
        k = static_cast<u8>(k - left);
        ++c.lp; ++c.dp; c.progress = 0;
    }
}

NI LEVEL_CODE void ColMapSeed(const u16 leftCol, Cursor stat, DynamicCursor dyn) {
    ColMapBaseCol = leftCol;
    ColMapOrigin  = 0;
    ColMapMaxBase = nColumns > ColMapWidth()
                  ? static_cast<u16>(nColumns - ColMapWidth()) : 0;
    colLeftStat   = stat;          // leftmost held column (base), row 0
    colLeftDyn    = dyn;
    ColMapBasePx  = static_cast<u16>(leftCol << 4);
    gateDry[0] = gateDry[1] = false;
    cexpr(PNES_FIXED_VIEWPORT) auto width = ColMapWidth();
    #pragma clang loop unroll(disable)   // unrolled, this was 4.6KB of level-code bank
    for (u8 i = 0; i < width; i++) {
        SlotCol[i] = ViewMap + i * levelHeight;
        ColMapStamp(i, stat, dyn);     // leaves stat/dyn at the next column
    }
    colRightStat = stat;               // first column past the window, row 0
    colRightDyn  = dyn;
}

NI LEVEL_CODE void ColMapSeedAt(const u16 camLeftCol) {
    const u16 maxBase = nColumns > ColMapWidth() ? static_cast<u16>(nColumns - ColMapWidth()) : 0;
    u16 base = camLeftCol > 4 ? static_cast<u16>(camLeftCol - 4) : 0;   // ColMapTrack's lead
    if (base > maxBase) base = maxBase;
    DynamicCursor dyn{ DynLengths, DynData, 0 };
    for (u16 c = 0; c < base; ++c) DynSkip(dyn, levelHeight);
    ColMapSeed(base, { ColIndex + base }, dyn);
}

AI
static void AdvancePairBackward(Cursor& s, DynamicCursor& d) {
    --s.ip;
    const u8* dlp  = d.lp;  u8* ddp = d.dp;  u8 dprog = d.progress;
    #pragma clang loop unroll(disable)
    for (u8 n = levelHeight; n != 0;) {   // a run at a time
        if (dprog == 0) {
            if (dlp == DynLengths) break;
            --dlp; --ddp; dprog = *dlp;
        }
        const u8 k = dprog < n ? dprog : n;
        dprog = static_cast<u8>(dprog - k);
        n     = static_cast<u8>(n - k);
    }
    d.lp = dlp; d.dp = ddp; d.progress = dprog;
}

// One column per call. Slots keep their column's start cursors, and a stamp
// ends at the next column's, so sliding right walks nothing.
NI LEVEL_CODE static void ColMapSlideTo(const u16 desired) {
    if (ColMapBaseCol < desired) {             // window slides right
        ColMapSlideRight(colRightStat, colRightDyn);      // base++; cursors move past it
        const u8 s = ColMapOrigin;                        // the new base's slot
        colLeftStat.ip = ColIndex + ColMapBaseCol;
        colLeftDyn     = { ColRunLen[s], ColRunData[s], ColRunProg[s] };
    }
    else {                                     // window slides left
        AdvancePairBackward(colLeftStat, colLeftDyn);     // entering column
        const u8 e = ColMapOrigin == 0 ? static_cast<u8>(ColMapWidth() - 1)
                                       : static_cast<u8>(ColMapOrigin - 1);   // evicted slot
        colRightStat.ip = ColIndex + ColMapBaseCol + ColMapWidth() - 1;   // evicted column is next past the window
        colRightDyn     = { ColRunLen[e], ColRunData[e], ColRunProg[e] };
        ColMapSlideLeft(colLeftStat, colLeftDyn);         // base--
    }
}

NI LEVEL_CODE void ColMapTrack(const u16 camLeftCol) {
    u16 desired = camLeftCol > 4 ? static_cast<u16>(camLeftCol - 4) : 0;
    if (desired > ColMapMaxBase) desired = ColMapMaxBase;   // hoisted, see its decl
    if (ColMapBaseCol != desired) ColMapSlideTo(desired);
}

LEVEL_CODE void ColMapSlideRight(Cursor& newRightStat, DynamicCursor& newRightDyn) {
    ColMapStamp(ColMapOrigin, newRightStat, newRightDyn);
    ColMapBaseCol++;
    ColMapBasePx = static_cast<u16>(ColMapBasePx + 16);
    if (++ColMapOrigin >= ColMapWidth()) ColMapOrigin = 0;
    gateDry[0] = gateDry[1] = false;   // gates are keyed by slot
}

LEVEL_CODE void ColMapSlideLeft(Cursor newLeftStat, DynamicCursor newLeftDyn) {
    ColMapBaseCol--;
    ColMapBasePx = static_cast<u16>(ColMapBasePx - 16);
    if (ColMapOrigin == 0) ColMapOrigin = ColMapWidth() - 1;
    else                   ColMapOrigin--;
    ColMapStamp(ColMapOrigin, newLeftStat, newLeftDyn);
    gateDry[0] = gateDry[1] = false;
}

AI static u8 ColMapSlot(const u16 col) {
    const u16 d = col - ColMapBaseCol;
    if (d >= ColMapWidth()) return kNoSlot;       // outside window = air
    u8 slot = ColMapOrigin + static_cast<u8>(d);
    if (slot >= ColMapWidth()) slot -= ColMapWidth();
    return slot;
}

const u8* ColMapColumn(const u16 col) {
    const u8 slot = ColMapSlot(col);
    if (slot == kNoSlot) return nullptr;          // outside window = air (caller skips)
    return SlotCol[slot];
}

#if PNES_LAYERS > 1
const u8* ColMapStaticColumn(const u8 slot) { return StatMap + (SlotCol[slot] - ViewMap); }
#endif

// Slot holding the column dpx (px past the window's left edge) falls in.
AI static u8 SlotOfPx(const u16 dpx) {
    if (dpx >= static_cast<u16>(ColMapWidth() * 16)) return kNoSlot;   // outside window = air
#ifdef TARGET_NES
    const u8 d = static_cast<u8>(static_cast<u8>(dpx >> 1) >> 3);    // dpx < 384: one 16-bit shift
#else
    const u8 d = static_cast<u8>(dpx >> 4);
#endif
    u8 slot = static_cast<u8>(ColMapOrigin + d);
    if (slot >= ColMapWidth()) slot = static_cast<u8>(slot - ColMapWidth());
    return slot;
}

// The cells an AABB covers, in 8-bit maths: 16-bit shifts cost ~40 cycles each
// here. w, h <= 17 (two cells). False when entirely off-field.
AI static bool BoxFor(const u16 px, const u16 py, const vec2<u8> &d, CellBox& box) {
    const u8 hi = static_cast<u8>(py >> 8);
    if (hi >= 16) return false;                                    // past 4096px: no level reaches it (255 rows)
    const u8 lo = static_cast<u8>(py);
    const u8 t  = static_cast<u8>(hi << 4 | lo >> 4);              // py >> 4
    const u8 tb = static_cast<u8>(t + (static_cast<u8>((lo & 15) + d.y - 1) >> 4));
    if (tb < kHudRows || t >= kHudRows + levelHeight) return false;
    box.rowT = t < kHudRows ? 0 : static_cast<u8>(t - kHudRows);
    box.rowB = tb >= kHudRows + levelHeight ? static_cast<u8>(levelHeight - 1)
                                            : static_cast<u8>(tb - kHudRows);

    const u16 dpx = static_cast<u16>(px - ColMapBasePx);
    const bool two = static_cast<u8>((static_cast<u8>(px) & 15) + d.x - 1) >= 16;
    if (dpx >= static_cast<u16>(ColMapWidth() * 16)) {   // left edge off the window
        box.a = kNoSlot;
        box.b = two ? SlotOfPx(static_cast<u16>(dpx + 16)) : kNoSlot;
        return true;
    }
#ifdef TARGET_NES
    const u8 dc = static_cast<u8>(static_cast<u8>(dpx >> 1) >> 3);   // dpx < 384: one 16-bit shift
#else
    const u8 dc = static_cast<u8>(dpx >> 4);
#endif
    u8 slot = static_cast<u8>(ColMapOrigin + dc);
    if (slot >= ColMapWidth()) slot = static_cast<u8>(slot - ColMapWidth());
    box.a = slot;
    if (!two) { box.b = slot; return true; }
    // The next column: a slot on, unless that leaves the window.
    if (static_cast<u8>(dc + 1) >= ColMapWidth()) { box.b = kNoSlot; return true; }
    box.b = static_cast<u8>(slot + 1) >= ColMapWidth() ? u8{0} : static_cast<u8>(slot + 1);
    return true;
}

// Classes are single bits, so one AND tests any set of them.
static_assert(static_cast<u8>(MetatileCollision::Solid) == 0x04
           && static_cast<u8>(MetatileCollision::Collect) == 0x08
           && static_cast<u8>(MetatileCollision::Platform) == 0x10);

AI static bool ColumnHits(const u8 slot, const u8 rowT, const u8 rowB, const u8 want) {
    if (slot == kNoSlot) return false;             // outside window = air
    const u8* col = SlotCol[slot];
    if (Metatiles_ATTR[col[rowT]] & want) return true;
    return rowB != rowT && (Metatiles_ATTR[col[rowB]] & want);   // h <= 17: two rows at most
}

// AABB test against the window's cells. want: the classes that block (kHit*).
NI bool Blocked(const u16 px, const u16 py, const vec2<u8> dimensions, const u8 want) {
    profile(Blocked);
    CellBox box;
    if (!BoxFor(px, py, dimensions, box)) return false;
    if (ColumnHits(box.a, box.rowT, box.rowB, want)) return true;
    return box.b != box.a && ColumnHits(box.b, box.rowT, box.rowB, want);
}

NI void CellsFor(const u16 px, const u16 py, const vec2<u8> dimensions) {
    cells.off = !BoxFor(px, py, dimensions, cells);
}

NI bool CellsSolid() {
    if (cells.off) return false;
    if (ColumnHits(cells.a, cells.rowT, cells.rowB, 0x04)) return true;
    return cells.b != cells.a && ColumnHits(cells.b, cells.rowT, cells.rowB, 0x04);
}

// Takes the coin at (slot, r) if the dynamic plane still holds one there.
NI static bool TakeCell(const u8 slot, const u8 r) {
    DynamicCursor pd{ ColRunLen[slot], ColRunData[slot], ColRunProg[slot] };
    DynSkip(pd, r);
    if (pd.Fetch() == 0) return false;            // static coin art: not collectable
    *pd.dp = 0;                                   // permanent removal
#if PNES_LAYERS > 1
    const u8 reveal = StatMap[(SlotCol[slot] - ViewMap) + r];
#else
    const u8 reveal = StaticCell(ColStatBase[slot], r);   // walk the column's runs to row r
#endif
    SlotCol[slot][r] = reveal;
    const u8 d = slot >= ColMapOrigin ? static_cast<u8>(slot - ColMapOrigin)
                                      : static_cast<u8>(slot + ColMapWidth() - ColMapOrigin);
    coinPick = { static_cast<u16>(ColMapBaseCol + d), r, reveal };
    return true;
}

AI static bool TakeFromColumn(const u8 slot, const u8 rowT, const u8 rowB) {
    if (slot == kNoSlot) return false;
    const u8* c = SlotCol[slot];
    if ((Metatiles_ATTR[c[rowT]] & 0x08) && TakeCell(slot, rowT)) return true;
    return rowB != rowT && (Metatiles_ATTR[c[rowB]] & 0x08) && TakeCell(slot, rowB);
}

// At most one coin per call, which bounds the VRAM-queue burst.
NI bool CollectCoins(const u8 who, const u16 px, const u16 py, const vec2<u8> dimensions) {
    CellsFor(px, py, dimensions);
    return CollectCoinsInCells(who);
}

// The cells changed since they last held no coin: look, and take one.
NI static bool CollectCoinsLook(const u8 who) {
    const u8 a = cells.a, b = cells.b, rowT = cells.rowT, rowB = cells.rowB;
    if (TakeFromColumn(a, rowT, rowB) || (b != a && TakeFromColumn(b, rowT, rowB))) {
        gateDry[who] = false;
        return true;
    }
    gateA[who] = a; gateB[who] = b; gateT[who] = rowT; gateBot[who] = rowB;
    gateDry[who] = true;
    return false;
}

// Usually the gate: the same cells as last time, which held no coin.
NI bool CollectCoinsInCells(const u8 who) {
    profile(CollectCoins);
    if (cells.off) return false;
    if (gateDry[who] && gateA[who] == cells.a && gateB[who] == cells.b
        && gateT[who] == cells.rowT && gateBot[who] == cells.rowB) return false;
    return CollectCoinsLook(who);
}

}   // namespace demo::level
