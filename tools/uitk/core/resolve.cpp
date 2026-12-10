#include "resolve.hpp"

#include "expr.hpp"

#include <algorithm>
#include <set>
#include <unordered_map>
#include <vector>

namespace uitk {

namespace {

constexpr int kNametableQuadW = 32;
constexpr int kNametableQuadH = 30;

struct Viewport {
    long long tx, ty, px, py;
    std::optional<PanelTiles> panel;
};

// The shared fixed-point loop: every geometry expression of every node,
// resolved against @p vp until nothing more resolves.
struct Resolution {
    std::map<std::pair<const Node*, int>, long long> resolved;
    std::map<const Node*, int> errorMask;
    std::set<std::string> duplicateNames;
    std::unordered_map<std::string, const Node*> byName;
};

Resolution resolveAll(const std::vector<Node*>& nodes, const Viewport& vp, std::string_view target,
                      std::string_view build) {
    Resolution r;
    for (const Node* n : nodes) {
        const std::string base = bareName(n);
        if (r.byName.count(base)) r.duplicateNames.insert(base);
        r.byName[base] = n;
    }

    struct Pending {
        const Node* node;
        int prop;
        ExprPtr ast;
    };
    std::vector<Pending> pending;
    for (const Node* n : nodes) {
        for (int prop = 0; prop < 4; ++prop) {
            std::string src = trimmed(n->geomExpr[static_cast<size_t>(prop)]);
            if (src.empty()) src = std::to_string(kGeomDefaults[prop]);
            ExprPtr ast = parseExpr(src);
            if (!ast) {
                r.errorMask[n] |= (1 << prop);
                continue;
            }
            pending.push_back({n, prop, ast});
        }
    }

    auto resolveIdent = [&](const std::string& name, int prop) -> std::optional<long long> {
        if (prop < 0) {
            if (name == "VIEWPORT_TX") return vp.tx;
            if (name == "VIEWPORT_TY") return vp.ty;
            if (name == "VIEWPORT_PX") return vp.px;
            if (name == "VIEWPORT_PY") return vp.py;
            if (name == "PANEL1_X") return vp.panel ? vp.panel->x : 0;
            if (name == "PANEL1_Y") return vp.panel ? vp.panel->y : 0;
            if (name == "PANEL1_TX") return vp.panel ? vp.panel->tx : vp.tx;
            if (name == "PANEL1_TY") return vp.panel ? vp.panel->ty : vp.ty;
            return std::nullopt;
        }
        if (r.duplicateNames.count(name)) return std::nullopt;
        const auto it = r.byName.find(name);
        if (it == r.byName.end()) return std::nullopt;
        if (prop == 4) {
            return isComponent(it->second) ? std::optional<long long>(static_cast<long long>(it->second->text.size()))
                                           : std::nullopt;
        }
        if (prop == 5) return isEffectivelyHidden(it->second, target, build) ? 0 : 1;
        const auto found = r.resolved.find({it->second, prop});
        return found != r.resolved.end() ? std::optional<long long>(found->second) : std::nullopt;
    };

    bool progress = true;
    while (progress && !pending.empty()) {
        progress = false;
        for (size_t i = pending.size(); i-- > 0;) {
            const std::string selfName = bareName(pending[i].node);
            const auto v = evalExpr(pending[i].ast, [&](const std::string& name, int prop) {
                return resolveIdent(name == "this" ? selfName : name, prop);
            });
            if (!v) continue;
            r.resolved[{pending[i].node, pending[i].prop}] = *v;
            pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(i));
            progress = true;
        }
    }
    for (const Pending& p : pending) r.errorMask[p.node] |= (1 << p.prop);
    return r;
}

long long clampProp(int prop, long long v) { return prop >= 2 ? std::max<long long>(1, v) : std::max<long long>(0, v); }

}  // namespace

