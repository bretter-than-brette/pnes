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

// A metatile's collision type, 0-63, stored in ATTR's bits 7..2. Values, not
// flags: aetool exports Collision's index, so the order here must match it.
enum class MetatileCollision : u8 {
    None     = 0,   // no collision
    Solid    = 1,   // blocks the actor
    Collect  = 2,   // collectable
    Platform = 3,   // one-way: solid only to feet landing from above
    Climbable = 4,  // the player grabs it with up and climbs
    Water    = 5,   // the player swims in it
    Hurt     = 6,   // hurts the player
};
inline constexpr u8 kCollisionTypes = 64;

// Hit classes, one bit each: queries AND a set of them against a type's hits.
inline constexpr u8 kHitSolid   = 0x01;   // blocks everyone
inline constexpr u8 kHitCoin    = 0x02;   // collectable
inline constexpr u8 kHitOneWay  = 0x04;   // blocks feet landing from above
inline constexpr u8 kHitClimb   = 0x08;   // climbable
inline constexpr u8 kHitWater   = 0x10;   // swimmable
inline constexpr u8 kHitHurt    = 0x20;   // hurts
inline constexpr u8 kHitCollect = kHitSolid | kHitCoin;
inline constexpr u8 kHitLanding = kHitSolid | kHitOneWay;

// Each collision type's hit classes, by type.
extern const std::array<u8, kCollisionTypes> kCollisionHits;

inline MetatileCollision GetMetatileCollisions(const u8 metatile) {
    return static_cast<MetatileCollision>(Metatiles_ATTR[metatile] >> 2);
}

// The metatile's hit classes: what collision queries test.
inline u8 MetatileHits(const u8 metatile) {
    return kCollisionHits[Metatiles_ATTR[metatile] >> 2];
}

constexpr u8 operator|(MetatileCollision c, u8 palette) {
    return static_cast<u8>(static_cast<u8>(c) << 2) | (palette & MetatilePaletteMask);
}

constexpr bool IsBlocking(MetatileCollision c) {
    return c == MetatileCollision::Solid || c == MetatileCollision::Collect;
}
