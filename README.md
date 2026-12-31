<p align="center">
  <img src="docs/hleb/icon.png" width="112" alt="Hleb icon">
</p>

<h1 align="center">hleb</h1>

<p align="center">
  A one-button game launcher. You press Play; it finds the game, picks the settings and keeps tuning them.
</p>

<p align="center">
  <img src="docs/hleb/menu.png" width="49%" alt="Hleb main menu">
  <img src="docs/hleb/settings.png" width="49%" alt="Hleb settings, Display section">
</p>

> Unofficial fan project. Not affiliated with, endorsed by or connected to Rockstar Games or Take-Two Interactive.
> No game files are included: you need your own, legally obtained copy of the game.

## Play

1. Download the zip from [Releases](https://github.com/CeleryMan3/hleb-launcher/releases/latest), unzip it into a folder of its own and start `Hleb Launcher.exe`. It finds the game on any drive.
2. Press Play. The first time, Hleb offers to install the emulator that fits your graphics card. You can also choose one in Settings → Emulator, or unzip your own into `Content\runtimes`.

The first start prepares shaders and takes a while. After each session, Hleb adjusts the settings for the next one, so play at least two minutes in the world.

## What it does

- **Finds the game.** It searches every drive for `game_scarlett_master.exe` and remembers the folder. Settings → Game lets you pick another folder or search again.
- **Picks the settings.** From your graphics card, video memory, processor and screen, it chooses the console profile, upscaler, render scale, texture detail and frame cap.
- **Keeps tuning.** It reads each session's frame rate and lowers or raises the settings for the next start. When the processor is the limit, it trims crowds, traffic and draw distance, and keeps a change only if it adds at least 5%.
- **Avoids known crashes.** It raises the NVIDIA driver's shader memory once, applies the emulators' published crash workarounds, and checks an emulator's files before starting it.
- **Installs and updates emulators.** Settings → Emulator downloads each one's newest release from its own page, checks it and replaces the old version. No git or build tools. Your saves, settings, key bindings and shader cache stay.
- **Keeps your saves apart.** Settings → Save game switches between your own progress and a 100% save. Switching never deletes either one. Your saves are backed up before a start, the last five kept.
- **Helps when something breaks.** Each message says what happened in plain words and has a button that fixes it or takes you there. Settings → Logs lists your last sessions with their frame rate, copies the latest logs so you can paste them in a chat (**Copy logs**, also in the crash message), and saves a report zip for a bug report: no saves, no game files, your user name removed.
- **Plays with others.** Servers lists the public servers of [AmericasM](https://americasm.tech), a separate multiplayer program, with their player counts. Join opens the AmericasM you installed on that server; Hleb doesn't contain or download it. The list is asked for when you open the page.
- **Says what limits your FPS.** While you play, Hleb measures the processor, the graphics card, video memory and the drive with Windows' own counters (no administrator rights). Settings → Performance then shows what held the frame rate back, how sure it is, and what to do about it. The measurements stay in `Content\logs\diagnostics` and go into the report zip.
- **Finds what the card spends its time on.** On a GTX 10 card, Hleb times one play session by itself: how many milliseconds of a frame go into trees, shadows, people, buildings and the rest. Nothing to press. Settings → Performance also says if the PC's memory runs slower than it can, or if the game is on a hard disk.
- **Keyboard and mouse, or a controller.** Both work in the launcher and in the game. English, French, Russian, Italian, Spanish and German.

## Emulators

Choose one in Settings → Emulator, or let Hleb choose. Each keeps its own shader cache and its own learned settings.

| Emulator | Cards |
|---|---|
| [Vodka](https://github.com/skuza-oss/vodka) | NVIDIA RTX, processor with AVX2 |
| [LarpCity](https://github.com/larpcity/larp) | NVIDIA RTX; AMD RX 6000 and newer, Intel Arc B-series with its `-amd` / `-arc` build |
| [PascalVODKA](https://github.com/CheatoOfficial/pascalvodka) | NVIDIA GTX 10 (6 GB or more), processor with AVX2 |

Already have Gimzzy? Hleb still runs it on NVIDIA RTX cards: put its folder in `Content\runtimes`. Hleb doesn't download or update it.

### GTX 1080 Ti and other GTX 10 cards

These cards have no mesh shaders, so the other emulators leave most of the world undrawn. Hleb picks PascalVODKA on them by itself, with FSR and frame generation paced to your screen.

- **Settings.** Hleb starts these cards at 50% render size and raises it if there is room. NVIDIA Reflex and far shadows are off, because [measurements on a real GTX 1080 Ti](https://github.com/vp-fraps/pascal-gtx10) gained frames that way.
- **Driver.** Use NVIDIA driver 582.78 or newer. A GTX 10 player had frequent crashes on a 560 driver and none on 582.78. Hleb warns you if yours is older.
- **Speed.** GTX 1080 Ti owners report about 18 to 30 real FPS at 1080p, with drops to 10–12 in the heaviest places. Frame generation then fills a 60 Hz screen from that.
- **First start.** People and buildings stay invisible until PascalVODKA has converted their shaders. It did that on one processor thread, which could take over an hour. Hleb swaps in a [multi-threaded build of the same converter](third_party/meshemu-conv): about 7 minutes on 16 threads, mostly during the first loading screen.
- **Known problems.** Some players still see lights that are too bright and a phone that is hard to read in daylight. These are PascalVODKA's own open issues.

Hleb was tested on a newer card pretending to be a GTX 1080 Ti, not yet on a real one. Reports are welcome: Settings → Logs → Save a report.

Cards older than that can't draw the game, and Hleb says so before it starts.

### Linux

Use a Wine with fast thread waits: GE-Proton with `WINEFSYNC=1`, or a kernel with ntsync (6.14 or newer). Without one, every wait between the game's threads goes through a second process. On a Ryzen 9 3900X with an RTX 5070 Ti, the same kind of scene went from 21 to 34 real FPS with GE-Proton 10-34 in place of Wine 11.23 on kernel 6.8. Hleb measures this before the first start and tells you. It makes no difference on Windows.

- The game folder must hold real files or hard links. GE-Proton shows symbolic links as something else, and the emulator then misses the game's own DLLs.
- NVIDIA's Linux driver loses what it saves in a shader cache past 4 GB. Hleb offers to delete one that has grown past it.

## Build

Visual Studio 2022 or clang-cl with the Windows SDK, plus CMake and Ninja:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The output is `build/out/Hleb Launcher.exe`.

Tests for the optimizer:

```
g++ -std=c++20 -I src/launcher tests/optimizer_test.cpp -o optimizer_test && ./optimizer_test
```

## License

GPL-3.0, see [LICENSE](LICENSE).

<sub>Hleb started from the launcher of [VI-AIO](https://github.com/elaaabozak/VI-AIO) by elaaabozak. It uses [miniz](https://github.com/richgel999/miniz) (MIT) and the Onest typeface (OFL).</sub>
