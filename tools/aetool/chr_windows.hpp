#pragma once

// The BG pattern table as MMC3 sees it: four 1 KiB windows, each banked from
// any 1 KiB of the blob or stepped through an animated region. Tile id / 64
// picks the window.

#include "chr_blob.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

struct ChrWindows {
    static constexpr int kCount = 4;
    static constexpr int kTiles = kCount * ChrBlob::kBankTiles;   // 256

    // Blob bank per window. Defaults follow BankLevelChr:
    // dynamicLevelTiles, staticLevelTiles, ui's second KiB, the pad after normalSprites.
    std::array<int, kCount> banks{0x1000 / ChrBlob::kBankBytes, 0x3000 / ChrBlob::kBankBytes,
                                  0x3C00 / ChrBlob::kBankBytes, 0x0800 / ChrBlob::kBankBytes};

    // Animated region shown instead of the bank; empty for the bank. banks[]
    // keeps its value so switching back restores it.
    std::array<std::string, kCount> animated{};

    static int windowOf(int tileId) { return tileId / ChrBlob::kBankTiles; }
};

// Blob byte offset each window currently starts at.
using WindowOffsets = std::array<int, ChrWindows::kCount>;

// How a metatile collides: up to 64 types, exported as the index. Mirrors
// MetatileCollision in demo/src/graphics/metatiles.hpp; add new forms here and
// to kCollisionNames.
enum class Collision : std::uint8_t {
    None,       // passes through
    Solid,      // blocks the actor
    Collect,    // collectable
    Platform,   // one-way: solid only to feet landing from above
    Climbable,  // the player grabs it with up and climbs
    Water,      // the player swims in it
    Hurt,       // hurts the player
};

// Saved name of each form, in enum order.
inline constexpr std::array<const char*, 7> kCollisionNames{"none", "solid", "collect", "platform", "climbable", "water", "hurt"};

// Which level layer a metatile belongs to.
enum class Layer : std::uint8_t {
    Static,
    Dynamic,
};

// Saved name of each layer, in enum order.
inline constexpr std::array<const char*, 2> kLayerNames{"static", "dynamic"};

// Four CHR tile ids, in screen order: top-left, top-right, bottom-left,
// bottom-right, drawn in one of the layout's three palette slots.
struct Metatile {
    std::array<std::uint8_t, 4> tiles{};
    std::uint8_t palette = 0;   // slot 0-2
    Collision collision = Collision::None;
    Layer layer = Layer::Static;
};

// A named set of background colours 1-3; colour 0 is the shared backdrop.
struct Palette {
    std::string name;
    std::array<std::uint8_t, 3> colours{};
};

// The project's palette library. A metatile layout picks three of them; BG
// palette 3 is the HUD's, so a layout never has a fourth.
struct Palettes {
    static constexpr int kSlots = 3;

    std::uint8_t backdrop = 0x0C;
    // Defaults are the demo's BGColours.
    std::vector<Palette> library{{"bg0", {0x08, 0x18, 0x09}}, {"bg1", {0x17, 0x27, 0x37}}, {"bg2", {0x06, 0x0A, 0x0B}}};

    const Palette* find(const std::string& name) const {
        for (const Palette& p : library)
            if (p.name == name) return &p;
        return nullptr;
    }
};

using MetatileSet = std::array<Metatile, 256>;

// Library palette names in slots 0-2.
using PaletteSession = std::array<std::string, Palettes::kSlots>;
