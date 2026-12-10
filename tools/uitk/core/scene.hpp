// A .uis scene as plain data: the tree uitk-qt edits, without the widgets.
#pragma once

#include "text.hpp"

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace uitk {

enum class Kind { Branch, CtTextBox, RtTextBox, NegSpace, SingleChoice, Button, Slider, Canvas, Rect };

enum class TextAlign { Left = 0, Center = 1, Right = 2 };

struct Node {
    std::string name;  // as shown in the tree, prefix included: "[CT] title"
    Kind kind = Kind::Branch;

    std::array<std::string, 4> geomExpr{"0", "0", "1", "1"};  // pos x/y, size w/h

    // Text boxes.
    TextAlign align = TextAlign::Left;
    std::string text;
    std::string splitter = " ";
    std::string charmapOverride;
    bool provideErasing = false;  // ctTextBox only

    // Buttons.
    bool defaultEnabled = true;
    bool toggleable = false;
    bool hasBox = true;

    bool sliderVertical = false;

    // SingleChoice.
    int defaultOption = 0;
    bool choiceVertical = true;
    bool provideBounds = false;

    bool canvasVertical = true;

    StrList hideTargets;

    Node* parent = nullptr;
    std::vector<std::unique_ptr<Node>> children;
};

struct Scene {
    std::unique_ptr<Node> root = std::make_unique<Node>();  // heap: children point at it
    int quadrant = 0;
    std::string target;
    std::string linkerPrefix;
    std::string bssPrefix;
    std::string dataPrefix;
    std::string charmap;
    std::string specialInclude;
    bool bssSeparate = false;
    std::string bssSymbolPrefix;
};

// --- Node classification, as uitk-qt's is*Item helpers ---------------------

inline bool isCtTextBox(const Node* n) { return n && n->kind == Kind::CtTextBox; }
inline bool isRtTextBox(const Node* n) { return n && n->kind == Kind::RtTextBox; }
inline bool isComponent(const Node* n) { return isCtTextBox(n) || isRtTextBox(n); }
inline bool isNegSpace(const Node* n) { return n && n->kind == Kind::NegSpace; }
inline bool isRect(const Node* n) { return n && n->kind == Kind::Rect; }
inline bool isSingleChoice(const Node* n) { return n && n->kind == Kind::SingleChoice; }
inline bool isButton(const Node* n) { return n && n->kind == Kind::Button; }
inline bool isSlider(const Node* n) { return n && n->kind == Kind::Slider; }
inline bool isCanvas(const Node* n) { return n && n->kind == Kind::Canvas; }
inline bool isGeometry(const Node* n) {
    return isComponent(n) || isNegSpace(n) || isButton(n) || isSlider(n) || isRect(n);
}
inline bool isPrefixed(const Node* n) { return isGeometry(n) || isSingleChoice(n) || isCanvas(n); }

const char* requiredPrefixFor(const Node* n);
std::string bareName(const Node* n);

std::vector<Node*> collectGeometryNodes(const Node& root);  // depth-first, root excluded

// --- Targets ---------------------------------------------------------------

// A function, not a global: other files copy it during static initialization.
const StrList& targetNames();

std::optional<std::pair<int, int>> viewportTilesForTarget(std::string_view target);

struct PanelTiles {
    int x, y, tx, ty;
};
std::optional<PanelTiles> panel1TilesForTarget(std::string_view target);

// Empty if @p target names no known target (case-insensitive).
std::string canonicalTargetName(std::string_view target);

// --- Hiding ----------------------------------------------------------------

constexpr char kBuildDebug[] = "Debug";
constexpr char kBuildRelease[] = "Release";

// @p build is the build being exported; empty in the editor, where Debug and
// Release hide nothing.
bool isEffectivelyHidden(const Node* n, std::string_view target, std::string_view build);
bool usesBuildHiding(const Node& n);

// --- Loading ---------------------------------------------------------------

// Fails with a message on unreadable JSON or an invalid node name.
std::optional<Scene> loadScene(const std::string& path, std::string& error);

}  // namespace uitk
