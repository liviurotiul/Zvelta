# Zvelta

Twelve audio plugins for heavy music: six effects for guitar, bass and whole mixes, five synths and a drum library.
VST3 (and VST2) for Windows and Linux, free and open source. Every plugin looks like a small machine of its own, drawn in pixels,
and its screen shows what the sound is doing.

![All twelve plugins](screenshots/_contact_sheet.png)

## The plugins

| | What it does | Presets |
|---|---|---|
| **Effects** | | |
| [LBass](plugins/lbass) | Makes a bass audible under guitars: overtones, growl, pick attack and an even low end. | 15 |
| [Octopussy](plugins/octopussy) | Adds one and two octaves below a guitar, also on chords, or retunes it by 1 to 12 semitones (drop D to drop C, E to B standard). It answers 150 ms late, so it is for recorded tracks, not for playing live. | 17 |
| [Scalpel](plugins/scalpel) | A boost with gate for in front of the amp: cuts the boom, pushes the pick. Set it to your lowest string, E2 down to D1. | 14 |
| [Neon Rack](plugins/neonrack) | 80s studio rack for clean guitar: compressor, chorus, echo in time with the song, plate reverb. 8 styles. | 21 |
| [Kaleido](plugins/kaleido) | Pitch shifter that feeds back into itself: chorus, falling and rising trails, broken lo-fi. Hold HOLD and the trails feed themselves. | 19 |
| [Patina](plugins/patina) | Plays your track through 18 devices (cassette, vinyl, radio, phone, old sampler, empty arena ...). One knob from clean to full. | 18 |
| **Instruments** | | |
| [Bigfoot](plugins/bigfoot) | Analog-style synth with a ladder filter: basses, leads, brass, pads. WALK plays riffs from one held key. | 36 |
| [Plastikeys](plugins/plastikeys) | 80s home keyboard and phase distortion: digital basses, electric pianos, toy sounds. | 36 |
| [Prism](plugins/prism) | Digital synth: supersaws, wavetables, FM, arpeggios, plucks, basses. | 37 |
| [Hellforge](plugins/hellforge) | Distorted synth for riffs next to down-tuned guitars, with gate and stutter patterns. | 44 |
| [Epoch](plugins/epoch) | Film-score synth: pads, choirs, brass, hits, risers that end on the beat, drones. | 64 |
| [Crater](plugins/crater) | 43 dark drum hits, one per key: snare bombs, impacts, risers, swells, techno kicks. Risers and swells land on the bar. Takes your own snare WAV. [Sound list](docs/crater_sound_list.md) | 10 |

Point at any knob for half a second and it explains itself. A click on a preset's name opens the list, a click on the handwritten
*zvelta* opens window size, undo and A/B. What changed from version to version is in the [changelog](CHANGELOG.md).

| The preset list, here in Epoch | Kaleido while HOLD is down |
|---|---|
| ![Preset list](screenshots/Epoch_browser.png) | ![Kaleido, HOLD](screenshots/Kaleido_hold.png) |

## Install

Get the newest version from the [releases page][releases].

### Windows (64-bit)

1. Close your DAW.
2. Start `Zvelta-<version>-windows-x64-setup.exe`, tick the plugins you want, click Next.
3. Start the DAW and let it scan for plugins. They are listed under the vendor Zvelta.

### Linux (x86_64)

    tar xf Zvelta-<version>-linux-x86_64.tar.gz
    cd Zvelta-<version>-linux-x86_64
    ./install.sh

Then let your DAW scan for plugins. No root needed. Some plugins only: `./install.sh --only Prism,LBass`.
You need glibc 2.28 or newer (Debian 10, Ubuntu 20.04, Fedora 29, RHEL 8 and later) and libX11. Under Wayland the windows run
through XWayland.

## Questions

**Windows says "Windows protected your PC".** The setup is not signed, because a certificate costs money every year. Click **More info**,
then **Run anyway**. If you want to be sure the file is intact, compare `Get-FileHash <file>` in PowerShell with `SHA256SUMS`
on the releases page.

**Where do the files go?**

| | Windows | Linux |
|---|---|---|
| VST3 | `C:\Program Files\Common Files\VST3\Zvelta` | `~/.vst3/Zvelta` |
| VST2 (only if you ask for it) | `Zvelta` in the VST2 folder you choose | `~/.vst/Zvelta` |
| Settings | `%APPDATA%\Zvelta` | `~/.config/zvelta` |

