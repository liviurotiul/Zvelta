# Install

Downloads are on the [releases page](../../../releases).

## Windows (64-bit)

1. Close your DAW.
2. Run `Zvelta-<version>-windows-x64-setup.exe` and pick the plugins you want. The setup is not signed: if Windows shows a warning,
   click **More info**, then **Run anyway**.
3. Open the DAW and rescan. To update, run the new setup. To uninstall, use Settings, Apps, "Zvelta plugins".

## Linux (x86_64)

    tar xf Zvelta-<version>-linux-x86_64.tar.gz
    cd Zvelta-<version>-linux-x86_64
    ./install.sh

Then rescan in the DAW. Needs glibc 2.28 or newer and libX11, no root. To update, run the new `install.sh`. To uninstall, run
`~/.vst3/Zvelta/uninstall.sh`.

## Where the files go

| | Windows | Linux |
|---|---|---|
| VST3 | `C:\Program Files\Common Files\VST3\Zvelta` | `~/.vst3/Zvelta` |
| VST2 (optional) | `Zvelta` in the VST2 folder you choose | `~/.vst/Zvelta` |
| Settings | `%APPDATA%\Zvelta` | `~/.config/zvelta` |

Use VST3 if your DAW can load it. VST2 versions save the knob positions only, so Crater forgets a loaded snare file.

Octopussy has 150 ms of latency: use it on recorded tracks, not for playing live.

## Build from source

Linux (C++17 compiler, CMake 3.20, Ninja or Make, X11 development files):

    sh scripts/install.sh

Windows (MinGW-w64 g++, CMake 3.21, Ninja):

    cmake --preset windows-mingw
    cmake --build --preset windows-mingw
    powershell -ExecutionPolicy Bypass -File scripts\install.ps1

Tests (Python 3.8):

    python scripts/test.py

Packages (Windows needs NSIS 3):

    cmake --build --preset windows-mingw --target dist
    python packaging/package.py
