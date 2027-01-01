# What differs between Windows (MinGW-w64, MSVC) and Linux: names, flags, libraries.
#   zvelta_flags      compile options + link options every target uses
#   zvelta_warnings   warnings, for our own code only
# Sets ZVELTA_VST3_ARCH, ZVELTA_VST3_SUFFIX, ZVELTA_VST2_SUFFIX, ZVELTA_GUI_BACKEND, ZVELTA_GUI_LIBS.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)      # only the plugin entry points are exported
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

string(TOLOWER "${CMAKE_SYSTEM_PROCESSOR}" cpu)
if(cpu MATCHES "^(x86_64|amd64|x64)$")
  set(cpu x86_64)
elseif(cpu MATCHES "^(aarch64|arm64)$")
  set(cpu aarch64)
else()
  message(FATAL_ERROR "Unsupported processor '${CMAKE_SYSTEM_PROCESSOR}' (x86_64 and aarch64 are).")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "The plugins are 64-bit only: use a 64-bit compiler.")
endif()

# Folder names inside a .vst3 bundle are fixed by the VST3 specification.
if(WIN32)
  if(cpu STREQUAL "aarch64")
    set(ZVELTA_VST3_ARCH arm64-win)
  else()
    set(ZVELTA_VST3_ARCH x86_64-win)
  endif()
  set(ZVELTA_VST3_SUFFIX .vst3)
  set(ZVELTA_VST2_SUFFIX .dll)
  set(ZVELTA_GUI_BACKEND win32)
  set(ZVELTA_GUI_LIBS gdi32 user32 shell32)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(ZVELTA_VST3_ARCH ${cpu}-linux)
  set(ZVELTA_VST3_SUFFIX .so)
  set(ZVELTA_VST2_SUFFIX .so)
  set(ZVELTA_GUI_BACKEND x11)
  set(THREADS_PREFER_PTHREAD_FLAG ON)
  find_package(Threads REQUIRED)
  find_package(X11)
  if(NOT X11_FOUND)
    message(FATAL_ERROR "The X11 development files are missing. Install them and configure again:\n"
      "  Debian/Ubuntu: sudo apt install libx11-dev\n"
      "  Fedora:        sudo dnf install libX11-devel\n"
      "  Arch:          sudo pacman -S libx11")
  endif()
  set(ZVELTA_GUI_LIBS X11::X11 Threads::Threads ${CMAKE_DL_LIBS})
else()
  message(FATAL_ERROR "Zvelta builds on Windows and Linux; ${CMAKE_SYSTEM_NAME} has no GUI backend yet.")
endif()

add_library(zvelta_flags INTERFACE)
add_library(zvelta_warnings INTERFACE)

if(MSVC)
  # one self-contained file per plugin: static C++ runtime
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_compile_options(zvelta_flags INTERFACE /utf-8 /permissive- /EHsc /bigobj /fp:precise)
  target_compile_definitions(zvelta_flags INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
  target_link_options(zvelta_flags INTERFACE $<$<CONFIG:Release>:/OPT:REF,ICF>)
  target_compile_options(zvelta_warnings INTERFACE /W3 $<$<BOOL:${ZVELTA_WARNINGS_AS_ERRORS}>:/WX>)
else()
  target_compile_options(zvelta_flags INTERFACE
    # No -ffast-math anywhere: the filters, limiters and NaN guards rely on real IEEE arithmetic (x != x, signed
    # zero, no reassociation). The two flags below change no result: they only say that nobody reads errno after
    # sqrt()/log() and that nobody traps on FP exceptions, which lets those calls be inlined and vectorised.
    -fno-math-errno
    -fno-trapping-math
    # Off, or ARM builds would fuse a*b+c where x86-64 rounds twice and the patches would differ per platform.
    -ffp-contract=off
    -ffunction-sections -fdata-sections)
  target_link_options(zvelta_flags INTERFACE -Wl,--gc-sections)
  if(NOT ZVELTA_SANITIZE)
    target_link_options(zvelta_flags INTERFACE $<$<CONFIG:Release>:-s>)
  endif()
  target_compile_options(zvelta_warnings INTERFACE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
    $<$<BOOL:${ZVELTA_WARNINGS_AS_ERRORS}>:-Werror>)
  if(WIN32)
    # -static: libstdc++, libgcc and winpthread go into the plugin, so it needs no MinGW DLLs
    target_link_options(zvelta_flags INTERFACE -static -static-libgcc -static-libstdc++)
  else()
    # -fno-gnu-unique: otherwise a host can never unload the plugin again (dlclose keeps "unique" symbols alive)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
      target_compile_options(zvelta_flags INTERFACE -fno-gnu-unique)
    endif()
    if(NOT ZVELTA_SANITIZE)
      # The C++ runtime is linked in and kept private (--exclude-libs), so the plugin neither depends on the
      # distribution's libstdc++ version nor clashes with the one the host brings along.
      target_link_options(zvelta_flags INTERFACE -static-libstdc++ -static-libgcc -Wl,--exclude-libs,ALL
        -Wl,--no-undefined -Wl,-z,relro,-z,now)
    endif()
  endif()
  if(ZVELTA_SANITIZE)
    # On newer kernels start the programs under "setarch -R": older sanitizer runtimes loop on DEADLYSIGNAL otherwise.
    target_compile_options(zvelta_flags INTERFACE -fsanitize=${ZVELTA_SANITIZE} -fno-omit-frame-pointer -g1)
    target_link_options(zvelta_flags INTERFACE -fsanitize=${ZVELTA_SANITIZE})
  endif()
endif()
