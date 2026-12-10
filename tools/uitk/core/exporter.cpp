#include "exporter.hpp"

#include "codegen.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace uitk {

namespace {

bool writeIfChanged(const fs::path& path, const std::string& content) {
    std::error_code ec;
    const bool existedBefore = fs::exists(path, ec);
    if (existedBefore) {
        std::ifstream in(path, std::ios::binary);
        std::stringstream current;
        current << in.rdbuf();
        if (in && current.str() == content) {
            std::fprintf(stdout, "  unchanged  %s\n", path.string().c_str());
            return true;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out || !out.write(content.data(), static_cast<std::streamsize>(content.size()))) {
        std::fprintf(stderr, "  FAILED     %s\n", path.string().c_str());
        return false;
    }
    std::fprintf(stdout, "  %s    %s\n", existedBefore ? "updated" : "created", path.string().c_str());
    return true;
}

// Writes @p content when @p wanted, otherwise deletes a stale copy.
bool writeOrRemove(const fs::path& path, bool wanted, const std::string& content) {
    if (wanted) return writeIfChanged(path, content);
    std::error_code ec;
    if (!fs::exists(path, ec)) return true;
    const bool ok = fs::remove(path, ec);
    std::fprintf(stdout, ok ? "  removed    %s\n" : "  FAILED     %s\n", path.string().c_str());
    return ok;
}

}  // namespace

std::string sceneNameFor(const std::string& path, const std::string& override_) {
    if (!override_.empty()) return override_;
    return path.empty() ? std::string("scene") : fs::path(path).stem().string();
}

bool exportTarget(const Scene& scene, const std::string& dir, const std::string& target,
                  const std::string& sceneName, const GeomValues& editor) {
    const fs::path targetDir = fs::path(dir + "/" + toLower(target));
    std::error_code ec;
    fs::create_directories(targetDir, ec);
    if (ec) return false;

    const GeneratedFiles files = generateCode(scene, target, sceneName, editor);
    const fs::path base(dir + "/" + toLower(target) + "/" + sceneName);
    const bool hppOk = writeIfChanged(base.string() + ".hpp", files.hpp);
    const bool cppOk = writeOrRemove(base.string() + ".cpp", files.cppHasContent, files.cpp);
    const bool bssOk = writeOrRemove(dir + "/" + toLower(target) + "/bss.hpp", files.bssHasContent, files.bss);
    return hppOk && cppOk && bssOk;
}

}  // namespace uitk
