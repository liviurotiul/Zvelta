#!/usr/bin/env python3
"""Packs the plugins for users. Build the target "dist" first.

    python packaging/package.py                      build/dist -> build/packages/
    python packaging/package.py --dist D --out O     other folders

Windows: Zvelta-<version>-windows-x64-setup.exe (needs NSIS 3: https://nsis.sourceforge.io) and ...-windows-x64.zip
Linux:   Zvelta-<version>-linux-<processor>.tar.gz

Which plugins there are, their categories and the version all come from dist/plugins.json, so a new plugin needs no
change here. Python 3.8+, standard library only.
"""
import argparse
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE / "windows"))


def plugin_files(dist, info):
    """Every file of every plugin, relative to dist. Stops if the installers would miss one."""
    arch, windows = info["platform"], info["platform"].endswith("-win")
    files = []
    for p in info["plugins"]:
        name = p["name"]
        bundle = dist / "VST3" / f"{name}.vst3"
        wanted = bundle / "Contents" / arch / (name + (".vst3" if windows else ".so"))
        found = [f for f in bundle.rglob("*") if f.is_file()]
        if found != [wanted]:
            sys.exit(f"package.py: {bundle} must hold {wanted.relative_to(bundle)} and nothing else (installer.nsi installs one file per plugin)")
        files += [wanted, dist / "VST2" / (name + (".dll" if windows else ".so"))]
    for f in files:
        if not f.is_file():
            sys.exit(f"package.py: {f} is missing (build with ZVELTA_BUILD_VST2=ON)")
    return [f.relative_to(dist) for f in files]


def library_path(file):
    """The RPATH or RUNPATH of a 64-bit ELF file, or None."""
    b = file.read_bytes()
    if b[:6] != b"\x7fELF\x02\x01":
        return None
    start, (size, count) = struct.unpack_from("<Q", b, 32)[0], struct.unpack_from("<HH", b, 54)
    segments = [struct.unpack_from("<IIQQQQ", b, start + i * size) for i in range(count)]     # type, flags, offset, address, -, size
    for kind, _, offset, _, _, length in segments:
        if kind != 2:       # PT_DYNAMIC
            continue
        tags = dict(struct.unpack_from("<QQ", b, offset + i) for i in range(0, length, 16))
        for tag in (15, 29):        # DT_RPATH, DT_RUNPATH: an offset in the string table DT_STRTAB (5)
            if tag in tags:
                at = next(tags[5] - s[3] + s[2] for s in segments if s[0] == 1 and s[3] <= tags[5] < s[3] + s[5]) + tags[tag]
                return b[at:b.index(b"\0", at)].decode(errors="replace")
    return None


def texts(info):
    """The text files of the packages: how to install, and the licences."""
    system = "windows" if info["platform"].endswith("-win") else "linux"
    names = "\n".join(f"  {p['name']:<12} {p['category']}" for p in info["plugins"])
    readme = (HERE / system / "README.txt").read_text(encoding="utf-8").replace("@VERSION@", info["version"]).replace("@PLUGINS@", names)
    own = "".join(f.read_text(encoding="utf-8") + "\n\n" for f in sorted(REPO.glob("LICENSE*")))
    vst3 = (REPO / "third_party/pluginterfaces/LICENSE.txt").read_text(encoding="utf-8")
    licences = own + "The plugins contain code of the VST3 interfaces (pluginterfaces), under this licence:\n\n" + vst3
    if system == "windows":     # linked in with -static
        licences += "\n\nThe plugins also contain the runtime of the compiler, MinGW-w64:\n\n" + (HERE / "windows/MINGW_LICENSES.txt").read_text(encoding="utf-8")
    return {"README.txt": readme, "LICENSES.txt": licences}


def make_zip(target, dist, info, files):
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for f in files:
            z.write(dist / f, f"{target.stem}/{f.as_posix()}")
        for name, text in texts(info).items():
            z.writestr(f"{target.stem}/{name}", text.replace("\n", "\r\n"))


def make_tar(target, dist, info, files):
    top = target.name[:-len(".tar.gz")]
    with tarfile.open(target, "w:gz") as t:
        def add(name, data, mode, mtime):
            e = tarfile.TarInfo(f"{top}/{name}")        # owner root, no names of the build machine
            e.size, e.mode, e.mtime = len(data), mode, mtime
            t.addfile(e, io.BytesIO(data))
        for f in files:
            add(f.as_posix(), (dist / f).read_bytes(), 0o755, int((dist / f).stat().st_mtime))
        now = int((dist / "plugins.json").stat().st_mtime)
        add("plugins.json", (dist / "plugins.json").read_bytes(), 0o644, now)
        for name, text in texts(info).items():
            add(name, text.encode(), 0o644, now)
        for name in ("install.sh", "uninstall.sh"):
            add(name, (HERE / "linux" / name).read_bytes().replace(b"\r\n", b"\n"), 0o755, now)


