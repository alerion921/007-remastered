<p align="center">
  <img src="launcher/icon-512.png" alt="007 Remastered" width="160">
</p>

<h1 align="center">007 Remastered</h1>

An unofficial Windows launcher for Xbox-era Bond games, using static recompilation to build native PC versions
from your own game files. Each game has its own source project and launcher tab.

[Getting started](#getting-started) · [Features](#features) · [Project layout](#project-layout) ·
[Credits](#credits) · [License](#license)

> [!IMPORTANT]
> You need a supported, legally acquired Xbox copy of each game you want to play. The game disc images and
> executables needed to build and play are not supplied by this repository.

## Games

| Game | Project | Supported discs |
|---|---|---|
| 007: NightFire | Main project | [Disc metadata](games/nightfire/metadata/game.json) |
| 007: Agent Under Fire | Playable; not all missions or multiplayer have been tested | [Disc metadata](games/auf/metadata/game.json) |
| 007: Everything or Nothing | Native PC port | [Disc metadata](games/eon/metadata/game.json) |
| 007: From Russia with Love | Native PC port | [Disc metadata](games/frwl/metadata/game.json) |
| GoldenEye: Rogue Agent | Experimental, in development | [Disc metadata](games/rogueagent/metadata/game.json) |

The metadata lists recognized disc versions and hashes. Features and compatibility vary by game.

## Getting started

You need 64-bit Windows 10 or 11, an internet connection, and a supported Xbox disc image (`.iso`) or a folder
containing the disc's files.

### 1. Get the launcher

Check the [releases page](https://github.com/alerion921/007-remastered/releases) for a `007Remastered.exe`
download. If one is not available, build it from this repository:

1. Install [Git for Windows](https://git-scm.com/download/win), [Node.js LTS](https://nodejs.org/), and
   [Visual Studio 2022](https://visualstudio.microsoft.com/vs/community/) with the **Desktop development with C++**
   workload, the Windows SDK, and **C++ Clang Compiler for Windows**.
2. In Command Prompt, run:
   ```bat
   git clone https://github.com/alerion921/007-remastered.git
   cd 007-remastered
   build-launcher.bat
   ```
3. Run `007Remastered.exe` from the repository folder. The build script can offer to install missing tools or
   Visual Studio components and may request administrator approval.

### 2. Install a game

1. Open the game's tab and select your disc image or its extracted files. Alternatively, place an image beside
   the launcher, or put the files in `assets\nightfire`, `assets\auf`, `assets\eon`, `assets\frwl`, or
   `assets\rogueagent` beside it.
2. Accept the displayed Microsoft license terms and select **Install**. The launcher uses its bundled source,
   downloads build tools and dependencies as needed, and builds the game locally. The first build can take a
   considerable amount of time.
3. Select **Play** when the build finishes.

New installations normally keep game data and launcher settings beside the executable; older installations can
retain launcher settings in AppData until portable mode is enabled. Keep your original disc files accessible:
the launcher may link to them rather than copy them.

To update a launcher built from this checkout, run `git pull` and `build-launcher.bat` again, then use the
launcher to update or rebuild a game when offered.

## Features

- Game-specific graphics, display, input and quality-of-life settings, including mouse and keyboard support.
- NightFire enhancements include configurable rendering, texture packs, story co-op and multiplayer options.
- A launcher library with per-game installation, settings, texture tools and updates. Texture pack support differs
  by game; Everything or Nothing currently exports textures rather than loading the generated pack in-game.
- A multiplayer server browser for NightFire and Agent Under Fire, and an option to host a master server.

See the individual project documentation for game-specific features and limitations:
[Agent Under Fire](games/auf/project/README.md), [Everything or Nothing](games/eon/project/README.md), and
[From Russia with Love](games/frwl/project/README.md).

## Project layout

| Path | Contents |
|---|---|
| `games/<game>/project/` | Each game's source, configuration and project-specific license |
| `games/<game>/metadata/` | Launcher game and toolchain configuration |
| [`games/GAME_SOURCES.md`](games/GAME_SOURCES.md) | Sources and pinned revisions for the included upstream projects |
| `sdk/` | Shared runtime, recompiler and launcher service used by NightFire and Rogue Agent |
| [`sdk/launcher/`](sdk/launcher/README.md) | Launcher service and build-system details |
| `launcher/electron/` | Electron launcher, interface and source-bundle packaging |
| `build-launcher.bat` | Windows launcher build and packaging entry point |

Agent Under Fire, Everything or Nothing and From Russia with Love each include their own SDK under their project
folder. The launcher packages the local game and SDK sources as Git bundles; CMake can fetch additional libraries.

## Credits

- [papand7/007-NightFire-Remastered](https://github.com/papand7/007-NightFire-Remastered) and Harry's
  [NightFire](https://github.com/hk21x/nightfire-recomp) and
  [Agent Under Fire](https://github.com/hk21x/007-agentunderfire-recomp) projects.
- [Everything or Nothing](https://github.com/hk21x/007eon-recomp) by Harry and
  [From Russia with Love](https://github.com/TGP482/007FRWL-XBERecomp) by TGP482.
- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) by TGP482 and the associated runtime projects.

## License

The project is distributed under the [MIT License](LICENSE). Included game projects and SDKs retain their own
copyright notices and licenses; see their `LICENSE` files, including the [shared SDK license](sdk/LICENSE), and
[game source provenance](games/GAME_SOURCES.md).

Other components have separate terms: for example, the
[Sour Gummy font](games/nightfire/project/third_party/fonts/OFL.txt) uses the SIL Open Font License,
[stb_truetype](games/nightfire/project/third_party/stb/stb_truetype.h) includes its license in the header,
[SMAA](sdk/runtime/gpu/smaa/LICENSE.txt) has its own notice, and
[LLVM](sdk/tools/LLVM-LICENSE.txt) uses the Apache License 2.0 with LLVM exceptions. The
[DirectX-Headers notice](sdk/runtime/compat/DIRECTX-HEADERS-LICENSE.txt) covers attributed compatibility
definitions. Build-time downloads and packaged dependencies may have additional license requirements; consult
their own notices before redistribution.

007, James Bond and the named games belong to their respective owners. This project is not affiliated with or
endorsed by them.
