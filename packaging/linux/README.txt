Zvelta @VERSION@ for Linux

INSTALL    ./install.sh                     all plugins, for you, to ~/.vst3/Zvelta. No root needed.
           ./install.sh --only Prism,LBass  some of them
           sudo ./install.sh --system       for all users, to /usr/local/lib/vst3/Zvelta
           ./install.sh --help              more: VST2, other folders
           Then let your DAW scan for plugins again.
UPDATE     The same command with the new version.
UNINSTALL  ~/.vst3/Zvelta/uninstall.sh      also works without this folder
BY HAND    Copy the folders inside VST3 to ~/.vst3

Needed: a 64-bit distribution with glibc 2.28 or newer (Debian 10, Ubuntu 20.04, Fedora 29, RHEL 8 and later) and libX11.
Settings are in ~/.config/zvelta.

PLUGINS
@PLUGINS@
