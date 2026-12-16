<p align="center">
  <img src="launcher/icon-512.png" alt="007 Remastered" width="160">
</p>

<h1 align="center">007 Remastered</h1>

<p align="center">
  Five Xbox-era Bond games, recompiled to run natively on PC, from one launcher.<br>
  Modern graphics, mouse and keyboard, co-op and multiplayer: built on your PC from your own copy of each game.
</p>

<p align="center">
  <a href="https://github.com/alerion921/007-remastered-launcher/releases/latest"><b>Download</b></a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="#features">Features</a> ·
  <a href="BUILDING.md">Building from source</a>
</p>

> [!IMPORTANT]
> **No game files are included.** Each game is built from your own copy of it (the Xbox disc image, or the disc's
> files). This repository holds only source code.

## The games

| Game | Status | Platforms |
|---|---|---|
| **007: NightFire** | Remastered, the main project | Windows |
| **007: Agent Under Fire** | Playable | Windows |
| **007: Everything or Nothing** | Playable | Windows |
| **007: From Russia with Love** | Playable | Windows |
| **GoldenEye: Rogue Agent** | In development | Windows |

Each game has its own tab in the launcher. The launcher carries every game's source, so installing one needs no
download except the build tools (Clang, CMake, Ninja and the Windows SDK, fetched once and shared by all the games).

## Getting started

You need **Windows 10 or 11 (64-bit)** and your own copy of the game: the Xbox disc image (`.iso`) or the disc's files.

### 1. Get the launcher

**Option A: download it.** If there's a release, download **`007Remastered.exe`** from the
[Releases page](https://github.com/alerion921/007-remastered-launcher/releases) and put it in its own folder, for
example `C:\Games\007`. Then go to step 2.

**Option B: build it yourself** (always works, takes about 10 minutes the first time):

1. Install these, keeping their default settings:
   - [Git](https://git-scm.com/download/win)
   - [Node.js](https://nodejs.org), the **LTS** version
   - [Visual Studio 2022 Community](https://visualstudio.microsoft.com/vs/community/). In the installer, tick
     **Desktop development with C++**, then under **Individual components** also tick
     **C++ Clang Compiler for Windows**.
2. Open a Command Prompt where you want the project, and download it:
   ```
   git clone https://github.com/alerion921/007-remastered-launcher.git
   cd 007-remastered-launcher
   ```
3. Build the launcher:
   ```
   build-launcher.bat
   ```
   When it's done, **`007Remastered.exe`** is in the same folder.

### 2. Install a game

1. Run **`007Remastered.exe`** and open the game's tab at the top.
2. Choose your disc image or the folder with the disc's files. (Or put them in `assets\nightfire`, `assets\auf`,
   `assets\eon` or `assets\frwl` beside the launcher, and it finds them by itself.)
3. Press **Install**. The launcher downloads the build tools once (Clang, CMake, Ninja and parts of the Windows SDK,
   shared by all the games) and builds the game on your PC from your disc. The first build of each game takes 30 to
   90 minutes; updates after that only rebuild what changed.
4. Press **Play**.

Everything stays in the launcher's folder: your installs, saves and settings. Nothing is installed into Windows, and
the whole folder can be moved or copied to another PC.

**To update** when you built the launcher yourself: run `git pull`, then `build-launcher.bat` again. The launcher
then offers each game's update.

## Features

### NightFire

**Graphics**
- Vulkan renderer with **ray traced** lighting, shadows and reflections (RTX-class graphics cards).
- **HD textures:** your own copy's textures upscaled 4x by AI on your PC.
- **Styles:** Original, Enhanced, Toon, Retro and Noir, switched live from the menu.
- Any resolution, ultrawide screens, field of view, HDR, and frame rates past 60.
- TAA, SMAA, FXAA, FSR 2, NVIDIA DLSS and DLAA.
- Richer explosions, water, snow, ambient occlusion, bloom, fog and optional motion blur; ragdolls; upscaled movies.

**Controls**
- PC-shooter mouse aiming with aim down sights, sprint and hold-to-crouch.
- A **weapon bar** with the number keys 1 to 9 picking weapons and gadgets.
- Custom crosshairs and hit effects.
- Every key rebindable.
- Xbox, PlayStation and Switch controllers with rumble.
- Steering wheels with force feedback for the driving missions.

**Play together**
- **Story co-op** in split screen or over the network.
- **Multiplayer** over LAN or online through a master server, with AI bots and teams.

**Menus and more**
- Modern menus made for the mouse, with every setting inside the game.
- 19 achievements, a photo mode, screenshots (F12), a performance overlay and quick restart.
- Discord status.

### The other games

- **Agent Under Fire:** ray tracing, aim down sights, story co-op, LAN multiplayer, modern menus and achievements.
- **Everything or Nothing** and **From Russia with Love:** native PC ports with widescreen, high resolutions, mouse
  and keyboard and modern graphics options, from their original projects.
- **Rogue Agent:** an early port, in progress.

### The launcher

- One tab per game: **Install**, **Play** and **Update**.
- Every setting is available outside the game too.
- **HD Textures:** collect every texture with one button, then make your HD pack with one click.
- **Your music** as the soundtrack.
- **Servers:** a multiplayer server browser, or host a master server on your own PC.

## Building from source

For developers. Players only need the launcher.

```
git clone https://github.com/alerion921/007-remastered-launcher.git
```

Then see [BUILDING.md](BUILDING.md) to build NightFire or the launcher, and [COMBINED.md](COMBINED.md) for local
multiplayer tests and releasing.

| Folder | What it is |
|---|---|
| `src/`, `config/` | NightFire's port: hooks, features and the recompiler's settings |
| `sdk/` | The runtime and recompiler every game builds on, and the launcher's core (`sdk/launcher`) |
| `launcher/` | The 007 Remastered launcher (Electron) and each game's launcher settings (`launcher/games`) |
| `third_party/` | The other games' projects, which the launcher carries ([GAME_SOURCES.md](third_party/GAME_SOURCES.md)) |
| `server/` | The multiplayer master server |
| `scripts/` | Build and development scripts |

## Credits

- **The ports this project started from:** [papand7/007-NightFire-Remastered](https://github.com/papand7/007-NightFire-Remastered),
  and Harry's (hk21x) original [NightFire](https://github.com/hk21x/nightfire-recomp) and
  [Agent Under Fire](https://github.com/hk21x/007-agentunderfire-recomp) ports.
- **Everything or Nothing:** [hk21x/007eon-recomp](https://github.com/hk21x/007eon-recomp) by Harry.
- **From Russia with Love:** [TGP482/007FRWL-XBERecomp](https://github.com/TGP482/007FRWL-XBERecomp) by TGP482.
- **The recompiler:** [TGP482/XboxXBE-Recomp](https://github.com/TGP482/XboxXBE-Recomp) by TGP482.

## License

MIT: see [LICENSE](LICENSE). The projects in `third_party/` keep their own MIT licences.

007, James Bond and the games named here are the property of their owners. This project is not affiliated with or
endorsed by them, and contains none of the games' code or files.
