// --- Code export -----------------------------------------------------------
//
// Turns a resolved scene into a target-specific .hpp/.cpp pair. Two textbox
// kinds, never mixed: a ctTextBox's text is known at design time, so wrapping
// and alignment are baked here into a self-contained placement function tagged
// with the scene's linker_prefix; an rtTextBox's is not, so it becomes a thin
// always-inline wrapper around ui::text::Make, defined in the header (an
// always_inline free function needs vague linkage across TUs) and taking only
// the buffer, since Make finds its own end.
//
// Button and Slider nodes emit no bodies at all -- only geometry, one piece of
// state each, and the hooks hand-written code must define. A button's state is a
// bit in the scene-wide `button_state` mask; a slider's is its own `amount`
// byte, which uitk allocates and then leaves alone, because a slider's bounds
// belong to whatever it controls rather than to the scene. Negative-space nodes
// emit nothing. Nothing here decides call order, and nothing draws a
// SingleChoice's selection -- both are the caller's.
//
// Everything lands in `namespace gen::<sceneName>`, so two scenes can reuse
// component names freely.
//
// Positions are baked as constants on a fixed-panel target and re-derived at
// runtime through video::viewport_*() on a variadic one, where VIEWPORT_* cannot
// collapse to a number (see kVariadicTargets).
//
// Every string here must stay byte-identical to what uitk-qt emitted.

#include "codegen.hpp"

#include "expr.hpp"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <set>
#include <unordered_map>
#include <vector>

namespace uitk {

namespace {

constexpr int kNametableQuadW = 32;
constexpr int kNametableQuadH = 30;

// Targets whose viewport size is not fixed at compile time -- "gamecube
// onwards", except PSP, which keeps a fixed letterboxed panel. Everything NOT in
// this set bakes a SingleChoice's member positions to constants.
const std::set<std::string, std::less<>> kVariadicTargets{"GCN", "DS", "Wii", "Wii U", "3DS", "Switch", "PS2", "PC", "Android"};

// The subset whose viewport is genuinely unknown until the game runs:
// video::viewport_tx() resolves to an extern or a live SDL mode pointer there,
// so an expression over VIEWPORT_* is not a constant expression and a
// `constexpr Rect` would not compile. Deliberately NOT the same split as
// kVariadicTargets -- that one decides whether placement is EMITTED as a runtime
// expression, this one whether the resulting Rect can be constexpr STORAGE.
const std::set<std::string, std::less<>> kRuntimePosTargets{"GCN", "Wii", "Wii U", "PS2", "PC", "Android"};

const char* boolLiteral(bool b) { return b ? "true" : "false"; }

std::string cStringEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char ch : s) {
        if (ch == '\\' || ch == '"') out += '\\';
        out += ch;
    }
    return out;
}

std::string cCharEscape(char ch) {
    if (ch == '\\' || ch == '\'') return std::string("\\") + ch;
    return std::string(1, ch);
}

StrList wrapTextIntoRows(const std::string& text, char splitter, int w) {
    const StrList words = split(text, splitter);
    StrList rows;
    std::string current;
    for (const std::string& word : words) {
        if (current.empty()) {
            current = word;
        } else if (static_cast<int>(current.size() + 1 + word.size()) <= w) {
            current += splitter;
            current += word;
        } else {
            rows.push_back(current);
            current = word;
        }
    }
    rows.push_back(current);
    return rows;
}

std::vector<Node*> singleChoiceMembers(const Node* sc, std::string_view target, std::string_view build) {
    std::vector<Node*> out;
    for (const auto& child : sc->children) {
        if (isComponent(child.get()) && !isEffectivelyHidden(child.get(), target, build)) out.push_back(child.get());
    }
    return out;
}

bool hasGeneratedPass(const Node* n, std::string_view target, std::string_view build) {
    if (isSlider(n)) return true;
    if (isButton(n)) return n->toggleable;
    return isSingleChoice(n) && !singleChoiceMembers(n, target, build).empty();
}

bool isCanvasComponent(const Node* n, std::string_view target, std::string_view build) {
    const Node* parent = n ? n->parent : nullptr;
    while (parent && !isPrefixed(parent)) parent = parent->parent;
    return parent && isCanvas(parent) && hasGeneratedPass(n, target, build);
}

std::vector<Node*> canvasComponents(const Node* canvas, std::string_view target, std::string_view build) {
    std::vector<Node*> out;
    std::function<void(const Node*)> visit = [&](const Node* n) {
        for (const auto& child : n->children) {
            if (!isPrefixed(child.get())) {
                visit(child.get());  // transparent branch
                continue;
            }
            if (isEffectivelyHidden(child.get(), target, build)) continue;
            if (hasGeneratedPass(child.get(), target, build)) out.push_back(child.get());
        }
    };
    visit(canvas);
    return out;
}

// Mirrors src/nes/video.cpp's xy_to_nt_addr exactly, so NES export can bake the
// same VRAM address ppu::CartesianToAddress would compute. Only valid for the
// fixed single-page wrap NES itself uses; never called for another target.
uint16_t nesNtAddr(int x, int y) {
    constexpr uint16_t base = 0x2000;
    const auto ux = static_cast<uint16_t>(x);
    const auto uy = static_cast<uint16_t>(y);
    const auto nt_h = static_cast<uint16_t>((ux >> 5 & 1) << 10);
    const uint16_t col = ux & 0x1F;
    if (uy < 30) return static_cast<uint16_t>(base + nt_h + (uy << 5) + col);
    const auto nt_v = static_cast<uint16_t>((uy / 30) << 11);
    const uint16_t row = uy % 30;
    return static_cast<uint16_t>(base + nt_h + nt_v + row * 32 + col);
}

// --- Separate BSS ----------------------------------------------------------
//
// With Generate BSS Separately set, none of a scene's mutable storage is
// declared in the header: it moves to <scene>/<target>/bss.hpp as plain
// unqualified `type name;` declarations -- no namespace, no guard, nothing a
// compiler could object to being pasted into the middle of a struct the project
// already has. That is the point: a scene's state becomes a member of something
// the game owns rather than an object uitk placed itself.
//
// State only -- a Slider's amount, a SingleChoice's option, the scene-wide
// button_state mask. Geometry, a SingleChoice's anchor table and a Canvas's focus
// index are mutable too and all stay put: they are derived from the layout and
// re-derived by Make() on every boot, so persisting them would keep something
// the next build may contradict.
//
// Emitted bodies still name the storage unqualified, so the header declares a
// reference bound to the real object -- constant-initialized, so it costs
// nothing. The flattened name is the node's path from the scene root, which is
// what guarantees two of them cannot collide.
struct BssSplit {
    bool enabled = false;
    std::string symbolPrefix;
    StrList* decls = nullptr;
    std::string path;

