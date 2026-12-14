#include "project.hpp"

#include <toml++/toml.hpp>

#include <charconv>
#include <format>
#include <fstream>
#include <sstream>

namespace {
std::string hex(int v) { return std::format("0x{:04X}", v); }
std::string hex2(int v) { return std::format("0x{:02X}", v); }

// Each window is a bank number or an animated region's name.
void readWindows(const toml::array* windows, ChrWindows& out) {
    if (!windows) return;
    for (std::size_t w = 0; w < windows->size() && w < out.banks.size(); ++w) {
        if (const auto name = (*windows)[w].value<std::string>()) out.animated[w] = *name;
        else out.banks[w] = (*windows)[w].value_or(out.banks[w]);
    }
}

void readSession(const toml::array* names, PaletteSession& out) {
    if (!names) return;
    for (std::size_t s = 0; s < names->size() && s < out.size(); ++s)
        out[s] = (*names)[s].value_or(std::string());
}

void writeWindows(std::ostream& toml, const ChrWindows& windows) {
    toml << "windows   = [";
    for (std::size_t w = 0; w < windows.banks.size(); ++w) {
        toml << (w ? ", " : " ");
        if (windows.animated[w].empty()) toml << windows.banks[w];
        else toml << '"' << windows.animated[w] << '"';
    }
    toml << " ]    # per PPU window: a 1 KiB blob bank, or an animated region's name\n";
}

bool isBlank(const Metatile& mt) {
    return mt.palette == 0 && mt.collision == Collision::None && mt.layer == Layer::Static
        && std::ranges::all_of(mt.tiles, [](std::uint8_t t) { return t == 0; });
}

Layer layerFromName(const std::string& name) {
    for (std::size_t i = 0; i < kLayerNames.size(); ++i)
        if (name == kLayerNames[i]) return static_cast<Layer>(i);
    return Layer::Static;
}

Collision collisionFromName(const std::string& name) {
    for (std::size_t i = 0; i < kCollisionNames.size(); ++i)
        if (name == kCollisionNames[i]) return static_cast<Collision>(i);
    return Collision::None;
}
}