def find_makensis(given):
    for c in (given, shutil.which("makensis"), *(Path(os.environ[v]) / "NSIS/makensis.exe" for v in ("ProgramFiles(x86)", "ProgramFiles") if v in os.environ)):
        if c and Path(c).is_file():
            return str(Path(c).resolve())
    sys.exit("package.py: makensis was not found. Install NSIS 3 (https://nsis.sourceforge.io, or: winget install NSIS.NSIS),\n"
             "pass --makensis <file>, or make only the zip with --no-installer.")


def win(path):
    """The Python of MSYS2 writes paths with /, which NSIS does not understand everywhere."""
    return str(path).replace("/", "\\")


def make_installer(target, dist, info, makensis, legacy_vst2=None):
    """legacy_vst2: a folder in place of C:\\VST; makes the test variant that needs no administrator."""
    import art
    with tempfile.TemporaryDirectory() as tmp:
        art.draw(tmp)
        (Path(tmp) / "LICENSES.txt").write_text(texts(info)["LICENSES.txt"], encoding="utf-8")
        lines = [f'!define VERSION "{info["version"]}"', f'!define DIST "{win(dist)}"', f'!define GENERATED_DIR "{win(tmp)}"',
                 f'!define OUT_FILE "{win(target)}"', f'!define LEGACY_VST2 "{win(legacy_vst2 or "C:/VST")}"', "!macro EachPlugin ACTION"]
        lines += [f'  !insertmacro ${{ACTION}} "{p["name"]}" "{p["category"]}" {int(p["installVst2"])}' for p in info["plugins"]]
        generated = Path(tmp) / "plugins.nsh"
        generated.write_text("\n".join(lines + ["!macroend", ""]), encoding="utf-8")
        cmd = [makensis, "-V2", "-WX", "-INPUTCHARSET", "UTF8", f"-DGENERATED={win(generated)}"] + (["-DTEST"] if legacy_vst2 else [])
        if subprocess.run(cmd + [win(HERE / "windows/installer.nsi")]).returncode:
            sys.exit("package.py: makensis failed")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--dist", type=Path, default=REPO / "build/dist")
    ap.add_argument("--out", type=Path, help="default: the folder packages next to dist")
    ap.add_argument("--makensis", help="the NSIS compiler, if it is not found by itself")
    ap.add_argument("--no-installer", action="store_true", help="Windows: only the zip")
    a = ap.parse_args()
    dist = a.dist.resolve()
    out = (a.out or dist.parent / "packages").resolve()
    if not (dist / "plugins.json").is_file():
        sys.exit(f"package.py: {dist / 'plugins.json'} not found. Build the target dist first (cmake --build build --target dist).")
    info = json.loads((dist / "plugins.json").read_text(encoding="utf-8"))
    files = plugin_files(dist, info)
    for f in files:     # it would show folders of this computer, and the plugin would look for libraries there
        path = library_path(dist / f)
        if path:
            sys.exit(f"package.py: {f} looks for libraries in {path} (RPATH). Some compilers, conda's for example, add that by themselves.\n"
                     "Build with the compiler of your distribution, or remove it from the files in dist: patchelf --remove-rpath <file>")
    system = {"x86_64-win": "windows-x64", "arm64-win": "windows-arm64"}.get(info["platform"]) or "linux-" + info["platform"].replace("-linux", "")
    base = f"{info['suite']}-{info['version']}-{system}"
    out.mkdir(parents=True, exist_ok=True)
    made = []
    if system.startswith("linux"):
        made.append(out / f"{base}.tar.gz")
        make_tar(made[-1], dist, info, files)
    else:
        made.append(out / f"{base}.zip")
        make_zip(made[-1], dist, info, files)
        if system == "windows-x64" and not a.no_installer:
            made.append(out / f"{base}-setup.exe")
            make_installer(made[-1], dist, info, find_makensis(a.makensis))
    for f in made:
        print(f"{f}   {f.stat().st_size / 1e6:.1f} MB, {len(info['plugins'])} plugins")


if __name__ == "__main__":
    main()
