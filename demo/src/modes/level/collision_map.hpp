#pragma once

#include "cursor.hpp"
#include "dynamic.hpp"                 // DynamicCursor (dynamic-plane producer edge)
#include "../../graphics/metatiles.hpp"   // kHit*
#include <pnes/video.hpp>      // video::viewport_tx (window width tracks the viewport)
#include <pnes/types.hpp>      // vec2
#include <intsh>
using namespace br0::intsh;

namespace demo::level {

// Shared composite-metatile window, one byte per cell.
//
// Both planes -- static walls/ground and dynamic coins -- are RLE-compressed, so
// decoding either per query is the cost this avoids: a column is decoded ONCE on
// entry into a flat RAM window holding the composite metatile id (dynamic over
// static). Collision is then a flat index plus a one-mask class decode, and only
// the single column entering as the camera scrolls re-decodes.
//
// The audience split falls out of that class: Solid blocks everyone, Collect
// blocks the player only (enemies test == Solid, so they pass through coins),
// None is air.
//
// The window is the viewport plus 4 columns either side, centred on the camera,
// and it is a ring -- a world column maps base-relative to the leftmost column
// held, so the non-power-of-2 width needs subtract and one conditional wrap
// rather than a modulo.

// Every platform: the viewport's metatile columns plus 4 either side, at the
// level's full height. A fixed viewport sizes the array to it exactly.
#ifdef PNES_FIXED_VIEWPORT
constexpr u8 ColMapWidth() { return static_cast<u8>((video::viewport_tx() >> 1) + 8); }   // NES 24, GBA 23
constexpr u8 kColMapWidth = ColMapWidth();      // array bound AND ring modulus
#else
inline u16 ColMapWidth() { return static_cast<u16>((video::viewport_tx() >> 1) + 8); }
constexpr u8 kColMapWidth = 128;                // array bound only: runtime viewport (super-ultrawide cap)
#endif

extern u8 ViewMap[];
extern u16 ColMapBaseCol;
extern u8  ColMapOrigin;
extern u8* SlotCol[];   // a window slot's column

const u8* ColMapColumn(u16 col);

#if PNES_LAYERS > 1
// A window slot's static column, coins left out: what the layer under them shows.
const u8* ColMapStaticColumn(u8 slot);
#endif

// Stamps the column at (stat, dyn) into slot, leaving them at the next column.
void ColMapStamp(u8 slot, Cursor& stat, DynamicCursor& dyn);

void ColMapSeed(u16 leftCol, Cursor stat, DynamicCursor dyn);
// Seeds the window as ColMapTrack(camLeftCol) would hold it, cursors walked from column 0.
void ColMapSeedAt(u16 camLeftCol);

void ColMapTrack(u16 camLeftCol);

void ColMapSlideRight(Cursor& newRightStat, DynamicCursor& newRightDyn);
void ColMapSlideLeft(Cursor newLeftStat, DynamicCursor newLeftDyn);

bool Blocked(u16 px, u16 py, vec2<u8> dimensions, u8 want);   // want: kHit* class mask

struct CoinPick { u16 col; u8 row; u8 reveal; };

extern CoinPick coinPick;

bool CollectCoins(u8 who, u16 px, u16 py, vec2<u8> dimensions);   // who: 0 or 1, the player

// The cells an AABB covers, worked out once for several queries. a, b: left and
// right slots (b == a for one column); off: entirely off-field, every query clear.
// One global, not a parameter: absolute loads are far cheaper than a pointer's.
struct CellBox { u8 a, b, rowT, rowB; bool off; };
extern CellBox cells;
void CellsFor(u16 px, u16 py, vec2<u8> dimensions);   // sets cells
bool CellsHit(u8 want);                   // Blocked(..., want) for cells' AABB
inline bool CellsSolid() { return CellsHit(kHitSolid); }
bool CollectCoinsInCells(u8 who);         // CollectCoins for cells' AABB

}   // namespace demo::level
