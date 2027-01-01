#!/bin/sh
# Installs the Zvelta plugins that lie next to this script (VST3/, VST2/). See --help.
set -eu
unset CDPATH        # (cd would print the folder)

usage() {
    cat <<'END'
Usage: ./install.sh [options]

  (none)           all plugins as VST3, for you alone: ~/.vst3/Zvelta
  --only A,B       only these plugins
  --vst2           the VST2 versions too: ~/.vst/Zvelta
  --system         for all users: /usr/local/lib/vst3/Zvelta and /usr/local/lib/vst/Zvelta (needs root)
  --dir DIR        VST3 folder in place of ~/.vst3; the plugins go to DIR/Zvelta
  --vst2-dir DIR   the same for VST2 (implies --vst2)
  --from DIR       where the plugins are, if not next to this script
  --list           show the plugins and stop

An installed version is replaced. To remove the plugins: ~/.vst3/Zvelta/uninstall.sh
END
}
die() { echo "install.sh: $*" >&2; exit 1; }

here=$(cd "$(dirname "$0")" && pwd)
from=$here only='' vst2='' system='' dir='' dir2='' list=''
while [ $# -gt 0 ]; do
    case $1 in
        --only|--dir|--vst2-dir|--from) [ $# -ge 2 ] || die "$1 needs a value" ;;
    esac
    case $1 in
        --only)     only="$only,$2"; shift ;;
        --dir)      dir=$2; shift ;;
        --vst2-dir) dir2=$2 vst2=1; shift ;;
        --from)     from=$2; shift ;;
        --vst2)     vst2=1 ;;
        --system)   system=1 ;;
        --list)     list=1 ;;
        -h|--help)  usage; exit 0 ;;
        *)          die "unknown option '$1' (see --help)" ;;
    esac
    shift
done
[ -d "$from/VST3" ] || die "there is no folder VST3 in $from"
from=$(cd "$from" && pwd)

if [ -z "$system$dir" ] && [ -n "${SUDO_USER:-}" ]; then
    die "without --system the plugins are only for you: run it without sudo"
fi
[ -n "${HOME:-}" ] || [ -n "$system$dir" ] || die "HOME is not set"
if [ -n "$system" ]; then
    : "${dir:=/usr/local/lib/vst3}" "${dir2:=/usr/local/lib/vst}"
else
    : "${dir:=$HOME/.vst3}" "${dir2:=$HOME/.vst}"
fi

# ---- the selection
all=$(cd "$from/VST3" && for b in *.vst3; do [ ! -d "$b" ] || echo "${b%.vst3}"; done)
[ -n "$all" ] || die "no plugins in $from/VST3"
[ -z "$list" ] || { echo "$all"; exit 0; }
names=$all
if [ -n "$only" ]; then
    names=''
    for w in $(echo "$only" | tr ',' ' '); do
        n=$(echo "$all" | grep -ixF -e "$w") || die "there is no plugin '$w'. There are: $(echo $all)"
        names="$names $n"
    done
    [ -n "$names" ] || die "--only names no plugin. There are: $(echo $all)"
fi
set -- $names

# ---- does this computer fit?
arch=$(uname -m)-linux
[ -f "$from/VST3/$1.vst3/Contents/$arch/$1.so" ] || die "these plugins are for $(ls "$from/VST3/$1.vst3/Contents"), this computer is $arch"
if command -v ldd >/dev/null 2>&1; then
    problems=$(LC_ALL=C ldd "$from/VST3/$1.vst3/Contents/$arch/$1.so" 2>&1 | grep 'not found' | sort -u) || problems=''
    case $problems in
        '') ;;
        *GLIBC_*) die "this distribution is too old for these files (glibc). Build from the sources instead: scripts/install.sh" ;;
        *) echo "Warning: a library is missing, the plugins will not load until it is installed"
           echo "(libX11: apt install libx11-6, dnf install libX11, pacman -S libx11):"
           echo "$problems" ;;
    esac
fi

# ---- copy. The old files are replaced, never written to: a DAW that has a plugin loaded goes on with the old one.
target=$dir/Zvelta target2=''
mkdir -p "$target" 2>/dev/null && [ -w "$target" ] || die "no right to write to $target$([ -z "$system" ] || echo ' (run it with sudo)')"
target=$(cd "$target" && pwd)
if [ -n "$vst2" ]; then
    mkdir -p "$dir2/Zvelta" 2>/dev/null && [ -w "$dir2/Zvelta" ] || die "no right to write to $dir2/Zvelta"
    target2=$(cd "$dir2/Zvelta" && pwd)
fi
for n; do
    [ -z "$vst2" ] || [ -f "$from/VST2/$n.so" ] || die "$from/VST2/$n.so is missing"
done
new=$target/.new.$$
trap 'rm -rf "${new:?}"' EXIT
trap 'exit 1' HUP INT TERM
updated=0
for n; do
    cp -R "$from/VST3/$n.vst3" "$new"
    chmod -R u=rwX,go=rX "$new"
    if [ -e "$target/$n.vst3" ] || [ -L "$target/$n.vst3" ]; then
        updated=$((updated + 1))
        rm -rf "${target:?}/${n:?}.vst3"
    fi
    mv "$new" "$target/$n.vst3"
    echo "$n.vst3" >> "$target/installed.txt"       # what the uninstaller may remove: here by name, VST2 with its path
    if [ -n "$vst2" ]; then
        cp "$from/VST2/$n.so" "$new"
        chmod 755 "$new"
        mv -f "$new" "$target2/$n.so"
        echo "$target2/$n.so" >> "$target/installed.txt"
    fi
done
sort -u "$target/installed.txt" > "$new"
chmod 644 "$new"
mv -f "$new" "$target/installed.txt"
cp "$here/uninstall.sh" "$target/uninstall.sh"
chmod 755 "$target/uninstall.sh"

echo "Installed: $*"
echo "  VST3   $target"
[ -z "$vst2" ] || echo "  VST2   $target2"
[ "$updated" = 0 ] || echo "  ($updated of $# replaced an earlier version)"
echo "Let your DAW scan for plugins again. To remove them: $target/uninstall.sh"
