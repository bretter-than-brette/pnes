// Writing a scene's generated code to <dir>/<target>/, as Export Target does.
#pragma once

#include "resolve.hpp"
#include "scene.hpp"

#include <string>

namespace uitk {

// The scene name generated code uses: @p override if set, else the file's
// name without its last extension.
std::string sceneNameFor(const std::string& path, const std::string& override_);

// Writes <dir>/<lowercased target>/<sceneName>.hpp (+ .cpp and bss.hpp when
// they have content, removing stale ones), logging each file to stdout.
// Unchanged files are left untouched.
bool exportTarget(const Scene& scene, const std::string& dir, const std::string& target,
                  const std::string& sceneName, const GeomValues& editor);

}  // namespace uitk
