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

Every game is a native PC build made from your own disc, with PC settings that live in the game's own menus.
Features and compatibility vary by game; the sections below list what each one offers.

### 007: NightFire

**Graphics and display**

- **Widescreen and ultrawide:** any resolution and aspect ratio, with the 3D view widened and the HUD and menus kept
  in a clear 16:9 centre. Fullscreen, borderless and windowed modes, vertical sync and a frame rate cap, with
  extra frames drawn in between the game's 60 steps a second above 60.
- **Graphics quality presets:** Low to Ultra set everything at once, and every row stays adjustable.
- **Shader styles:** the console's own look, **Enhanced**, **Toon** (outlines, lighting bands, halftone), **Retro**
  (pixel size, colour depth, dithering, vertex snapping) and **Noir**, each with its own options.
- **Ray tracing (RTX-class GPUs):** ray traced shading, shadows from effect lights, full lighting from the level's
  lamps and a sun, and bounced light (global illumination).
- **Modern lighting and effects:** ambient occlusion, contact shadows, bloom, screen-space reflections, light
  shafts, fog and light bounce, depth of field, optional motion blur and smooth turning, HDR output, and AgX or ACES
  tone mapping with exposure, contrast, colour, vignette and film grain.
- **Living world:** soft particles, flashes and fire that light the room, water with ripples, reflections, depth
  tint and foam, reflective ice and polished floors, detailed grass, snow and rock, persistent blood, and optional
  ragdolls.
- **Upscaling and anti-aliasing:** FSR 2 and NVIDIA DLSS (including DLAA) with Quality, Balanced, Performance and
  Ultra Performance modes, MSAA, SMAA, FXAA, anisotropic filtering, contrast adaptive sharpening and render scale.
- **HD textures:** replacement texture packs, PBR maps, and a launcher tool that collects the game's textures from
  your disc and builds an AI-upscaled pack in one click.
- **Sharp 2D:** text, HUD and menu pictures redrawn at high resolution, with modern Xbox button prompts and your
  own keys shown in the on-screen hints.
- **Driving missions:** run natively at 60 frames a second, with keyboard, controller and steering wheel support.

**Controls**

- **Mouse and keyboard:** direct mouse look and aiming, sensitivity and invert, fully rebindable keys, sprint
  (hold or toggle), number keys that pick weapons and gadgets, a weapon bar, and mounted-gun aiming.
- **Aim down sights:** raise the gun and zoom in, with adjustable zoom and optional background blur.
- **Crosshairs and feedback:** your own crosshair (dot, cross, ring or cross and dot, in your choice of colour and
  size), hit markers, floating damage numbers, hurt effects and a light weapon sway and head bob.
- **Tighter movement:** quicker starts and direction changes and less floaty jumps, decided by the host in
  multiplayer.
- **Controllers:** Xbox, PlayStation and Switch pads with hot plugging, rumble, and dead zone and sensitivity per
  stick.
- **Steering wheels:** bindings, rotation range and force feedback for wheels, pedals and shifters.
- **Characters' feet** stand on slopes and steps.

**Sound**

- **3D sound:** sounds placed by their direction, duller behind you, muffled through walls and echoing indoors.

**Menus and extras**

- **Modern menus:** every menu redrawn in a modern theme and made for the mouse, with the classic menus one
  setting away. All PC settings sit in the game's own menus: graphics, display, controls, co-op and more.
- **Achievements:** 19, with pop-ups and a page that shows what you have unlocked and how close you are to the
  medal ones.
- **Photo mode:** fly the camera anywhere nearby, change the field of view, exposure, depth of field and look, and
  take the shot without the HUD. Photo mode is for single-player.
- **Screenshots:** F12 saves a full resolution PNG in the Screenshots folder beside the game.
- **Quality of life:** field of view, Hide HUD, a performance overlay (FPS, frame time graph and GPU time), quick
  restart, skip the intro movies, start straight in the menus, pause in the background, Quit Game in the main menu,
  reset all settings in one button, a shader cache, and a Discord status that shows your mission.
- **Languages and discs:** the game's languages, and both the European (PAL) and US (NTSC) discs.

**Multiplayer and co-op**

- **Multiplayer:** host or join matches on your network or over the internet, with AI bots, teams, character and
  codename choice, and drop-in play. A host that leaves ends the match for everyone with a message, and kicked
  players are told why. Suicide in the pause menu respawns you.
- **Online play:** list your game on the master server and find others in the Multiplayer menu's online browser or
  the launcher's server list. Games use the same UDP port, and each shows whether it is a multiplayer match or a
  co-op game.
- **Story co-op lobby:** play the whole story with a friend, on the same PC in split screen (side by side or one
  above the other) or over the network, each player in their own fullscreen window. Host or join from the
  Multiplayer menu: the host picks the mission and difficulty and can kick, every player picks their own character
  and codename and readies up, and the host starts the mission when all are ready. Friendly fire can be turned on
  or off, and Keep Together and Player 2 Respawn options keep the pair close. Cutscenes and intro movies follow the
  host.
