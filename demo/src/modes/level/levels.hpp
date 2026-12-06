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
    // Fixed level height. With the 4-tile-row HUD above it, its 56 tile rows fill
    // two stacked nametables exactly, so the whole height stays resident in VRAM.
    constexpr auto levelHeight = 28;
    constexpr i16 kHudRows = 2;   // metatile rows
    constexpr u8  kLevelNtRow    = kHudRows * 2;       // nametable row of level tile row 0
    constexpr u8  kLevelTileRows = levelHeight * 2;
    constexpr u16 kHudPx         = kHudRows * 16;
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
        constexpr u16 levelPx = levelHeight * 16;
        return levelPx > PlayfieldPx() ? static_cast<u16>(levelPx - PlayfieldPx()) : 0;
    }

    // One vblank's VRAM writes, built by StreamColumns and drained by the NMI.
    // Op i: len > 0 is a vertical run of len tiles, taken in order from VRAMData;
    // len == 0 is one attribute byte, VRAMOpVal. NES ops carry a ready PPU
    // address; elsewhere tile x, y.
    constexpr u8 kVRAMOps  = 24;
    constexpr u8 kVRAMData = 64;
#ifdef TARGET_NES
    extern u8 VRAMOpHi[kVRAMOps], VRAMOpLo[kVRAMOps];
#else
    extern u16 VRAMOpX[kVRAMOps], VRAMOpY[kVRAMOps];
#endif
    extern u8 VRAMOpLen[kVRAMOps], VRAMOpVal[kVRAMOps];
    extern u8 VRAMData[kVRAMData];
    extern atomic u8 vramOpCount;   // written last; the NMI zeroes it once drained

    // Tile columns streamed ahead of the view, off-screen. NES two-screen has no
    // spare columns, so none.
#if defined(TARGET_NES) && ALTERNATIVE_NAMETABLE != 1
    constexpr u16 kLookTiles = 0;
#else
    constexpr u16 kLookTiles = 8;
#endif
    // Tile columns drawn at setup: the view plus its lookahead, within the level.
    AI inline u16 SeedTileCols() {
        cexpr(PNES_FIXED_VIEWPORT) u16 n = static_cast<u16>(video::viewport_tx() + kLookTiles);
        return n < nColumns * 2 ? n : static_cast<u16>(nColumns * 2);
    }

    // Streams full-height tile columns into the nametable as the camera needs them.
    void StreamSeed(u16 drawnTileCols);
    void StreamColumns();

    // One attribute byte write, ready for vblank: where, and the byte.
    struct AttrWrite {
#ifdef TARGET_NES
        u16 addr;
#else
        vec2<u16> pos;   // tile x, y
#endif
        u8 value;
    };
    // The attribute byte over metatile (col, row), built from the collision map,
    // so a collected coin's reveal and its neighbours' palettes are all current.
    AttrWrite AttrAt(u16 col, u8 row);

    // Draws level metatile columns from firstCol, nTileCols tile columns, immediately
    // (rendering off) at nametable x 0: metatile rows [firstRow, firstRow + nRows)
    // at nametable row kLevelNtRow down, attributes included.
    void PopulateNameTableColumns(u16 firstCol, u16 nTileCols, u8 firstRow, u8 nRows);
}
