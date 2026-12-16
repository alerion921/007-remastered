# The other games' source

The launcher carries every game's source, so installing a game on a new PC downloads only the build tools (and the
libraries CMake fetches while building). Each game has a `project` folder and `metadata` configuration. NightFire and
Rogue Agent share the root `sdk`; the three below carry their own `project/sdk`. The launcher packages the current
local files into Git bundles, without requiring this folder to be a Git checkout.

| Folder | Game | Project, commit | Runtime (`sdk/`), commit |
|---|---|---|---|
| `auf` | 007: Agent Under Fire | https://github.com/papand7/nightfire-recomp `796d29a5c71f` (2026-11-25) | https://github.com/papand7/XboxXBERecomp `e8efb4006f31` (2026-11-25) |
| `eon` | 007: Everything or Nothing | https://github.com/hk21x/007eon-recomp `bfa47c95857f` (2026-12-02) | https://github.com/hk21x/XboxXBERecomp `068400d22238` (2026-11-21) |
| `frwl` | 007: From Russia with Love | https://github.com/TGP482/007FRWL-XBERecomp `7c9021dabd40` (2026-12-13) | https://github.com/TGP482/XboxXBE-Recomp `15a0c2b06ee0` (2026-12-13) |

All six are MIT licensed (their `LICENSE` files are kept). Left out of the copies: the projects' screenshots of the
games (`docs/img`), their AI instructions (`CLAUDE.md`) and GitHub workflows (`.github`). Also left out, as this
launcher is Windows only: development notes and release notes (`docs`, `FINDINGS.md`, `LESSONS.md`, `PROGRESS.md`,
`ACHIEVEMENTS.md`), Linux/Android helper scripts (`scripts`, `sdk/scripts`), the headless test harness (`sdk/harness`,
`sdk/tests`), release packaging and `build.bat` (the launcher builds the games), the SDK's Linux/macOS launcher
(`sdk/launcher/posix`, `sdk/launcher/test`), `sdk/templates`, the SDK's preview and sync tools and `.recomp.json`. No game files, disc images or
recompiled code are in them: each build makes its code from the player's own disc.

From Russia with Love's project has no `sdk/` submodule (its CMake fetched TGP482's runtime from `main`). Here the
runtime is pinned in `frwl/project/sdk`, which its CMake takes first, and the launcher's bundle gives the game `sdk/` as a
submodule, so its build reaches nothing but the libraries.