    BssSplit at(const std::string& nodeName) const {
        BssSplit next = *this;
        next.path = path.empty() ? nodeName : (path + "_" + nodeName);
        return next;
    }

    std::string flat(const std::string& name) const { return path.empty() ? name : (path + "_" + name); }

    std::string decl(const std::string& placementTok, const std::string& type, const std::string& name,
                     const std::string& init = {}, int arrayLen = -1) const {
        const std::string subscript = (arrayLen >= 0) ? arg("[%1]", arrayLen) : std::string();
        if (!enabled) {
            const std::string initTok = init.empty() ? std::string() : (" = " + init);
            return arg("%1inline %2 %3%4%5;", placementTok, type, name, subscript, initTok);
        }
        const std::string storedType = startsWith(type, "atomic ") ? type : ("atomic " + type);
        decls->push_back(arg("%1 %2%3;", storedType, flat(name), subscript));
        const std::string owner = symbolPrefix + flat(name);
        if (arrayLen >= 0) {
            return arg(arg(arg("inline %1 (&%2)[%3] = %4;", storedType, name), arrayLen), owner);
        }
        return arg("inline %1& %2 = %3;", storedType, name, owner);
    }
};

struct CtTextBoxGen {
    std::string rootDecls;
    std::string body;
};

// Everything one target's export shares.
struct Ctx {
    const Scene& scene;
    std::string target;
    std::string build;
    const TargetGeometry& geom;
    int ntOffX = 0;
    int ntOffY = 0;
    bool isNes = false;
    bool variadic = false;
    bool runtimePos = false;
    std::string ntOffXExpr;
    std::string ntOffYExpr;
    std::unordered_map<std::string, const Node*> firstByName;  // geometry nodes, first in scene order

    bool hidden(const Node* n) const { return isEffectivelyHidden(n, target, build); }

    const Node* find(const Node* self, const std::string& rawName) const {
        const std::string wanted = (rawName == "this") ? bareName(self) : rawName;
        const auto it = firstByName.find(wanted);
        return it != firstByName.end() ? it->second : nullptr;
    }
};

long long resolvePositionRef(const Ctx& c, const Node* self, const std::string& rawName, int prop) {
    const Node* other = c.find(self, rawName);
    if (!other) return 0;
    switch (prop) {
        case 0:
        case 1:
        case 2:
        case 3: return c.geom.at(other, prop);
        case 4: return static_cast<long long>(other->text.size());
        case 5: return c.hidden(other) ? 0 : 1;
        default: return 0;
    }
}

std::string emitGeomComponent(const Ctx& c, const Node* n, int prop, bool variadic, int depth = 0) {
    if (variadic) {
        std::string src = trimmed(n->geomExpr[static_cast<size_t>(prop)]);
        if (src.empty()) src = "0";
        if (const ExprPtr ast = parseExpr(src)) {
            auto resolveFor = [&c, n](const std::string& name, int p) { return resolvePositionRef(c, n, name, p); };
            auto substitute = [&c, n, depth](const std::string& name, int p) -> std::optional<std::string> {
                if (p < 0 || p > 3 || depth >= 16) return std::nullopt;
                const Node* other = c.find(n, name);
                if (!other) return std::nullopt;
                return "(" + emitGeomComponent(c, other, p, true, depth + 1) + ")";
            };
            return emitExprCpp(ast, resolveFor, substitute);
        }
    }
    return std::to_string(c.geom.at(n, prop));
}

CtTextBoxGen genCtTextBoxBody(const Ctx& c, const Node* n, const std::string& dataPrefixTok,
                              const std::string& charmapFn) {
    const int x = c.geom.x(n) + c.ntOffX;
    const int y = c.geom.y(n) + c.ntOffY;
    const int w = c.geom.w(n);
    const int h = c.geom.h(n);
    const TextAlign align = n->align;
    const char splitter = n->splitter.empty() ? ' ' : n->splitter[0];
    const std::string& text = n->text;

    StrList rootLines;
    StrList bodyLines;
    if (!text.empty()) {
        const StrList rows = wrapTextIntoRows(text, splitter, w);
        for (int row = 0; row < h && row < static_cast<int>(rows.size()); ++row) {
            const std::string& rowText = rows[static_cast<size_t>(row)];
            if (rowText.empty()) break;
            const int slack = w - static_cast<int>(rowText.size());
            const int startCol = (align == TextAlign::Left) ? 0 : (align == TextAlign::Right) ? slack : slack / 2;

            std::string sourceArgs;  // the (source, count) args to WriteFromBufferToNameTable
            if (charmapFn.empty()) {
                const std::string rowVar = arg("row%1", row);
                bodyLines.push_back(arg("    static const char %1[] = \"%2\";", rowVar, cStringEscape(rowText)));
                sourceArgs = arg("reinterpret_cast<const u8*>(%1), sizeof(%1) - 1", rowVar);
            } else {
                const std::string dataName = arg("row%1", row);
                rootLines.push_back(arg("%1inline constexpr auto %2 = %3.encode(\"%4\");", dataPrefixTok, dataName,
                                        charmapFn, cStringEscape(rowText)));
                sourceArgs = arg("SIZED_STR(%1)", dataName);
            }

            if (c.isNes) {
                bodyLines.push_back(arg(arg("    ppu::WriteFromBufferToNameTable(0x%1, %2, 0);",
                                            hex(nesNtAddr(x + startCol, y + row), 4)),
                                        sourceArgs));
            } else if (c.variadic) {
                const std::string xExpr = emitGeomComponent(c, n, 0, true);
                const std::string yExpr = emitGeomComponent(c, n, 1, true);
                std::string xFinal = startCol ? arg(arg("(%1 + %2)", xExpr), startCol) : xExpr;
                std::string yFinal = row ? arg(arg("(%1 + %2)", yExpr), row) : yExpr;
                if (c.ntOffXExpr != "0") xFinal = arg("(%1 + %2)", xFinal, c.ntOffXExpr);
                if (c.ntOffYExpr != "0") yFinal = arg("(%1 + %2)", yFinal, c.ntOffYExpr);
                bodyLines.push_back(arg("    ppu::WriteFromBufferToNameTable("
                                        "vec2<u16>{static_cast<u16>(%1), static_cast<u16>(%2)}, %3, 0);",
                                        xFinal, yFinal, sourceArgs));
            } else {
                bodyLines.push_back(arg(arg(arg("    ppu::WriteFromBufferToNameTable(vec2<u16>{%1, %2}, %3, 0);",
                                                x + startCol),
                                            y + row),
                                        sourceArgs));
            }
        }
    }
    return {join(rootLines, "\n"), join(bodyLines, "\n")};
}

