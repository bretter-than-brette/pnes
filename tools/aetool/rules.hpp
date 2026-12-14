#pragma once

// Rules: named templates laid over a layout's metatile grid like tracing
// paper, marking which metatile ids should hold which part of a set.

#include <array>
#include <span>
#include <string_view>

// One cell of a rule, relative to its top-left.
struct RuleCell {
    int dx, dy;
    const char* role;    // short label drawn on the overlay
    const char* about;   // what belongs there
};

// A rectangle of the footprint, outlined as one piece.
struct RuleBlock {
    int x, y, w, h;
};

// Neighbours of a cell, true where they belong to the same set:
// N, NE, E, SE, S, SW, W, NW.
using Neighbours = std::array<bool, 8>;
enum : int { kN, kNE, kE, kSE, kS, kSW, kW, kNW };

// A child shape a placement may add and size itself, offset from the rule's top-left.
struct RuleChildDef {
    std::string_view kind;
    const char* label;      // drawn in each of its cells
    const char* about;
    int dx, dy, width, height;   // defaults
    int maxWidth, maxHeight;
};

struct RuleDef {
    std::string_view name;
    int width, height;   // footprint in metatiles
    std::span<const RuleCell> cells;
    std::span<const RuleBlock> blocks;
    int (*pick)(const Neighbours&);   // index into cells for a member with these neighbours
    int fill;                         // index into cells a fresh stroke paints
    std::span<const RuleChildDef> children = {};
};

// Edges and middle in a 3x3, inner corners in a 2x2 to its right. An inner
// corner is named for the corner its notch sits in.
inline constexpr RuleCell kSmartTerrainEdges[] = {
    {0, 0, "UL", "upper-left outer corner"},  {1, 0, "T", "top edge"},    {2, 0, "UR", "upper-right outer corner"},
    {0, 1, "L", "left edge"},                 {1, 1, "M", "middle fill"}, {2, 1, "R", "right edge"},
    {0, 2, "BL", "bottom-left outer corner"}, {1, 2, "B", "bottom edge"}, {2, 2, "BR", "bottom-right outer corner"},
    {3, 0, "iUL", "inner corner, notch upper-left"},  {4, 0, "iUR", "inner corner, notch upper-right"},
    {3, 1, "iBL", "inner corner, notch bottom-left"}, {4, 1, "iBR", "inner corner, notch bottom-right"},
};

inline constexpr RuleBlock kSmartTerrainBlocks[] = {{0, 0, 3, 3}, {3, 0, 2, 2}};

// Open sides decide the outer pieces; with all four closed, an open diagonal
// is an inner corner.
inline int pickSmartTerrainEdge(const Neighbours& n) {
    enum { UL, T, UR, L, M, R, BL, B, BR, iUL, iUR, iBL, iBR };
    if (!n[kN] && !n[kW]) return UL;
    if (!n[kN] && !n[kE]) return UR;
    if (!n[kS] && !n[kW]) return BL;
    if (!n[kS] && !n[kE]) return BR;
    if (!n[kN]) return T;
    if (!n[kS]) return B;
    if (!n[kW]) return L;
    if (!n[kE]) return R;
    // An open diagonal reads the template cell diagonally opposite its name.
    if (!n[kNW]) return iBR;
    if (!n[kNE]) return iBL;
    if (!n[kSW]) return iUR;
    if (!n[kSE]) return iUL;
    return M;
}

// Details: a user-sized shape of extra terrain pieces; its use comes later.
inline constexpr RuleChildDef kSmartTerrainChildren[] = {
    {"details", "D", "details", 0, 3, 5, 1, 16, 16},
};

inline constexpr std::array<RuleDef, 1> kRules{{
    {"smart_terrain_edges", 5, 3, kSmartTerrainEdges, kSmartTerrainBlocks, pickSmartTerrainEdge, 4,
     kSmartTerrainChildren},
}};

inline const RuleChildDef* findChild(const RuleDef& def, std::string_view kind) {
    for (const RuleChildDef& c : def.children)
        if (c.kind == kind) return &c;
    return nullptr;
}

// The rule cell covering metatile id, if placement covers it.
inline const RuleCell* ruleCellAt(const RuleDef& def, int column, int row, int id) {
    for (const RuleCell& c : def.cells)
        if ((row + c.dy) * 16 + column + c.dx == id) return &c;
    return nullptr;
}

inline const RuleDef* findRule(std::string_view name) {
    for (const RuleDef& r : kRules)
        if (r.name == name) return &r;
    return nullptr;
}
