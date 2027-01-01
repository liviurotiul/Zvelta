#!/bin/sh
# Removes the Zvelta plugins that install.sh installed, and nothing else. See --help.
set -eu
unset CDPATH

usage() {
    cat <<'END'
Usage: uninstall.sh [options]

  (none)      the installation this script lies in, otherwise the one in ~/.vst3/Zvelta
  --only A,B  only these plugins
  --system    the installation in /usr/local/lib/vst3/Zvelta (needs root)
  --dir DIR   the installation in DIR/Zvelta
END
}
die() { echo "uninstall.sh: $*" >&2; exit 1; }

here=$(cd "$(dirname "$0")" && pwd)
only='' target=${HOME:-}/.vst3/Zvelta
[ ! -f "$here/installed.txt" ] || target=$here
while [ $# -gt 0 ]; do
    case $1 in
        --only)    [ $# -ge 2 ] || die "$1 needs a value"; only="$only,$2"; shift ;;
        --dir)     [ $# -ge 2 ] || die "$1 needs a value"; target=$2/Zvelta; shift ;;
        --system)  target=/usr/local/lib/vst3/Zvelta ;;
        -h|--help) usage; exit 0 ;;
        *)         die "unknown option '$1' (see --help)" ;;
    esac
    shift
done
[ -f "$target/installed.txt" ] || die "nothing is installed in $target"
[ -w "$target" ] || die "no right to change $target (run it with sudo)"
target=$(cd "$target" && pwd)
record=$target/installed.txt

if [ -n "$only" ]; then
    only=$(echo "$only" | tr -s ', ' '\n\n' | sed '/^$/d')
    [ -n "$only" ] || die "--only names no plugin"
    there=$(sed 's|.*/||; s|\.[^.]*$||' "$record" | sort -u)
    for w in $only; do
        echo "$there" | grep -qixF -e "$w" || die "'$w' is not installed. There are: $(echo $there)"
    done
fi
rest=$target/.rest.$$
trap 'rm -f "$rest"' EXIT
: > "$rest"
while IFS= read -r f; do
    name=${f##*/}
    if [ -n "$only" ] && ! echo "${name%.*}" | grep -qixF -e "$only"; then
        printf '%s\n' "$f" >> "$rest"
        continue
    fi
    case $f in
        ?*.vst3)         f=$target/$name ;;     # always in this folder, whatever path leads to it
        /*/Zvelta/?*.so) ;;
        *)               continue ;;
    esac
    if [ ! -e "$f" ] && [ ! -L "$f" ]; then
        echo "not there any more: $f"
        continue
    fi
    rm -rf "${f:?}"
    case $f in *.so) rmdir "${f%/*}" 2>/dev/null || : ;; esac
    echo "removed $f"
done < "$record"

if [ -s "$rest" ]; then
    cat "$rest" > "$record"
else
    rm -f "$record" "$rest" "$target/uninstall.sh"
    rmdir "$target" 2>/dev/null || echo "$target stays, it holds other files"
fi