std::string loadProject(const std::filesystem::path& path, Project& out) {
    toml::table doc;
    try {
        doc = toml::parse_file(path.string());
    } catch (const toml::parse_error& err) {
        return std::format("{} (line {})", err.description(), err.source().begin.line);
    }

    Project p;
    if (const auto blob = doc["project"]["blob"].value<std::string>(); blob && !blob->empty())
        p.blob = (std::filesystem::absolute(path).parent_path() / *blob).lexically_normal();

    auto exportPath = [&](const char* key) -> std::filesystem::path {
        const std::string rel = doc["export"][key].value_or(std::string());
        return rel.empty() ? std::filesystem::path() : (std::filesystem::absolute(path).parent_path() / rel).lexically_normal();
    };
    p.exports.dir = exportPath("dir");
    p.exports.spawnDir = exportPath("spawn_dir");
    p.exports.dynCapacity = std::clamp(doc["export"]["dyn_capacity"].value_or(512), 1, 65535);

    if (const auto* animated = doc["animated"].as_array())
        for (const auto& node : *animated)
            if (const auto* t = node.as_table())
                p.animated.push_back({(*t)["name"].value_or(std::string()),
                                      (*t)["lma"].value_or(0),
                                      (*t)["size"].value_or(ChrBlob::kBankBytes),
                                      (*t)["frame_size"].value_or(ChrBlob::kBankBytes),
                                      (*t)["rate"].value_or(8)});

    if (const auto backdrop = doc["palettes"]["backdrop"].value<int>()) p.palettes.backdrop = *backdrop & 0x3F;
    if (const auto* library = doc["palette"].as_array()) {
        p.palettes.library.clear();
        for (const auto& node : *library) {
            const auto* t = node.as_table();
            if (!t) continue;
            Palette pal{(*t)["name"].value_or(std::string())};
            if (const auto* colours = (*t)["colours"].as_array())
                for (std::size_t c = 0; c < colours->size() && c < 3; ++c)
                    pal.colours[c] = (*colours)[c].value_or(0) & 0x3F;
            p.palettes.library.push_back(std::move(pal));
        }
    }

    if (const auto* layouts = doc["layout"].as_array()) {
        p.layouts.clear();
        for (const auto& node : *layouts) {
            const auto* t = node.as_table();
            if (!t) continue;
            MetatileLayout layout{(*t)["name"].value_or(std::string())};
            readWindows((*t)["windows"].as_array(), layout.windows);
            readSession((*t)["palettes"].as_array(), layout.palettes);
            if (const auto* metatiles = (*t)["metatiles"].as_array())
                for (const auto& m : *metatiles) {
                    const auto* mt = m.as_table();
                    if (!mt) continue;
                    const int id = (*mt)["id"].value_or(-1);
                    if (id < 0 || id >= static_cast<int>(layout.metatiles.size())) continue;
                    Metatile& dst = layout.metatiles[id];
                    if (const auto* tiles = (*mt)["tiles"].as_array())
                        for (std::size_t c = 0; c < tiles->size() && c < 4; ++c)
                            dst.tiles[c] = static_cast<std::uint8_t>((*tiles)[c].value_or(0));
                    dst.palette = static_cast<std::uint8_t>((*mt)["palette"].value_or(0) % Palettes::kSlots);
                    dst.collision = collisionFromName((*mt)["collision"].value_or(std::string()));
                    dst.layer = layerFromName((*mt)["layer"].value_or(std::string()));
                }
            if (const auto* rules = (*t)["rules"].as_array())
                for (const auto& r : *rules)
                    if (const auto* rt = r.as_table()) {
                        RulePlacement placed{(*rt)["type"].value_or(std::string()), (*rt)["column"].value_or(0),
                                             (*rt)["row"].value_or(0)};
                        if (const auto* children = (*rt)["children"].as_array())
                            for (const auto& c : *children)
                                if (const auto* ct = c.as_table())
                                    placed.children.push_back({(*ct)["kind"].value_or(std::string()),
                                                               (*ct)["dx"].value_or(0), (*ct)["dy"].value_or(0),
                                                               (*ct)["width"].value_or(1), (*ct)["height"].value_or(1)});
                        placed.clampChildren();
                        layout.rules.push_back(std::move(placed));
                    }
            p.layouts.push_back(std::move(layout));
        }
    } else {
        // Projects from before layouts kept one session at the top level.
        MetatileLayout& only = p.layouts.front();
        readWindows(doc["project"]["windows"].as_array(), only.windows);
        readSession(doc["palettes"]["slots"].as_array(), only.palettes);
    }
    if (p.layouts.empty()) p.layouts.push_back({"layout_1"});

    // Planes are one hex string per row, two digits a metatile.
    auto readPlane = [](const toml::array* rows, LevelMap& map, std::vector<std::uint8_t>& plane) {
        plane.assign(static_cast<std::size_t>(map.width) * map.height, 0);
        if (!rows) return;
        for (int y = 0; y < map.height && y < static_cast<int>(rows->size()); ++y) {
            const std::string row = (*rows)[y].value_or(std::string());
            for (int x = 0; x < map.width && 2 * x + 1 < static_cast<int>(row.size()); ++x)
                std::from_chars(row.data() + 2 * x, row.data() + 2 * x + 2, plane[map.index(x, y)], 16);
        }
    };
    if (const auto* maps = doc["map"].as_array())
        for (const auto& node : *maps) {
            const auto* t = node.as_table();
            if (!t) continue;
            LevelMap map{(*t)["name"].value_or(std::string()), (*t)["layout"].value_or(std::string()),
                         (*t)["width"].value_or(0), (*t)["height"].value_or(0)};
            if (map.width <= 0 || map.height <= 0) continue;
            const toml::array* stat = (*t)["static"].as_array();
            readPlane(stat ? stat : (*t)["rows"].as_array(), map, map.staticCells);
            readPlane((*t)["dynamic"].as_array(), map, map.dynamicCells);
            if (const auto* spawns = (*t)["spawns"].as_array())
                for (std::size_t i = 0; i < spawns->size() && i < map.spawns.size(); ++i)
                    if (const auto* xy = (*spawns)[i].as_array(); xy && xy->size() >= 2)
                        map.spawns[i] = {(*xy)[0].value_or(-1), (*xy)[1].value_or(-1)};
            map.ensureSpawns();
            p.maps.push_back(std::move(map));
        }

    p.activeLayout = doc["project"]["active"].value_or(std::string());
    if (p.layoutIndex(p.activeLayout) < 0) p.activeLayout = p.layouts.front().name;

    out = std::move(p);
    return {};
}

