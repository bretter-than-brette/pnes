#pragma once

// Level export in the demo's format: the static plane as a column dictionary
// of run tokens with a pattern table, the dynamic plane as air-only RLE, and
// the level's own metatile table. Qt-free.
//
// Only the metatiles the level uses ship, renumbered in layout order (0 stays
// 0: the dynamic plane's "none"), and both planes are written in those ids.
// The layout's four CHR windows ship too (<map>_chr), animated ones as banks
// to step through.

#include "project.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

struct LevelExport {
    std::string error;   // non-empty: nothing should be written
    std::string summary;
    // (file name, body), e.g. ("1-1_st", "0x08, 0x01, ..."). One-player spawn
    // under "<name>_spawn"; both players in twoPlayerSpawn.
    std::vector<std::pair<std::string, std::string>> files;
    std::string twoPlayerSpawn;
};

LevelExport exportLevel(const LevelMap& map, const MetatileLayout& layout,
                        const std::vector<AnimatedRegion>& regions, int dynCapacity);
// The map's own layout from project, or an error.
LevelExport exportLevel(const Project& project, const LevelMap& map, int dynCapacity);

// Writes the files to dir and, if spawnDir isn't empty, the two-player spawn
// there. Leaves files whose contents already match. Returns an error or "".
std::string writeLevelExport(const LevelExport& e, const std::string& name, const std::filesystem::path& dir,
                             const std::filesystem::path& spawnDir);
