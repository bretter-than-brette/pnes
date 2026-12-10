// Turns a scene into one target's generated .hpp/.cpp/bss.hpp text.
#pragma once

#include "resolve.hpp"
#include "scene.hpp"

#include <string>
#include <string_view>

namespace uitk {

struct GeneratedFiles {
    std::string hpp;
    std::string cpp;
    bool cppHasContent = false;
    std::string bss;
    bool bssHasContent = false;
};

// @p editor is resolveForEditor(scene).values. Debug- and Release-hidden nodes
// produce one header gated on NDEBUG.
GeneratedFiles generateCode(const Scene& scene, std::string_view target, const std::string& sceneName,
                            const GeomValues& editor);

}  // namespace uitk
