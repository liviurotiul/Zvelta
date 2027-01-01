#!/bin/sh
# Linux, from the sources: builds the plugins and installs them, no root needed.
#
#   sh scripts/install.sh                       build everything, install to ~/.vst3/Zvelta
#   sh scripts/install.sh --only Prism,LBass    some plugins
#   sh scripts/install.sh --help                all options
set -eu
unset CDPATH

usage() {
    cat <<'END'
Usage: sh scripts/install.sh [--build-dir DIR] [--jobs N] [options of packaging/linux/install.sh]

  --build-dir DIR   where to build (default: build/install, apart from a developer's build/)
  --jobs N          compile N files at a time (default: one per processor)
END
    sh "$repo/packaging/linux/install.sh" --help | sed '1d; /--from/d; /--list/d'
}
die() { echo "scripts/install.sh: $*" >&2; exit 1; }

repo=$(cd "$(dirname "$0")/.." && pwd)
build=$repo/build/install jobs='' only='' vst2=OFF system='' want=''
for a; do       # everything but --build-dir and --jobs goes on to the installer
    shift
    case $want in
        build) build=$a want=''; continue ;;
        jobs)  jobs=$a want=''; continue ;;
        only)  only="$only,$a" want='' ;;
        dir)   want='' ;;
        *)  case $a in
                --build-dir)   want=build; continue ;;
                --jobs)        want="jobs"; continue ;;
                --only)        want=only ;;
                --dir)         want=dir ;;
                --vst2-dir)    want=dir vst2=ON ;;
                --vst2)        vst2=ON ;;
                --system)      system=1 ;;
                -h|--help)     usage; exit 0 ;;
                *)             die "unknown option '$a' (see --help)" ;;
            esac ;;
    esac
    set -- "$@" "$a"
done
[ -z "$want" ] || die "the last option needs a value"

# ---- is everything there to build with? Small test programs answer for the compiler, the static C++ runtime and X11.
missing='' cxx=${CXX:-}
need=$(sed -n 's/^cmake_minimum_required(VERSION \([0-9.]*\).*/\1/p' "$repo/CMakeLists.txt")
have=$(cmake --version 2>/dev/null | sed -n '1s/[^0-9]*\([0-9.]*\).*/\1/p') || :
old=''
if [ -z "$have" ]; then missing="$missing, CMake"
elif [ "$(printf '%s\n%s\n' "$need" "$have" | sort -V | head -n 1)" != "$need" ]; then
    missing="$missing, CMake $need or newer (installed: $have)" old=1
fi
command -v ninja >/dev/null 2>&1 || command -v make >/dev/null 2>&1 || missing="$missing, Ninja"
for c in c++ g++ clang++; do
    [ -n "$cxx" ] || ! command -v $c >/dev/null 2>&1 || cxx=$c
done
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
if [ -z "$cxx" ]; then
    missing="$missing, a C++ compiler, the X11 development files"
else
    printf '#include <optional>\n#include <string>\nint main() { return (int)std::optional<std::string>("")->size(); }\n' > "$tmp/a.cpp"
    printf '#include <X11/Xlib.h>\nint main() { return 0; }\n' > "$tmp/x.cpp"
    # (CXX may hold options, so it is not quoted)
    if ! $cxx -std=c++17 "$tmp/a.cpp" -o "$tmp/a" 2>"$tmp/log"; then missing="$missing, a working C++17 compiler"
    elif ! $cxx -std=c++17 -static-libstdc++ -static-libgcc "$tmp/a.cpp" -o "$tmp/a" 2>"$tmp/log"; then missing="$missing, the static C++ runtime"
    fi
    $cxx $(pkg-config --cflags x11 2>/dev/null) -c "$tmp/x.cpp" -o "$tmp/x.o" 2>/dev/null || missing="$missing, the X11 development files"
fi
if [ -n "$missing" ]; then
    echo "To build the plugins, this is missing: ${missing#, }" >&2
    [ ! -s "$tmp/log" ] || sed 's/^/    /; 5q' "$tmp/log" >&2
    if command -v apt-get >/dev/null 2>&1; then cmd='sudo apt install g++ cmake ninja-build libx11-dev'
    elif command -v dnf >/dev/null 2>&1; then
        cmd='sudo dnf install gcc-c++ libstdc++-static cmake ninja-build libX11-devel'
        . /etc/os-release
        case " $ID ${ID_LIKE:-}:$VERSION_ID" in     # there, some of it is in a repository that is switched off at first
            " rhel "*)     repo="sudo subscription-manager repos --enable codeready-builder-for-rhel-${VERSION_ID%%.*}-$(uname -m)-rpms" ;;
            *" rhel"*:8*)  repo='sudo dnf install dnf-plugins-core && sudo dnf config-manager --set-enabled powertools' ;;
            *" rhel"*)     repo='sudo dnf install dnf-plugins-core && sudo dnf config-manager --set-enabled crb' ;;
            *)             repo='' ;;
        esac
        [ -z "$repo" ] || cmd="$repo
    $cmd"
    elif command -v pacman >/dev/null 2>&1; then cmd='sudo pacman -S --needed gcc cmake ninja libx11'
    elif command -v zypper >/dev/null 2>&1; then cmd='sudo zypper install gcc-c++ cmake ninja libX11-devel'
    else cmd='(your package manager: a C++17 compiler, CMake 3.20 or newer, Ninja, the X11 development files)'
    fi
    printf 'Install it with\n\n    %s\n\nand start this script again.\n' "$cmd" >&2
    [ -z "$old" ] || echo "If your distribution has no newer CMake: https://cmake.org/download (unpack it and put its folder bin into PATH)." >&2
    exit 1
fi

# ---- plugin names -> folder names
folders=''
for w in $(echo "$only" | tr ',' ' '); do
    f=$(grep -liE "\"name\" *: *\"$w\"" "$repo"/plugins/*/plugin.json | head -n 1) || :
    [ -n "$f" ] || die "there is no plugin '$w'. There are: $(sed -n 's/.*"name" *: *"\([^"]*\)".*/\1/p' "$repo"/plugins/*/plugin.json | tr '\n' ' ')"
    f=${f%/plugin.json}
    folders="$folders${folders:+;}${f##*/}"
done
[ -z "$only" ] || [ -n "$folders" ] || die "--only names no plugin"

[ -n "$jobs" ] || jobs=$(nproc 2>/dev/null || echo 2)
if [ ! -f "$build/CMakeCache.txt" ] && command -v ninja >/dev/null 2>&1; then
    export CMAKE_GENERATOR=Ninja
fi
echo "Building in $build"
cmake -S "$repo" -B "$build" -DCMAKE_BUILD_TYPE=Release -DZVELTA_BUILD_TESTS=OFF "-DZVELTA_BUILD_VST2=$vst2" "-DONLY_PLUGINS=$folders" > "$tmp/log" 2>&1 ||
    { cat "$tmp/log" >&2; die "CMake failed"; }
cmake --build "$build" --parallel "$jobs" --target dist
echo
if [ -n "$system" ] && [ "$(id -u)" != 0 ]; then
    line=''
    for a in "$repo/packaging/linux/install.sh" --from "$build/dist" "$@"; do
        case $a in
            *[!A-Za-z0-9_./,=-]*|'') a="'$(printf '%s' "$a" | sed "s/'/'\\\\''/g")'" ;;
        esac
        line="$line $a"
    done
    echo "Built. Installing for all users needs root:"
    printf '    sudo sh%s\n' "$line"
    exit 0
fi
sh "$repo/packaging/linux/install.sh" --from "$build/dist" "$@"