std::string genCtTextBoxEraseBody(const Ctx& c, const Node* n, const std::string& charmapFn) {
    const int x = c.geom.x(n) + c.ntOffX;
    const int y = c.geom.y(n) + c.ntOffY;
    const int w = c.geom.w(n);
    const int h = c.geom.h(n);
    const std::string tileExpr = charmapFn.empty() ? "' '" : "blank";

    StrList bodyLines;
    if (!charmapFn.empty()) bodyLines.push_back(arg("    constexpr auto blank = %1(' ');", charmapFn));
    for (int row = 0; row < h; ++row) {
        if (c.isNes) {
            bodyLines.push_back(
                arg(arg(arg("    ppu::WriteRepeatedToNameTable(0x%1, %2, %3, 0);", hex(nesNtAddr(x, y + row), 4)),
                        tileExpr),
                    w));
        } else if (c.variadic) {
            const std::string xExpr = emitGeomComponent(c, n, 0, true);
            const std::string yExpr = emitGeomComponent(c, n, 1, true);
            std::string xFinal = xExpr;
            std::string yFinal = row ? arg(arg("(%1 + %2)", yExpr), row) : yExpr;
            if (c.ntOffXExpr != "0") xFinal = arg("(%1 + %2)", xFinal, c.ntOffXExpr);
            if (c.ntOffYExpr != "0") yFinal = arg("(%1 + %2)", yFinal, c.ntOffYExpr);
            bodyLines.push_back(arg(arg("    ppu::WriteRepeatedToNameTable("
                                        "vec2<u16>{static_cast<u16>(%1), static_cast<u16>(%2)}, %3, %4, 0);",
                                        xFinal, yFinal, tileExpr),
                                    w));
        } else {
            bodyLines.push_back(
                arg(arg(arg(arg("    ppu::WriteRepeatedToNameTable(vec2<u16>{%1, %2}, %3, %4, 0);", x), y + row),
                        tileExpr),
                    w));
        }
    }
    return join(bodyLines, "\n");
}

StrList childNamespaceNames(const Ctx& c, const Node* n) {
    StrList names;
    for (const auto& child : n->children) {
        if (!isPrefixed(child.get())) {
            const StrList inner = childNamespaceNames(c, child.get());  // transparent branch
            names.insert(names.end(), inner.begin(), inner.end());
            continue;
        }
        if (c.hidden(child.get())) continue;
        if (isSingleChoice(child.get()) && singleChoiceMembers(child.get(), c.target, c.build).empty()) continue;
        names.push_back(bareName(child.get()));
    }
    return names;
}

StrList genGeometryStorage(const Ctx& c, const Node* n, const StrList& extraMakeSeeds = {}) {
    const int x = c.geom.x(n) + c.ntOffX;
    const int y = c.geom.y(n) + c.ntOffY;
    const int w = c.geom.w(n);
    const int h = c.geom.h(n);

    std::string xCpp = std::to_string(x);
    std::string yCpp = std::to_string(y);
    std::string wCpp = std::to_string(w);
    std::string hCpp = std::to_string(h);
    if (c.variadic) {
        xCpp = emitGeomComponent(c, n, 0, true);
        yCpp = emitGeomComponent(c, n, 1, true);
        if (c.ntOffXExpr != "0") xCpp = arg("(%1 + %2)", xCpp, c.ntOffXExpr);
        if (c.ntOffYExpr != "0") yCpp = arg("(%1 + %2)", yCpp, c.ntOffYExpr);
        xCpp = arg("static_cast<u16>(%1)", xCpp);
        yCpp = arg("static_cast<u16>(%1)", yCpp);
        const std::string wExpr = emitGeomComponent(c, n, 2, true);
        const std::string hExpr = emitGeomComponent(c, n, 3, true);
        if (contains(wExpr, "video::")) wCpp = arg("static_cast<u8>(%1)", wExpr);
        if (contains(hExpr, "video::")) hCpp = arg("static_cast<u8>(%1)", hExpr);
    }
    const std::string rectLiteral = arg("Rect{{%1, %2}, {%3, %4}}", xCpp, yCpp, wCpp, hCpp);

    StrList makeTail;
    for (const std::string& kid : childNamespaceNames(c, n)) makeTail.push_back(arg("    %1::Make();", kid));
    makeTail.insert(makeTail.end(), extraMakeSeeds.begin(), extraMakeSeeds.end());
    const std::string childTail = makeTail.empty() ? std::string() : ("\n" + join(makeTail, "\n"));

    StrList lines;
    if (c.runtimePos) {
        lines.push_back("inline atomic Rect rect;");
        lines.push_back("inline atomic u16 pos;");
        lines.push_back(arg("inline AI void Make() {\n"
                            "    const Rect r = %1;\n"
                            "    rect = r;\n"
                            "    pos = ppu::CartesianToAddress(r.pos);%2\n"
                            "}",
                            rectLiteral, childTail));
        return lines;
    }

    lines.push_back(arg("inline constexpr Rect rect = %1;", rectLiteral));
    if (c.isNes) {
        lines.push_back(arg("inline constexpr u16 pos = 0x%1;", hex(nesNtAddr(x, y), 4)));
        lines.push_back(makeTail.empty() ? std::string("inline AI void Make() {}")
                                         : arg("inline AI void Make() {\n%1\n}", join(makeTail, "\n")));
    } else {
        lines.push_back("inline atomic u16 pos;");
        lines.push_back(makeTail.empty() ? std::string("inline AI void Make() { pos = ppu::CartesianToAddress(rect.pos); }")
                                         : arg("inline AI void Make() {\n"
                                               "    pos = ppu::CartesianToAddress(rect.pos);%1\n}",
                                               childTail));
    }
    return lines;
}

