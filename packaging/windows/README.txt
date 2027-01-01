Zvelta @VERSION@ for Windows (64-bit)

INSTALL BY HAND
1. Close your DAW.
2. Copy the folders inside "VST3" to
       C:\Program Files\Common Files\VST3\Zvelta
   (create the folder "Zvelta"; Windows asks for administrator rights).
3. Start your DAW and let it scan for plugins.

Every plugin is a folder that ends in .vst3. Copy the whole folder, not only the file in it.
If an early version of a plugin is in a folder such as VST3\Synths, delete it there, or your DAW finds the plugin twice.

"VST2" has the same plugins as .dll files. You need them only if your host cannot load VST3; copy them to the folder
your host scans for VST2 plugins.

UPDATE     Copy the new folders over the old ones, with the DAW closed.
UNINSTALL  Delete the folders you copied. Settings are in %APPDATA%\Zvelta.

The setup program (Zvelta-@VERSION@-windows-x64-setup.exe) does all this for you.

PLUGINS
@PLUGINS@
