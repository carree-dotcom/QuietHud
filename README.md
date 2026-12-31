# QuietHud

A mod for GTA VI build 1.0.2.1 (offline, single player), loaded as a DLL by Vodka Continued.

- **Minimap:** hidden in a vehicle until D-pad down is pressed.
- **Destination marker:** the marker of your destination, or of the running mission's route, is drawn at any distance.

**Status:** passes its offline checks, not yet tested in the running game. It changes game code in memory, so crashes are possible. On any other build it should change nothing.

## Install

Close the game and copy `QuietHud.dll` and `QuietHud.ini` to the `mods` folder of Vodka Continued. Delete them to uninstall. Settings are explained in `QuietHud.ini`; the mod writes `QuietHud.log` beside the DLL.

## Build

1. Extract [llvm-mingw](https://github.com/mstorsjo/llvm-mingw/releases) `20261215-ucrt-x86_64` into `tools/llvm-mingw-dl/`.
2. Run `./build.sh` from Git Bash. The result is in `build/`.

## Offline test

`tests/offline.cpp` maps the game file without starting it and calls its HUD code with made-up data. From Git Bash, with the compiler's `bin` folder in `PATH`:

```sh
x86_64-w64-mingw32-clang++ -std=c++20 -O1 -fms-extensions -static tests/offline.cpp -o build/offline.exe
./build/offline.exe 'path\to\game_scarlett_master.exe' 'full\path\to\build\QuietHud.dll'
```

## Credits

Finding and detouring the title is adapted from [x3GPS](https://github.com/Alexr03/x3GPS) (MIT, see `THIRD-PARTY.txt`). The HUD visibility tree layout comes from the notes of [VISE](https://github.com/letilav0/VISE).