std::string genSingleChoiceDecl(const Ctx& c, const Node* sc, const std::string& bssPrefixTok,
                                const std::string& dataPrefixTok, const BssSplit& bss) {
    const std::vector<Node*> members = singleChoiceMembers(sc, c.target, c.build);
    if (members.empty()) return {};
    const int nOptions = static_cast<int>(members.size());
    const int defaultOption = std::clamp(sc->defaultOption, 0, nOptions - 1);
    const bool scVertical = sc->choiceVertical;

    StrList lines;

    if (c.runtimePos) {
        lines.push_back(arg(arg("%1inline atomic Rect options[%2];", bssPrefixTok), nOptions));
    } else {
        StrList entries;
        for (const Node* m : members) entries.push_back(arg("%1::rect", bareName(m)));
        lines.push_back(
            arg(arg(arg("%1inline constexpr Rect options[%2] = {%3};", dataPrefixTok), nOptions), join(entries, ", ")));
    }

    lines.push_back(bss.decl(bssPrefixTok, "atomic u8", "option", std::to_string(defaultOption)));
    lines.push_back(arg("inline constexpr u8 nOptions = %1;", nOptions));
    lines.push_back(arg("inline constexpr bool vertical = %1;", boolLiteral(scVertical)));

    const bool wantRect = sc->provideBounds || isCanvasComponent(sc, c.target, c.build);
    const std::string boundsFold =
        "    u16 x0 = options[0].pos.x;\n"
        "    u16 y0 = options[0].pos.y;\n"
        "    u16 x1 = static_cast<u16>(options[0].pos.x + options[0].size.x);\n"
        "    u16 y1 = static_cast<u16>(options[0].pos.y + options[0].size.y);\n"
        "    for (u8 i = 1; i < nOptions; ++i) {\n"
        "        const Rect r = options[i];\n"
        "        if (r.pos.x < x0) x0 = r.pos.x;\n"
        "        if (r.pos.y < y0) y0 = r.pos.y;\n"
        "        if (static_cast<u16>(r.pos.x + r.size.x) > x1) x1 = static_cast<u16>(r.pos.x + r.size.x);\n"
        "        if (static_cast<u16>(r.pos.y + r.size.y) > y1) y1 = static_cast<u16>(r.pos.y + r.size.y);\n"
        "    }\n";
    const std::string boundsValue = "Rect{{x0, y0}, {static_cast<u8>(x1 - x0), static_cast<u8>(y1 - y0)}}";
    if (wantRect) {
        if (c.runtimePos) {
            lines.push_back(arg("%1inline atomic Rect rect;", bssPrefixTok));
        } else {
            lines.push_back(
                arg("%1inline constexpr Rect rect = [] {\n%2    return %3;\n}();", dataPrefixTok, boundsFold, boundsValue));
        }
    }

    StrList makeBody;
    for (const std::string& kid : childNamespaceNames(c, sc)) makeBody.push_back(arg("    %1::Make();", kid));
    if (c.runtimePos) {
        for (size_t i = 0; i < members.size(); ++i) {
            makeBody.push_back(
                arg(arg("    { const Rect r = %1::rect; options[%2] = r; }", bareName(members[i])), static_cast<int>(i)));
        }
        if (wantRect) {
            const std::string nestedFold = replaceAll(boundsFold, "\n    ", "\n        ");
            makeBody.push_back(arg("    {\n    %1        rect = %2;\n    }", nestedFold, boundsValue));
        }
    }
    makeBody.push_back(arg("    option = %1;", defaultOption));

    lines.push_back(arg("inline AI void Make() {\n%1\n}", join(makeBody, "\n")));
    lines.push_back("void DrawChange(u8 from, u8 to);");

    const std::string scBack = scVertical ? "input::UP" : "input::LEFT";
    const std::string scFwd = scVertical ? "input::DOWN" : "input::RIGHT";
    lines.push_back(arg("inline AI void Pass(const u8 inputs) {\n"
                        "    const u8 from = option;\n"
                        "\n"
                        "    if (inputs & %1) {\n"
                        "        if (from == 0) return;\n"
                        "        const u8 to = static_cast<u8>(from - 1);\n"
                        "        option = to;\n"
                        "        DrawChange(from, to);\n"
                        "        return;\n"
                        "    }\n"
                        "\n"
                        "    if (inputs & %2) {\n"
                        "        if (from == nOptions - 1) return;\n"
                        "        const u8 to = static_cast<u8>(from + 1);\n"
                        "        option = to;\n"
                        "        DrawChange(from, to);\n"
                        "        return;\n"
                        "    }\n"
                        "}",
                        scBack, scFwd));

    lines.push_back(c.runtimePos ? std::string("inline AI bool Click(const vec2<u16> at) {\n"
                                               "    const u8 from = option;\n"
                                               "\n"
                                               "    for (u8 i = 0; i < nOptions; i++) {\n"
                                               "        const Rect r = options[i];\n"
                                               "        if (!r.Contains(at)) continue;\n"
                                               "        if (i == from) return true;\n"
                                               "        option = i;\n"
                                               "        DrawChange(from, i);\n"
                                               "        return true;\n"
                                               "    }\n"
                                               "\n"
                                               "    return false;\n"
                                               "}")
                                 : std::string("inline AI bool Click(const vec2<u16> at) {\n"
                                               "    const u8 from = option;\n"
                                               "\n"
                                               "    for (u8 i = 0; i < nOptions; i++) {\n"
                                               "        if (!options[i].Contains(at)) continue;\n"
                                               "        if (i == from) return true;\n"
                                               "        option = i;\n"
                                               "        DrawChange(from, i);\n"
                                               "        return true;\n"
                                               "    }\n"
                                               "\n"
                                               "    return false;\n"
                                               "}"));

    bool allDrawable = true;
    bool allErasable = true;
    for (const Node* m : members) {
        if (!isCtTextBox(m)) {
            allDrawable = false;
            allErasable = false;
            break;
        }
        if (!m->provideErasing) allErasable = false;
    }
    if (allDrawable) {
        StrList drawBody;
        StrList eraseBody;
        for (const Node* m : members) {
            drawBody.push_back(arg("    %1::Draw();", bareName(m)));
            eraseBody.push_back(arg("    %1::Erase();", bareName(m)));
        }
        lines.push_back(arg("inline AI void Draw() {\n%1\n}", join(drawBody, "\n")));
        if (allErasable) lines.push_back(arg("inline AI void Erase() {\n%1\n}", join(eraseBody, "\n")));
    }

    return join(lines, "\n") + "\n";
}

