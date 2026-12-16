#pragma once
// The game a launcher is made for (its game.json, built into the launcher) and the check of a player's copy
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace launcher {

struct GameConfig {
    std::string title;       // "Project Gotham Racing 2"
    std::string short_name;  // "PGR2": the folder the launcher works in, and the window
    std::string exe;         // the built exe's name, without .exe
    std::string xbe;         // "default.xbe"
    std::map<std::string, std::string> releases;  // xbe SHA-1 -> release name; a copy must be one of them
    std::string repo, branch;  // the game's source (git)
    // the launcher's own version, set by the launcher (not game.json): a release's tag ("v1.0.2"), whose source it
    // builds, or "dev" for one built from a branch, which builds the branch
    std::string version = "dev";
    std::string toolchain;     // toolchain.json's address
    std::string package;       // a prebuilt release's zip ("PGR2-package.zip"), from game.json; empty: the whole build
    std::map<std::string, std::string> packages;  // a disc's own zip, by its xbe's SHA-1, where discs build differently
    // the release whose packages are taken (game.json "package_release", e.g. "v1.6.3"): empty, the newest release (a
    // dev launcher) or the launcher's own tag. A disc packages does not name is built whole from the source
    std::string package_release;
    // a package taken as it is published (game.json "package_sha256" and "package_size": no <zip>.json beside it on
    // the release), and one whose exe builds its own code at its first start ("package_builds_on_start": no
    // --prepare-code, no <exe>.dll before it has run once): 007 From Russia with Love's releases
    std::string package_sha256;
    uint64_t package_size = 0;
    bool package_builds_on_start = false;
    bool music = false;        // the game plays Xbox custom soundtracks: the launcher makes them from a music folder
    // a game of several programs (007: Everything or Nothing's driving.xbe): every xbe the build recompiles, taken from
    // the player's copy into the source's assets, and every exe the build makes that the game runs, installed beside
    // the first; game.json "xbes" and "exes", by default only xbe and exe
    std::vector<std::string> xbes, exes;
    // a release with other programs than xbes lists (Agent Under Fire's USA disc): game.json "release_xbes", xbe SHA-1 -> its xbes
    std::map<std::string, std::vector<std::string>> release_xbes;
};

bool ParseGameConfig(const std::string& json_text, GameConfig& game, std::string& error);

struct GameCheck {
    bool ok = false;
    bool iso = false;     // a disc image, else a folder of the disc's files
    std::string release;  // which one ("PAL (Europe)")
    std::string sha1;
    std::string error;    // why not, for the player
    std::filesystem::path path;  // the image, or the folder holding the xbe
};

// path: an .iso, a folder with the disc's files, or the xbe in such a folder
GameCheck CheckGame(const GameConfig& game, const std::filesystem::path& path);
// the game's files already in an assets folder: <base>/assets/<nightfire|auf|eon> (the game's short name as these
// folders are named), and for NightFire the repository's own assets folder too, at base and one and two folders up (a
// launcher run from the repository's out folder finds the repository's). The disc's files there, or an .iso there.
// The first folder holding a copy CheckGame accepts; !ok and the folders' messages in log when none does
std::vector<std::filesystem::path> AssetFolders(const GameConfig& game, const std::filesystem::path& base);
GameCheck FindInAssets(const GameConfig& game, const std::filesystem::path& base, std::vector<std::string>* log = nullptr);
// the xbe's bytes from a checked copy
bool ReadXbe(const GameConfig& game, const GameCheck& copy, std::vector<uint8_t>& out, std::string& error);
// another xbe of the copy by its name (GameConfig::xbes)
bool ReadXbeNamed(const std::string& name, const GameCheck& copy, std::vector<uint8_t>& out, std::string& error);

}  // namespace launcher
