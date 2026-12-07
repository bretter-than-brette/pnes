#pragma once

#include "types.hpp"

#include <intsh>
#include <pnes/technology.hpp>
#include <pnes/types.hpp>      // vec2
#include <pnes/video.hpp>      // viewport/panel sizes
using namespace br0::intsh;

// Dual-screen: the level stays on the top panel; the lower panel shows empty plane.
#if defined(TARGET_NDS) || defined(TARGET_CTR)
#define LEVEL_BLANK_LOWER_PANEL 1
#endif

namespace demo::level {
    // Each level's height, in metatile rows: set by LoadLevel. Arrays that hold
    // a whole column are sized by the tallest exported level. kHudPx is the
    // HUD's screen height, and the band world Y keeps above the level.
    constexpr u8 kHeight_1_1 =
        #include "../../../tiled/include/1-1_h"
    ;
    constexpr u8 kMaxLevelHeight = kHeight_1_1;   // the tallest of the levels above
    extern u8 levelHeight;
    constexpr i16 kHudRows = 2;   // metatile rows
    constexpr u8  kLevelNtRow    = kHudRows * 2;       // title preview: nametable row of level tile row 0
    constexpr u16 kHudPx         = kHudRows * 16;

#if defined(TARGET_NES) && ALTERNATIVE_NAMETABLE != 1
#error "the level needs four-screen nametables: the HUD lives in the bottom pages"
#endif

    // --- Nametable layout ----------------------------------------------------
    // The level is a ring across the top two pages: RingTiles() wide, RingSlots()
    // metatile rows tall, level row r in slot r % RingSlots(). The HUD sits in
    // the bottom-left page from kHudPageRow down.
#ifdef TARGET_NES
    constexpr u16 PageRows()  { return 30; }
    constexpr u16 RingTiles() { return 64; }
    // Hardware wraps the ring's bottom into the bottom pages. Slot 0 and the last
    // slot are copied there, so a wrap within 16px of a split needs no split.
    constexpr bool kWrapCopies = true;
#else
    constexpr u16 PageRows()  { return video::viewport_ty() < 30 ? 30 : video::viewport_ty(); }
    AI inline u16 RingTiles() {
        cexpr(PNES_FIXED_VIEWPORT) u16 w = video::viewport_tx() < 32 ? 32 : video::viewport_tx();
        return static_cast<u16>(((w + 3) & ~3u) * 2);
    }
    constexpr bool kWrapCopies = false;   // IRQs land exactly: every wrap is a split
#endif
    constexpr u16 PagePx()    { return static_cast<u16>(PageRows() * 8); }
    // Slots: half a page's tile rows, fewer for a level shorter than that (set by LoadLevel).
    constexpr u8  kRingSlotsMax = static_cast<u8>(PageRows() / 2);
    extern u8 ringSlots;
    AI inline u8  RingSlots() { return ringSlots; }
    AI inline u16 RingPx()    { return static_cast<u16>(RingSlots() * 16); }
    constexpr u16 kCopyBand   = 16;      // px of wrap a slot copy covers

    constexpr u8  kHudPageRow = 4;       // clear of slot 0's copy, and attribute-aligned
    constexpr u16 HudTileRow() { return static_cast<u16>(PageRows() + kHudPageRow); }
    constexpr u16 HudScrollY() { return static_cast<u16>(PagePx() + kHudPageRow * 8); }

    // Resident rows [ringTop, ringTop + RingSlots()); ringTopSlot is ringTop's slot.
    extern u8 ringTop, ringTopSlot;
    constexpr u8 kNotResident = 0xFF;
    AI inline u8 RingSlotOf(const u8 row) {
        const u8 d = static_cast<u8>(row - ringTop);
        if (d >= RingSlots()) return kNotResident;
        const u8 s = static_cast<u8>(ringTopSlot + d);
        return s >= RingSlots() ? static_cast<u8>(s - RingSlots()) : s;
    }
    // Whether slot s also has a copy in the bottom pages, at the same rows.
    AI inline bool HasCopy(const u8 s) {
        return kWrapCopies && RingSlots() < levelHeight && (s == 0 || s == RingSlots() - 1);
    }

#ifdef TARGET_NES
    // PPU addresses for tile (x, y): x bit 5 picks the left/right page, y >= 30 the lower.
    AI inline u16 Page(const u16 x, const u16 y) {
        return static_cast<u16>(((x & 32) << 5) | (y >= 30 ? 0x800 : 0));
    }
    AI inline u16 NtAddr(const u16 x, const u16 y) {
        const u16 prow = y >= 30 ? static_cast<u16>(y - 30) : y;
        return static_cast<u16>(0x2000 + Page(x, y) + (prow << 5) + (x & 31));
    }
    AI inline u16 AtAddr(const u16 x, const u16 y) {
        const u16 prow = y >= 30 ? static_cast<u16>(y - 30) : y;
        return static_cast<u16>(0x23C0 + Page(x, y) + ((prow >> 2) << 3) + ((x & 31) >> 2));
    }
#endif
    extern u16 nColumns;

    // Highest cameraX the level allows. Derived from nColumns, so constant for
    // the level -- but it sat in the camera-scroll path and was recomputed every
    // frame the player moved, for an answer that cannot change.
    extern u16 maxCameraX;
    extern const u8* TileData;
    extern const Level Levels[];
    extern vec2<u16> levelSpawn[2];   // sprite top-left per player, map px; set by LoadLevel
    constexpr u8 kSpawnFaceLeft = 1;  // level loading flag: spawn object flipped in Tiled
    extern u8 levelSpawnFlags[2];
    bool LoadLevel(u16 n);

