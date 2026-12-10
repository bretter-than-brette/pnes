// Resolving geometry expressions to numbers: once against the scene's authored
// target (what the editor shows, and what gates export), then per export target.
#pragma once

#include "scene.hpp"

#include <array>
#include <map>
#include <string>
#include <string_view>

namespace uitk {

using GeomValues = std::map<const Node*, std::array<long long, 4>>;

constexpr long long kGeomDefaults[4] = {0, 0, 1, 1};

struct EditorResolve {
    GeomValues values;  // every geometry node, unresolved properties at their defaults
    StrList problems;   // one line per node that would show red in the editor
};

// The editor's check, viewport taken from the scene's target (NES if unknown).
// Unlike uitk-qt, the viewport is never capped to the screen.
EditorResolve resolveForEditor(const Scene& scene);

// One export target's geometry. A property that will not resolve for this
// target keeps the editor's value, as uitk-qt's cached roles did.
struct TargetGeometry {
    GeomValues values;
    const GeomValues* editor = nullptr;

    long long at(const Node* n, int prop) const;
    int x(const Node* n) const { return static_cast<int>(at(n, 0)); }
    int y(const Node* n) const { return static_cast<int>(at(n, 1)); }
    int w(const Node* n) const;
    int h(const Node* n) const;
};

TargetGeometry resolveForTarget(const Scene& scene, std::string_view target, std::string_view build,
                                const GeomValues& editor);

}  // namespace uitk
