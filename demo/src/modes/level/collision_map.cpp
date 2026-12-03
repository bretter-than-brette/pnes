#include "collision_map.hpp"

#include "levels.hpp"                  // levelHeight, kHudRows
#include "../../graphics/metatiles.hpp"   // GetMetatileCollisions, MetatileCollision
#include "../../banks.hpp"             // FIXED, LEVEL_CODE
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

colmap_cold u8  ViewMap[kColMapWidth * levelHeight];
colmap_cold u16 ColMapBaseCol;
colmap_cold u8  ColMapOrigin;

static constexpr std::array<u16, kColMapWidth> kSlotOffset = []() constexpr {
    std::array<u16, kColMapWidth> a{};
    for (u8 i = 0; i < kColMapWidth; i++) a[i] = static_cast<u16>(i * levelHeight);
    return a;
}();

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
    colmap_cold u8* SlotCol[kColMapWidth];          // ViewMap + kSlotOffset[slot]

    constexpr u8 kNoSlot = 0xFF;
}

colmap_cold CoinPick coinPick;

// Per player: the cells last scanned held no coin, so skip until they change.
struct CoinGate { u8 a, b, rowT, rowB; bool dry; };   // keyed by slot: reset on slides
colmap_cold static CoinGate coinGate[2];

// A run at a time: a coin is a run of one and air merges into long runs, so the
// run bookkeeping is paid a few times per column, not per cell.
NI LEVEL_CODE void ColMapStamp(const u8 slot, Cursor& stat, DynamicCursor& dyn) {
    u8* col = ViewMap + kSlotOffset[slot];

    ColStatBase[slot] = stat.dp;
    ColRunLen[slot]   = dyn.lp;
    ColRunData[slot]  = dyn.dp;
    ColRunProg[slot]  = dyn.progress;

    const u8* sdat = stat.dp;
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
            #pragma clang loop unroll(disable)
            for (; r != end; r++) col[r] = sdat[r];
        }
        dp = static_cast<u8>(dp + n);
        if (dp >= *dlen) { ++dlen; ++ddat; dp = 0; }
    }

    stat.dp      = sdat + levelHeight;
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
    coinGate[0].dry = coinGate[1].dry = false;
    cexpr(TARGET_NES) auto width = ColMapWidth();
    #pragma clang loop unroll(disable)   // unrolled, this was 4.6KB of level-code bank
    for (u8 i = 0; i < width; i++) {
        SlotCol[i] = ViewMap + kSlotOffset[i];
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
    ColMapSeed(base, { TileData + base * levelHeight }, dyn);
}

AI
static void AdvancePairBackward(Cursor& s, DynamicCursor& d) {
    s.dp -= levelHeight;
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
        colLeftStat.dp = ColStatBase[s];
        colLeftDyn     = { ColRunLen[s], ColRunData[s], ColRunProg[s] };
    }
    else {                                     // window slides left
        AdvancePairBackward(colLeftStat, colLeftDyn);     // entering column
        const u8 e = ColMapOrigin == 0 ? static_cast<u8>(ColMapWidth() - 1)
                                       : static_cast<u8>(ColMapOrigin - 1);   // evicted slot
        colRightStat.dp = ColStatBase[e];                 // evicted column is next past the window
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
    coinGate[0].dry = coinGate[1].dry = false;   // gates are keyed by slot
}

LEVEL_CODE void ColMapSlideLeft(Cursor newLeftStat, DynamicCursor newLeftDyn) {
    ColMapBaseCol--;
    ColMapBasePx = static_cast<u16>(ColMapBasePx - 16);
    if (ColMapOrigin == 0) ColMapOrigin = ColMapWidth() - 1;
    else                   ColMapOrigin--;
    ColMapStamp(ColMapOrigin, newLeftStat, newLeftDyn);
    coinGate[0].dry = coinGate[1].dry = false;
}

AI static u8 ColMapSlot(const u16 col) {
    const u16 d = col - ColMapBaseCol;
    if (d >= ColMapWidth()) return kNoSlot;       // outside window = air
    u8 slot = ColMapOrigin + static_cast<u8>(d);
    if (slot >= ColMapWidth()) slot -= ColMapWidth();
    return slot;
}