// Emits one Button node's declarations: geometry, the Enable/Disable (and opt-in
// Toggle) that write its enabled bit, the Enabled() that reads it, and Pass().
// uitk provides no appearance -- a button could be a 1x1 tickbox or a sprite --
// so Draw() is a hook hand-written code must supply, and enabled/disabled is all
// the memory this toolkit offers. The enabled bit lives in the scene-wide
// `button_state` array, eight buttons to a byte.
std::string genButtonDecl(const Ctx& c, const Node* n, int bitIndex, const std::string& stateArrayName,
                          const BssSplit& bss) {
    const bool toggleable = n->toggleable;
    const bool defaultEnabled = n->defaultEnabled;
    const int byteIndex = bitIndex / 8;
    const int bitInByte = bitIndex % 8;
    const std::string byteExpr = arg(arg("%1[%2]", stateArrayName), byteIndex);
    const std::string maskExpr = arg("(1u << %1)", bitInByte);

    StrList stateSeed;
    if (bss.enabled) {
        stateSeed.push_back(defaultEnabled ? arg("    %1 |= %2;", byteExpr, maskExpr)
                                           : arg("    %1 &= static_cast<u8>(~%2);", byteExpr, maskExpr));
    }

    StrList lines = genGeometryStorage(c, n, stateSeed);

    lines.push_back(arg("inline AI void Enable() { %1 |= %2; }", byteExpr, maskExpr));
    lines.push_back(arg("inline AI void Disable() { %1 &= static_cast<u8>(~%2); }", byteExpr, maskExpr));
    if (toggleable) {
        lines.push_back(arg("inline AI bool Toggle() {\n"
                            "    const u8 next = static_cast<u8>(%1 ^ %2);\n"
                            "    %1 = next;\n"
                            "    return next & %2;\n"
                            "}",
                            byteExpr, maskExpr));
    }
    lines.push_back(arg("inline AI bool Enabled() { return %1 & %2; }", byteExpr, maskExpr));
    lines.push_back("void Draw();");

    if (toggleable) {
        lines.push_back("inline AI void Pass(const u8 payload) {\n"
                        "    const u8 wanted = payload & static_cast<u8>(~(input::UP | input::DOWN |\n"
                        "        input::LEFT | input::RIGHT\n"
                        "    ));\n"
                        "\n"
                        "    if (!wanted) return;\n"
                        "    Toggle();\n"
                        "    Draw();\n"
                        "}");
        lines.push_back(c.runtimePos ? std::string("inline AI bool Click(const vec2<u16> at) {\n"
                                                   "    const Rect r = rect;\n"
                                                   "    if (!r.Contains(at)) return false;\n"
                                                   "    Toggle();\n"
                                                   "    Draw();\n"
                                                   "    return true;\n"
                                                   "}")
                                     : std::string("inline AI bool Click(const vec2<u16> at) {\n"
                                                   "    if (!rect.Contains(at)) return false;\n"
                                                   "    Toggle();\n"
                                                   "    Draw();\n"
                                                   "    return true;\n"
                                                   "}"));
    }

    return join(lines, "\n") + "\n";
}

// Emits one Slider node's declarations: geometry, the `amount` byte, the
// forced-to-define hooks and the generated Pass(). `amount` is storage only --
// a slider's range, step and clamping belong to what it controls.
std::string genSliderDecl(const Ctx& c, const Node* n, const std::string& bssPrefixTok, const BssSplit& bss) {
    const bool vertical = n->sliderVertical;

    const std::string amountDecl = bss.decl(bssPrefixTok, "atomic u8", "amount", "0");
    StrList lines;
    if (bss.enabled) lines.push_back(amountDecl);
    const StrList geomLines = genGeometryStorage(c, n);
    lines.insert(lines.end(), geomLines.begin(), geomLines.end());
    if (!bss.enabled) lines.push_back(amountDecl);

    lines.push_back(arg("inline constexpr bool vertical = %1;", boolLiteral(vertical)));
    lines.push_back("void Draw();");
    lines.push_back("void DrawChange(u8 amt);");
    lines.push_back("void DrawClick(u8 cell);");

    const std::string slBack = vertical ? "input::UP" : "input::LEFT";
    const std::string slFwd = vertical ? "input::DOWN" : "input::RIGHT";
    lines.push_back(arg("inline AI void Pass(const u8 payload) {\n"
                        "    const u8 cur = amount;\n"
                        "\n"
                        "    if      (payload & %1) DrawChange(static_cast<u8>(cur + 1));\n"
                        "    else if (payload & %2) DrawChange(static_cast<u8>(cur - 1));\n"
                        "}",
                        slFwd, slBack));

    const std::string slAxis = vertical ? "y" : "x";
    lines.push_back(c.runtimePos ? arg("inline AI bool Click(const vec2<u16> at) {\n"
                                       "    const Rect r = rect;\n"
                                       "    if (!r.Contains(at)) return false;\n"
                                       "    DrawClick(static_cast<u8>(at.%1 - r.pos.%1));\n"
                                       "    return true;\n"
                                       "}",
                                       slAxis)
                                 : arg("inline AI bool Click(const vec2<u16> at) {\n"
                                       "    if (!rect.Contains(at)) return false;\n"
                                       "    DrawClick(static_cast<u8>(at.%1 - rect.pos.%1));\n"
                                       "    return true;\n"
                                       "}",
                                       slAxis));

    return join(lines, "\n") + "\n";
}

bool componentHasDraw(const Ctx& c, const Node* n) {
    if (isSingleChoice(n)) {
        const std::vector<Node*> members = singleChoiceMembers(n, c.target, c.build);
        if (members.empty()) return false;
        return std::all_of(members.begin(), members.end(), [](const Node* m) { return isCtTextBox(m); });
    }
    return isSlider(n) || isButton(n);
}

