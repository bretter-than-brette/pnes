// `aetool`: the headless level exporter. No Qt, so a configure step can run it.

#include "level_export.hpp"
#include "project.hpp"

#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

void usage(std::FILE* to) {
    std::fputs("usage: aetool -i PROJECT.aet [-o DIR] [--spawn-dir DIR] [--dyn-capacity N] [-m MAP]... [-q]\n"
               "       aetool -i PROJECT.aet --list\n"
               "\n"
               "Exports each map in the demo's level format: <map>_st _so _sc _sp _dt _dl _h _mt (its\n"
               "used metatiles) _chr (its CHR windows), and a one-player <map>_spawn, into DIR (default: the project's\n"
               "[export] dir).\n"
               "  --spawn-dir DIR     also write both players' <map>_spawn there\n"
               "  --dyn-capacity N    DYN_RUN_CAPACITY (default: the project's, else 512)\n"
               "  -m, --map MAP       only this map (repeatable)\n"
               "  -q, --quiet         no per-map summary\n",
               to);
}

}   // namespace

int main(int argc, char** argv) {
    std::string input, out, spawnDir;
    std::vector<std::string> only;
    int capacity = -1;
    bool list = false, quiet = false;

    for (int i = 1; i < argc; ++i) {
        const std::string_view a = argv[i];
        auto value = [&]() -> const char* {
            if (i + 1 < argc) return argv[++i];
            std::fprintf(stderr, "aetool: %s needs a value\n", argv[i]);
            std::exit(2);
        };
        if (a == "-h" || a == "--help") {
            usage(stdout);
            return 0;
        } else if (a == "-i" || a == "--input") {
            input = value();
        } else if (a == "-o" || a == "--out") {
            out = value();
        } else if (a == "--spawn-dir") {
            spawnDir = value();
        } else if (a == "--dyn-capacity") {
            const std::string_view v = value();
            if (std::from_chars(v.data(), v.data() + v.size(), capacity).ec != std::errc{} || capacity < 1
                || capacity > 65535) {
                std::fprintf(stderr, "aetool: --dyn-capacity must be 1-65535, got \"%.*s\"\n",
                             static_cast<int>(v.size()), v.data());
                return 2;
            }
        } else if (a == "-m" || a == "--map") {
            only.emplace_back(value());
        } else if (a == "--list") {
            list = true;
        } else if (a == "-q" || a == "--quiet") {
            quiet = true;
        } else {
            std::fprintf(stderr, "aetool: unknown argument \"%s\"\n", argv[i]);
            usage(stderr);
            return 2;
        }
    }
    if (input.empty()) {
        usage(stderr);
        return 2;
    }

    Project project;
    if (const std::string error = loadProject(input, project); !error.empty()) {
        std::fprintf(stderr, "aetool: %s: %s\n", input.c_str(), error.c_str());
        return 1;
    }
    if (list) {
        for (const LevelMap& m : project.maps)
            std::printf("%s %dx%d layout=%s\n", m.name.c_str(), m.width, m.height, m.layout.c_str());
        return 0;
    }

    for (const std::string& name : only)
        if (project.mapIndex(name) < 0) {
            std::fprintf(stderr, "aetool: %s: no map named \"%s\"\n", input.c_str(), name.c_str());
            return 1;
        }
    const std::filesystem::path dir = out.empty() ? project.exports.dir : std::filesystem::path(out);
    if (dir.empty()) {
        std::fprintf(stderr, "aetool: %s: no output folder: pass -o or set [export] dir\n", input.c_str());
        return 2;
    }
    if (capacity < 0) capacity = project.exports.dynCapacity;

    // Compress everything first, so a bad map leaves no partial export.
    std::vector<const LevelMap*> maps;
    std::vector<LevelExport> results;
    int failed = 0;
    for (const LevelMap& m : project.maps) {
        if (!only.empty() && std::ranges::find(only, m.name) == only.end()) continue;
        LevelExport e = exportLevel(project, m, capacity);
        if (!e.error.empty()) {
            std::fprintf(stderr, "aetool: %s: %s: %s\n", input.c_str(), m.name.c_str(), e.error.c_str());
            ++failed;
        }
        maps.push_back(&m);
        results.push_back(std::move(e));
    }
    if (failed) return 1;

    for (std::size_t i = 0; i < maps.size(); ++i) {
        if (const std::string error = writeLevelExport(results[i], maps[i]->name, dir, spawnDir); !error.empty()) {
            std::fprintf(stderr, "aetool: %s\n", error.c_str());
            return 1;
        }
        if (!quiet) std::printf("  %s\n", results[i].summary.c_str());
    }
    return 0;
}