- **Safe online play:** both PCs run the game in lockstep and check each other's game state to catch any drift. Each
  player's input comes from their own window only, and one player's pause menu never stops the other.
- **Everything in one place:** all multiplayer and co-op settings live in the Multiplayer menu.

### 007: Agent Under Fire

- **Widescreen:** true proportions on any screen wider than 4:3, with the 3D view widened and the HUD and menus
  kept in a 4:3 centre. The console's own 4:3 picture is kept on a 4:3 screen. Field of view from 50 to 150%.
- **High frame rates:** on foot the game follows the frame rate cap (60 by default, up to 240 or unlimited) at its
  real speed, and driving missions and mounted guns run at 60 game steps a second with extra frames drawn in
  between.
- **Mouse and keyboard:** direct mouse look on foot and on mounted guns, mouse control of the menus (with a pointer
  and click to select), the wheel to zoom a scope, and prompts that show your keys. Controllers are supported too.
- **Sharper graphics:** render scale, MSAA, FXAA and SMAA, texture filtering, sharpening, smooth alpha edges and
  enhanced textures, with sharp text and HUD pictures.
- **HD textures:** replacement packs loaded from `mods/textures`, with a dump option to make the originals.
- **PC settings in the game:** a row in the main menu and a RECOMP tab on the pause screen, on foot and driving.
- **Achievements,** auto-aim, skip intro movies, slow motion held at half speed, and F12 screenshots.
- **Languages:** English, French and German.

### 007: Everything or Nothing

- **Widescreen and ultrawide:** the game's own 16:9 mode, and with Aspect **Fill** the 3D view widens to 21:9 or
  wider with the HUD and menus kept in the middle. The driving missions widen too, with the scenery drawn out to
  the edges and 60 frames a second.
- **Sharper graphics:** render scale, MSAA up to 8x, FXAA and SMAA, sharpening, anisotropic filtering, sharp text
  and HUD pictures, and a shader cache against stutter.
- **Mouse and keyboard:** direct mouse aiming and free aim with a crosshair (from the hip, in wall cover, on the
  rope and through a scope), a small lock-on dot, rebindable keys and prompts that show your keys.
- **Controllers:** Xbox, PlayStation and Switch pads with hot plugging, rumble and modern button pictures.
- **PC Settings in the game's menus,** covering game, driving and HUD, display, graphics and mouse options.
- **39 achievements** with pop-ups and a list.
- **Quality of life:** skip intro movies, field of view, Hide HUD, Quit Game in the main menu, smooth slow motion
  in the driving missions, F12 screenshots, and both the European and US discs.
- **Textures:** the launcher collects and upscales the game's textures; loading the finished pack in-game is not
  available for this game yet.

### 007: From Russia with Love

- **Display:** monitor choice, fullscreen, borderless or windowed, any resolution, render resolution from 20 to
  200%, field of view from 45 to 140 degrees, a frame cap or none, V-Sync, HDR10 output, an FPS counter, FMV scaling
  and a colour blind mode.
- **Graphics:** DirectX 12, DirectX 11 or Vulkan (switchable while playing), MSAA, SMAA, anisotropic filtering, a
  draw distance of up to 8x and ambient occlusion (SSAO or GTAO).
- **Textures:** replace the game's textures with your own `.dds` or `.png` images, or dump them as PNG or DDS.
- **Input:** raw-input mouse and keyboard, rebindable controls, SDL3 controllers, free aim for every gun and gyro
  aiming on controllers with motion sensors.
- **General:** skip the intro and pop-ups, skippable cutscenes, autosave, persistent bodies, an inventory pause,
  pause on focus loss and master and music volume.
- **Extras:** a boot splash and a custom menu cursor.

### GoldenEye: Rogue Agent

Experimental and in development.

### The launcher

- **Library:** every game on its own tab with **Install**, **Play**, **Update**, **Start over** and a game log.
- **Settings:** every option, also outside the game.
- **HD Textures:** collect every texture with one button (no playing needed) or while you play, then make your
  HD pack with one click on your GPU.
- **Your music:** a folder of your songs becomes the game's soundtrack, where the game supports it.
- **Laptop mode:** one switch lowers the heavy extras and the render scale, caps the frame rate, and asks Windows
  to use the fast graphics card. Your settings come back when you turn it off.
- **Server browser:** games on your PC, your network and the master server, for NightFire and Agent Under Fire,
  with one-click **Join** that starts the game and connects. Co-op games are listed too.
- **Master server:** save several master servers, or run one inside the launcher so friends can find your games.
- **Portable installs:** the game, its data and the launcher's settings stay beside the launcher, so the whole
  folder can move to another PC.

See the individual project documentation for more details and limitations:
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