std::string genCanvasDecl(const Ctx& c, const Node* canvas, const std::string& bssPrefixTok) {
    const std::vector<Node*> comps = canvasComponents(canvas, c.target, c.build);
    const int size = static_cast<int>(comps.size());
    const bool vertical = canvas->canvasVertical;

    StrList lines;
    if (size > 0) {
        lines.push_back(arg("inline constexpr u8 size = %1;", size));
        StrList entries;
        for (const Node* comp : comps) entries.push_back(arg("    {&%1::rect, &%1::Pass},", bareName(comp)));
        lines.push_back(arg("inline constexpr InvokeableComponant components[size] {\n%1\n};", join(entries, "\n")));
        lines.push_back(arg("%1inline atomic u8 index = 0;", bssPrefixTok));
        lines.push_back(arg("inline constexpr bool vertical = %1;", boolLiteral(vertical)));
        lines.push_back("void DrawUpdate(const Rect& last, const Rect& current);");
        lines.push_back("void DrawComponentSelection(const Rect& current);");
    }

    StrList makeBody;
    for (const std::string& kid : childNamespaceNames(c, canvas)) makeBody.push_back(arg("    %1::Make();", kid));
    if (size > 0) makeBody.push_back("    index = 0;");
    lines.push_back(makeBody.empty() ? std::string("inline AI void Make() {}")
                                     : arg("inline AI void Make() {\n%1\n}", join(makeBody, "\n")));

    if (size == 0) return join(lines, "\n") + "\n";

    const bool allDrawable =
        std::all_of(comps.begin(), comps.end(), [&c](const Node* comp) { return componentHasDraw(c, comp); });
    if (allDrawable) {
        StrList drawBody;
        for (const Node* comp : comps) drawBody.push_back(arg("    %1::Draw();", bareName(comp)));
        lines.push_back(arg("inline AI void DrawComponents() {\n%1\n}", join(drawBody, "\n")));
    }

    if (size == 1) {
        lines.push_back("inline AI void Pass(const u8 payload) {\n"
                        "    components[0].func(payload);\n"
                        "}");
        lines.push_back(arg("inline AI bool PassClick(const vec2<u16> at) {\n"
                            "    return %1::Click(at);\n"
                            "}",
                            bareName(comps[0])));
        return join(lines, "\n") + "\n";
    }

    const std::string back = vertical ? "input::UP" : "input::LEFT";
    const std::string fwd = vertical ? "input::DOWN" : "input::RIGHT";
    lines.push_back(arg("inline AI void Pass(const u8 payload) {\n"
                        "    const u8 from = index;\n"
                        "\n"
                        "    if (payload & %1) {\n"
                        "        if (from == 0) return;\n"
                        "        index = static_cast<u8>(from - 1);\n"
                        "        const Rect last = *components[from].rect;\n"
                        "        const Rect current = *components[from - 1].rect;\n"
                        "        DrawUpdate(last, current);\n"
                        "        return;\n"
                        "    }\n"
                        "\n"
                        "    if (payload & %2) {\n"
                        "        if (from == size - 1) return;\n"
                        "        index = static_cast<u8>(from + 1);\n"
                        "        const Rect last = *components[from].rect;\n"
                        "        const Rect current = *components[from + 1].rect;\n"
                        "        DrawUpdate(last, current);\n"
                        "        return;\n"
                        "    }\n"
                        "\n"
                        "    components[from].func(payload);\n"
                        "}",
                        back, fwd));

    lines.push_back("inline AI void Focus(const u8 to) {\n"
                    "    const u8 from = index;\n"
                    "    if (from == to) return;\n"
                    "\n"
                    "    index = to;\n"
                    "    const Rect last = *components[from].rect;\n"
                    "    const Rect current = *components[to].rect;\n"
                    "    DrawUpdate(last, current);\n"
                    "}");

    StrList clickBody;
    for (size_t i = 0; i < comps.size(); ++i) {
        clickBody.push_back(
            arg(arg("    if (%1::Click(at)) { Focus(%2); return true; }", bareName(comps[i])), static_cast<int>(i)));
    }
    lines.push_back(arg("inline AI bool PassClick(const vec2<u16> at) {\n%1\n\n    return false;\n}", join(clickBody, "\n")));

    return join(lines, "\n") + "\n";
}

