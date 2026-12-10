#include "scene.hpp"

#include "json.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <functional>
#include <set>
#include <sstream>

namespace uitk {

const char* requiredPrefixFor(const Node* n) {
    if (!n) return "";
    switch (n->kind) {
        case Kind::CtTextBox: return "[CT] ";
        case Kind::RtTextBox: return "[RT] ";
        case Kind::NegSpace: return "[N] ";
        case Kind::SingleChoice: return "[SC] ";
        case Kind::Button: return "[B] ";
        case Kind::Slider: return "[S] ";
        case Kind::Canvas: return "[C] ";
        case Kind::Rect: return "[R] ";
        case Kind::Branch: return "";
    }
    return "";
}

std::string bareName(const Node* n) {
    const std::string_view prefix = requiredPrefixFor(n);
    return n->name.size() >= prefix.size() ? n->name.substr(prefix.size()) : std::string();
}

std::vector<Node*> collectGeometryNodes(const Node& root) {
    std::vector<Node*> out;
    std::function<void(const Node&)> visit = [&](const Node& n) {
        for (const auto& child : n.children) {
            if (isGeometry(child.get())) out.push_back(child.get());
            visit(*child);
        }
    };
    visit(root);
    return out;
}

const StrList& targetNames() {
    static const StrList names = {"NES", "GBA", "GCN", "DS", "Wii", "Wii U", "3DS", "Switch", "PSP", "PS2", "PC", "Android"};
    return names;
}

std::optional<std::pair<int, int>> viewportTilesForTarget(std::string_view target) {
    struct Entry {
        std::string_view name;
        int tx, ty;
    };
    static constexpr Entry kSizes[] = {
        {"NES", 32, 30},     // hardware PPU, fixed 256x240
        {"GBA", 30, 20},     // 240x160 panel
        {"GCN", 40, 30},     // runtime TV width; 40 = a standard 640x480 NTSC mode
        {"DS", 32, 48},      // both 256x192 panels stacked: 256x384
        {"Wii", 40, 30},     // same runtime-TV path as GCN
        {"Wii U", 52, 30},   // widescreen, scaled to fill the panel
        {"3DS", 50, 60},     // 400x240 top over 320x240 bottom: 400x480
        {"Switch", 52, 30},  // widescreen, scaled to fill the panel
        {"PSP", 60, 30},     // 480x272 panel, letterboxed to 480x240
        {"PS2", 40, 30},     // runtime: 40 on a 4:3 TV, 52 on 16:9 (as Wii)
    };
    for (const Entry& e : kSizes) {
        if (e.name == target) return std::pair{e.tx, e.ty};
    }
    return std::nullopt;
}

std::optional<PanelTiles> panel1TilesForTarget(std::string_view target) {
    if (target == "DS") return PanelTiles{0, 24, 32, 24};   // 256x192 under a 256x192 top
    if (target == "3DS") return PanelTiles{5, 30, 40, 30};  // 320x240 centred under a 400x240 top
    return std::nullopt;
}

std::string canonicalTargetName(std::string_view target) {
    const std::string wanted = toLower(target);
    for (const std::string& t : targetNames()) {
        if (toLower(t) == wanted) return t;
    }
    return {};
}

bool isEffectivelyHidden(const Node* n, std::string_view target, std::string_view build) {
    for (; n && isPrefixed(n); n = n->parent) {
        const StrList& hidden = n->hideTargets;
        if (std::find(hidden.begin(), hidden.end(), target) != hidden.end()) return true;
        if (!build.empty() && std::find(hidden.begin(), hidden.end(), build) != hidden.end()) return true;
    }
    return false;
}

bool usesBuildHiding(const Node& n) {
    for (const auto& child : n.children) {
        const StrList& hidden = child->hideTargets;
        if (std::find(hidden.begin(), hidden.end(), kBuildDebug) != hidden.end() ||
            std::find(hidden.begin(), hidden.end(), kBuildRelease) != hidden.end())
            return true;
        if (usesBuildHiding(*child)) return true;
    }
    return false;
}

namespace {

bool validIdentifier(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(s.begin(), s.end(),
                       [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

void loadNode(Node& parent, const json::Value& obj) {
    auto node = std::make_unique<Node>();
    Node& n = *node;
    n.parent = &parent;
    n.name = obj["name"].toString();

    const std::string kind = obj["kind"].toString();
    if (kind == "ctTextBox") n.kind = Kind::CtTextBox;
    else if (kind == "rtTextBox") n.kind = Kind::RtTextBox;
    else if (kind == "negspace") n.kind = Kind::NegSpace;
    else if (kind == "button") n.kind = Kind::Button;
    else if (kind == "slider") n.kind = Kind::Slider;
    else if (kind == "rect") n.kind = Kind::Rect;
    else if (kind == "singlechoice") n.kind = Kind::SingleChoice;
    else if (kind == "canvas") n.kind = Kind::Canvas;

    if (isGeometry(&n)) {
        n.geomExpr = {obj["posXExpr"].toString("0"), obj["posYExpr"].toString("0"),
                      obj["sizeWExpr"].toString("1"), obj["sizeHExpr"].toString("1")};
        if (isComponent(&n)) {
            n.align = static_cast<TextAlign>(obj["align"].toInt());
            n.text = obj["text"].toString();
            n.splitter = obj["splitter"].toString(" ");
            n.charmapOverride = obj["charmapOverride"].toString();
            if (isCtTextBox(&n)) n.provideErasing = obj["provideErasing"].toBool(false);
        }
        if (isButton(&n)) {
            n.defaultEnabled = obj["defaultEnabled"].toBool(true);
            n.toggleable = obj["toggleable"].toBool(false);
            n.hasBox = obj["hasBox"].toBool(true);
        }
        if (isSlider(&n)) n.sliderVertical = obj["vertical"].toBool(false);
    } else if (isSingleChoice(&n)) {
        n.defaultOption = obj["defaultOption"].toInt(0);
        n.choiceVertical = obj["vertical"].toBool(true);
        n.provideBounds = obj["provideBounds"].toBool(false);
    } else if (isCanvas(&n)) {
        n.canvasVertical = obj["vertical"].toBool(true);
    }

    if (isPrefixed(&n)) {
        // The editor adds a missing prefix to a name, so loading does too.
        const std::string_view prefix = requiredPrefixFor(&n);
        if (!startsWith(n.name, prefix)) n.name = std::string(prefix) + n.name;
        for (const json::Value& t : obj["hideTargets"].array) {
            if (t.type == json::Value::Type::String) n.hideTargets.push_back(t.string);
        }
    }

    for (const json::Value& child : obj["children"].array) loadNode(n, child);
    parent.children.push_back(std::move(node));
}

// The editor refuses a name that is not an identifier or that repeats another
// node's full name; a scene that has one anyway is rejected here.
bool checkNames(const Node& root, std::string& error) {
    std::set<std::string> seen;
    std::function<bool(const Node&)> visit = [&](const Node& n) {
        for (const auto& child : n.children) {
            if (isPrefixed(child.get())) {
                if (!validIdentifier(bareName(child.get()))) {
                    error = "invalid node name \"" + child->name + "\"";
                    return false;
                }
                if (!seen.insert(child->name).second) {
                    error = "duplicate node name \"" + child->name + "\"";
                    return false;
                }
            }
            if (!visit(*child)) return false;
        }
        return true;
    };
    return visit(root);
}

}  // namespace

std::optional<Scene> loadScene(const std::string& path, std::string& error) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        error = "could not read scene file";
        return std::nullopt;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    const std::optional<json::Value> doc = json::parse(buffer.str());
    if (!doc || doc->type != json::Value::Type::Object) {
        error = "not a valid .uis (JSON) file";
        return std::nullopt;
    }

    Scene scene;
    const json::Value& quadrant = doc->has("quadrant") ? (*doc)["quadrant"] : (*doc)["nametable"];
    scene.quadrant = std::clamp(quadrant.toInt(0), 0, 3);
    scene.target = (*doc)["target"].toString();
    scene.linkerPrefix = (*doc)["linker_prefix"].toString();
    scene.bssPrefix = (*doc)["bss_prefix"].toString();
    scene.dataPrefix = (*doc)["data_prefix"].toString();
    scene.charmap = (*doc)["charmap"].toString();
    scene.specialInclude = (*doc)["special_include"].toString();
    scene.bssSeparate = (*doc)["bss_separate"].toBool(false);
    scene.bssSymbolPrefix = (*doc)["bss_symbol_prefix"].toString();

    for (const json::Value& node : (*doc)["nodes"].array) loadNode(*scene.root, node);
    if (!checkNames(*scene.root, error)) return std::nullopt;
    return scene;
}

}  // namespace uitk