    // Pixel height of the scrolling playfield under the HUD.
    AI inline u16 PlayfieldPx() {
#ifdef LEVEL_BLANK_LOWER_PANEL
        return static_cast<u16>(video::panel_rect(0).h - kHudPx);   // lower panel is blanked
#else
        return static_cast<u16>(video::viewport_py() - kHudPx);
#endif
    }
    AI inline u16 MaxCameraY() {
        const u16 levelPx = static_cast<u16>(levelHeight * 16);
        return levelPx > PlayfieldPx() ? static_cast<u16>(levelPx - PlayfieldPx()) : 0;
    }

    // One vblank's VRAM writes, built by StreamRows/Cols/Tails and drained by the NMI.
    // Op i: len > 0 is a run of len & 0x7F bytes, taken in order from VRAMData,
    // down a column, or across a row with kVRAMHoriz; len == 0 is one attribute
    // byte, VRAMOpVal. NES ops carry a ready PPU address; elsewhere tile x, y,
    // and VRAMOpVal 1 marks a run of attribute bytes across.
    constexpr u8 kVRAMOps  = 32;
    constexpr u8 kVRAMHoriz = 0x80;
    constexpr u8 kVRAMData = 96;
    // Two batches, drained in turn: one builds while the other waits for its
    // vblank, so a batch that runs into vblank costs the next nothing.
    constexpr u8 kVRAMBufs = 2;
#ifdef TARGET_NES
    extern u8 VRAMOpHi[kVRAMBufs][kVRAMOps], VRAMOpLo[kVRAMBufs][kVRAMOps];
#else
    extern u16 VRAMOpX[kVRAMBufs][kVRAMOps], VRAMOpY[kVRAMBufs][kVRAMOps];
#endif
    extern u8 VRAMOpLen[kVRAMBufs][kVRAMOps], VRAMOpVal[kVRAMBufs][kVRAMOps];
    extern u8 VRAMData[kVRAMBufs][kVRAMData];
    extern atomic u8 vramOpCount[kVRAMBufs];   // per batch, written last; the drain zeroes it
    extern atomic u8 vramFlushBuf;             // the batch the next drain takes
    extern u8 vramDrainOp, vramDrainData;      // where a part-drained batch resumes
    extern u8 vramBatchesQueued;               // batches ever queued, wrapping
    extern atomic u8 vramBatchesDone;          // and fully drained (or dropped)

    // Flush costs, in units of one tile byte (16 cycles in the drain's loop).
    constexpr u8 kRunCost  = 8;   // ~125 cycles: fit check, address, polarity, loop entry and exit
    constexpr u8 kAttrCost = 4;   // ~60 cycles: fit check, one attribute byte, address included
    // Units one vblank's drain may spend when nothing else is owed. NTSC: the
    // drain starts by ~line 246.5 and must end before the pre-render line; 76
    // fills that exactly, 64 leaves ~2 lines for IRQ entry jitter.
    constexpr u8 kVBlankUnits    = 64;
    constexpr u8 kVBlankUnitsPAL = 200;

    // Tile columns streamed ahead of the view, off-screen. Moving fast
    // vertically, claims stop at kLookTilesFast: every row crossed before a
    // claimed column shows must be rewritten into it.
    constexpr u16 kLookTiles     = 8;
    constexpr u8  kLookTilesFast = 3;
    extern u8 lookTiles;   // set by player 1's motion
    // Tile columns drawn at setup: the view plus its lookahead, within the level.
    AI inline u16 SeedTileCols() {
        cexpr(PNES_FIXED_VIEWPORT) u16 n = static_cast<u16>(video::viewport_tx() + kLookTiles);
        return n < nColumns * 2 ? n : static_cast<u16>(nColumns * 2);
    }

    // Streams ring-height tile columns as the camera moves sideways, and rewrites
    // a slot across the drawn columns when it moves a row up or down.
    void StreamSeed(u16 drawnTileCols);
    void StreamPrepare();   // ring bank: moves the resident rows; first
    // Then the batch, by bank: StreamRows and StreamTails (stream), StreamCols (cols), in that order.
    void StreamRows();
    void StreamCols();
    void StreamTails();

    // Which side of the view the ring keeps its spare row: set by player 1's
    // motion, below in a fall, above while a jump can still come.
    extern bool ringSpareBelow;

    // Flush units this vblank already owes elsewhere (coin writes, palette).
    extern u8 vblankReserve;

    // One attribute byte write, ready for vblank: where, and the byte.
    struct AttrWrite {
#ifdef TARGET_NES
        u16 addr;
#else
        vec2<u16> pos;   // tile x, y
#endif
        u8 value;
    };
    // The attribute byte over metatile column col in ring slot slot (copy: its
    // bottom-page copy), built from the collision map, so a collected coin's
    // reveal and its neighbours' palettes are all current.
    AttrWrite AttrAt(u16 col, u8 slot, bool copy);

    // Draws level metatile columns from firstCol, nTileCols tile columns, immediately
    // (rendering off) at nametable x 0: metatile rows [firstRow, firstRow + nRows)
    // at nametable row kLevelNtRow down, attributes included.
    void PopulateNameTableColumns(u16 firstCol, u16 nTileCols, u8 firstRow, u8 nRows);
}
