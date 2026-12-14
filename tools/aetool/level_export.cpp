#include "level_export.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <fstream>
#include <map>
#include <sstream>

namespace {

// Static column tokens, one byte PPPP LLLL:
//   P = 0:    a run of L + 1 (L = 15: the next byte is the length), then its tile.
//   P = 1-15: pattern P - 1 of the level's table, its stretch run L + 1 long.
// A pattern is up to 4 (tile, length) pairs, 8 bytes; length 0xFF marks the
// stretch run, 0 ends a short pattern.
constexpr int kPatMax     = 15;
constexpr int kPatPairs   = 4;
constexpr int kPatStretch = 0xFF;
constexpr int kStretchMax = 16;
constexpr int kStretch    = -1;   // a pattern pair's length when it's the stretch run

using Run = std::pair<int, int>;   // tile, length
using Runs = std::vector<Run>;
using Pattern = std::vector<Run>;  // length kStretch for the stretch run

Runs runsOf(const std::vector<int>& col) {
    Runs out;
    for (int v : col) {
        if (!out.empty() && out.back().first == v) ++out.back().second;
        else out.emplace_back(v, 1);
    }
    return out;
}

bool fits(const Pattern& p, const Runs& rr, std::size_t i) {
    if (i + p.size() > rr.size()) return false;
    for (std::size_t j = 0; j < p.size(); ++j) {
        const auto [pt, pn] = p[j];
        const auto [rt, rn] = rr[i + j];
        if (pt != rt || (pn == kStretch ? rn > kStretchMax : pn != rn)) return false;
    }
    return true;
}

// Greedy: the longest pattern that fits (first of equals), else a plain run.
std::vector<int> tokenise(const Runs& rr, const std::vector<Pattern>& pats) {
    std::vector<int> out;
    for (std::size_t i = 0; i < rr.size();) {
        int best = -1;
        for (int k = 0; k < static_cast<int>(pats.size()); ++k)
            if (fits(pats[k], rr, i) && (best < 0 || pats[k].size() > pats[best].size())) best = k;
        if (best >= 0) {
            const Pattern& p = pats[best];
            const auto s = std::ranges::find(p, kStretch, &Run::second) - p.begin();
            out.push_back((best + 1) << 4 | (rr[i + s].second - 1));
            i += p.size();
            continue;
        }
        const auto [t, n] = rr[i++];
        if (n <= 15) out.insert(out.end(), {n - 1, t});
        else out.insert(out.end(), {0x0F, n, t});
    }
    return out;
}

// Up to 15 patterns, each the one that saves the most bytes at the time.
std::vector<Pattern> pickPatterns(const std::vector<Runs>& entries) {
    std::map<Pattern, std::size_t> slot;
    std::vector<std::pair<Pattern, int>> seen;   // first-seen order, with counts
    for (const Runs& rr : entries)
        for (int k = 2; k <= kPatPairs; ++k)
            for (int i = 0; i + k <= static_cast<int>(rr.size()); ++i)
                for (int s = 0; s < k; ++s) {
                    if (rr[i + s].second > kStretchMax) continue;
                    bool ok = true;
                    for (int j = 0; j < k; ++j) ok &= j == s || rr[i + j].second < kPatStretch;
                    if (!ok) continue;
                    Pattern p(rr.begin() + i, rr.begin() + i + k);
                    p[s].second = kStretch;
                    const auto [it, fresh] = slot.try_emplace(p, seen.size());
                    if (fresh) seen.emplace_back(std::move(p), 0);
                    ++seen[it->second].second;
                }

    std::vector<std::pair<Pattern, int>> repeated;
    for (auto& e : seen)
        if (e.second > 1) repeated.push_back(std::move(e));
    std::ranges::stable_sort(repeated, std::greater{}, &std::pair<Pattern, int>::second);
    if (repeated.size() > 300) repeated.resize(300);

    auto size = [&](const std::vector<Pattern>& ps) {
        std::size_t n = 8 * ps.size();
        for (const Runs& rr : entries) n += tokenise(rr, ps).size();
        return n;
    };
    std::vector<Pattern> pats;
    std::size_t cost = size(pats);
    while (static_cast<int>(pats.size()) < kPatMax) {
        const Pattern* best = nullptr;
        std::size_t bestCost = cost;
        for (const auto& [p, count] : repeated) {
            if (std::ranges::find(pats, p) != pats.end()) continue;
            pats.push_back(p);
            const std::size_t c = size(pats);
            pats.pop_back();
            if (c < bestCost) {
                best = &p;
                bestCost = c;
            }
        }
        if (!best) break;
        pats.push_back(*best);
        cost = bestCost;
    }
    return pats;
}

// The engine's decode (StaticRuns), to check the export round-trips.
std::vector<int> detokenise(const std::vector<int>& tok, const std::vector<Pattern>& pats) {
    std::vector<int> out;
    for (std::size_t i = 0; i < tok.size();) {
        const int b = tok[i++];
        if (b >> 4) {
            for (const auto [t, n] : pats[(b >> 4) - 1]) out.insert(out.end(), n == kStretch ? (b & 15) + 1 : n, t);
        } else {
            int n = (b & 15) + 1;
            if (n == 16) n = tok[i++];
            out.insert(out.end(), n, tok[i++]);
        }
    }
    return out;
}

template <typename T, typename F>
std::string join(const std::vector<T>& v, F fmt) {
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) out += (i ? ", " : "") + fmt(v[i]);
    return out;
}
std::string hex(int v) { return std::format("0x{:02x}", v); }

}   // namespace

