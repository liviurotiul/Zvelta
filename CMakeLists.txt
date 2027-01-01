# Zvelta: pixel-art audio plugins (VST3 + VST2) for Windows and Linux.
#
#   cmake --preset windows-mingw   (or windows-msvc, linux)      configure into build/
#   cmake --build --preset windows-mingw                         build everything
#   cmake --build --preset windows-mingw --target dist           collect the plugins in build/dist/
#   python scripts/test.py                                       run all tests
#
# Without presets: cmake -S . -B build -G Ninja && cmake --build build
cmake_minimum_required(VERSION 3.20)
project(Zvelta VERSION 1.0.0 DESCRIPTION "Pixel-art audio plugins" LANGUAGES CXX)

get_property(ZVELTA_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(NOT ZVELTA_MULTI_CONFIG AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
if(CMAKE_SOURCE_DIR STREQUAL PROJECT_SOURCE_DIR)
  set(ZVELTA_TOP_LEVEL ON)
else()
  set(ZVELTA_TOP_LEVEL OFF)
endif()

option(ZVELTA_BUILD_VST2 "Also build the VST2 version of every plugin" ON)
option(ZVELTA_BUILD_TESTS "Build the tests" ${ZVELTA_TOP_LEVEL})
option(ZVELTA_WARNINGS_AS_ERRORS "Stop on compiler warnings" OFF)
set(ZVELTA_SANITIZE "" CACHE STRING "Test builds with sanitizers, GCC/Clang on Linux: address,undefined or thread")
# -DONLY_PLUGINS="bigfoot;prism" builds some plugin folders only, e.g. each in a build tree of its own:
#   cmake -S . -B build/dev/prism -DONLY_PLUGINS=prism
set(ONLY_PLUGINS "" CACHE STRING "Semicolon list of plugin folder names to build (empty = all)")

list(APPEND CMAKE_MODULE_PATH ${PROJECT_SOURCE_DIR}/cmake)
include(ZveltaPlatform)   # platform names, compiler and linker flags -> target zvelta_flags
include(ZveltaPlugin)     # add_audio_plugin()

# ---- shared code: parameters, presets, state, GUI toolkit (one platform file each)
set(ZVELTA_GUI_PLATFORM ${PROJECT_SOURCE_DIR}/common/gui/gui_${ZVELTA_GUI_BACKEND}.cpp)
add_library(plugin_common STATIC
  common/core/plugin_core.cpp
  common/gui/pixel_gui.cpp)
if(EXISTS ${ZVELTA_GUI_PLATFORM})
  target_sources(plugin_common PRIVATE ${ZVELTA_GUI_PLATFORM})
endif()
target_include_directories(plugin_common PUBLIC common)
target_link_libraries(plugin_common PUBLIC zvelta_flags ${ZVELTA_GUI_LIBS} PRIVATE zvelta_warnings)

if(ZVELTA_BUILD_TESTS)
  enable_testing()
  include(ZveltaTests)    # testkit library, host checks, CTest entries
endif()

# ---- plugins: every plugins/<name>/CMakeLists.txt is picked up automatically
file(GLOB ZVELTA_PLUGIN_FILES CONFIGURE_DEPENDS ${PROJECT_SOURCE_DIR}/plugins/*/CMakeLists.txt)
foreach(name IN LISTS ONLY_PLUGINS)
  if(NOT EXISTS ${PROJECT_SOURCE_DIR}/plugins/${name}/CMakeLists.txt)
    message(FATAL_ERROR "ONLY_PLUGINS: there is no plugins/${name}/CMakeLists.txt")
  endif()
endforeach()
foreach(file IN LISTS ZVELTA_PLUGIN_FILES)
  get_filename_component(dir ${file} DIRECTORY)
  get_filename_component(name ${dir} NAME)
  if(NOT ONLY_PLUGINS OR name IN_LIST ONLY_PLUGINS)
    add_subdirectory(${dir})
  endif()
endforeach()

zvelta_add_dist_target()
if(ZVELTA_BUILD_TESTS)
  zvelta_finish_tests()
endif()
