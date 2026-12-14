#pragma once

#include "types.hpp"

#include <intsh>
#include <pnes/technology.hpp>
#include <pnes/types.hpp>      // vec2
#include <pnes/video.hpp>      // viewport/panel sizes
using namespace br0::intsh;

// Dual-screen: the level fills the top panel; the HUD tops the lower panel, empty plane below it.
#if defined(TARGET_NDS) || defined(TARGET_CTR)
#define LEVEL_HUD_LOWER_PANEL 1
#endif

namespace demo::level {
    // Each level's height, in metatile rows: set by LoadLevel. Arrays that hold
    // a whole column are sized by the tallest exported level. kHudPx is the
    // HUD's screen height, and the band world Y keeps above the level.
    constexpr u8 kHeight_map_1 =
        #include "../../../levels/gen/map_1_h"
    ;
    constexpr u8 kMaxLevelHeight = kHeight_map_1;   // the tallest of the levels above
    extern u8 levelHeight;
    constexpr i16 kHudRows = 2;   // metatile rows
    constexpr u8  kLevelNtRow    = kHudRows * 2;       // title preview: nametable row of level tile row 0
    constexpr u16 kHudPx         = kHudRows * 16;
    // Screen row the playfield starts at: under the HUD, or the top of a panel of its own.
#ifdef LEVEL_HUD_LOWER_PANEL
    constexpr u16 kPlayfieldTop  = 0;
    constexpr u8  kHudPanel      = 1;
#else
    constexpr u16 kPlayfieldTop  = kHudPx;
    constexpr u8  kHudPanel      = 0;
#endif
    // HUD text is right-aligned to its panel's right edge, in plane tiles.
    constexpr u16 HudRightTx() {
        return static_cast<u16>((video::panel_rect(kHudPanel).x + video::panel_rect(kHudPanel).w) >> 3);
    }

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
    // Metatile column m sits at ring position m + ringColOff. Even, so attribute
    // pairs hold; the title sets it so its preview is the level's ring as drawn.
    extern u8 ringColOff;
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
    // Coins draw on their own layer over the statics. With one layer it folds
    // onto layer 0, which then holds the composite (coins over statics).
    constexpr u8 kCoinLayer = 1;

    extern u16 nColumns;

    // Highest cameraX the level allows. Derived from nColumns, so constant for
    // the level -- but it sat in the camera-scroll path and was recomputed every
    // frame the player moved, for an answer that cannot change.
    extern u16 maxCameraX;
    extern const u8*  ColDict;    // static plane: distinct columns, as tokens
    extern const u16* ColOff;     // static plane: each entry's offset into ColDict
    extern const u8*  ColIndex;   // static plane: per column, its entry
    extern const Level Levels[];
    extern vec2<u16> levelSpawn[2];   // sprite top-left per player, map px; set by LoadLevel
    constexpr u8 kSpawnFaceLeft = 1;  // level loading flag: spawn object flipped in Tiled
    extern u8 levelSpawnFlags[2];
    bool LoadLevel(u16 n);

    // Pixel height of the scrolling playfield.
    AI inline u16 PlayfieldPx() {
#ifdef LEVEL_HUD_LOWER_PANEL
        return video::panel_rect(0).h;   // the whole top panel
#else
        return static_cast<u16>(video::viewport_py() - kHudPx);
#endif
    }
    AI inline u16 MaxCameraY() {
        const u16 levelPx = static_cast<u16>(levelHeight * 16);
        return levelPx > PlayfieldPx() ? static_cast<u16>(levelPx - PlayfieldPx()) : 0;
    }

    // Streaming: once a frame, after the camera and the collision window move,
    // StreamFrame builds one unit -- a ring row across the draw window, or a
    // metatile column down the ring -- and the vblank IRQ uploads it whole.
    void StreamSeed(u8 viewSlot = kNotResident);   // setup: places the ring around the camera; viewSlot: the view's top row's slot
    void PreviewSeed();                            // the title's ring preview: the ring placed at the camera
    void StreamPreview();                          // NES, rendering off: then UL drawn, the HUD band blank
    void StreamRestale(u8 slots);                  // slots [0, slots) and the copies rewrite
    bool StreamIdle();                             // nothing pending and the draw window whole
    extern u8 previewBelow[40];                    // NES: the row under the preview's view, tiles then attributes
    void StreamFrame();       // stream bank: retires the last unit, builds the next
    void UploadStreamUnit();  // vblank, or setup with rendering off: writes a built unit
    bool StreamUnitReady();   // a unit is built and not yet uploaded

    // Which side of the view the ring keeps its spare row: set by player 1's
    // motion, below in a fall, above while a jump can still come.
    extern bool ringSpareBelow;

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