// Collision class bits as metatiles.hpp has them, by Collision.
constexpr int kCollisionBits[] = {0x00, 0x04, 0x08, 0x10};

LevelExport exportLevel(const Project& project, const LevelMap& map, int dynCapacity) {
    const int i = project.layoutIndex(map.layout);
    if (i < 0) {
        LevelExport e;
        e.error = "its metatile layout \"" + map.layout + "\" is missing";
        return e;
    }
    return exportLevel(map, project.layouts[i], project.animated, dynCapacity);
}

LevelExport exportLevel(const LevelMap& source, const MetatileLayout& layout,
                        const std::vector<AnimatedRegion>& regions, int dynCapacity) {
    LevelExport e;
    const int w = source.width, h = source.height;

    // CHR windows, PPU $0000-$0C00: first bank, frames, vblanks a frame, banks a step.
    std::vector<int> chr;
    for (int win = 0; win < ChrWindows::kCount; ++win) {
        const std::string& name = layout.windows.animated[win];
        if (name.empty()) {
            chr.insert(chr.end(), {layout.windows.banks[win], 1, 0, 0});
            continue;
        }
        const auto r = std::ranges::find(regions, name, &AnimatedRegion::name);
        if (r == regions.end()) {
            e.error = std::format("window {} shows animated region \"{}\", which is missing", win, name);
            return e;
        }
        constexpr int kBank = ChrBlob::kBankBytes;
        const int last = (r->lma + (r->frames() - 1) * r->frameSize) / kBank;
        if (r->lma % kBank || r->frameSize % kBank || r->frameSize <= 0 || r->frames() > 255 || r->rate < 1
            || r->rate > 255 || last > 255) {
            e.error = std::format("animated region \"{}\" can't be banked: its LMA and frame size must be whole "
                                  "1 KiB banks, at most 255 frames and banks, a rate of 1-255 vblanks", name);
            return e;
        }
        chr.insert(chr.end(), {r->lma / kBank, r->frames(), r->rate, r->frameSize / kBank});
    }

    // Used metatiles only, in layout order; 0 always, as the dynamic plane's "none".
    std::array<bool, 256> used{};
    used[0] = true;
    for (std::uint8_t id : source.staticCells) used[id] = true;
    for (std::uint8_t id : source.dynamicCells) used[id] = true;
    std::array<std::uint8_t, 256> compact{};
    std::vector<int> ids;
    for (int id = 0; id < 256; ++id)
        if (used[id]) {
            compact[id] = static_cast<std::uint8_t>(ids.size());
            ids.push_back(id);
        }
    LevelMap map = source;
    for (std::uint8_t& id : map.staticCells) id = compact[id];
    for (std::uint8_t& id : map.dynamicCells) id = compact[id];

    // Plane-major, as LoadMetatilePlanes copies it: top-left, top-right,
    // bottom-left, bottom-right CHR tiles, then collision | palette.
    std::vector<int> metatiles;
    for (int plane = 0; plane < 5; ++plane)
        for (int id : ids) {
            const Metatile& mt = layout.metatiles[id];
            metatiles.push_back(plane < 4 ? mt.tiles[plane]
                                          : kCollisionBits[static_cast<int>(mt.collision)] | (mt.palette & 3));
        }

    // Static plane: a column dictionary. Each distinct column is stored once,
    // as tokens, and the level is one u8 index per column.
    std::map<std::vector<int>, int> slot;
    std::vector<std::vector<int>> dict;
    std::vector<int> index;
    for (int x = 0; x < w; ++x) {
        std::vector<int> col(h);
        for (int y = 0; y < h; ++y) col[y] = map.staticCells[map.index(x, y)];
        const auto [it, fresh] = slot.try_emplace(col, static_cast<int>(dict.size()));
        if (fresh) dict.push_back(col);
        index.push_back(it->second);
    }
    if (dict.size() > 256) {
        e.error = std::format("{} distinct columns, over the 256 a u8 index can name", dict.size());
        return e;
    }
    std::vector<Runs> entries;
    for (const auto& col : dict) entries.push_back(runsOf(col));
    const std::vector<Pattern> pats = pickPatterns(entries);
    std::vector<int> tokens, offsets;
    for (std::size_t c = 0; c < dict.size(); ++c) {
        const std::vector<int> tok = tokenise(entries[c], pats);
        if (detokenise(tok, pats) != dict[c]) {
            e.error = std::format("static column {} does not round-trip", c);
            return e;
        }
        offsets.push_back(static_cast<int>(tokens.size()));
        tokens.insert(tokens.end(), tok.begin(), tok.end());
    }
    std::vector<int> patBytes;
    for (const Pattern& p : pats)
        for (int j = 0; j < kPatPairs; ++j) {
            const Run r = j < static_cast<int>(p.size()) ? p[j] : Run{0, 0};
            patBytes.insert(patBytes.end(), {r.first, r.second == kStretch ? kPatStretch : r.second});
        }

    // Dynamic plane, column-major: air merges into runs (up to 255), every
    // other cell is its own run, since a run is what taking a coin blanks.
    std::vector<int> dynTiles, dynLengths;
    for (int x = 0; x < w; ++x)
        for (int y = 0; y < h; ++y) {
            const int v = map.dynamicCells[map.index(x, y)];
            if (v || dynTiles.empty() || dynTiles.back() || dynLengths.back() == 0xFF) {
                dynTiles.push_back(v);
                dynLengths.push_back(1);
            } else {
                ++dynLengths.back();
            }
        }
    if (static_cast<int>(dynTiles.size()) > dynCapacity) {
        e.error = std::format("the dynamic plane has {} runs, over DYN_RUN_CAPACITY ({}); thin it or raise "
                              "DYN_RUN_CAPACITY", dynTiles.size(), dynCapacity);
        return e;
    }

    const std::string& n = map.name;
    e.files = {
        {n + "_st", join(tokens, hex)},
        {n + "_so", join(offsets, [](int v) { return std::to_string(v); })},
        {n + "_sc", join(index, hex)},
        {n + "_sp", patBytes.empty() ? "0x00" : join(patBytes, hex)},   // no empty arrays
        {n + "_dt", join(dynTiles, hex)},
        {n + "_dl", join(dynLengths, hex)},
        {n + "_h", std::to_string(h)},
        {n + "_mt", join(metatiles, hex)},
        {n + "_chr", join(chr, hex)},
    };
    // Sprite top-left in level pixels, then flags (facing isn't modelled yet).
    auto spawn = [&](int i) { return std::format("{}, {}, 0,\n", map.spawns[i].x, map.spawns[i].y); };
    e.files.emplace_back(n + "_spawn", spawn(0));
    for (int i = 0; i < LevelMap::kPlayers; ++i) e.twoPlayerSpawn += spawn(i);

    const std::size_t staticBytes = tokens.size() + 2 * offsets.size() + w + std::max<std::size_t>(patBytes.size(), 1);
    e.summary = std::format("{}: {} dynamic runs (cap {}), static {} distinct columns, {} patterns: {} bytes of {} "
                            "flat; {} metatiles used, {} bytes",
                            n, dynTiles.size(), dynCapacity, dict.size(), pats.size(), staticBytes, w * h, ids.size(),
                            metatiles.size());
    return e;
}

std::string writeLevelExport(const LevelExport& e, const std::string& name, const std::filesystem::path& dir,
                             const std::filesystem::path& spawnDir) {
    if (!e.error.empty()) return e.error;
    std::vector<std::pair<std::filesystem::path, const std::string*>> out;
    for (const auto& [file, body] : e.files) out.emplace_back(dir / file, &body);
    if (!spawnDir.empty()) out.emplace_back(spawnDir / (name + "_spawn"), &e.twoPlayerSpawn);

    for (const auto& [path, body] : out) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
        if (std::ifstream in{path, std::ios::binary}) {
            std::ostringstream old;
            old << in.rdbuf();
            if (old.str() == *body) continue;   // untouched, so nothing recompiles
        }
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        if (!(file << *body)) return "Could not write " + path.string();
    }
    return {};
}
