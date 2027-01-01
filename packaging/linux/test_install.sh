#!/bin/sh
# Tests install.sh and uninstall.sh of a finished package, in a temporary HOME.
#
#   packaging/linux/test_install.sh build/packages/Zvelta-1.0.0-linux-x86_64.tar.gz [shell]      (shell: sh, dash, bash)
set -u
[ $# -ge 1 ] || { sed -n '2,4p' "$0"; exit 2; }
sh=${2:-sh}
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
HOME="$tmp/a home"
CDPATH=$tmp
export HOME CDPATH
unset SUDO_USER
mkdir "$HOME" "$tmp/un pack"
tar -xzf "$1" -C "$tmp/un pack" --strip-components=1 || exit 1
pkg="$tmp/un pack" v3="$HOME/.vst3/Zvelta" v2="$HOME/.vst/Zvelta" failed=0
all=$("$sh" "$pkg/install.sh" --list)
first=$(echo "$all" | sed -n 1p) second=$(echo "$all" | sed -n 2p)

check() { what=$1; shift; if "$@"; then echo "  ok   $what"; else echo "  FAIL $what"; failed=1; fi; }
run() { script=$1; shift; "$sh" "$script" "$@" > "$tmp/log" 2>&1; }
fails() { ! run "$@"; }
says() { grep -qF -e "$1" "$tmp/log"; }
count() { [ "$(find "$1" -name "$2" -type f 2>/dev/null | wc -l)" -eq "$3" ]; }
same() { diff -r "$pkg/VST3/$1.vst3" "$v3/$1.vst3" > /dev/null; }
n=$(echo "$all" | wc -l)

echo "with $sh, $n plugins"
check "install everything"                      run "$pkg/install.sh"
check "all VST3, no VST2"                       count "$v3" '*.so' "$n"
check "no VST2 without --vst2"                  test ! -e "$v2"
check "the files are the right ones"            same "$first"
check "refuses unknown plugins"                 fails "$pkg/install.sh" --only NoSuchPlugin
check "and names the known ones"                says "$second"
check "refuses unknown options"                 fails "$pkg/install.sh" --onyl x
check "refuses an option without its value"     fails "$pkg/install.sh" --only
check "refuses an empty selection"              fails "$pkg/install.sh" --only ,
check "and says so"                             says "names no plugin"
echo old > "$v3/$first.vst3/leftover"
mkdir -p "$HOME/.vst3/$first.vst3" "$v2"
echo foreign > "$HOME/.vst3/$first.vst3/foreign"
echo foreign > "$v2/foreign.so"
lower=$(echo "$first" | tr '[:upper:]' '[:lower:]')
check "update two, with VST2"                   run "$pkg/install.sh" --only "$lower, $second" --vst2
check "says what was replaced"                  says "2 of 2 replaced"
check "the old bundle is replaced completely"   same "$first"
check "two VST2 files"                          count "$v2" '[A-Z]*.so' 2
check "remove one"                              run "$v3/uninstall.sh" --only "$lower"
check "only that one, in both formats"          test ! -e "$v3/$first.vst3" -a ! -e "$v2/$first.so" -a -e "$v3/$second.vst3" -a -e "$v2/$second.so"
check "remove one that is not there: an error"  fails "$v3/uninstall.sh" --only "$second,$lower"
check "and nothing is removed"                  test -e "$v3/$second.vst3" -a -e "$v2/$second.so"
check "remove the rest"                         run "$v3/uninstall.sh"
check "nothing of ours is left"                 test ! -e "$v3" -a ! -e "$v2/$second.so"
check "other plugins stay"                      test -e "$HOME/.vst3/$first.vst3/foreign" -a -e "$v2/foreign.so"
check "nothing to remove: an error"             fails "$pkg/uninstall.sh"
check "--dir and --vst2-dir"                    run "$pkg/install.sh" --only "$first" --dir "$tmp/my 3" --vst2-dir "$tmp/my 2"
check "installed there"                         test -e "$tmp/my 3/Zvelta/$first.vst3" -a -e "$tmp/my 2/Zvelta/$first.so" -a ! -e "$v3"
check "removed there"                           run "$pkg/uninstall.sh" --dir "$tmp/my 3"
check "with both folders"                       test ! -e "$tmp/my 3/Zvelta" -a ! -e "$tmp/my 2/Zvelta"
mkdir "$tmp/real" && ln -s "$tmp/real" "$tmp/link"
HOME=$tmp/link
check "install through a linked home"           run "$pkg/install.sh" --only "$first,$second" --vst2
HOME=$tmp/real
check "again through its real path"             run "$pkg/install.sh" --only "$first" --vst2
check "uninstall through the real path"         run "$tmp/real/.vst3/Zvelta/uninstall.sh"
check "nothing is left"                         test -z "$(find "$tmp/real" -type f)"
check "install, then move the home folder"      run "$pkg/install.sh" --only "$first" --vst2
mv "$tmp/real" "$tmp/moved"
HOME=$tmp/moved
check "uninstall there"                         run "$tmp/moved/.vst3/Zvelta/uninstall.sh"
check "VST3 is gone, VST2 is named"             test ! -e "$tmp/moved/.vst3/Zvelta"
check "with its old path"                       says "not there any more: $tmp/real/.vst/Zvelta/$first.so"
[ $failed = 0 ] && echo PASSED || { echo FAILED; cat "$tmp/log"; }
exit $failed