**VST3 or VST2?** VST3, if your DAW can load it. VST2 versions keep the knob positions only: Crater forgets your snare file, and some old
projects open with new settings or on another patch.

**How do I update?** Run the new setup or the new `install.sh`. It replaces the files where they are.

**Will my old projects sound the same?** They open with the same presets and settings, and new features stay off. Some sound a little
different because bugs were repaired, a few noticeably. The honest list is in the [changelog](CHANGELOG.md#old-projects).

**How do I get rid of it?** Windows: Settings, Apps, "Zvelta plugins". Linux: `~/.vst3/Zvelta/uninstall.sh`. To remove a single
plugin on Windows, run the setup again and untick it. Your settings stay.

**Is there a Mac version?** No.

**Can I install without the setup?** Yes: unpack `Zvelta-<version>-windows-x64.zip` and follow its `README.txt`. For unattended
installs: `setup.exe /S /VST3=Prism,LBass /VST2=none`. Installed plugins that are not in the list are removed. All options are at the top
of [installer.nsi](packaging/windows/installer.nsi), for Linux in `./install.sh --help`.

## What has been tested

- Windows 11, built with MinGW-w64: automated tests of every plugin, and programs that load the finished VST3 and VST2 files as a host does.
- Linux: built and tested the same way on Ubuntu.
- **Not tested:** macOS (there is no version), Visual Studio (a preset exists, nobody has compiled it), and most DAWs. The current versions
  have hardly been used in real hosts yet.
- The sound was checked by measurement. Trust your ears, and please open an issue if something is wrong.

## For developers

```
common/      shared code: parameters and state, DSP library, pixel GUI toolkit, VST2 and VST3 wrappers
plugins/     one folder per plugin: sources and tests
tools/       test library and the programs that check editors and finished plugins
scripts/     build-and-install scripts, test runner
packaging/   setup, archives and their tests
docs/        Crater's sound list
```

Everything is C++17 without a framework. The only third-party code is Steinberg's VST3 interface headers
([third_party](third_party/README.md)).

### Build and install from the sources

**Linux**, one command. It says what is missing and how to install it on your distribution (needed: a C++17 compiler, CMake 3.20 or newer,
Ninja or Make, the X11 development files):

    sh scripts/install.sh                        # or: sh scripts/install.sh --only Prism,LBass

**Windows**, with MinGW-w64 g++, CMake 3.21 or newer and Ninja in the PATH:

    cmake --preset windows-mingw
    cmake --build --preset windows-mingw
    powershell -ExecutionPolicy Bypass -File scripts\install.ps1         # -Only Prism,LBass  for some plugins

`install.ps1` installs to the same folders as the setup and keeps the replaced version in `Documents\Zvelta\Replaced`.
Its options: `Get-Help .\scripts\install.ps1 -Detailed`.

### Test

Needs Python 3.8 or newer and a build in `build/` (on Linux: `cmake --preset linux`, then `cmake --build --preset linux`;
presets need CMake 3.21).

    python scripts/test.py                       # all plugins
    python scripts/test.py Prism --no-cpu        # one plugin, without the CPU benchmarks
    python scripts/test.py --formats             # also loads the finished VST3 and VST2 files as a host does

One plugin in a build folder of its own:

    cmake -S . -B build/dev/prism -G Ninja -DONLY_PLUGINS=prism
    ninja -C build/dev/prism
    python scripts/test.py Prism --build-dir build/dev/prism

### Packages and releases

    cmake --build --preset windows-mingw --target dist      # or: --preset linux
    python packaging/package.py                             # -> build/packages/  (Windows: needs NSIS 3)
    python packaging/windows/test_installer.py              # Windows: tests the setup in a temporary folder, no admin
    sh packaging/linux/test_install.sh build/packages/*.tar.gz

New plugins appear in all packages by themselves. To publish a version, set `VERSION` in `CMakeLists.txt`, commit, and push a tag such as
`v1.0.0`. GitHub then builds, tests and publishes the setup, the zip, the tar.gz and `SHA256SUMS`. A release needs all tests to pass.

## Credits and license

Zvelta is a vibecoded hobby project. It is not a company, only a made-up name that looked good in handwriting.

License: [GPL-3.0](LICENSE). You may use, change and share the plugins; whoever passes on a changed version has to pass on its source
too. Music you make with them is yours. VST is a trademark of Steinberg Media Technologies GmbH.

[releases]: ../../releases/latest
