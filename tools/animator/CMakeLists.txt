cmake_minimum_required(VERSION 3.21)

project(animator CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

set(CMAKE_AUTOMOC ON)

set(ANIMATOR_GUI "AUTO" CACHE STRING "Build the designer GUI: ON, OFF or AUTO")
set_property(CACHE ANIMATOR_GUI PROPERTY STRINGS ON OFF AUTO)

if(ANIMATOR_GUI)
    if(ANIMATOR_GUI STREQUAL "AUTO")
        find_package(QT NAMES Qt6 Qt5 QUIET COMPONENTS Widgets)
    else()
        find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
    endif()
    if(QT_FOUND)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
    endif()
endif()

find_package(tomlplusplus CONFIG QUIET)

if(NOT tomlplusplus_FOUND)
    message(STATUS "animator: no system toml++, fetching it instead")
    include(FetchContent)
    FetchContent_Declare(tomlplusplus
            GIT_REPOSITORY https://github.com/marzer/tomlplusplus.git
            GIT_TAG v3.4.0
            GIT_SHALLOW TRUE
    )
    FetchContent_MakeAvailable(tomlplusplus)
endif()

# The pipeline's Qt-free half, shared by both executables.
add_library(animator-core STATIC
        chr_table.cpp
        codegen.cpp
        exporter.cpp
        palette.cpp
        project.cpp
)
target_include_directories(animator-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(animator-core PUBLIC tomlplusplus::tomlplusplus)
set_target_properties(animator-core PROPERTIES AUTOMOC OFF)

# animator: the headless exporter. No Qt.
add_executable(animator exporter_main.cpp)
target_link_libraries(animator PRIVATE animator-core)
set_target_properties(animator PROPERTIES AUTOMOC OFF)

if(QT_FOUND)
    add_executable(animator-qt
            main.cpp
            animation_preview.cpp
            frame_window.cpp
            palette_store.cpp
            palette_window.cpp
            metasprite_field.cpp
            metasprite_frame.cpp
            metasprite_page.cpp
            tile_canvas.cpp
            tile_image.cpp
    )
    target_link_libraries(animator-qt PRIVATE
            animator-core
            Qt${QT_VERSION_MAJOR}::Widgets
    )

    if(WIN32)
        set_target_properties(animator-qt PROPERTIES WIN32_EXECUTABLE TRUE)
    elseif(APPLE)
        set_target_properties(animator-qt PROPERTIES
                MACOSX_BUNDLE TRUE
                INSTALL_RPATH "@executable_path")
    endif()
elseif(ANIMATOR_GUI STREQUAL "AUTO")
    message(STATUS
            "animator: no Qt Widgets found -- building the animator exporter only. "
            "Install Qt6 (or Qt5) for the animator-qt designer, or pass "
            "-DANIMATOR_GUI=ON to make a missing Qt an error instead.")
endif()
