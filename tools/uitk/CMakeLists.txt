cmake_minimum_required(VERSION 3.21)

project(uitk CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build type" FORCE)
endif()

# uitk (the exporter) needs only a C++ compiler; uitk-qt (the designer) needs Qt.
set(UITK_GUI "AUTO" CACHE STRING "Build the uitk-qt designer: ON, OFF or AUTO")
set_property(CACHE UITK_GUI PROPERTY STRINGS ON OFF AUTO)

add_library(uitk-core STATIC
        core/codegen.cpp
        core/exporter.cpp
        core/expr.cpp
        core/json.cpp
        core/resolve.cpp
        core/scene.cpp
        core/text.cpp
)
target_include_directories(uitk-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

add_executable(uitk cli_main.cpp)
target_link_libraries(uitk PRIVATE uitk-core)

if(UITK_GUI)
    if(UITK_GUI STREQUAL "AUTO")
        find_package(QT NAMES Qt6 Qt5 QUIET COMPONENTS Widgets)
    else()
        find_package(QT NAMES Qt6 Qt5 REQUIRED COMPONENTS Widgets)
    endif()
    if(QT_FOUND)
        find_package(Qt${QT_VERSION_MAJOR} REQUIRED COMPONENTS Widgets)
    endif()
endif()

if(QT_FOUND)
    add_executable(uitk-qt main.cpp)
    set_target_properties(uitk-qt PROPERTIES AUTOMOC ON)
    target_link_libraries(uitk-qt PRIVATE uitk-core Qt${QT_VERSION_MAJOR}::Widgets)

    if(WIN32)
        set_target_properties(uitk-qt PROPERTIES WIN32_EXECUTABLE TRUE)
    elseif(APPLE)
        set_target_properties(uitk-qt PROPERTIES
                MACOSX_BUNDLE TRUE
                INSTALL_RPATH "@executable_path")
    endif()
elseif(UITK_GUI)
    message(STATUS "uitk: Qt not found, building the exporter only (no uitk-qt)")
endif()
