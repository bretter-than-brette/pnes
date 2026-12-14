#pragma once
#include <intsh>
#include <array>
#include "../banks.hpp"   // LEVEL_GRAPHICS
using namespace br0::intsh;

// The loaded level's metatiles, by its own (used-only) ids. Quadrant arrays as
// streaming reads them: UL top-left, BL top-right, UR bottom-left, BR bottom-right.
extern std::array<u8, 256> Metatiles_UL;
extern std::array<u8, 256> Metatiles_UR;
extern std::array<u8, 256> Metatiles_BL;
extern std::array<u8, 256> Metatiles_BR;
extern std::array<u8, 256> Metatiles_ATTR; // collision (7..2) | palette (1..0)

// Copies a level's table (aetool's <map>_mt): count entries per plane, the
// planes in the order UL, BL, UR, BR, ATTR.
void LoadMetatilePlanes(const u8* table, u16 count);

inline constexpr u8 MetatileCollisionMask = 0b1111'1100;
inline constexpr u8 MetatilePaletteMask   = 0b0000'0011;

enum class MetatileCollision : u8 {
    None    = 0x00,   // no collision
    Solid   = 0x04,   // blocks the actor
    Collect  = 0x08,  // collectable
    Platform = 0x10,  // one-way: solid only to feet landing from above
};

// Class sets for collision queries: one AND tests them all.
inline constexpr u8 kHitSolid   = static_cast<u8>(MetatileCollision::Solid);
inline constexpr u8 kHitCollect = kHitSolid | static_cast<u8>(MetatileCollision::Collect);
inline constexpr u8 kHitLanding = kHitSolid | static_cast<u8>(MetatileCollision::Platform);

constexpr u8 operator|(MetatileCollision c, u8 palette) {
    return static_cast<u8>(c) | (palette & MetatilePaletteMask);
}

constexpr bool IsBlocking(MetatileCollision c) {
    return c == MetatileCollision::Solid || c == MetatileCollision::Collect;
}

inline MetatileCollision GetMetatileCollisions(const u8 metatile) {
    return static_cast<MetatileCollision>(Metatiles_ATTR[metatile] & MetatileCollisionMask);
}