std::string saveProject(const std::filesystem::path& path, const Project& project) {
    std::ostringstream toml;
    toml << "# pnes area editor project\n\n"
            "[project]\n";
    const std::string blob = project.blob.empty() ? std::string()
        : project.blob.lexically_proximate(std::filesystem::absolute(path).parent_path()).generic_string();
    toml << "blob   = \"" << blob << "\"    # CHR blob, relative to this file\n"
         << "active = \"" << project.activeLayout << "\"    # layout open in the metatile editor\n";

    auto relative = [&](const std::filesystem::path& p) {
        return p.empty() ? std::string() : p.lexically_proximate(std::filesystem::absolute(path).parent_path()).generic_string();
    };
    toml << "\n[export]    # Export Level; folders relative to this file\n"
         << "dir          = \"" << relative(project.exports.dir) << "\"    # the level include files\n"
         << "spawn_dir    = \"" << relative(project.exports.spawnDir) << "\"    # two-player spawns; empty to skip\n"
         << "dyn_capacity = " << project.exports.dynCapacity << "    # DYN_RUN_CAPACITY\n";

    toml << "\n[palettes]    # NES colour indices; BG palette 3 is the HUD's\n"
         << "backdrop = " << hex2(project.palettes.backdrop) << "    # shared colour 0\n";

    for (const Palette& pal : project.palettes.library)
        toml << "\n[[palette]]\n"
             << "name    = \"" << pal.name << "\"\n"
             << "colours = [" << hex2(pal.colours[0]) << ", " << hex2(pal.colours[1]) << ", "
             << hex2(pal.colours[2]) << "]\n";

    for (const AnimatedRegion& a : project.animated)
        toml << "\n[[animated]]\n"
             << "name       = \"" << a.name << "\"\n"
             << "lma        = " << hex(a.lma) << "\n"
             << "size       = " << hex(a.size) << "\n"
             << "frame_size = " << hex(a.frameSize) << "    # bytes shown per frame\n"
             << "rate       = " << a.rate << "    # vblanks per frame\n";

    for (const MetatileLayout& layout : project.layouts) {
        toml << "\n[[layout]]\n"
             << "name      = \"" << layout.name << "\"\n";
        writeWindows(toml, layout.windows);
        toml << "palettes  = [";
        for (int s = 0; s < Palettes::kSlots; ++s) toml << (s ? ", " : " ") << '"' << layout.palettes[s] << '"';
        toml << " ]    # [[palette]] in slots 0-2\n"
             << "metatiles = [    # blank ones (all tile 0, slot 0, no collision, static) are left out\n";
        for (std::size_t id = 0; id < layout.metatiles.size(); ++id) {
            const Metatile& mt = layout.metatiles[id];
            if (isBlank(mt)) continue;
            toml << "    { id = " << hex2(static_cast<int>(id)) << ", tiles = [" << hex2(mt.tiles[0]) << ", "
                 << hex2(mt.tiles[1]) << ", " << hex2(mt.tiles[2]) << ", " << hex2(mt.tiles[3])
                 << "], palette = " << static_cast<int>(mt.palette)
                 << ", collision = \"" << kCollisionNames[static_cast<int>(mt.collision)] << "\""
                 << ", layer = \"" << kLayerNames[static_cast<int>(mt.layer)] << "\" },\n";
        }
        toml << "]\n"
             << "rules     = [    # tracing-paper templates over the grid, by top-left metatile\n";
        for (const RulePlacement& r : layout.rules)
        {
            toml << "    { type = \"" << r.type << "\", column = " << r.column << ", row = " << r.row;
            if (!r.children.empty()) {
                toml << ", children = [";
                for (std::size_t i = 0; i < r.children.size(); ++i) {
                    const RuleChild& c = r.children[i];
                    toml << (i ? ", " : " ") << "{ kind = \"" << c.kind << "\", dx = " << c.dx << ", dy = " << c.dy
                         << ", width = " << c.width << ", height = " << c.height << " }";
                }
                toml << " ]";
            }
            toml << " },\n";
        }
        toml << "]\n";
    }

    auto writePlane = [&](const char* key, const LevelMap& map, const std::vector<std::uint8_t>& plane) {
        toml << key << " = [\n";
        for (int y = 0; y < map.height; ++y) {
            toml << "    \"";
            for (int x = 0; x < map.width; ++x) toml << std::format("{:02X}", plane[map.index(x, y)]);
            toml << "\",\n";
        }
        toml << "]\n";
    };
    for (const LevelMap& map : project.maps) {
        toml << "\n[[map]]\n"
             << "name    = \"" << map.name << "\"\n"
             << "layout  = \"" << map.layout << "\"    # [[layout]] its metatile ids index\n"
             << "width   = " << map.width << "    # metatile columns\n"
             << "height  = " << map.height << "    # metatile rows\n"
             << "spawns  = [";
        for (std::size_t i = 0; i < map.spawns.size(); ++i)
            toml << (i ? ", " : " ") << "[" << map.spawns[i].x << ", " << map.spawns[i].y << "]";
        toml << " ]    # per player: sprite top-left, level pixels\n"
             << "# planes: one hex string per row, two digits a metatile id\n";
        writePlane("static ", map, map.staticCells);
        writePlane("dynamic", map, map.dynamicCells);   // 00 = none
    }

    std::ofstream file(path, std::ios::trunc);
    if (!file) return "Could not open the file for writing.";
    file << toml.str();
    file.close();
    if (!file) return "Could not write the file.";
    return {};
}

