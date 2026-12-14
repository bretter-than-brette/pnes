#include "autotile.hpp"

#include <algorithm>

namespace {
constexpr int kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};   // N, NE, E, SE, S, SW, W, NW
constexpr int kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
}

bool RuleSet::member(int id) const {
    return std::ranges::find(ids, id) != ids.end();
}

std::vector<RuleSet> ruleSets(const MetatileLayout& layout) {
    std::vector<RuleSet> out;
    for (int i = 0; i < static_cast<int>(layout.rules.size()); ++i) {
        const RulePlacement& p = layout.rules[i];
        const RuleDef* def = findRule(p.type);
        if (!def) continue;
        RuleSet set{i, def};
        for (const RuleCell& c : def->cells) set.ids.push_back((p.row + c.dy) * 16 + p.column + c.dx);
        set.plane = layout.metatiles[set.fillId()].layer;
        out.push_back(std::move(set));
    }
    return out;
}

bool retileCell(LevelMap& map, Layer plane, const std::vector<RuleSet>& sets, int x, int y) {
    std::vector<std::uint8_t>& cells = plane == Layer::Static ? map.staticCells : map.dynamicCells;
    std::uint8_t& id = cells[map.index(x, y)];
    const auto set = std::ranges::find_if(sets, [&](const RuleSet& s) { return s.plane == plane && s.member(id); });
    if (set == sets.end()) return false;

    // Off the level counts as more of the same, so edges stop at the border.
    Neighbours n{};
    for (int d = 0; d < 8; ++d) {
        const int nx = x + kDx[d], ny = y + kDy[d];
        n[d] = nx < 0 || ny < 0 || nx >= map.width || ny >= map.height || set->member(cells[map.index(nx, ny)]);
    }
    const auto picked = static_cast<std::uint8_t>(set->ids[set->def->pick(n)]);
    if (picked == id) return false;
    id = picked;
    return true;
}

std::vector<std::pair<int, int>> retileAround(LevelMap& map, Layer plane, const std::vector<RuleSet>& sets,
                                              int x, int y, bool includeCentre) {
    std::vector<std::pair<int, int>> changed;
    for (int cy = y - 1; cy <= y + 1; ++cy)
        for (int cx = x - 1; cx <= x + 1; ++cx) {
            if (cx < 0 || cy < 0 || cx >= map.width || cy >= map.height) continue;
            if (!includeCentre && cx == x && cy == y) continue;
            if (retileCell(map, plane, sets, cx, cy)) changed.emplace_back(cx, cy);
        }
    return changed;
}

void retileAfterResize(LevelMap& map, const std::vector<RuleSet>& sets, int dx, int dy, int oldW, int oldH) {
    for (int y = 0; y < map.height; ++y)
        for (int x = 0; x < map.width; ++x) {
            const int ox = x - dx, oy = y - dy;
            if (ox >= 1 && oy >= 1 && ox < oldW - 1 && oy < oldH - 1) continue;   // untouched interior
            retileCell(map, Layer::Static, sets, x, y);
            retileCell(map, Layer::Dynamic, sets, x, y);
        }
}