GeneratedFiles generateCodeForBuild(const Scene& scene, std::string_view targetView, std::string_view build,
                                    const std::string& sceneName, const GeomValues& editor) {
    const std::string target(targetView);
    const TargetGeometry geom = resolveForTarget(scene, target, build, editor);

    // A page is max(32x30, viewport), as the runtime's plane is: PSP's is 60 wide.
    const auto vpTiles = viewportTilesForTarget(target);
    const int pageW = std::max(kNametableQuadW, vpTiles ? vpTiles->first : 0);
    const int pageH = std::max(kNametableQuadH, vpTiles ? vpTiles->second : 0);
    const int quadrant = scene.quadrant;

    Ctx c{scene, target, std::string(build), geom, 0, 0, false, false, false, {}, {}, {}};
    c.ntOffX = (quadrant & 1) * pageW;
    c.ntOffY = ((quadrant >> 1) & 1) * pageH;
    c.isNes = (target == "NES");
    c.variadic = kVariadicTargets.count(target) > 0;
    c.runtimePos = kRuntimePosTargets.count(target) > 0;
    c.ntOffXExpr = !(quadrant & 1) ? std::string("0")
                   : c.variadic    ? std::string("(video::viewport_tx() < 32 ? 32 : video::viewport_tx())")
                                   : std::to_string(pageW);
    c.ntOffYExpr = !((quadrant >> 1) & 1) ? std::string("0")
                   : c.variadic           ? std::string("(video::viewport_ty() < 30 ? 30 : video::viewport_ty())")
                                          : std::to_string(pageH);
    for (const Node* n : collectGeometryNodes(*scene.root)) c.firstByName.try_emplace(bareName(n), n);

    const std::string bssPrefixTrim = trimmed(scene.bssPrefix);
    const std::string dataPrefixTrim = trimmed(scene.dataPrefix);
    const std::string bssPrefixTok = (c.isNes && !bssPrefixTrim.empty()) ? (bssPrefixTrim + " ") : std::string();
    const std::string dataPrefixTok = (c.isNes && !dataPrefixTrim.empty()) ? (dataPrefixTrim + " ") : std::string();
    const std::string charmapTrimmed = trimmed(scene.charmap);
    const std::string defaultCharmapFn = charmapTrimmed.empty() ? std::string() : ("charmap_" + charmapTrimmed);
    auto nodeCharmapFn = [&defaultCharmapFn](const Node* n) -> std::string {
        const std::string override_ = trimmed(n->charmapOverride);
        return override_.empty() ? defaultCharmapFn : ("charmap_" + override_);
    };

    StrList bssDecls;
    BssSplit bss;
    bss.enabled = scene.bssSeparate;
    bss.symbolPrefix = trimmed(scene.bssSymbolPrefix);
    bss.decls = &bssDecls;
    bss.path = sceneName;

    StrList hppDecls;
    StrList cppDefs;
    bool usesInput = false;
    std::set<std::string> usedCharmapFns;

    const std::string kButtonStateArrayName = "button_state";
    std::vector<const Node*> visibleButtons;
    for (const Node* n : collectGeometryNodes(*scene.root)) {
        if (isButton(n) && !c.hidden(n)) visibleButtons.push_back(n);
    }
    std::unordered_map<const Node*, int> buttonBitIndex;
    for (size_t i = 0; i < visibleButtons.size(); ++i) buttonBitIndex[visibleButtons[i]] = static_cast<int>(i);
    if (!visibleButtons.empty()) {
        const int byteCount = static_cast<int>((visibleButtons.size() + 7) / 8);
        std::vector<unsigned> byteDefaults(static_cast<size_t>(byteCount), 0u);
        for (size_t i = 0; i < visibleButtons.size(); ++i) {
            if (visibleButtons[i]->defaultEnabled) byteDefaults[i / 8] |= (1u << (i % 8));
        }
        StrList byteLiterals;
        for (unsigned b : byteDefaults) byteLiterals.push_back(arg("0x%1", hex(b, 2)));
        hppDecls.push_back(arg("// Every Button's enabled/disabled bit, packed into the fewest bytes that fit\n"
                               "// them all -- one bit per button, in the order they appear in the scene.\n"
                               "%1\n",
                               bss.decl({}, "atomic u8", kButtonStateArrayName, "{" + join(byteLiterals, ", ") + "}",
                                        byteCount)));
    }

    StrList makeAll;
    std::function<StrList(const Node*, const std::string&, const BssSplit&)> emitNodeNamespace =
        [&](const Node* node, const std::string& qualPrefix, const BssSplit& nodeBss) -> StrList {
        StrList emitted;
        for (const auto& childPtr : node->children) {
            const Node* child = childPtr.get();
            if (!isPrefixed(child)) {
                const StrList inner = emitNodeNamespace(child, qualPrefix, nodeBss);  // transparent branch
                emitted.insert(emitted.end(), inner.begin(), inner.end());
                continue;
            }
            if (c.hidden(child)) continue;

            const std::string name = bareName(child);
            const std::string qual = qualPrefix.empty() ? name : (qualPrefix + "::" + name);
            const BssSplit childBss = nodeBss.at(name);

            StrList body = emitNodeNamespace(child, qual, childBss);

            if (isButton(child)) {
                const auto bit = buttonBitIndex.find(child);
                body.push_back(genButtonDecl(c, child, bit != buttonBitIndex.end() ? bit->second : 0,
                                             kButtonStateArrayName, childBss));
                if (child->toggleable) usesInput = true;
                makeAll.push_back(qual);
            } else if (isSlider(child)) {
                body.push_back(genSliderDecl(c, child, bssPrefixTok, childBss));
                usesInput = true;
                makeAll.push_back(qual);
            } else if (isSingleChoice(child)) {
                const std::string decl = genSingleChoiceDecl(c, child, bssPrefixTok, dataPrefixTok, childBss);
                if (decl.empty()) continue;  // no visible options -- nothing to construct
                body.push_back(decl);
                usesInput = true;
                makeAll.push_back(qual);
            } else if (isCanvas(child)) {
                body.push_back(genCanvasDecl(c, child, bssPrefixTok));
                if (canvasComponents(child, c.target, c.build).size() > 1) usesInput = true;
                makeAll.push_back(qual);
            } else {
                StrList own = genGeometryStorage(c, child);
                makeAll.push_back(qual);

                const std::string charmapFn = nodeCharmapFn(child);
                if (!charmapFn.empty() && isComponent(child)) usedCharmapFns.insert(charmapFn);

                if (isCtTextBox(child)) {
                    const CtTextBoxGen gen = genCtTextBoxBody(c, child, dataPrefixTok, charmapFn);
                    if (!gen.rootDecls.empty()) own.push_back(gen.rootDecls);
                    own.push_back(arg("inline AI void Draw() {\n%1\n}", gen.body));
                    if (child->provideErasing) {
                        own.push_back(arg("inline AI void Erase() {\n%1\n}", genCtTextBoxEraseBody(c, child, charmapFn)));
                    }
                } else if (isRtTextBox(child)) {
                    const int w = geom.w(child);
                    const int h = geom.h(child);
                    const char splitter = child->splitter.empty() ? ' ' : child->splitter[0];
                    const std::string mapExpr = charmapFn.empty() ? std::string("ui::text::ascii") : charmapFn;
                    const std::string callExpr =
                        arg(arg(arg("ui::text::Make<%1, '%2'>(buff, vec2<u8>{%3, %4})", mapExpr, cCharEscape(splitter)),
                                w),
                            h);
                    own.push_back(arg("inline AI ui::text::textBuffer* MakeText(const u8* buff) {\n"
                                      "    return %1;\n"
                                      "}",
                                      callExpr));
                }
                body.push_back(join(own, "\n\n"));
            }

            emitted.push_back(arg("namespace %1 {\n\n%2\n}  // namespace %1\n", name, join(body, "\n\n")));
        }
        return emitted;
    };

    const StrList top = emitNodeNamespace(scene.root.get(), {}, bss);
    hppDecls.insert(hppDecls.end(), top.begin(), top.end());

    if (!makeAll.empty()) {
        StrList callLines;
        for (const std::string& qual : makeAll) callLines.push_back(arg("    %1::Make();", qual));
        hppDecls.push_back(arg("// Resolves every node's geometry and seeds every menu's running state.\n"
                               "// On a runtime-viewport target nothing may read a node's rect/pos until\n"
                               "// this (or that node's own Make()) has run; on a fixed one it is still\n"
                               "// emitted, so no call site needs a #if to decide whether it exists.\n"
                               "inline AI void Make() {\n%1\n}",
                               join(callLines, "\n")));
    }

    StrList hppIncludes{"#include <intsh>", "#include <pnes/types.hpp>", "#include <pnes/video.hpp>",
                        "#include <pnes/extras/ui/text.hpp>", "#include <pnes/extras/ui/types.hpp>"};
    if (usesInput) hppIncludes.push_back("#include <pnes/input.hpp>");
    if (!trimmed(scene.specialInclude).empty()) hppIncludes.push_back(trimmed(scene.specialInclude));

    std::string charmapNote;
    if (!usedCharmapFns.empty()) {
        const StrList sorted(usedCharmapFns.begin(), usedCharmapFns.end());
        charmapNote = arg("\n// NOTE: %1 must already be in scope here.\n", join(sorted, ", "));
    }

    std::set<std::string> usedSegmentMacros;
    if (c.isNes) {
        for (const std::string& p : {trimmed(scene.linkerPrefix), bssPrefixTrim, dataPrefixTrim}) {
            if (!p.empty()) usedSegmentMacros.insert(p);
        }
    }
    std::string segmentGuards;
    if (!usedSegmentMacros.empty()) {
        StrList guardLines;
        for (const std::string& macroName : usedSegmentMacros) {
            guardLines.push_back(arg("#ifndef %1\n"
                                     "#error \"%1 is not set -- add it to local.cmake.\"\n"
                                     "#endif",
                                     macroName));
        }
        segmentGuards = "\n" + join(guardLines, "\n") + "\n";
    }
    const std::string& requirementsNote = charmapNote;

    GeneratedFiles out;
    out.hpp = arg("#pragma once\n\n"
                  "// Generated by uitk from \"%1\" -- do not edit by hand.\n"
                  "%4"
                  "\n%2\n"
                  "%5"
                  "\nusing namespace br0::intsh;\n\n"
                  "namespace gen::%1 {\n\n"
                  "%3"
                  "\n}  // namespace gen::%1\n",
                  sceneName, join(hppIncludes, "\n"), join(hppDecls, "\n\n"), requirementsNote, segmentGuards);
    out.cpp = arg("// Generated by uitk from \"%1\" -- do not edit by hand.\n\n"
                  "#include \"%2.hpp\"\n\n"
                  "namespace gen::%1 {\n\n"
                  "%3"
                  "\n}  // namespace gen::%1\n",
                  sceneName, sceneName, join(cppDefs, "\n"));
    out.cppHasContent = !cppDefs.empty();
    if (scene.bssSeparate && !bssDecls.empty()) {
        out.bss = arg("// Generated by uitk from \"%1\" -- do not edit by hand.\n"
                      "// %2's mutable state, as plain declarations: no guards and no namespace,\n"
                      "// to be included wherever the project wants this storage to live. The\n"
                      "// generated header reaches it back through \"%3\".\n"
                      "//\n"
                      "// DO NOT STRIP THE `atomic`. Where this gets pasted into a save struct in\n"
                      "// memory the startup code does not clear (a battery-backed NOLOAD section\n"
                      "// on the NES), C++'s zero-initialization promise is one LLVM still makes\n"
                      "// and acts on: at LTO -- llvm-mos's default -- GlobalOpt field-splits such\n"
                      "// a struct and folds every member nothing stores to down to that zero,\n"
                      "// deleting the storage. One volatile access anywhere in the object stops\n"
                      "// that for the whole object, so these declarations are also what protects\n"
                      "// the plain members the project put beside them. The access has to\n"
                      "// survive, not just the qualifier -- see BssSplit::decl.\n\n"
                      "%4\n",
                      sceneName, target, bss.symbolPrefix, join(bssDecls, "\n"));
        out.bssHasContent = true;
    }
    return out;
}

