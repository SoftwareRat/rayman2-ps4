rayman2-pc-sdl @VERSION@ for macOS 11 or newer, Intel and Apple silicon
https://github.com/Torisutan/rayman2-pc-sdl

An engine for Rayman 2: The Great Escape, built from a decompilation of the PC version. No game data is
included: you need your own copy of the PC game (GOG release), installed. The installer runs on Windows;
copy the installed game folder (the one with Data in it) to the Mac.

Install
1. Drag rayman2-pc-sdl into Applications and open it there.
2. macOS says it cannot check the app, because it is not registered with Apple (that costs a yearly fee).
   Open System Settings, Privacy & Security, scroll down and choose Open Anyway. On macOS 14 and older:
   right-click the app and choose Open. This is needed once.
3. Choose the game folder when the game asks for it. It is only read, and it has to stay where it is.

Port Options in the main menu: under Graphics choose the renderer, OpenGL (the default) or Metal. Modern
graphics, anti-aliasing, render scale and anisotropy need Metal.

Settings, saves and logs: ~/Library/Application Support/UbiSoft/Rayman 2. Attach the newest log to a bug
report. In the Finder: Go, Go to Folder.

Tested on an Intel Mac. Reports from Apple silicon are welcome on GitHub.

Rayman is a trademark of Ubisoft. This project is not affiliated with or endorsed by Ubisoft.