EditorResolve resolveForEditor(const Scene& scene) {
    const std::vector<Node*> nodes = collectGeometryNodes(*scene.root);

    // The editor's Target combo falls back to its first entry for an unknown name.
    const bool known = std::find(targetNames().begin(), targetNames().end(), scene.target) != targetNames().end();
    const std::string target = known ? scene.target : targetNames().front();
    Viewport vp{32, 30, 0, 0, panel1TilesForTarget(target)};
    if (const auto tiles = viewportTilesForTarget(target)) {
        vp.tx = tiles->first;
        vp.ty = tiles->second;
    }
    vp.px = vp.tx * 8;
    vp.py = vp.ty * 8;

    Resolution r = resolveAll(nodes, vp, target, {});
    for (const std::string& dup : r.duplicateNames) r.errorMask[r.byName[dup]] |= 0xF;

    EditorResolve out;
    struct Box {
        long long x, y, w, h;
    };
    std::map<const Node*, Box> boxes;
    for (const Node* n : nodes) {
        std::array<long long, 4> vals{};
        for (int prop = 0; prop < 4; ++prop) {
            const auto it = r.resolved.find({n, prop});
            vals[static_cast<size_t>(prop)] = clampProp(prop, it != r.resolved.end() ? it->second : kGeomDefaults[prop]);
        }
        out.values[n] = vals;
        boxes[n] = {vals[0], vals[1], vals[2], vals[3]};
    }

    std::map<const Node*, StrList> overlaps;
    for (const Node* neg : nodes) {
        if (!isNegSpace(neg)) continue;
        for (const Node* other : nodes) {
            if (other == neg || isNegSpace(other)) continue;
            const Box& a = boxes[neg];
            const Box& b = boxes[other];
            if (a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h) {
                overlaps[neg].push_back(bareName(other));
                overlaps[other].push_back(bareName(neg));
            }
        }
    }

    for (const Node* n : nodes) {
        if (r.errorMask.count(n) && r.errorMask[n]) {
            out.problems.push_back(bareName(n) + ": cannot resolve one or more properties -- check for typos, "
                                                 "unknown/duplicate names, or a dependency cycle");
        }
        if (overlaps.count(n)) {
            out.problems.push_back(bareName(n) + ": violated negative space: overlaps " + join(overlaps[n], ", "));
        }
    }
    return out;
}

long long TargetGeometry::at(const Node* n, int prop) const {
    if (!n || prop < 0 || prop > 3) return 0;
    if (const auto it = values.find(n); it != values.end()) return it->second[static_cast<size_t>(prop)];
    if (editor) {
        if (const auto it = editor->find(n); it != editor->end()) return it->second[static_cast<size_t>(prop)];
    }
    return kGeomDefaults[prop];
}

int TargetGeometry::w(const Node* n) const { return std::clamp<int>(static_cast<int>(at(n, 2)), 1, 255); }
int TargetGeometry::h(const Node* n) const { return std::clamp<int>(static_cast<int>(at(n, 3)), 1, 255); }

TargetGeometry resolveForTarget(const Scene& scene, std::string_view target, std::string_view build,
                                const GeomValues& editor) {
    const std::vector<Node*> nodes = collectGeometryNodes(*scene.root);
    const auto tiles = viewportTilesForTarget(target);
    Viewport vp{tiles ? tiles->first : kNametableQuadW, tiles ? tiles->second : kNametableQuadH, 0, 0,
                panel1TilesForTarget(target)};
    vp.px = vp.tx * 8;
    vp.py = vp.ty * 8;

    const Resolution r = resolveAll(nodes, vp, target, build);

    TargetGeometry out;
    out.editor = &editor;
    for (const Node* n : nodes) {
        std::array<long long, 4> vals{};
        for (int prop = 0; prop < 4; ++prop) {
            long long value;
            if (const auto it = r.resolved.find({n, prop}); it != r.resolved.end()) {
                value = it->second;
            } else {
                const auto e = editor.find(n);
                value = e != editor.end() ? e->second[static_cast<size_t>(prop)] : kGeomDefaults[prop];
            }
            vals[static_cast<size_t>(prop)] = clampProp(prop, value);
        }
        out.values[n] = vals;
    }
    return out;
}

}  // namespace uitk
