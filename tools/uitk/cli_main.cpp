// uitk: exports .uis scenes to generated C++ from the command line. No Qt, so
// it builds anywhere a host compiler does; the designer is uitk-qt.

#include "core/exporter.hpp"
#include "core/resolve.hpp"
#include "core/scene.hpp"

#include <cstdio>
#include <string>

namespace {

void usage() {
    std::fprintf(stderr,
                 "usage: uitk (-e -t <target> | -E) -i <scene.uis> -o <output dir> [-n <scene name>]\n"
                 "  -e, --export       export one target\n"
                 "  -E, --export-all   export every target\n"
                 "  -t, --target       target for -e: %s\n"
                 "  -i, --input        scene file\n"
                 "  -o, --output       output directory; each target gets a subdirectory\n"
                 "  -n, --name         scene name in generated code (default: the file's name)\n",
                 uitk::join(uitk::targetNames(), ", ").c_str());
}

}  // namespace

int main(int argc, char** argv) {
    bool exportOne = false;
    bool exportAll = false;
    std::string input;
    std::string output;
    std::string target;
    std::string nameOverride;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool wantsValue = (a == "-i" || a == "--input" || a == "-o" || a == "--output" || a == "-t" ||
                                 a == "--target" || a == "-n" || a == "--name");
        if (wantsValue && i + 1 >= argc) {
            std::fprintf(stderr, "uitk: %s requires an argument\n", a.c_str());
            return 1;
        }
        if (a == "-e" || a == "--export") exportOne = true;
        else if (a == "-E" || a == "--export-all") exportAll = true;
        else if (a == "-i" || a == "--input") input = argv[++i];
        else if (a == "-o" || a == "--output") output = argv[++i];
        else if (a == "-t" || a == "--target") target = argv[++i];
        else if (a == "-n" || a == "--name") nameOverride = argv[++i];
        else if (a == "-h" || a == "--help") {
            usage();
            return 0;
        } else {
            std::fprintf(stderr, "uitk: unknown argument \"%s\"\n", a.c_str());
            usage();
            return 1;
        }
    }

    if (!exportOne && !exportAll) {
        usage();
        return 1;
    }
    if (exportOne && exportAll) {
        std::fprintf(stderr, "uitk: -e/--export and -E/--export-all are mutually exclusive\n");
        return 1;
    }
    if (input.empty()) {
        std::fprintf(stderr, "uitk: -e/-E requires -i/--input <scene.uis>\n");
        return 1;
    }
    if (output.empty()) {
        std::fprintf(stderr, "uitk: -e/-E requires -o/--output <output dir>\n");
        return 1;
    }
    if (exportOne && target.empty()) {
        std::fprintf(stderr, "uitk: -e/--export requires -t/--target <target> "
                             "(use -E/--export-all to export every target instead)\n");
        return 1;
    }

    std::string error;
    const std::optional<uitk::Scene> scene = uitk::loadScene(input, error);
    if (!scene) {
        std::fprintf(stderr, "uitk: could not read scene file: %s (%s)\n", input.c_str(), error.c_str());
        return 1;
    }
    const uitk::EditorResolve editor = uitk::resolveForEditor(*scene);
    if (!editor.problems.empty()) {
        std::fprintf(stderr, "uitk: cannot export %s: one or more components have unresolved properties\n",
                     input.c_str());
        for (const std::string& p : editor.problems) std::fprintf(stderr, "  %s\n", p.c_str());
        return 1;
    }

    const std::string sceneName = uitk::sceneNameFor(input, nameOverride);
    std::fprintf(stdout, "uitk: exporting %s (scene \"%s\") to %s\n", input.c_str(), sceneName.c_str(),
                 output.c_str());

    if (exportAll) {
        uitk::StrList failed;
        for (const std::string& t : uitk::targetNames()) {
            std::fprintf(stdout, "%s:\n", t.c_str());
            if (!uitk::exportTarget(*scene, output, t, sceneName, editor.values)) failed.push_back(t);
        }
        if (!failed.empty()) {
            std::fprintf(stderr, "uitk: could not write generated files for: %s\n", uitk::join(failed, ", ").c_str());
            return 1;
        }
        std::fprintf(stdout, "uitk: exported %d target(s) successfully\n", static_cast<int>(uitk::targetNames().size()));
        return 0;
    }

    const std::string canonical = uitk::canonicalTargetName(target);
    if (canonical.empty()) {
        std::fprintf(stderr, "uitk: unknown target \"%s\" -- expected one of: %s\n", target.c_str(),
                     uitk::join(uitk::targetNames(), ", ").c_str());
        return 1;
    }
    std::fprintf(stdout, "%s:\n", canonical.c_str());
    if (!uitk::exportTarget(*scene, output, canonical, sceneName, editor.values)) {
        std::fprintf(stderr, "uitk: could not write generated files to: %s\n", output.c_str());
        return 1;
    }
    std::fprintf(stdout, "uitk: export complete\n");
    return 0;
}