// Line-diffs the release and debug outputs: shared lines stay plain, the rest
// is gated so each build preprocesses back to exactly its own output.
std::string mergeBuilds(const std::string& release, const std::string& debug) {
    if (release == debug) return release;
    const StrList a = split(release, '\n');
    const StrList b = split(debug, '\n');
    const size_t n = a.size();
    const size_t m = b.size();
    std::vector<int> lcs((n + 1) * (m + 1), 0);
    auto at = [&](size_t i, size_t j) -> int& { return lcs[i * (m + 1) + j]; };
    for (size_t i = n; i-- > 0;) {
        for (size_t j = m; j-- > 0;) {
            at(i, j) = (a[i] == b[j]) ? at(i + 1, j + 1) + 1 : std::max(at(i + 1, j), at(i, j + 1));
        }
    }

    StrList out;
    StrList relOnly;
    StrList dbgOnly;
    auto append = [&out](const StrList& lines) { out.insert(out.end(), lines.begin(), lines.end()); };
    auto flush = [&] {
        if (!relOnly.empty() && !dbgOnly.empty()) {
            out.push_back("#ifdef NDEBUG");
            append(relOnly);
            out.push_back("#else");
            append(dbgOnly);
            out.push_back("#endif");
        } else if (!relOnly.empty()) {
            out.push_back("#ifdef NDEBUG");
            append(relOnly);
            out.push_back("#endif");
        } else if (!dbgOnly.empty()) {
            out.push_back("#ifndef NDEBUG");
            append(dbgOnly);
            out.push_back("#endif");
        }
        relOnly.clear();
        dbgOnly.clear();
    };
    size_t i = 0;
    size_t j = 0;
    while (i < n || j < m) {
        if (i < n && j < m && a[i] == b[j]) {
            flush();
            out.push_back(a[i]);
            ++i;
            ++j;
        } else if (j >= m || (i < n && at(i + 1, j) >= at(i, j + 1))) {
            relOnly.push_back(a[i++]);
        } else {
            dbgOnly.push_back(b[j++]);
        }
    }
    flush();
    return join(out, "\n");
}

}  // namespace

GeneratedFiles generateCode(const Scene& scene, std::string_view target, const std::string& sceneName,
                            const GeomValues& editor) {
    if (!usesBuildHiding(*scene.root)) return generateCodeForBuild(scene, target, {}, sceneName, editor);

    const GeneratedFiles rel = generateCodeForBuild(scene, target, kBuildRelease, sceneName, editor);
    const GeneratedFiles dbg = generateCodeForBuild(scene, target, kBuildDebug, sceneName, editor);
    GeneratedFiles out;
    out.hpp = mergeBuilds(rel.hpp, dbg.hpp);
    out.cpp = mergeBuilds(rel.cpp, dbg.cpp);
    out.cppHasContent = rel.cppHasContent || dbg.cppHasContent;
    out.bss = mergeBuilds(rel.bss, dbg.bss);
    out.bssHasContent = rel.bssHasContent || dbg.bssHasContent;
    return out;
}

}  // namespace uitk
