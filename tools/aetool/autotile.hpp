#pragma once

// Auto-tiling: a placed rule as a brush whose cells pick their metatile from
// the rule's pattern by which neighbours belong to the same set. Qt-free.

#include "project.hpp"
#include "rules.hpp"

#include <utility>
#include <vector>

// One placed rule as something to paint with.
struct RuleSet {
    int placement = -1;               // index into the layout's rules
    const RuleDef* def = nullptr;
    Layer plane = Layer::Static;      // the plane its fill metatile is tagged for
    std::vector<int> ids;             // metatile id per rule cell, in def->cells order

    bool member(int id) const;
    int fillId() const { return ids[def->fill]; }
};

std::vector<RuleSet> ruleSets(const MetatileLayout& layout);

// After (x, y) changed on plane, re-picks every member of a set in its 3x3
// neighbourhood; (x, y) itself only if includeCentre. Returns the cells it changed.
std::vector<std::pair<int, int>> retileAround(LevelMap& map, Layer plane, const std::vector<RuleSet>& sets,
                                              int x, int y, bool includeCentre);

// Re-picks (x, y) alone if it belongs to a set. Returns whether it changed.
bool retileCell(LevelMap& map, Layer plane, const std::vector<RuleSet>& sets, int x, int y);

// After a resize that put the old w x h content at (dx, dy): re-picks every new
// cell and the old content's outer ring, whose edges were the level's border.
void retileAfterResize(LevelMap& map, const std::vector<RuleSet>& sets, int dx, int dy, int oldW, int oldH);
