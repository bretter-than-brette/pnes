#pragma once

// An aetool project (.aet): TOML, paths relative to the file. Qt-free.

#include "chr_windows.hpp"

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

// A named, project-wide series of graphics that animates: size bytes from lma,
// played frameSize bytes at a time.
struct AnimatedRegion {
    std::string name;
    int lma = 0;
    int size = ChrBlob::kBankBytes;
    int frameSize = ChrBlob::kBankBytes;
    int rate = 8;   // vblanks per frame

    int frames() const { return frameSize > 0 ? std::max(1, size / frameSize) : 1; }
    int frameAt(long vblank) const { return static_cast<int>((vblank / std::max(1, rate)) % frames()); }
};

// A child shape of a placed rule, offset from the rule's top-left.
struct RuleChild {
    std::string kind;   // a RuleChildDef kind
    int dx = 0, dy = 0, width = 1, height = 1;
};

// A rule laid over the metatile grid, its top-left at (column, row).
struct RulePlacement {
    std::string type;   // a RuleDef name
    int column = 0;
    int row = 0;
    std::vector<RuleChild> children;

    RuleChild* child(const std::string& kind) {
        for (RuleChild& c : children)
            if (c.kind == kind) return &c;
        return nullptr;
    }
    // Keeps every child whole on the 16x16 grid, moving it rather than shrinking it.
    void clampChildren() {
        for (RuleChild& c : children) {
            c.width = std::clamp(c.width, 1, 16);
            c.height = std::clamp(c.height, 1, 16);
            c.dx = std::clamp(column + c.dx, 0, 16 - c.width) - column;
            c.dy = std::clamp(row + c.dy, 0, 16 - c.height) - row;
        }
    }
};

// 256 metatiles and the CHR windows and palettes they were built against.
struct MetatileLayout {
    std::string name;
    ChrWindows windows;
    PaletteSession palettes{"bg0", "bg1", "bg2"};
    MetatileSet metatiles{};
    std::vector<RulePlacement> rules;
};

// A player's start: sprite top-left in level pixels (row 0 is the level's top,
// not the HUD band above it). Negative until placed.
struct Spawn {
    int x = -1;
    int y = -1;
    bool placed() const { return x >= 0 && y >= 0; }
};

// A level: two planes of width x height metatile ids from one layout, stored
// row-major. The dynamic plane draws over the static one; 0 there is "none",
// as the engine reads it.
struct LevelMap {
    static constexpr int kPlayers  = 2;
    static constexpr int kSpritePx = 16;   // Mary: two 8x16 sprite tiles

    std::string name;
    std::string layout;
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> staticCells;    // width * height
    std::vector<std::uint8_t> dynamicCells;   // width * height, 0 = none
    std::array<Spawn, kPlayers> spawns{};

    std::size_t index(int x, int y) const { return static_cast<std::size_t>(y) * width + x; }
    // Gives any unplaced player a start near the bottom-left, and keeps both inside the level.
    void ensureSpawns();

    // A copy at w x h. anchorX/anchorY 0, 1, 2: grow or cut at the right/bottom,
    // both sides evenly, or the left/top. New static cells repeat the nearest
    // old cell when extend, else take fill; new dynamic cells are empty.
    // Spawns move with the content, then are kept inside.
    LevelMap resized(int w, int h, int anchorX, int anchorY, bool extend, std::uint8_t fill) const;
    // Where old cell (0, 0) lands in resized(w, h, anchorX, anchorY, ...).
    static int shiftFor(int oldSize, int newSize, int anchor) { return (newSize - oldSize) * anchor / 2; }
};

// Where Export Level writes; paths absolute once loaded, empty for unset.
struct ExportSettings {
    std::filesystem::path dir;        // the demo's level includes, e.g. demo/tiled/include
    std::filesystem::path spawnDir;   // two-player spawns (a build's levels/); empty to skip
    int dynCapacity = 512;            // DYN_RUN_CAPACITY
};

struct Project {
    static constexpr const char* kExtension = ".aet";

    std::filesystem::path blob;      // absolute once loaded; empty for none
    std::vector<AnimatedRegion> animated;
    Palettes palettes;
    std::vector<MetatileLayout> layouts{{"layout_1"}};   // never empty
    std::string activeLayout = "layout_1";              // open in the metatile editor
    std::vector<LevelMap> maps;
    ExportSettings exports;

    const AnimatedRegion* region(const std::string& name) const;
    int layoutIndex(const std::string& name) const;     // -1 if missing
    int mapIndex(const std::string& name) const;        // -1 if missing
    // Where each window starts in the blob at this vblank.
    WindowOffsets windowOffsets(const ChrWindows& windows, long vblank) const;
};

// Each returns an empty string on success, otherwise why it failed.
std::string loadProject(const std::filesystem::path& path, Project& out);
std::string saveProject(const std::filesystem::path& path, const Project& project);