const AnimatedRegion* Project::region(const std::string& name) const {
    for (const AnimatedRegion& r : animated)
        if (r.name == name) return &r;
    return nullptr;
}

int Project::layoutIndex(const std::string& name) const {
    for (std::size_t i = 0; i < layouts.size(); ++i)
        if (layouts[i].name == name) return static_cast<int>(i);
    return -1;
}

int Project::mapIndex(const std::string& name) const {
    for (std::size_t i = 0; i < maps.size(); ++i)
        if (maps[i].name == name) return static_cast<int>(i);
    return -1;
}

WindowOffsets Project::windowOffsets(const ChrWindows& windows, long vblank) const {
    WindowOffsets out{};
    for (int w = 0; w < ChrWindows::kCount; ++w) {
        const AnimatedRegion* r = windows.animated[w].empty() ? nullptr : region(windows.animated[w]);
        out[w] = r ? r->lma + r->frameAt(vblank) * r->frameSize : windows.banks[w] * ChrBlob::kBankBytes;
    }
    return out;
}

LevelMap LevelMap::resized(int w, int h, int anchorX, int anchorY, bool extend, std::uint8_t fill) const {
    LevelMap out = *this;
    out.width = w;
    out.height = h;
    out.staticCells.assign(static_cast<std::size_t>(w) * h, fill);
    out.dynamicCells.assign(out.staticCells.size(), 0);
    const int dx = shiftFor(width, w, anchorX), dy = shiftFor(height, h, anchorY);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const int ox = x - dx, oy = y - dy;
            const bool inside = ox >= 0 && oy >= 0 && ox < width && oy < height;
            if (inside) {
                out.staticCells[out.index(x, y)] = staticCells[index(ox, oy)];
                out.dynamicCells[out.index(x, y)] = dynamicCells[index(ox, oy)];
            } else if (extend) {
                out.staticCells[out.index(x, y)] =
                    staticCells[index(std::clamp(ox, 0, width - 1), std::clamp(oy, 0, height - 1))];
            }
        }
    for (Spawn& s : out.spawns) s = {s.x + dx * 16, s.y + dy * 16};
    out.ensureSpawns();
    return out;
}

void LevelMap::ensureSpawns() {
    const int maxX = std::max(0, width * 16 - kSpritePx);
    const int maxY = std::max(0, height * 16 - kSpritePx);
    for (int i = 0; i < kPlayers; ++i) {
        Spawn& s = spawns[i];
        if (!s.placed()) s = {16 + i * 24, std::max(0, height * 16 - 48)};
        s.x = std::clamp(s.x, 0, maxX);
        s.y = std::clamp(s.y, 0, maxY);
    }
}
