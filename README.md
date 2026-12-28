# Nemesis Reborn

A readable C++ reconstruction of *Nemesis of the Roman Empire* (2004), together with a set of mods that bring the
game to modern machines: windowed play, any resolution, a scaled main menu, smooth scrolling and zoom, smoother
unit motion, flowing water, and move orders that set which way an army faces.

The source was recovered from the retail executable and checked function by function against it in an emulator.

**No game files are included.** Building anything here needs your own copy of the game. It must be the English
retail release at **version 1.01**, the version the game reports in its main menu and in multiplayer. Copies with
patch 1.02 applied, other languages and the demo won't work: the mods and the recovered source are tied to the
addresses of that exact `tpw.exe`.

## Layout

| Path | What it is |
|---|---|
| `src/nemesis/<layer>/<Module>.h/.cpp` | The game's source, one module per original class or subsystem, layered `platform` → `base` → `graphics`/`resource` → `world` → `engine` → `game` → `ui`/`editor` → `app` (plus `media` and `network`) |
| `src/nemesis/stl/` | The STLport containers the game was built with |
| `src/mod/` | The mods (see below) |
| `tools/build.py` | Builds `Nemesis.exe` from your `tpw.exe` and the mods |
| `tools/addresses.txt` | Addresses in `tpw.exe` of the game functions, variables and imports the mods use, and of the functions they replace |
| `tools/runtime.cpp` | Small helpers (`memcpy`, `_ftol2`, ...) the modern compiler may call that the 2004 exe lacks |
| `tools/include/` | An empty `malloc.h` the compiler's SSE headers want |
| `docs/compiler-gaps.md` | Functions whose source could not be proven identical to the original, because a modern compiler cannot reproduce the code Visual C++ 6 generated for them |

## The mods

| File | What it does |
|---|---|
| `display.cpp`, `screen.cpp` | Windowed play and free resolutions: the game draws into a 16-bit picture of its own that is copied to the window |
| `camera.cpp`, `scrolling.cpp` | The map is drawn off-screen and shown at any position and zoom, once per monitor refresh; arrow keys and screen-edge scrolling |
| `scaler.cpp` | The picture scaler used for zoom and the menus (SSE2, multi-threaded) |
| `menus.cpp`, `options.cpp` | The main menu enlarged to the window; a "Windowed" option and a resolution setting of its own |
| `keys.cpp` | Focus, Alt+Enter, the mouse wheel, Escape and the clipboard keys |
| `layout.cpp`, `bars.cpp` | Dialog controls that stretch with the screen; the top bar filled on screens wider than 1600 pixels |
| `motion.cpp` | Units move every frame instead of about 7 steps a second |
| `formation_orders.cpp` | Directed move orders: right-click on the ground and drag to choose which way the army faces when it arrives. While the button is held, the map shows where every soldier will stand, an arrow for the front, and blocked places in red. The facing travels inside the game's own move command, so saved games and replays keep it, and commands without one read as before; in multiplayer every player needs this build |
| `water.cpp` | Animated terrain cross-fades between frames instead of switching every 200 ms |
| `redraw.cpp`, `visibility.cpp`, `zoommap.cpp` | Tables the game sized for screens up to 2048 pixels, made large enough for any resolution |

## How the build works

`Nemesis.exe` is your original `tpw.exe` plus one extra section, `.nemesis`, holding the compiled mods. A game
function a mod defines again gets a jump to the mod's version written over its first bytes; everything else runs
the game's original machine code. `tools/build.py` explains the details in its docstring.

The source in `src/nemesis` is the reference the mods are written against: mods include its headers to use the
game's classes, and `tools/addresses.txt` tells the build where those functions and variables are in `tpw.exe`.

## Building

You need:

- Windows, and Python 3.8 or later (no packages needed).
- **Visual C++ 14.0** (the C++ tools of Visual Studio 2015), installed in its default folder
  `C:\Program Files (x86)\Microsoft Visual Studio 14.0\VC`, or set `NEMESIS_VC` to its `VC` folder.
  No Developer Command Prompt or `vcvars` is needed: the script sets up the compiler's environment itself.
- The **Windows 10 SDK** headers (checked with 10.0.22621.0; the newest installed one is used otherwise), or set
  `NEMESIS_SDK` to a versioned folder such as `C:\Program Files (x86)\Windows Kits\10\Include\10.0.22621.0`.
- Your own retail **`tpw.exe`**, English version 1.01 (not patched to 1.02). Only this file is accepted, with SHA-256
  `EE167D152AA8C0AFBF9937A676574C2F8BEDF1E5344531B2542376AD0E6D22FA`; the build refuses any other file.

Then:

```
mkdir original
copy "C:\path\to\your\game\tpw.exe" original\
python tools\build.py
```

This writes `build\Nemesis.exe` (and `build\Nemesis.names.txt`, where each mod function landed, for a debugger).
Copy `Nemesis.exe` into the game's folder, next to `tpw.exe`, and start it from there. Your `tpw.exe` is never
changed.

Options:

```
python tools\build.py --exe D:\Games\Nemesis\tpw.exe --out D:\Games\Nemesis\Nemesis.exe
python tools\build.py src\mod\display.cpp src\mod\screen.cpp      # only some mods
```

When a mod starts using a game function or variable that is not yet in `tools/addresses.txt`, the build stops with
`unresolved: <symbol>`; add the symbol and its address there.
