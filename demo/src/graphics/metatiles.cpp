#include "metatiles.hpp"

#include <intsh>
#include <array>
using namespace br0::intsh;

// Each level ships its own metatiles (see levels.cpp); LoadLevel copies them here.
std::array<u8, 256> Metatiles_UL{};
std::array<u8, 256> Metatiles_BL{};
std::array<u8, 256> Metatiles_UR{};
std::array<u8, 256> Metatiles_BR{};
std::array<u8, 256> Metatiles_ATTR{};

// Hit classes by collision type; types left out hit nothing.
constexpr std::array<u8, kCollisionTypes> CollisionHits() {
    std::array<u8, kCollisionTypes> t{};
    t[static_cast<u8>(MetatileCollision::Solid)]    = kHitSolid;
    t[static_cast<u8>(MetatileCollision::Collect)]  = kHitCoin;
    t[static_cast<u8>(MetatileCollision::Platform)] = kHitOneWay;
    t[static_cast<u8>(MetatileCollision::Climbable)] = kHitClimb;
    t[static_cast<u8>(MetatileCollision::Water)]    = kHitWater;
    t[static_cast<u8>(MetatileCollision::Hurt)]     = kHitHurt;
    return t;
}
constinit const std::array<u8, kCollisionTypes> kCollisionHits = CollisionHits();

void LoadMetatilePlanes(const u8* table, const u16 count) {
    std::array<u8, 256>* const planes[] = {&Metatiles_UL, &Metatiles_BL, &Metatiles_UR, &Metatiles_BR, &Metatiles_ATTR};
    for (std::array<u8, 256>* plane : planes) {
        for (u16 i = 0; i < count; ++i) (*plane)[i] = table[i];
        table += count;
    }
}
