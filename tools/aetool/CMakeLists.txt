cmake_minimum_required(VERSION 3.21)

project(aetool CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

set(AETOOL_GUI "AUTO" CACHE STRING "Build the aetool-qt editor: ON, OFF or AUTO")
set_property(CACHE AETOOL_GUI PROPERTY STRINGS ON OFF AUTO)

if(AETOOL_GUI)
    if(AETOOL_GUI STREQUAL "AUTO")
        find_package(Qt6 QUIET COMPONENTS Widgets)
    else()
        find_package(Qt6 REQUIRED COMPONENTS Widgets)
    endif()
endif()

find_package(tomlplusplus CONFIG QUIET)
if(NOT tomlplusplus_FOUND)
    message(STATUS "aetool: no system toml++, fetching it instead")
    include(FetchContent)
    FetchContent_Declare(tomlplusplus
            GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
            GIT_TAG v3.4.0
            GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(tomlplusplus)
endif()

# The Qt-free half: the project file, auto-tiling and level export.
add_library(aetool-core STATIC
        autotile.cpp
        autotile.hpp
        chr_blob.cpp
        chr_blob.hpp
        chr_windows.hpp
        level_export.cpp
        level_export.hpp
        map_limits.hpp
        project.cpp
        project.hpp
        rules.hpp
)
target_include_directories(aetool-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(aetool-core PUBLIC tomlplusplus::tomlplusplus)

# aetool: the headless exporter. No Qt.
add_executable(aetool cli_main.cpp)
target_link_libraries(aetool PRIVATE aetool-core)

if(Qt6_FOUND)
    qt_standard_project_setup()
    qt_add_executable(aetool-qt
            main.cpp
            animated_regions.cpp
            animated_regions.hpp
            blob_map.cpp
            blob_map.hpp
            chr_render.cpp
            chr_render.hpp
            export_dialog.cpp
            export_dialog.hpp
            grid_view.cpp
            grid_view.hpp
            main_window.cpp
            main_window.hpp
            map_canvas.cpp
            map_canvas.hpp
            map_dialogs.cpp
            map_dialogs.hpp
            map_editor.cpp
            map_editor.hpp
            metatile_layouts.cpp
            metatile_layouts.hpp
            nes_palette.hpp
            new_map.cpp
            new_map.hpp
            palette_editor.cpp
            palette_editor.hpp
            tray_view.cpp
            tray_view.hpp
    )
    target_link_libraries(aetool-qt PRIVATE aetool-core Qt6::Widgets)
    set_target_properties(aetool-qt PROPERTIES
            AUTOMOC ON
            WIN32_EXECUTABLE TRUE
            MACOSX_BUNDLE TRUE
    )
elseif(AETOOL_GUI STREQUAL "AUTO")
    message(STATUS "aetool: no Qt6 Widgets found -- building the aetool exporter only. "
                   "Install Qt6 for the aetool-qt editor, or pass -DAETOOL_GUI=ON to make "
                   "a missing Qt an error instead.")
endif()