FIXED const u8* ColMapColumn(const u16 col) {
    const u8 slot = ColMapSlot(col);
    if (slot == kNoSlot) return nullptr;          // outside window = air (caller skips)
    return SlotCol[slot];
}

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
struct CellBox { u8 a, b, rowT, rowB; };   // a, b: left/right slots, b == a for one column

AI static bool BoxFor(const u16 px, const u16 py, const vec2<u8> &d, CellBox& box) {
    const u8 hi = static_cast<u8>(py >> 8);
    if (hi >= 4) return false;                                     // far below the world
    const u8 lo = static_cast<u8>(py);
    const u8 t  = static_cast<u8>(hi << 4 | lo >> 4);              // py >> 4
    const u8 tb = static_cast<u8>(t + (static_cast<u8>((lo & 15) + d.y - 1) >> 4));
    if (tb < kHudRows || t >= kHudRows + levelHeight) return false;
    box.rowT = t < kHudRows ? 0 : static_cast<u8>(t - kHudRows);
    box.rowB = tb >= kHudRows + levelHeight ? static_cast<u8>(levelHeight - 1)
                                            : static_cast<u8>(tb - kHudRows);

    const u16 dpx = static_cast<u16>(px - ColMapBasePx);
    box.a = SlotOfPx(dpx);
    const u8 xr = static_cast<u8>((static_cast<u8>(px) & 15) + d.x - 1);
    box.b = xr < 16 ? box.a : SlotOfPx(static_cast<u16>(dpx + 16));
    return true;
}

// Classes are single bits, so one AND tests any set of them.
static_assert(static_cast<u8>(MetatileCollision::Solid) == 0x04
           && static_cast<u8>(MetatileCollision::Collect) == 0x08);

AI static bool ColumnHits(const u8 slot, const u8 rowT, const u8 rowB, const u8 want) {
    if (slot == kNoSlot) return false;             // outside window = air
    const u8* col = SlotCol[slot];
    if (Metatiles_ATTR[col[rowT]] & want) return true;
    return rowB != rowT && (Metatiles_ATTR[col[rowB]] & want);   // h <= 17: two rows at most
}

// AABB test against the window's cells. `collectBlocks` makes coins solid too.
NI FIXED bool Blocked(const u16 px, const u16 py, const vec2<u8> dimensions, const bool collectBlocks) {
    profile(Blocked);
    CellBox box;
    if (!BoxFor(px, py, dimensions, box)) return false;
    const u8 want = collectBlocks ? 0x0C : 0x04;
    if (ColumnHits(box.a, box.rowT, box.rowB, want)) return true;
    return box.b != box.a && ColumnHits(box.b, box.rowT, box.rowB, want);
}

// Takes the coin at (slot, r) if the dynamic plane still holds one there.
NI FIXED static bool TakeCell(const u8 slot, const u8 r) {
    DynamicCursor pd{ ColRunLen[slot], ColRunData[slot], ColRunProg[slot] };
    DynSkip(pd, r);
    if (pd.Fetch() == 0) return false;            // static coin art: not collectable
    *pd.dp = 0;                                   // permanent removal
    const u8 reveal = ColStatBase[slot][r];       // static plane is flat: direct index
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
NI FIXED bool CollectCoins(const u8 who, const u16 px, const u16 py, const vec2<u8> dimensions) {
    profile(CollectCoins);
    CellBox box;
    if (!BoxFor(px, py, dimensions, box)) return false;
    CoinGate& g = coinGate[who];
    if (g.dry && g.a == box.a && g.b == box.b && g.rowT == box.rowT && g.rowB == box.rowB) return false;
    if (TakeFromColumn(box.a, box.rowT, box.rowB)
        || (box.b != box.a && TakeFromColumn(box.b, box.rowT, box.rowB))) {
        g.dry = false;
        return true;
    }
    g = { box.a, box.b, box.rowT, box.rowB, true };
    return false;
}

}   // namespace demo::level
