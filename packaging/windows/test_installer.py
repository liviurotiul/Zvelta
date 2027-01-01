#!/usr/bin/env python3
"""Tests the Windows installer without administrator rights and without touching the real plugin folders.

    python packaging/windows/test_installer.py [--dist build/dist] [--makensis file]

It compiles the test variant of installer.nsi (user level, registry keys named ZveltaTest) and runs it silently
against a temporary folder: first installation, changed selection, update, copies from the early versions, plugins of
other makers with the same name, wrong options, a plugin that a DAW holds open, removal.
"""
import argparse
import ctypes
import json
import subprocess
import sys
import tempfile
import time
import winreg
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import package  # noqa: E402
from package import win  # noqa: E402

KEYS = (r"Software\ZveltaTest", r"Software\Microsoft\Windows\CurrentVersion\Uninstall\ZveltaTest")
failures = 0


def check(what, ok):
    global failures
    failures += not ok
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")


def registered():
    found = 0
    for k in KEYS:
        try:
            winreg.CloseKey(winreg.OpenKey(winreg.HKEY_CURRENT_USER, k, 0, winreg.KEY_READ | winreg.KEY_WOW64_64KEY))
            found += 1
        except OSError:
            pass
    return found


def clear_registry():
    for k in KEYS:
        subprocess.run(["reg", "delete", "HKCU\\" + k, "/f", "/reg:64"], capture_output=True)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dist", type=Path, default=package.REPO / "build/dist")
    ap.add_argument("--makensis")
    a = ap.parse_args()
    dist = a.dist.resolve()
    info = json.loads((dist / "plugins.json").read_text(encoding="utf-8"))
    names = [p["name"] for p in info["plugins"]]
    category = {p["name"]: p["category"] for p in info["plugins"]}
    vst2_default = [p["name"] for p in info["plugins"] if p["installVst2"]]
    one, two = names[0], names[1]
    clear_registry()        # of a run that was stopped

    with tempfile.TemporaryDirectory(prefix="zvelta test ") as tmp:     # (a path with a space, on purpose)
        tmp = Path(tmp).resolve()
        setup, app, vst3, vst2, legacy2 = tmp / "zvelta-test.exe", tmp / "app folder", tmp / "VST 3", tmp / "VST 2", tmp / "Old VST"
        package.make_installer(setup, dist, info, package.find_makensis(a.makensis), legacy2)

        def run(options="", dir2=vst2, last=f"/D={win(app)}"):
            return subprocess.run(f'"{win(setup)}" /S {options} /VST3DIR="{win(vst3)}" /VST2DIR="{win(dir2)}" {last}', timeout=120).returncode

        def in_bundle(name, folder):
            return folder / f"{name}.vst3/Contents/x86_64-win/{name}.vst3"

        def same(f, source):
            return f.is_file() and source.is_file() and f.read_bytes() == source.read_bytes()

        def installed(name, folder=vst3 / "Zvelta"):
            return same(in_bundle(name, folder), in_bundle(name, dist / "VST3"))

        def dlls(folder=vst2 / "Zvelta"):      # (the setup adds the folder Zvelta itself)
            return sorted(f.stem for f in folder.glob("*.dll") if same(f, dist / "VST2" / f.name))

        def put(f, text):
            f.parent.mkdir(parents=True, exist_ok=True)
            f.write_text(text)
            return f

        print("first installation, no options, a VST2 folder that holds a plugin of the same name")
        namesake = put(vst2 / f"{one}.dll", "not ours")
        check("exit code 0", run() == 0)
        check("the other maker's file is untouched", namesake.read_text() == "not ours")
        check(f"all {len(names)} VST3 plugins", all(installed(n) for n in names))
        check(f"VST2 only where plugin.json asks for it ({', '.join(vst2_default)})", dlls() == sorted(vst2_default))
        check("licences and uninstaller are there, listed in the Windows settings", (app / "LICENSES.txt").is_file() and (app / "uninstall.exe").is_file() and registered() == 2)

        print("changed selection")
        check("exit code 0", run(f"/VST3={one},{two.upper()} /VST2={one}") == 0)
        check("the others are removed, with their folders", sorted(p.name for p in (vst3 / "Zvelta").iterdir()) == sorted(f"{n}.vst3" for n in (one, two)))
        check("VST2 changed too", dlls() == [one])

        for wrong in (f"/VST3={one}x", f"/VST3={one},{two[:-1]}", f"/VST2={one};{two}", f'/VST3="{one}, {two}"', "/VST2=all,none"):
            check(f"{wrong}: exit code 2, nothing changed", run(wrong) == 2 and all(installed(n) for n in (one, two)) and dlls() == [one])

        print("update without options")
        in_bundle(one, vst3 / "Zvelta").write_text("an old version")
        check("exit code 0", run() == 0)
        check("updated, selection kept", [n for n in names if installed(n)] == [one, two] and dlls() == [one])
        check("without /D= the uninstaller stays where it was", run(last="") == 0 and (app / "uninstall.exe").is_file())
        check("with another /D= it moves", run(last=f"/D={win(tmp / 'app 2')}") == 0 and not app.exists() and (tmp / "app 2/uninstall.exe").is_file())
        check("and back", run() == 0 and not (tmp / "app 2").exists())
        foreign = put(vst2 / "Zvelta/Foreign.dll", "not ours")
        check("other VST2 folder, exit code 0", run(dir2=tmp / "Other VST2") == 0)
        check("moved there, the foreign plugin stays", dlls(tmp / "Other VST2/Zvelta") == [one] and not dlls() and foreign.exists())
        for spelling in ("Other VST2\\", "Other VST2\\zvelta", "Other VST2\\.\\Zvelta\\", "x\\..\\Other VST2"):
            check(f"the same folder as {spelling}", run(dir2=f"{tmp}\\{spelling}") == 0 and dlls(tmp / "Other VST2/Zvelta") == [one]
                  and [p.name for p in (tmp / "Other VST2").iterdir()] == ["Zvelta"])

        print("plugin in use")
        in_bundle(two, vst3 / "Zvelta").write_text("an old version")
        lib = ctypes.WinDLL(str(in_bundle(one, vst3 / "Zvelta")))
        check("setup stops with exit code 2", run() == 2)
        check("and has changed nothing", in_bundle(two, vst3 / "Zvelta").read_text() == "an old version")
        check("uninstaller stops with exit code 2", subprocess.run(f'"{win(app)}\\uninstall.exe" /S _?={win(app)}', timeout=60).returncode == 2)
        check("and has changed nothing", in_bundle(two, vst3 / "Zvelta").exists() and registered() == 2)
        ctypes.windll.kernel32.FreeLibrary(ctypes.c_void_p(lib._handle))

        print("copies of the first versions, sorted by category")
        old3 = put(in_bundle(one, vst3 / category[one]), "early version")
        old2 = put(legacy2 / category[one] / f"{one}.dll", "early version")
        put(in_bundle(two, vst3 / category[two]), "early version")
        strangers = [put(in_bundle(one, vst3), "not ours"), put(in_bundle(one, vst3 / "Other maker"), "not ours"), put(vst3 / f"{two}.vst3", "not ours"),
                     put(legacy2 / f"{one}.dll", "not ours")]
        check("exit code 0", run() == 0)
        check("updated in place", installed(one, vst3 / category[one]) and dlls(old2.parent) == [one])
        check("no second copy", not (vst3 / "Zvelta").exists() and not dlls(tmp / "Other VST2/Zvelta"))
        put(in_bundle(one, vst3 / "Zvelta"), "copied by hand")
        put(vst2 / f"Zvelta/{one}.dll", "copied by hand")
        check("copies made by hand in Zvelta go too", run() == 0 and not (vst3 / "Zvelta").exists() and not (vst2 / f"Zvelta/{one}.dll").exists() and installed(one, vst3 / category[one]))
        check("same names of other makers untouched", all(f.read_text() == "not ours" for f in strangers))
        check("empty selection: everything that was installed is removed", run("/VST3=none /VST2=none") == 0 and not old3.exists())
        check("nothing selected, nothing installed: exit code 2", run() == 2)
        check("all again, exit code 0", run("/VST3=all /VST2=all") == 0 and all(installed(n) for n in names) and dlls() == sorted(names))

        print("uninstall")
        subprocess.run([str(app / "uninstall.exe"), "/S"], timeout=60)      # (starts a copy of itself and returns)
        for _ in range(100):
            if not registered() and not app.exists():
                break
            time.sleep(0.2)
        check("registry entries and folder are gone", registered() == 0 and not app.exists())
        check("plugins are gone", not (vst3 / "Zvelta").exists() and not dlls())
        check("other makers' plugins stay", all(f.exists() for f in strangers + [foreign, namesake]))
    print("FAILED" if failures else "PASSED")
    return failures > 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    finally:
        clear_registry()
