// The launcher's work without a window, for the Electron launcher: a Builder driven by JSON lines on stdin, its status and log as JSON lines on
// stdout. One command a line: {"cmd": "state"}, {"cmd": "scan"}, {"cmd": "set_game", "path": ...}, {"cmd": "agree"},
// {"cmd": "build"}, {"cmd": "cancel"}, {"cmd": "play"}, {"cmd": "local_test", "mode": "coop" or "lan"}, {"cmd": "remove_build"}, {"cmd": "music", "path": ...},
// {"cmd": "check_update"}. Out: {"ev": "state", ...}, {"ev": "status", "step", "detail", "fraction"},
// {"ev": "log", "line"}, {"ev": "done", "job", "ok", "message"}, {"ev": "error", "message"}.
//   LauncherService(.exe) --game <games\<id>\metadata> --root <work folder> --games <folder whose .iso files are the player's game>
// Windows only (win/platform_win.cpp)
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>

#include <nlohmann/json.hpp>

#include "core/builder.h"
#include "core/title_image.h"
#include "core/update.h"
#include "core/util.h"
#include "embedded.h"

namespace fs = std::filesystem;
using json = nlohmann::json;
using namespace launcher;

namespace {

// Visual Studio Build Tools: the C++ libraries and the Windows SDK the Windows build fetches (a Linux build fetches
// nothing of Microsoft's: no license to accept)
#ifdef _WIN32
constexpr const char* kLicenseUrl = "https://go.microsoft.com/fwlink/?LinkId=2179911";
#else
constexpr const char* kLicenseUrl = "";
#endif

std::mutex g_out;
void Send(const json& j) {
    std::lock_guard l(g_out);
    std::string s = j.dump(-1, ' ', false, json::error_handler_t::replace);
    std::fwrite(s.data(), 1, s.size(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

uint64_t FreeBytes(const fs::path& dir) {
    fs::path d = dir;
    std::error_code ec;
    while (!d.empty() && !fs::exists(d, ec)) d = d.parent_path();
#ifdef _WIN32
    ULARGE_INTEGER avail{};
    GetDiskFreeSpaceExW(d.c_str(), &avail, nullptr, nullptr);
    return avail.QuadPart;
#else
    fs::space_info s = fs::space(d, ec);
    return ec ? 0 : uint64_t(s.available);
#endif
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

struct Service {
    GameConfig game;
    std::unique_ptr<Http> http = MakeHttp();
    std::unique_ptr<Platform> platform = MakePlatform();
    std::unique_ptr<Builder> builder;
    fs::path root, games;
    GameCheck copy;
    std::atomic<bool> busy{false}, update{false};
    std::string job_name;
    std::thread worker;
    std::mutex lock;
    Release release;
    bool release_newer = false;

    // the chosen copy's own title image (core/title_image.h) as <root>/cover.png, made once for each copy (its xbe's
    // SHA-1 in cover.sha1): the launcher's picture of the game comes from the player's disc
    std::string cover_for;
    fs::path Cover() {
        std::error_code ec;
        const fs::path png = root / "cover.png", stamp = root / "cover.sha1";
        if (!copy.ok || copy.sha1.empty()) return {};
        if (cover_for != copy.sha1) {
            cover_for = copy.sha1;
            std::string have;
            if (std::ifstream f{stamp, std::ios::binary}) std::getline(f, have);
            if (have != copy.sha1 || !fs::exists(png, ec)) {
                std::vector<uint8_t> xbe, out;
                std::string e;
                fs::remove(png, ec);
                if (ReadXbe(game, copy, xbe, e) && TitleImagePng(xbe, out, e)) {
                    fs::create_directories(root, ec);
                    std::ofstream(png, std::ios::binary).write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
                    builder->Log("cover: the disc's title image, " + U8(png));
                } else {
                    builder->Log("cover: none from the disc (" + e + ")");
                }
                std::ofstream(stamp, std::ios::binary) << copy.sha1;
            }
        }
        return fs::exists(png, ec) ? png : fs::path();
    }

    json State() {
        std::string too_long;
        bool built = builder->Built();
        std::error_code ec;
        json j = {{"ev", "state"},
                  {"title", game.title},
                  {"version", game.version},
                  {"root", U8(root)},
                  {"play_dir", U8(builder->PlayDir())},
                  {"test_logs", fs::is_directory(builder->PlayDir() / "local-test", ec)},
                  {"games_dir", U8(games)},
                  {"built", built},
                  {"built_version", builder->BuiltVersion()},
                  {"busy", bool(busy)},
                  {"job", job_name},
                  {"update", bool(update)},
                  {"agreed", !*kLicenseUrl || fs::exists(root / "agreed.txt", ec)},
                  {"os", platform->Os()},
                  {"license_url", kLicenseUrl},
                  {"free_bytes", FreeBytes(root)},
                  {"build_bytes", builder->BuildFilesBytes()},
                  {"path_too_long", !built && builder->PathTooLong(too_long)},
                  {"path_message", too_long},
                  {"install_command", busy ? std::string() : builder->install_command},  // written by jobs only
                  {"music", game.music},
                  {"music_dir", U8(builder->SavedMusic())},
                  {"cover", U8(Cover())},
                  {"game", {{"ok", copy.ok}, {"iso", copy.iso}, {"release", copy.release}, {"path", U8(copy.path)},
                            {"error", copy.error}}}};
        std::lock_guard l(lock);
        if (release_newer) j["release"] = {{"tag", release.tag}, {"name", release.name}, {"page", release.page}};
        return j;
    }

    void Start(const std::string& name, std::function<bool(std::string&, std::string&)> work) {
        if (busy) {
            Send({{"ev", "error"}, {"message", "Busy with " + job_name + "."}});
            return;
        }
        if (worker.joinable()) worker.join();
        busy = true;
        job_name = name;
        builder->cancel = false;
        worker = std::thread([this, name, work] {
            std::string error, message;
            bool ok = work(error, message);
            if (!ok && error == "cancelled") error = "Stopped. It carries on where it left off next time.";
            busy = false;
            Send({{"ev", "done"}, {"job", name}, {"ok", ok}, {"message", ok ? message : error}});
            Send(State());
        });
    }

    // the player's game: the copy chosen before while it is still there, else the first good .iso in games
    void Scan() {
        fs::path saved = builder->SavedGame();
        // an older launcher's copy in play/assets is not the player's choice: their own image is looked for again
        const bool old_copy = saved.parent_path().filename() == "assets" && saved.parent_path().parent_path().filename() == "play" &&
                              Lower(U8(saved.extension())) == ".iso";
        if (!saved.empty() && !old_copy) {
            GameCheck c = CheckGame(game, saved);
            if (c.ok) {
                copy = c;
                return;
            }
        }
        std::error_code ec;
        // the game's files already in an assets folder (assets/nightfire, assets/auf, assets/eon: beside the launcher,
        // or in the repository the launcher is run from): the disc's files, or an .iso there
        {
            std::vector<std::string> notes;
            GameCheck c = FindInAssets(game, games, &notes);
            for (const std::string& n : notes) builder->Log(n);
            if (c.ok) {
                SetGame(c);
                return;
            }
        }
        std::vector<fs::path> isos;
        for (auto& e : fs::directory_iterator(games, ec))
            if (e.is_regular_file(ec) && Lower(U8(e.path().extension())) == ".iso") isos.push_back(e.path());
        std::sort(isos.begin(), isos.end());
        GameCheck first_bad;
        for (const fs::path& iso : isos) {
            GameCheck c = CheckGame(game, iso);
            builder->Log("game: " + U8(iso.filename()) + (c.ok ? ": " + c.release : ": " + c.error));
            if (!c.ok) {
                if (first_bad.error.empty()) first_bad = c;
                continue;
            }
            SetGame(c);
            return;
        }
        copy = isos.empty() ? GameCheck{} : first_bad;
        if (isos.empty())
            copy.error = "Put your disc image (.iso) of the game in " + U8(games) + ", beside the launcher, or the game's files in " +
                         U8(AssetsHint()) + ".";
    }

    // where the message sends the player: the game's assets folder that is there (the repository's, run from it)
    fs::path AssetsHint() const {
        std::vector<fs::path> v = AssetFolders(game, games);
        std::error_code ec;
        for (const fs::path& p : v)
            if (p.filename() != "assets" && fs::is_directory(p, ec)) return p;
        return v.front();
    }

    void SetGame(GameCheck c) {
        std::string e;
        if (c.ok && !builder->SetGame(c, e)) c.ok = false, c.error = e;
        copy = c;
    }

    void Command(const json& j) {
        std::string cmd = j.value("cmd", "");
        if (cmd == "state") {
            Send(State());
        } else if (cmd == "scan") {
            if (!busy) Scan();
            Send(State());
        } else if (cmd == "set_game") {
            if (!busy) SetGame(CheckGame(game, PathOf(j.value("path", ""))));
            Send(State());
        } else if (cmd == "agree") {
            std::ofstream(root / "agreed.txt") << kLicenseUrl;
            Send(State());
        } else if (cmd == "build") {
            if (busy && job_name == "build") {  // a second click while it runs is not an error
                Send(State());
                return;
            }
            if (!copy.ok) {
                Send({{"ev", "error"}, {"message", copy.error.empty() ? "No game copy yet." : copy.error}});
                return;
            }
            update = false;
            Start("build", [this](std::string& e, std::string& m) {
                m = "The game is built. Press Play.";
                return builder->BuildAll(e);
            });
        } else if (cmd == "cancel") {
            builder->cancel = true;
        } else if (cmd == "play" || cmd == "local_test") {
            const std::string test = cmd == "play" ? "" : j.value("mode", "");
            std::string e;
            if (cmd == "local_test" && test.empty()) e = "Choose a local test mode.";
            if (busy) e = "Busy with " + job_name + ".";
            else if (!builder->Built()) e = "The game is not built yet.";
            else if (update) e = "A new version is ready. Update the game first.";
            else if (!copy.ok) e = copy.error.empty() ? "No game copy." : copy.error;
            const bool ok = e.empty() && builder->Launch(e, test);
            Send({{"ev", "done"}, {"job", cmd}, {"ok", ok}, {"message", e}});
        } else if (cmd == "start_over") {
            Start("start_over", [this](std::string& e, std::string& m) {
                m = "Cleaned up. Press Install to download and build again.";
                return builder->StartOver(e);
            });
        } else if (cmd == "install_requirements") {
            Start("install_requirements", [this](std::string& e, std::string& m) {
                m = "The build packages are installed. Press Install.";
                return builder->InstallRequirements(e);
            });
        } else if (cmd == "remove_build") {
            Start("remove_build", [this](std::string& e, std::string& m) {
                m = "Build files removed. An update builds everything again.";
                return builder->RemoveBuildFiles(e);
            });
        } else if (cmd == "music") {
            fs::path folder = PathOf(j.value("path", ""));
            Start("music", [this, folder](std::string& e, std::string& m) {
                std::string summary;
                bool ok = builder->ImportMusic(folder, summary, e);
                m = "Your music is ready. " + summary;
                return ok;
            });
        } else if (cmd == "check_update") {
            Start("check_update", [this](std::string& err, std::string&) {
                if (IsReleaseVersion(game.version)) {
                    Release r;
                    std::string e;
                    if (!LatestRelease(*http, game, r, e)) {
                        builder->Log("update check: " + (e.empty() ? std::string("no answer") : e));
                    } else {
                        bool newer = CompareVersions(r.tag, game.version) > 0;
                        builder->Log("update check: the latest release is " + r.tag + ", this launcher is " + game.version);
                        std::lock_guard l(lock);
                        release = r;
                        release_newer = newer;
                    }
                }
                bool available = false;
                if (builder->Built() && builder->UpdateAvailable(available, err)) update = available;
                err.clear();  // offline: no news is fine
                return true;
            });
        } else {
            Send({{"ev", "error"}, {"message", "unknown command " + cmd}});
        }
    }
};

#ifdef _WIN32
using Char = wchar_t;
#define ARG(s) L##s
#else
using Char = char;
#define ARG(s) s
#endif
fs::path Arg(int argc, Char** argv, const Char* name) {
    for (int i = 1; i + 1 < argc; i++)
        if (std::basic_string<Char>(argv[i]) == name) return fs::path(argv[i + 1]);
    return {};
}

// this program's own file
fs::path Self() {
#ifdef _WIN32
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return self;
#elif defined(__APPLE__)
    char self[4096];
    uint32_t size = sizeof self;
    std::error_code ec;
    if (_NSGetExecutablePath(self, &size) != 0) return {};
    return fs::canonical(self, ec);
#else
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
#endif
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
    SetConsoleOutputCP(CP_UTF8);
#else
int main(int argc, char** argv) {
#endif
    std::setvbuf(stdout, nullptr, _IOFBF, 1 << 16);
    Service s;
    std::string e;
    // one service for every game: the game's game.json and toolchain.json are read from its metadata folder
    fs::path meta = Arg(argc, argv, ARG("--game"));
    std::string gameJson, toolchainJson;
    auto slurp = [](const fs::path& p, std::string& out) {
        std::ifstream f(p, std::ios::binary);
        if (!f) return false;
        out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
        return true;
    };
    if (meta.empty() || !slurp(meta / "game.json", gameJson) || !slurp(meta / "toolchain.json", toolchainJson)) {
        Send({{"ev", "error"}, {"message", "--game must name a folder holding game.json and toolchain.json"}});
        return 1;
    }
    if (!ParseGameConfig(gameJson, s.game, e)) {
        Send({{"ev", "error"}, {"message", e}});
        return 1;
    }
    s.game.version = kLauncherVersion;
    s.games = Arg(argc, argv, ARG("--games"));
    if (s.games.empty()) s.games = Self().parent_path();
    s.root = Arg(argc, argv, ARG("--root"));
    if (s.root.empty()) s.root = s.games / s.game.short_name;
    std::error_code ec;
    fs::create_directories(s.root, ec);
    s.builder = std::make_unique<Builder>(s.game, s.root, *s.http, *s.platform);
    s.builder->fallback_toolchain = toolchainJson;
    s.builder->on_status = [](const Status& st) {
        Send({{"ev", "status"}, {"step", st.step}, {"detail", st.detail}, {"fraction", st.fraction}});
    };
    s.builder->on_log = [](const std::string& line) { Send({{"ev", "log"}, {"line", line}}); };
    s.Scan();
    Send(s.State());

    std::string line;
    while (std::getline(std::cin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        json j = json::parse(line, nullptr, false);
        if (j.is_discarded() || !j.is_object()) {
            Send({{"ev", "error"}, {"message", "not a command: " + line}});
            continue;
        }
        if (j.value("cmd", "") == "quit") break;
        s.Command(j);
    }
    // stdin closed (the launcher window went away): a build stops where it is, to carry on next time
    s.builder->cancel = true;
    if (s.worker.joinable()) s.worker.join();
    return 0;
}
