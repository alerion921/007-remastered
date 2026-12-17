// Modern menus, the game's side (src/common/modern_menu.cpp draws them): each frame in the menus (the pad reader's
// hook, controls.cpp) the page up is read from its widgets as they are now and handed to the UI, and the UI's clicks
// are played: the focus moved onto the row (MenuFocus), then A, B, left or right pressed on the polled pad.
// The page widget is the menu context's +0x1BC (0x25F1D0, player 1), its id +0x1B8; its widgets the list at +0x94 (the
// link +0xA0 dwords in), the focused one +0xAC. A widget: +0x18 id, +0x70 / +0x72 x, y (the page's 640 x 480), +0x7A bit
// 0 hidden, +0x7B type (1 button, 5 label, 6 list, 9 choice, 10 slider, 200 text box). Its text: a label's char* at
// +0xF4 (its string handle +0xF0, GetText 0x6D460), a button's its own label's (+0x94 in, so +0x188), a choice's shown
// item +0x304 (the item's text 8 in), a list's entries' columns (ListFirst), a text box's char* +0x1DC; a slider's
// value is message 0x40 (0x72630). A row is an id whose widgets include one to press (types 1, 6, 9, 10), its label
// the type 5 of the same id; the title is the topmost other text, the help the help box's (0x10000225), else the
// page's text box (a description); a page with no title and a text box is a message box ("Notice"). Several buttons
// of one id on a line are tabs (the pause screen's), the focused one the current. NF_MM_DUMP=1 logs each page's
// widgets as they change.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "app/app.h"
#include "common/nightfire.h"
#include "core/input.h"
#include "core/log.h"
#include "game/menu_page.h"
#include "game/lan_slots.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace {
using kernel::R32;
using kernel::W32;
constexpr uint32_t kCodenameKeyboard = 0x40000020, kCodenameKey = 0x10000074, kCodenameBuffer = 0x245200;
constexpr uint32_t kSetWidget = 0x72630, kGetText = 0x6D460, kHelpBox = 0x10000225;
uint32_t Context() { return nf::MenuContext(); }  // the menu context of this PC's player (online co-op: its seat's)

uint8_t U8(uint32_t a) { return *static_cast<const uint8_t*>(kernel::HostPtr(a)); }
int16_t S16(uint32_t a) { return *static_cast<const int16_t*>(kernel::HostPtr(a)); }

// a guest string, printable characters only (none where the pointer is not one)
std::string Text(uint32_t p, int most = 600) {
    std::string s;
    if (p < 0x10000 || !mem::IsCommitted(p)) return s;
    for (int i = 0; i < most; i++) {
        if (((p + i) & 0xFFF) == 0 && !mem::IsCommitted(p + i)) break;
        uint8_t c = U8(p + i);
        if (!c) break;
        if (c >= 0x20 && c < 0x7F) s += char(c);
        else if (c == '\n') s += ' ';
    }
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}
// "C O N T I N U E" (the pause screen's spaced capitals) as "Continue"
std::string Unspace(std::string t) {
    if (t.size() < 3 || t[1] != ' ') return t;
    for (size_t i = 1; i < t.size(); i += 2)
        if (t[i] != ' ') return t;
    std::string o;
    for (size_t i = 0; i < t.size(); i += 2) o += o.empty() ? t[i] : char(std::tolower(static_cast<unsigned char>(t[i])));
    return o;
}
// "SETTINGS" as "Settings": a label all capitals (4 letters or more) in title case
std::string Titled(std::string t) {
    int letters = 0;
    for (char c : t) {
        if (std::islower(static_cast<unsigned char>(c))) return t;
        letters += std::isalpha(static_cast<unsigned char>(c)) != 0;
    }
    if (letters < 4) return t;
    bool start = true;
    for (char& c : t) {
        if (std::isalpha(static_cast<unsigned char>(c))) c = start ? c : char(std::tolower(static_cast<unsigned char>(c))), start = false;
        else start = true;
    }
    return t;
}
std::string TextAt(uint32_t field) { return mem::IsCommitted(field) ? Text(R32(field)) : std::string(); }
// a linked list (type 6, drawn by 0x90FC0): its first entry the link at +0x270 less +0x27C dwords, each entry's +0
// the next; +0x504 columns, column c's text inline at c * 0x8C + 8 (the objectives' first column is an empty one, the
// score's second its points); +0x2C8 an entry the cursor skips (a header or a gap); +0x560 the entry shown
uint32_t ListFirst(uint32_t w) {
    const uint32_t l = R32(w + 0x270);
    return l ? l - R32(w + 0x27C) * 4 : 0;
}
int ListColumns(uint32_t w) { return std::clamp(int(R32(w + 0x504)), 1, 5); }
std::string ListText(uint32_t e, int c) { return mem::IsCommitted(e + c * 0x8C + 0x88) ? Text(e + c * 0x8C + 8) : ""; }
// an entry's words: its columns' texts, empty ones left out
std::vector<std::string> ListTexts(uint32_t w, uint32_t e) {
    std::vector<std::string> o;
    for (int c = 0; c < ListColumns(w); c++) {
        std::string t = ListText(e, c);
        size_t k = 0;
        while (k < t.size() && t[k] == ' ') k++;
        if (k < t.size()) o.push_back(t);
    }
    return o;
}
// "Press ~A to continue or ~B to cancel." as "Continue": a message box's one entry as the row it is
std::string PressTo(std::string t) {
    if (t.compare(0, 9, "Press ~A ") != 0) return t;
    size_t to = t.find(" to ", 6);
    if (to == std::string::npos) return t;
    std::string r = t.substr(to + 4);
    size_t end = r.find(" or ");
    if (end != std::string::npos) r.resize(end);
    while (!r.empty() && (r.back() == '.' || r.back() == ' ' || r.back() == '!')) r.pop_back();
    if (r.empty()) return t;
    r[0] = char(std::toupper(static_cast<unsigned char>(r[0])));
    return r;
}

std::map<uint32_t, uint32_t> g_lists;  // a list widget's table (0x7F680's), 24 bytes an entry

// the pages the game draws itself with the modern menus on: the title screen ("Press START", its copyright) and the
// other pages to wait through
bool ClassicPage(uint32_t page) {
    return page == 0x40000009 || page == 0x4000004A || page == 0x40000043 || page == 0x40000032 || page == 0x40000034;
}
int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
std::set<uint32_t> g_modern_pages;  // the pages seen drawn modern (the game's thread alone)
nf::ModernPage g_last_up;              // the last page drawn modern, and when
int64_t g_last_up_ms = -100000;

struct Seen {
    uint32_t id;
    uint8_t type;
    int x, y;
    std::string text;
    uint32_t w;
};
}  // namespace

namespace nf {

void ModernListSeen(uint32_t widget, uint32_t table) {
    if (g_lists.size() > 64) g_lists.clear();
    g_lists[widget] = table;
}

// hud.cpp: the game's widgets left undrawn: a modern page up, or about to be (a page drawn modern before, the pause
// screen, or one just after a modern one: the frames a page opens or closes in, its widgets not yet or no longer read)
bool ModernHidesClassic() {
    // online co-op: the other player's pause menu is up in this copy too (their seat's context): its widgets are not
    // this screen's to show, with modern menus on or off
    if (!MenuUp() && PartnerMenuUp()) return true;
    if (!modern_menus || !MenuUp()) return false;
    if (ModernMenuActive()) return true;
    const uint32_t pw = R32(Context() + 0x1BC);
    const uint32_t id = pw && mem::IsCommitted(pw + 0x18) ? R32(pw + 0x18) : 0;
    if (ClassicPage(id)) return false;
    return id == 0x4000004B || g_modern_pages.count(id) || NowMs() - g_last_up_ms < 500;
}

// Rename Codename: an entry of ours in Edit Codename's list (0x4000001D, src/game/pc_settings_page.cpp; off for
// Default), and F2 there. The new name is
// typed in the page's field (CodenameKey, as on the codename keyboard), then it is the loaded codename's (0x17D558, 15
// characters) and its entry's in the game's codename list (32 bytes a name from 0x2251B8: New Codename, Default, then
// the saved ones) and in the saves' names as the game last listed them (0x2A2E68, 9 bytes a name, 0x2ADF14 of them:
// 0xDFC60 adds a save's name there as it is made, 0xDFCE0 lists from there), and the page's Save Codename saves it: the game's save under the new name (a save is named by its
// codename, XCreateSaveGame), with all of the codename's progress and settings. The save under the old name is then
// moved out of the hard disk's saves into hdd\codename-backups, so the list has the new name alone (and the old save
// can be put back)
constexpr uint32_t kEditCodename = 0x4000001D, kRenameRow = 0x1000FCA0, kLoadedState = 0x17D550, kLoadedName = 0x17D558,
                   kNameList = 0x2251B8;
constexpr uint32_t kSaveNames = 0x2A2E68, kSaveNameCount = 0x2ADF14;  // the saves' names as last listed: 9 bytes each
constexpr size_t kNameMost = 8;  // (so a codename's name is at most 8 letters)
struct Rename {
    bool on = false;                   // the name being typed
    std::string text, old_name, note;  // note: why the last try was refused
    bool pending = false;              // saved under the new name: the old save moved out once the new one is there
    std::string from, to;
    int64_t until = 0, next_check = 0;
    std::vector<std::pair<std::filesystem::path, std::filesystem::path>> moved;  // the old save: where it was, where it is
    // Save Codename pressed a moment after the name is entered (the Enter that entered it let go first, the keys
    // kept from the game meanwhile): the list's id, its steps from the focused entry, when
    uint32_t save_list = 0;
    int save_steps = 0;
    int64_t save_at = 0, keys_until = 0;
};
Rename g_rename;

std::string LoadedCodename() {
    if (R32(kLoadedState) < 2) return {};
    const char* n = &kernel::G<char>(kLoadedName);
    return std::string(n, strnlen(n, kNameMost));
}
// the game's list entry with this name (0 none)
uint32_t ListedName(const std::string& name) {
    for (uint32_t k = 0; k < 64; k++) {
        const uint32_t a = kNameList + k * 0x20;
        if (!mem::IsCommitted(a + 0x1F)) break;
        const char* t = &kernel::G<char>(a);
        const std::string n(t, strnlen(t, 0x1F));
        if (n.empty() && k >= 2) break;
        if (k >= 2 && n == name) return a;
    }
    return 0;
}
bool SavedName(const std::string& name) {
    for (uint32_t k = 0, n = std::min(R32(kSaveNameCount), 0x1002u); k < n; k++) {
        const char* e = &kernel::G<char>(kSaveNames + k * 9);
        if (std::string(e, strnlen(e, 9)) == name) return true;
    }
    return false;
}
// the hard disk's save folders (UDATA\<title>\<save>) whose SaveMeta.xbx names this codename
std::vector<std::filesystem::path> SaveFolders(const std::string& name) {
    namespace fs = std::filesystem;
    std::vector<fs::path> found;
    const std::string udata = kernel::ResolvePath("\\Device\\Harddisk0\\Partition1\\UDATA", 0);
    std::error_code ec;
    if (udata.empty() || !fs::is_directory(udata, ec)) return found;
    for (const auto& title : fs::directory_iterator(udata, ec)) {
        if (!title.is_directory(ec)) continue;
        for (const auto& save : fs::directory_iterator(title.path(), ec)) {
            std::ifstream f(save.path() / "SaveMeta.xbx", std::ios::binary);
            if (!f) continue;
            std::string raw((std::istreambuf_iterator<char>(f)), {}), text;
            for (size_t i = 0; i + 1 < raw.size(); i += 2)  // UTF-16: the names are ASCII
                if (!raw[i + 1] && raw[i]) text += raw[i];
            const size_t at = text.find("Name=");
            if (at == std::string::npos) continue;
            std::string n = text.substr(at + 5);
            n = n.substr(0, n.find_first_of("\r\n"));
            if (n == name) found.push_back(save.path());
        }
    }
    return found;
}
// the save under the old name moved out of the saves before the new one is made (the game lists the saves as it saves,
// so the list then has the new name alone); put back if no save under the new name appears
void RenameMoveOld() {
    namespace fs = std::filesystem;
    g_rename.moved.clear();
    for (const fs::path& old : SaveFolders(g_rename.from)) {
        std::error_code ec;
        const fs::path backups = old.parent_path().parent_path().parent_path().parent_path() / "codename-backups";
        fs::create_directories(backups, ec);
        fs::path to = backups / (g_rename.from + " " + old.filename().string());
        for (int k = 2; fs::exists(to, ec) && k < 100; k++)
            to = backups / (g_rename.from + " " + old.filename().string() + " " + std::to_string(k));
        fs::rename(old, to, ec);
        if (!ec) g_rename.moved.push_back({old, to});
        LOGR("nightfire: codename \"%s\" renamed \"%s\": the old save %s %s", g_rename.from.c_str(), g_rename.to.c_str(),
             old.filename().string().c_str(), ec ? ("could not be moved: " + ec.message()).c_str() : ("moved to " + to.string()).c_str());
    }
}
void RenameFinish(int64_t now) {
    namespace fs = std::filesystem;
    if (!g_rename.pending || now < g_rename.next_check) return;
    g_rename.next_check = now + 500;
    if (!SaveFolders(g_rename.to).empty()) {
        g_rename.pending = false;
        LOGR("nightfire: codename \"%s\" saved", g_rename.to.c_str());
        return;
    }
    if (now < g_rename.until) return;
    g_rename.pending = false;
    for (const auto& [from, to] : g_rename.moved) {
        std::error_code ec;
        fs::rename(to, from, ec);
        LOGR("nightfire: no save under \"%s\" appeared: the old save put back (%s)", g_rename.to.c_str(),
             ec ? ec.message().c_str() : from.filename().string().c_str());
    }
}
// ---- the AI bots, how many (Scenario Options, 0x40000012: its AI Bots entry a value, Left / Right or a click
// changing it; Enter still opens Multiplayer Bot Setup for each bot's own settings). The bot setup's records: six of
// 0x12 bytes from 0x245282 (+0 accuracy, +2 aggression, +4 health, +6 speed, +7 reaction, +8 recovery, +0xB
// personality, +0xE playing, +0xF team, +0x10 character (the characters list's place), +0x11 set up on its page);
// 0x1A250 (the character) gives its 14 bytes of settings (as the bot page copies them), 0x7EAE0 its team. A bot added
// here is a random character (one no other bot plays), at 100 health, the rest its character's own; one already
// playing, or set up on its page, keeps what it has. The number is kept (mp_bots) and given again each time the page
// opens; coming back from the bots' own pages it is what they left.
constexpr uint32_t kSetupRow = 0x1000FCA2, kLobbyAction = 0x10000165;
constexpr uint32_t kDebriefing = 0x40000033, kDebriefColumn = 0x1000015D, kReplayRow = 0x1000FCA3;
constexpr uint32_t kScenarioOptions = 0x40000012, kBotRec = 0x245282, kBotRecSize = 0x12, kMostAiBots = nf::slots::kBotSlots;
uint32_t PlayingBots() {
    uint32_t n = 0;
    for (uint32_t i = 0; i < kMostAiBots; i++) n += U8(kBotRec + i * kBotRecSize + 0xE) != 0;
    return n;
}
void SetBots(X86Context& ctx, uint32_t want) {
    want = std::min(want, kMostAiBots);
    static std::mt19937 rng{std::random_device{}()};
    std::vector<int> taken;
    for (uint32_t i = 0; i < kMostAiBots; i++)
        if (U8(kBotRec + i * kBotRecSize + 0xE)) taken.push_back(U8(kBotRec + i * kBotRecSize + 0x10));
    const uint32_t eax = ctx.eax;
    // the sides, as the options' Continue checks them (0x89006): a character is MI6's ("good": 0x7EAE0, the record's
    // team) or not; a game without teams has at most one good player, a team game players on both sides. The joined
    // players (0x245240, 16 bytes each: +0 joined, +4 their side) count too
    const bool teams = (R32(0x26003C) & 0x20000000) != 0;
    int good = 0, bad = 0;
    for (uint32_t p = 0; p < 4; p++)
        if (U8(0x245240 + p * 16)) (R32(0x245244 + p * 16) ? good : bad)++;
    for (uint32_t i = 0; i < kMostAiBots; i++)
        if (i < want && U8(kBotRec + i * kBotRecSize + 0xE)) (U8(kBotRec + i * kBotRecSize + 0xF) ? good : bad)++;
    std::vector<bool> is_good(29);
    for (int c = 0; c < 29; c++) is_good[size_t(c)] = (kernel::CallGuest(ctx, 0x7EAE0, {uint32_t(c)}) & 0xFF) != 0;
    for (uint32_t i = 0; i < kMostAiBots; i++) {
        const uint32_t rec = kBotRec + i * kBotRecSize;
        if (i >= want) {
            kernel::G<uint8_t>(rec + 0xE) = 0;
            continue;
        }
        if (U8(rec + 0xE)) continue;  // playing already: as it is
        if (!U8(rec + 0x11)) {        // not set up on its page: a random character's settings at 100 health
            // the side this one may be: no game without teams gets a second good player, a team game the smaller side
            const bool may_good = teams ? good <= bad : good == 0, may_bad = teams ? bad <= good : true;
            std::vector<int> free;
            for (int c = 0; c < 29; c++) {
                const bool open = NetOn() || U8(0x17C8E0 + uint32_t(c) * 24 + 0x10);  // (network play has them all)
                const bool side = is_good[size_t(c)] ? may_good : may_bad;
                if (open && side && std::find(taken.begin(), taken.end(), c) == taken.end()) free.push_back(c);
            }
            if (free.empty())  // every character of that side taken: any of it again
                for (int c = 0; c < 29; c++)
                    if (is_good[size_t(c)] ? may_good : may_bad) free.push_back(c);
            if (free.empty()) free.push_back(int(rng() % 29));
            const int c = free[rng() % free.size()];
            taken.push_back(c);
            if (const uint32_t preset = kernel::CallGuest(ctx, 0x1A250, {uint32_t(c)}); preset && mem::IsCommitted(preset + 13))
                std::memcpy(&kernel::G<uint8_t>(rec), &kernel::G<uint8_t>(preset), 14);
            kernel::G<uint16_t>(rec + 4) = 100;
            kernel::G<uint8_t>(rec + 0x10) = uint8_t(c);
            kernel::G<uint8_t>(rec + 0xF) = is_good[size_t(c)] ? 1 : 0;
            (is_good[size_t(c)] ? good : bad)++;
        }
        kernel::G<uint8_t>(rec + 0xE) = 1;
    }
    // the setup's count and the match's bots as the bot page's Continue makes them (0x75DD0: the playing bots first,
    // 0x245281 how many, 0x245280 set up, [0x260048] the match's bots)
    kernel::CallGuest(ctx, 0x75DD0, {});
    ctx.eax = eax;
    LOGR("nightfire: AI bots: %u playing (the setup's count %u)", PlayingBots(), U8(0x245281));
}

void RenameStart() {
    g_rename.on = true, g_rename.note.clear();
    g_rename.old_name = g_rename.text = LoadedCodename();
}
bool CodenameRenamable() { return !LoadedCodename().empty(); }
void CodenameRenameStart() {
    if (!LoadedCodename().empty()) RenameStart();
}
// a key typed while renaming; true when the name is to be saved
bool RenameKey(char c) {
    if (c == '\b') {
        if (!g_rename.text.empty()) g_rename.text.pop_back();
    } else if (c == '\x1b') {
        g_rename.on = false;
        LOGR("nightfire: rename of %s cancelled", g_rename.old_name.c_str());
    } else if (c == '\n') {
        std::string n = g_rename.text;
        while (!n.empty() && n.back() == ' ') n.pop_back();
        while (!n.empty() && n.front() == ' ') n.erase(n.begin());
        if (n.empty()) g_rename.note = "The codename needs at least one letter or number.";
        else if (n == g_rename.old_name) g_rename.on = false;  // unchanged: nothing to do
        else if (ListedName(n) || SavedName(n) || !SaveFolders(n).empty()) g_rename.note = "There is already a codename called " + n + ".";
        else return g_rename.text = n, true;
    } else if (g_rename.text.size() < kNameMost && (std::isalnum(static_cast<unsigned char>(c)) || c == ' ')) {
        g_rename.text += char(std::toupper(static_cast<unsigned char>(c)));
    }
    return false;
}

// each row's help line, for the Info box while the pointer is over it (the focused row's is the page's): the game's
// table of them (0x17D640, 130 entries of 12 bytes: a widget's id, its value (message 0x35's) or 0xF0F0F0F0 any, its
// line's string handle; as 0x959E0 gives the help box the focused widget's), our items' and pages' own, a list
// table's (above), else the line last shown with the row focused
void RowHelp(X86Context& ctx, ModernPage& page, const std::vector<Seen>& seen, uint32_t focused_id) {
    static std::map<std::string, std::string> seen_help;  // page, row and step to the help shown with it focused
    auto key = [&](const ModernRow& r) { return std::to_string(page.page) + "/" + std::to_string(r.id) + "/" + r.label; };
    const uint32_t eax = ctx.eax;
    for (ModernRow& r : page.rows) {
        if (r.focused && !page.help.empty()) {
            if (r.help.empty()) r.help = page.help;
            if (seen_help.size() < 4000) seen_help[key(r)] = r.help;
            continue;
        }
        if (!r.help.empty()) continue;
        if (r.id == 0x1000FC01) r.help = "Picture, controls and more for this PC.";
        else if (r.id == 0x1000FC05) r.help = "Leave the game.";
        else if (r.id == 0x1000FC06) r.help = "Play over the network or the internet: host a game, join one on this network, online, or by its address.";
        if (r.help.empty()) {
            uint32_t w = 0;
            for (const Seen& v : seen)
                if (v.id == r.id && v.type != 5 && v.type != 200) w = v.w;
            if (w) {
                const uint32_t value = r.list ? uint32_t(int(kernel::CallGuest(ctx, kSetWidget, {w, 0x35, 0, 0})) + r.list_step)
                                              : kernel::CallGuest(ctx, kSetWidget, {w, 0x35, 0, 0});
                for (uint32_t i = 0; i < 130 && r.help.empty(); i++) {
                    const uint32_t e = 0x17D640 + i * 12;
                    if (R32(e) != r.id || (R32(e + 4) != value && R32(e + 4) != 0xF0F0F0F0u)) continue;
                    if (const uint32_t hh = R32(e + 8); hh && hh != ~0u) r.help = Text(kernel::CallGuest(ctx, kGetText, {hh, 0}), 1000);
                }
            }
        }
        if (r.help.empty() && !r.list)
            if (const char* g = GraphicsMenuHelp(page.page, r.id)) r.help = g;
        if (r.help.empty() && !r.list)
            if (const char* g = PcRowHelp(r.id)) r.help = g;
        if (r.help.empty())
            if (auto it = seen_help.find(key(r)); it != seen_help.end()) r.help = it->second;
    }
    ctx.eax = eax;
    (void)focused_id;
}

void ModernMenuFrame(X86Context& ctx) {
    ModernPage page;
    const uint32_t front = FrontPage();
    // the codename list (0x4000001B) back from Edit Codename (0x4000001D): the game keeps the list it made going in, so
    // a codename just made there was missing until the list was opened again. Opened again as the main menu opens it
    // (the saves read again only when it comes from the main menu): the pages cleared (0x92BC0), the main menu as
    // their root, then the list from it on the next frame (0x92C40, 0x44: go to a page)
    {
        static uint32_t was_front = 0;
        static int reopen = 0;  // 1: the main menu asked for, the list next
        if (front == 0x4000001B && was_front == 0x4000001D && !reopen) {
            const uint32_t eax = ctx.eax;
            kernel::CallGuest(ctx, 0x92BC0, {Context()});
            kernel::CallGuest(ctx, 0x92C40, {Context(), 0x44, 0x40000002, 1});
            ctx.eax = eax;
            reopen = 1;
        } else if (reopen && front == 0x40000002) {
            const uint32_t eax = ctx.eax;
            kernel::CallGuest(ctx, 0x92C40, {Context(), 0x44, 0x4000001B, 0});
            ctx.eax = eax;
            reopen = 0;
            LOGR("nightfire: codenames: the list opened again from the main menu (a new codename in it)");
        } else if (reopen && front != 0x4000001B) {
            reopen = 0;
        }
        was_front = front;
    }
    bool host = false, can_start = false, full = false;
    // the network's slots beside the join pages and the lobby (0x40000049: who is in, the bots, who is ready)
    if ((front == 0x40000019 || front == 0x40000051 || front == 0x40000049) && NetOn()) {
        auto lan = LanStatus();
        page.slots = std::move(lan.slots);
        page.me = lan.me;
        page.next_round = lan.next_round && menu_theme != 1;
        host = lan.host;
        can_start = lan.can_start;
        full = lan.full;
        if (host && menu_theme != 1)
            for (auto& slot : page.slots) {
                if (slot.peer <= 0 || slot.local != 0) continue;
                for (const auto& peer : lan.peers)
                    if (slot.peer == peer.peer) slot.kick_address = peer.address;
            }
        page.local_ports = LocalPorts();
        page.page = front;
        if (page.slots.empty()) page.waiting = lan.waiting();
    }
    if (!modern_menus || !MenuUp()) {
        ModernMenuPublish(page);
        return;
    }
    const uint32_t pw = R32(Context() + 0x1BC);
    if (!pw || !mem::IsCommitted(pw)) {
        ModernMenuPublish(page);
        return;
    }
    page.page = R32(pw + 0x18);
    if (menu_theme != 1) ReadPortraits();
    const uint32_t focused = R32(pw + 0xAC);
    const uint32_t focused_id = focused && mem::IsCommitted(focused) ? R32(focused + 0x18) : 0;
    const int px = S16(pw + 0x70), py = S16(pw + 0x72);
    std::vector<Seen> seen;
    uint32_t w = R32(pw + 0x94);
    if (w) w -= R32(pw + 0xA0) * 4;
    for (int n = 0; w && n < 400 && mem::IsCommitted(w); w = R32(w), n++) {
        if (U8(w + 0x7A) & 1) continue;
        Seen v{R32(w + 0x18), U8(w + 0x7B), px + S16(w + 0x70), py + S16(w + 0x72), {}, w};
        if (v.type == 5) v.text = TextAt(w + 0xF4);
        else if (v.type == 1) v.text = TextAt(w + 0x188);
        else if (v.type == 9) v.text = mem::IsCommitted(w + 0x304) && R32(w + 0x304) ? Text(R32(w + 0x304) + 8) : "";
        else if (v.type == 6 && mem::IsCommitted(w + 0x560) && R32(w + 0x560)) {
            auto t = ListTexts(w, R32(w + 0x560));
            if (!t.empty()) v.text = t.front();
        } else if (v.type == 200 && mem::IsCommitted(w + 0x1DC))  // a text box (0x94CF0): its words, wrapped
            v.text = Text(R32(w + 0x1DC), 1000);
        seen.push_back(std::move(v));
    }
    static uint32_t dumped = 0;
    static const bool dump = std::getenv("NF_MM_DUMP") != nullptr;
    static size_t dumped_n = 0;
    size_t sig = seen.size();  // the widgets, and the lists' first entries (a tab's turn changes the list alone)
    for (const Seen& v : seen) sig = sig * 31 + v.id + v.type + (v.type == 6 ? ListFirst(v.w) : 0);
    if (static const bool bots = std::getenv("NF_DUMP_BOTS") != nullptr; bots) {  // tests: the bot setup, as it changes
        static std::string last;
        std::string hex;
        for (uint32_t a = 0x245280; a < 0x2452EE; a++) {
            char b[4];
            std::snprintf(b, sizeof b, "%02X", U8(a));
            hex += b;
            if ((a - 0x245282) % 0x12 == 0x11) hex += ' ';
            if (a == 0x245281) hex += " | ";
        }
        if (hex != last) last = hex, LOGR("nightfire: bots: %s (page %08X)", hex.c_str(), page.page);
    }
    if (dump) {  // the focus, as it moves
        static uint32_t was_focus = 0;
        if (focused_id != was_focus)
            was_focus = focused_id, LOGR("nightfire: focus %08X on page %08X (codename %u \"%s\")", focused_id, page.page,
                                         R32(0x17D550), Text(0x17D558, 16).c_str());
    }
    if (dump) {  // the codename keyboard: its name and the key focused, as they change
        static std::string last;
        std::string now;
        for (const Seen& v : seen)
            if (v.id == 0x10000075) now += "name \"" + v.text + "\"";
        for (const Seen& v : seen)
            if (v.w == focused && v.id == 0x10000074) now += ", focus at " + std::to_string(v.x) + "," + std::to_string(v.y) + " \"" + v.text + "\"";
        if (!now.empty() && now != last) last = now, LOGR("nightfire: codename keyboard: %s", now.c_str());
    }
    if (dump && (dumped != page.page || dumped_n != sig)) {
        dumped = page.page, dumped_n = sig;
        LOGR("nightfire: modern menus: page %08X, %zu widgets, focus %08X", page.page, seen.size(), focused_id);
        for (const Seen& v : seen)
            LOGR("  %08X type %u at %d,%d \"%s\"%s", v.id, v.type, v.x, v.y, v.text.c_str(), v.w == focused ? " (focused)" : "");
        for (const Seen& v : seen) {  // a linked list's entries, their columns
            if (v.type != 6) continue;
            LOGR("    list %08X: %d columns, link %u, shown %08X", v.id, ListColumns(v.w), R32(v.w + 0x27C), R32(v.w + 0x560));
            for (uint32_t it = ListFirst(v.w), k = 0; it && k < 16 && mem::IsCommitted(it + 0x2C8); k++) {
                std::string cols;
                for (int c = 0; c < ListColumns(v.w); c++) cols += " | " + ListText(it, c);
                LOGR("    entry %u at %08X%s:%s", k, it, U8(it + 0x2C8) ? " (skipped)" : "", cols.c_str());
                it = R32(it);
            }
        }
    }
    // the rows: ids with a widget to press, top down
    std::map<uint32_t, ModernRow> rows;
    std::map<uint32_t, std::pair<int, int>> where;
    for (const Seen& v : seen) {
        if (v.type != 1 && v.type != 6 && v.type != 9 && v.type != 10) continue;
        if ((v.id >> 28) != 1 || v.id == 0x10000001 || v.id == 0x10000224 || v.id == kHelpBox) continue;
        // The classic lobby's second team header has a backing button with
        // the caption "1". The online roster replaces both team lists.
        if (menu_theme != 1 && page.page == 0x40000049 && v.id == 0x1000023E && NetOn()) continue;
        ModernRow& r = rows[v.id];
        r.id = v.id;
        auto [it, fresh] = where.emplace(v.id, std::make_pair(v.y, v.x));
        if (!fresh) it->second = std::min(it->second, std::make_pair(v.y, v.x));
        if (v.type == 1) r.kind = kModernButton, r.label = v.text;
        if (v.type == 9) r.kind = kModernChoice, r.value = v.text;
        if (v.type == 6) r.kind = kModernList, r.value = v.text;
        if (v.type == 10) {
            r.kind = kModernSlider;
            r.slider_value = kernel::CallGuest(ctx, kSetWidget, {v.w, 0x40, 0, 0});
            const bool scope = v.id == kScopeSlider;
            r.slider_max = scope ? kScopeMaxStep : 20;
            // the value itself beside the bar: a percent for ours, the step for the game's own sliders
            r.value = scope                    ? std::to_string(ScopePercent(r.slider_value)) + "%"
                    : v.id == kFovSlider   ? std::to_string(FovPercent(r.slider_value)) + "%"
                    : v.id == kMouseSlider ? std::to_string(MousePercent(r.slider_value)) + "%"
                                           : std::to_string(r.slider_value);
        }
    }
    for (const Seen& v : seen) {
        auto it = rows.find(v.id);
        if (v.type == 5 && it != rows.end() && it->second.label.empty()) it->second.label = v.text;
    }
    for (auto& [id, r] : rows) {
        if (!r.label.empty() || r.kind == kModernList) continue;
        const auto at = where[id];
        int best_dy = 1 << 30;
        for (const Seen& v : seen) {
            if (v.type != 5 || v.text.empty() || rows.count(v.id) || v.text.find('~') != std::string::npos) continue;
            int dy = at.first - v.y;
            if (dy > 0 && dy < 100 && std::abs(v.x - at.second) < 60 && dy < best_dy) best_dy = dy, r.label = v.text;
        }
    }
    std::vector<std::pair<std::pair<int, int>, ModernRow>> order;
    // tabs: three or more buttons of one id on one line (the pause screen's); that id's row is then its list
    {
        std::map<uint32_t, std::vector<const Seen*>> buttons;
        for (const Seen& v : seen)
            if (v.type == 1) buttons[v.id].push_back(&v);
        for (auto& [id, b] : buttons) {
            if (b.size() < 3 || b.front()->y != b.back()->y) continue;
            std::sort(b.begin(), b.end(), [](auto a, auto c) { return a->x < c->x; });
            for (const Seen* t : b) {  // the current tab: the focused widget (+0xAC) is its button
                if (t->w == focused) page.tab = int(page.tabs.size());
                page.tabs.push_back(Titled(Unspace(t->text)));
            }
            if (rows.count(id)) rows[id].label.clear(), rows[id].kind = kModernList;
        }
    }
    // a linked list (type 6, ListFirst): a row for each entry the cursor stops on (their steps from the shown one
    // count those alone); a table (columns of words, the score) where the page's button line has no ~A: its lines text
    bool select = false;
    for (const Seen& v : seen) select |= v.type == 5 && v.text.find("~A") != std::string::npos;
    std::vector<std::string> table;
    for (const Seen& v : seen) {
        // The pause layout picker is a one-column list sharing the tabs' id. Keep its
        // selected layout as a choice instead of losing it among the bindings table.
        if (page.page == 0x4000004B && v.type == 6 && R32(v.w + 0x20) == 9) {
            ModernRow r;
            r.id = v.id, r.kind = kModernChoice, r.label = "Joystick Layout", r.value = v.text;
            r.focused = true;
            order.push_back({{v.y, v.x}, r});
            continue;
        }
        if (v.type != 6 || !rows.count(v.id) || !rows[v.id].label.empty()) continue;
        const uint32_t shown = R32(v.w + 0x560);
        std::vector<std::vector<std::string>> entries;
        std::vector<uint32_t> ats;
        bool columns = false;
        for (uint32_t it = ListFirst(v.w); it && entries.size() < 40 && mem::IsCommitted(it + 0x2C8); it = R32(it)) {
            entries.push_back(ListTexts(v.w, it)), ats.push_back(it);
            columns |= entries.back().size() >= 2;
        }
        if (columns && !select) {  // each line its columns, a tab between them (the UI lines them up)
            for (size_t i = 0; i < entries.size(); i++) {
                if (entries[i].empty()) continue;
                std::string line;
                for (int c = 0; c < ListColumns(v.w); c++) line += (c ? "\t" : "") + Unspace(ListText(ats[i], c));
                table.push_back(line);
            }
            rows.erase(v.id);
            continue;
        }
        std::vector<std::pair<int, std::string>> picks;  // a step and its words
        int at = -1, k = 0;
        for (size_t i = 0; i < entries.size(); i++) {
            if (U8(ats[i] + 0x2C8)) continue;  // a header or a gap: the cursor passes it by
            if (ats[i] == shown) at = k;
            // its words: the first column that is not a lone mark (the objectives' "~I", a state's picture)
            for (const std::string& t : entries[i])
                if (!(t.size() == 2 && t[0] == '~')) {
                    picks.push_back({k, Titled(PressTo(Unspace(t)))});
                    break;
                }
            k++;
        }
        if (at < 0 || picks.empty()) continue;
        for (auto& [step, label] : picks) {
            ModernRow r;
            r.id = v.id, r.kind = kModernButton, r.label = label, r.list = true, r.list_step = step - at;
            r.focused = v.id == focused_id && step == at;
            order.push_back({{v.y, step}, r});
        }
        rows.erase(v.id);
    }
    // a list whose table 0x7F680 drew from (ModernListSeen: Select Difficulty's, Edit Codename's): a row for each of
    // its entries in the widget's range (+0x128 to +0x12C), 24 bytes an entry: +4 its label's string handle (GetText
    // 0x6D460), +0x10 enabled; the current one its value (message 0x40)
    for (const Seen& v : seen) {
        auto tl = g_lists.find(v.w);
        if (tl == g_lists.end() || (v.type != 6 && v.type != 10) || !rows.count(v.id) || !rows[v.id].label.empty()) continue;
        const int lo = int(R32(v.w + 0x128)), hi = int(R32(v.w + 0x12C));
        if (lo < 0 || hi < lo || hi - lo > 40 || !mem::IsCommitted(tl->second + uint32_t(hi + 1) * 24 - 1)) continue;
        const uint32_t eax = ctx.eax;
        const int cur = int(kernel::CallGuest(ctx, kSetWidget, {v.w, 0x40, 0, 0}) & 0xFF);
        std::vector<ModernRow> made;
        for (int k = lo; k <= hi; k++) {
            const uint32_t e = tl->second + uint32_t(k) * 24;
            ModernRow r;
            const uint32_t handle = R32(e + 4);
            if (handle && handle != ~0u) r.label = Titled(Text(kernel::CallGuest(ctx, kGetText, {handle, 0})));
            if (r.label.empty()) break;  // not the table it was (the widget's memory another's now)
            r.id = v.id, r.kind = kModernButton, r.list = true, r.list_step = k - cur, r.disabled = !U8(e + 0x10);
            r.focused = v.id == focused_id && k == cur;
            if (const uint32_t hh = R32(e + 8); hh && hh != ~0u)  // its help line's handle (as 0x7F680 gives the help box)
                r.help = Text(kernel::CallGuest(ctx, kGetText, {hh, 0}), 1000);
            // Match the original map ID, including scenario-specific lists and translations.
            if (menu_theme != 1 && page.page == 0x40000013)
                for (int i = 0; i < kMapCount; ++i)
                    if (R32(kMapTable + i * 24 + 12) == R32(e + 12)) r.map_preview = i;
            if (menu_theme != 1 && r.focused && page.page == 0x4000003F && tl->second == 0x245338) {  // bot setup copies the table here
                page.preview_id = int(R32(e + 12));
                page.preview_name = r.label;
            }
            made.push_back(r);
        }
        ctx.eax = eax;
        if (int(made.size()) != hi - lo + 1 || cur < lo || cur > hi) continue;
        for (ModernRow& r : made) order.push_back({{v.y, r.list_step + 100}, r});
        rows.erase(v.id);
    }
    // else a list: one widget to press (type 6 or 10) with no label of its own, and a label drawn on several lines
    // (0x7F680's five: the entries two before the current one to two after it): each line a row, the middle the current
    std::map<uint32_t, std::vector<const Seen*>> lines;
    for (const Seen& v : seen)
        if (v.type == 5 && !rows.count(v.id) && v.id != kHelpBox) lines[v.id].push_back(&v);
    const std::vector<const Seen*>* most = nullptr;
    for (auto& [id, l] : lines)
        if (l.size() >= 3 && (!most || l.size() > most->size())) most = &l;
    for (auto it = rows.begin(); most && it != rows.end(); ++it) {
        ModernRow& lr = it->second;
        if (!lr.label.empty() || (lr.kind != kModernList && lr.kind != kModernSlider)) continue;
        std::vector<const Seen*> l = *most;
        std::sort(l.begin(), l.end(), [](auto a, auto b) { return a->y < b->y; });
        const int mid = int(l.size() - 1) / 2;
        for (int k = 0; k < int(l.size()); k++) {
            if (l[k]->text.empty()) continue;
            ModernRow r;
            r.id = lr.id, r.kind = kModernButton, r.label = l[k]->text, r.list = true, r.list_step = k - mid;
            r.focused = lr.id == focused_id && k == mid;
            order.push_back({{where[lr.id].first, k}, r});
        }
        rows.erase(it);
        break;
    }
    for (auto& [id, r] : rows) {
        if (r.label.empty() && r.value.empty()) continue;
        if (r.label.empty()) r.label = r.kind == kModernList ? "" : r.value;
        r.focused = id == focused_id;
        order.push_back({where[id], r});
    }
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.first < b.first; });
    for (auto& [at, r] : order) {
        r.label = Unspace(r.label), r.value = Unspace(r.value);
        if (r.focused) page.focus = int(page.rows.size());
        page.rows.push_back(std::move(r));
    }
    // the title: the topmost text that is not a row's; the help box's line
    int best = 1 << 30;
    for (const Seen& v : seen) {
        if (v.type != 5 || v.text.empty()) continue;
        if (v.id == kHelpBox) {
            page.help = v.text;
            continue;
        }
        if (v.text.find('~') != std::string::npos) {
            page.prompt = v.text;
            continue;
        }
        if (rows.count(v.id)) continue;
        if (v.y < best && v.y < 120) best = v.y, page.title = v.text;
    }
    // the split screen's agents (labels "AGENT 1" ...), and a page of text: the labels that are not the title, the
    // prompt, a row's or one taken as a row's label (Choose Character), top down
    std::vector<const Seen*> text_lines;
    // a message box: a text box's words (0x94CF0), its button line a list's entry (not the help box's, nor the split
    // screen's "Connect the controller" boxes)
    std::vector<const Seen*> boxes;
    for (const Seen& v : seen) {
        if (v.type == 200 && !v.text.empty()) {
            if (v.id == kHelpBox && page.help.empty()) page.help = v.text;
            else if (v.id != kHelpBox && !rows.count(v.id)) boxes.push_back(&v);
            continue;
        }
        if (v.type != 5 || v.text.empty() || v.id == kHelpBox || rows.count(v.id) || v.text == page.title ||
            v.text.find('~') != std::string::npos)
            continue;
        if (v.text.size() == 7 && v.text.compare(0, 6, "AGENT ") == 0) {
            page.agents.push_back(Titled(v.text));
            continue;
        }
        bool used = false;
        for (const ModernRow& r : page.rows) used |= r.label == v.text;
        if (!used) text_lines.push_back(&v);
    }
    std::sort(page.agents.begin(), page.agents.end());
    if (page.title.empty() && page.page == 0x40000002) page.title = "Main Menu";
    if (page.title.empty() && page.page == 0x4000004B) page.title = "Paused";
    // a page with no title of its own: its text boxes are its message (the box's button "1" no row); else the first
    // is the page's description, the help line's when it has none (Select Map's, Scenario Options')
    const bool message = !boxes.empty() && page.agents.size() < 2 && page.title.empty();
    if (message) {
        text_lines.insert(text_lines.end(), boxes.begin(), boxes.end());
        std::vector<ModernRow> kept;
        page.focus = -1;
        for (ModernRow& r : page.rows) {
            if (std::none_of(r.label.begin(), r.label.end(), [](char c) { return std::isalpha(static_cast<unsigned char>(c)); }))
                continue;
            if (r.focused) page.focus = int(kept.size());
            kept.push_back(std::move(r));
        }
        page.rows = std::move(kept);
    } else if (!boxes.empty() && page.help.empty() && page.agents.size() < 2) {
        page.help = boxes.front()->text;
    }
    std::sort(text_lines.begin(), text_lines.end(), [](auto a, auto b) { return a->y != b->y ? a->y < b->y : a->x < b->x; });
    page.texts = table;
    // labels side by side on one line (the controls' "Y-Axis" and "Normal") one line, a tab between them
    for (size_t k = 0; k < text_lines.size(); k++) {
        std::string line = Unspace(text_lines[k]->text);
        while (k + 1 < text_lines.size() && text_lines[k]->type == 5 && text_lines[k + 1]->type == 5 &&
               std::abs(text_lines[k + 1]->y - text_lines[k]->y) <= 4)
            line += "\t" + Unspace(text_lines[++k]->text);
        if (std::find(page.texts.begin(), page.texts.end(), line) == page.texts.end()) page.texts.push_back(line);
    }
    if (!page.slots.empty() && page.page == 0x40000019 && page.rows.empty()) {
        page.help = "Press Enter to join or confirm your codename.";
        for (const auto* box : boxes)
            if (box->x < 300 && box->y < 230 && box->text.find("~A") != std::string::npos)
                page.help = box->text;
    }
    if (page.help.empty()) page.help = GraphicsMenuHelp(page.page, focused_id);
    RowHelp(ctx, page, seen, focused_id);
    // the multiplayer debriefing (0x40000033, filled by 0x8B9F7...): a column a fighter under four buttons (0x1000015D,
    // their label a picture's code, "1"), its place (0x10000156), name (0x10000158), points (0x10000159), kills (the
    // game's "Victories", 0x10000240), deaths (0x1000015A) and total (0x1000015C); the result under them (0x1000023D). Shown as a table, a
    // line a fighter, the result as the Info box's, and two buttons: Continue (A) and Replay (Y)
    if (page.page == kDebriefing) {
        std::vector<int> xs;
        for (const Seen& v : seen)
            if (v.id == kDebriefColumn && v.type == 1) xs.push_back(v.x);
        std::sort(xs.begin(), xs.end());
        struct Fighter {
            std::string place, name, points, kills, deaths, total;
        };
        std::vector<Fighter> cols(xs.size());
        std::string result;
        for (const Seen& v : seen) {
            if (v.id == 0x1000023D && v.type == 5) result = v.text;
            if (v.type != 5 || xs.empty()) continue;
            size_t c = 0;
            for (size_t k = 1; k < xs.size(); k++)
                if (std::abs(v.x - xs[k]) < std::abs(v.x - xs[c])) c = k;
            if (std::abs(v.x - xs[c]) > 60) continue;
            Fighter& f = cols[c];
            if (v.id == 0x10000156) f.place = v.text;
            else if (v.id == 0x10000158) f.name = v.text;
            else if (v.id == 0x10000159) f.points = v.text;
            else if (v.id == 0x10000240) f.kills = v.text;
            else if (v.id == 0x1000015A) f.deaths = v.text;
            else if (v.id == 0x1000015C) f.total = v.text;
        }
        page.tabs.clear(), page.tab = -1;
        page.texts = {"Agent\tPoints\tKills\tDeaths\tTotal"};
        for (const Fighter& f : cols)
            if (!f.name.empty())
                page.texts.push_back(f.place + "   " + f.name + "\t" + f.points + "\t" + f.kills + "\t" + f.deaths + "\t" + f.total);
        page.rows.clear();
        ModernRow go, replay;
        go.id = kDebriefColumn, go.label = "Continue", go.help = result.empty() ? "On to the lobby." : result;
        go.focused = true;
        replay.id = kReplayRow, replay.label = "Replay", replay.help = "Play this match again.";
        page.rows = {go, replay};
        page.focus = 0;
        page.help = result;
        page.prompt = "~A Continue  ~Y Replay";
        if (static const bool dump = std::getenv("NF_MM_DUMP") != nullptr; dump) {
            static std::string said;
            std::string all;
            for (const std::string& t : page.texts) all += " | " + t;
            if (all != said) said = all, LOGR("nightfire: debriefing:%s | %s", all.c_str(), result.c_str());
        }
    }
    // our pages' rows that open another page (More Settings' Key Bindings, Steering Wheel, Co-op, Achievements, ...:
    // a choice of one value, "Open", that A presses): buttons, as Style Options' and Effects', not values with arrows
    for (ModernRow& r : page.rows)
        if (r.kind == kModernChoice && (r.value == "Open" || r.value == "Restore")) r.kind = kModernButton, r.value.clear();
    // the pause screen: Quit last (under Settings and Photo Mode, ours after the game's three); the rows' order is the
    // UI's alone (each row keeps its steps from the current entry)
    if (page.page == 0x4000004B) {
        std::stable_partition(page.rows.begin(), page.rows.end(), [](const ModernRow& r) { return r.label.rfind("Quit", 0) != 0; });
        page.focus = -1;
        for (int i = 0; i < int(page.rows.size()); i++)
            if (page.rows[i].focused) page.focus = i;
    }
    const bool move_lobby = ModernLobbyMove();
    const int dpad = ModernDpadStep();  // a d-pad Left / Right this frame, for values of ours (each frame: none kept)
    // The host's initial choice is only written to the join record on confirmation.
    // Read the highlighted character with the same widget message as 0x88911.
    if (menu_theme != 1 && page.page == 0x40000051 && NetOn() && R32(0x245698) == 3) {
        for (const Seen& v : seen) {
            if (v.type != 9 || v.id != 0x100001A1) continue;
            const uint32_t eax = ctx.eax;
            const uint32_t id = kernel::CallGuest(ctx, kSetWidget, {v.w, 0x35, 0, 0});
            ctx.eax = eax;
            if (id >= kCharacterCount) break;
            page.preview_id = int(id);
            page.preview_name = v.text;
            for (LanSlot& slot : page.slots)
                if (slot.mine(page.me) && slot.local == 0)
                    slot.character_id = page.preview_id, slot.character = v.text;
            break;
        }
    }
    if (page.page == 0x40000049) {
        const bool online = NetOn();
        bool ready = false;
        const bool setup = host && SharedLobby();
        const std::string blocked = setup ? LobbyStartBlock() : "";
        const bool waiting = online && host && (!can_start || !blocked.empty());
        const bool offline = online && !host && page.me < 0;
        if (online && menu_theme != 1) {
            // The numbered roster already shows everyone. Keep the match details
            // separate from the classic list and its duplicate names and scores.
            page.texts.clear();
            page.title = page.next_round ? "Next round" : "Lobby";
            for (uint32_t id = 0x1000022D; id <= 0x10000232; ++id) {
                const auto it = std::find_if(seen.begin(), seen.end(), [=](const Seen& v) { return v.id == id; });
                page.match_details.push_back(it == seen.end() ? "" : it->text);
            }
        }
        if (online) {
            for (const LanSlot& slot : page.slots) {
                if (!slot.mine(page.me) || slot.local != 0) continue;
                if (dpad && !OnlinePanelOpen()) LobbyCharacter(dpad);
                ready = slot.ready;
                ModernRow r;
                r.id = kCharacterRow, r.kind = kModernChoice, r.label = "Your character";
                r.value = slot.character.empty() ? "-" : slot.character;
                page.preview_id = slot.character_id;
                page.preview_name = slot.character;
                page.rows.insert(page.rows.begin(), r);
                if (page.focus >= 0) page.focus++;
                break;
            }
            if (menu_theme != 1) {
                page.prompt = offline ? "~B Leave" : std::string(waiting ? "" : host ? "~A Start Game  " :
                              ready ? "~A Not ready  " : "~A Ready  ") + "~H Character  ~B Back";
            }
            if (full && menu_theme != 1) page.help = "All seven places are taken. You will connect automatically when a player leaves.";
            else if (page.next_round) page.help = "A match is in progress. If no bot is available to replace, you will join the next round.";
            else if (std::string hint = LobbyHint(); !hint.empty()) page.help = hint;
        }
        for (ModernRow& r : page.rows)
            if (r.id == kLobbyAction) {
                r.label = !online || host ? "Start Game" : ready ? "Ready (Enter: not ready)" : "I'm Ready";
                if (page.next_round) r.label = ready ? "Ready for next round" : "Ready up for next round";
                if (menu_theme != 1 && (waiting || offline)) {
                    r.label = waiting ? "Waiting for players" : full ? "Waiting for a place" : "Disconnected";
                    r.disabled = true;
                }
            }
        if (setup) {
            if (move_lobby && !OnlinePanelOpen()) FocusLobbySetup(!LobbySetupFocused());
            ModernRow options;
            options.id = kSetupRow;
            options.label = "Match setup";
            options.help = "Choose a scenario, map, AI bots and rules. Players stay in this lobby.";
            options.focused = LobbySetupFocused();
            const auto start = std::find_if(page.rows.begin(), page.rows.end(),
                [](const ModernRow& r) { return r.id == kLobbyAction; });
            if (start != page.rows.end()) {
                start->focused = !options.focused;
                start->help = blocked.empty() ? page.help : blocked;
                if (!blocked.empty()) page.help = blocked;
                if (blocked.empty() && options.focused) page.help = options.help;
                page.focus = int(start - page.rows.begin()) + (options.focused ? 0 : 1);
                page.rows.insert(start, options);
            }
            page.prompt = "~A Select  ~H Character  ~B Leave";
        } else if (SharedLobby() && !offline) {
            page.prompt = std::string(ready ? "~A Not ready" : "~A Ready") + "  ~H Character  ~B Leave";
        }
    }
    if (page.page == kScenarioOptions && SharedLobby() && !NetGuest() && !page.rows.empty()) {
        ModernRow& apply = page.rows.front();
        if (apply.id == 0x100000F4 && apply.list) {
            apply.label = "Apply and return to lobby";
            apply.help = "Save these settings and return to the lobby. Choose Start Game there to begin.";
            if (apply.focused) page.help = apply.help;
        }
    }
    if (page.title.empty() && message) page.title = "Notice";
    // the codename keyboard (0x40000020, Enter New Codename): the name typed on the PC's keyboard (CodenameKey). Each
    // key is the page's own key with that letter focused (message 0x22 to the menu context) and A pressed, so the
    // game's entry is kept (its first key replaces the name it offers, it keeps the length); the name is the buffer
    // 0x245200. The three keys without a letter, left to right: delete, space, done
    const int64_t frame_now = NowMs();
    RenameFinish(frame_now);
    // the AI bots, how many (Scenario Options): given as the page opens; taken from the bots' own pages coming back
    static uint32_t bots_page_was = 0;
    // Keep the saved preference when people arrive or leave. Only a deliberate
    // adjustment changes it. The game gets the count that fits this session.
    static uint32_t previous_limit = kMostAiBots;
    const bool online_bots = page.page == kScenarioOptions && NetOn();
    const bool no_bots = page.page == kScenarioOptions && std::any_of(page.rows.begin(), page.rows.end(),
        [](const ModernRow& r) { return r.list && r.label == "AI Bots" && r.disabled; });
    const uint32_t limit = no_bots ? 0u : online_bots ? uint32_t(slots::BotLimit(LanStatus().players)) : kMostAiBots;
    if (page.page == kScenarioOptions) {
        const bool from_bots = bots_page_was == 0x40000027 || bots_page_was == 0x4000002C || bots_page_was == 0x4000003F;
        if (from_bots && PlayingBots() != std::min(mp_bots, previous_limit)) {
            mp_bots = PlayingBots();
            app::Save();
        }
        const uint32_t wanted = std::min(mp_bots, limit);
        if ((bots_page_was != kScenarioOptions || limit != previous_limit) && PlayingBots() != wanted) SetBots(ctx, wanted);
        previous_limit = limit;
    }
    auto adjust_bots = [&](int delta) {
        const auto count = uint32_t(std::clamp(int(PlayingBots()) + delta, 0, int(limit)));
        if (count == PlayingBots()) return;
        mp_bots = count;
        SetBots(ctx, count);
        app::Save();
    };
    auto bot_value = [&] {
        return std::to_string(PlayingBots()) + (online_bots && menu_theme != 1 ? " / " + std::to_string(limit) : "");
    };
    if (page.page != 0) bots_page_was = page.page;
    static int bots_step = 1000;  // the AI Bots entry's place in the list (from the focused one)
    static uint32_t bots_row = 0;
    if (page.page == kScenarioOptions) {
        bots_row = 0;
        for (ModernRow& r : page.rows)
            if (r.list && r.label == "AI Bots") {
                if (no_bots || !limit) {
                    r.disabled = true;
                    r.label = no_bots ? "AI Bots  /  Unavailable" : "AI Bots  /  No space";
                    r.help = no_bots ? "This map or scenario does not allow AI bots." : "All seven places are reserved for players.";
                    if (r.focused) page.help = r.help;
                    continue;
                }
                r.kind = kModernChoice, r.value = bot_value();
                bots_row = r.id, bots_step = r.list_step;
                // the keys: Left / Right on it change how many
                if (r.focused) {
                    static bool was[2] = {};
                    const bool keys = input::KeyboardPlays() && !app::KeyCaptureBusy() && !OnlinePanelOpen();
                    const bool held[2] = {keys && input::KeyHeld(0x25), keys && input::KeyHeld(0x27)};
                    for (int k = 0; k < 2; k++) {
                        if ((held[k] && !was[k]) || dpad == (k ? 1 : -1)) {
                            adjust_bots(k ? 1 : -1);
                            r.value = bot_value();
                        }
                        was[k] = held[k];
                    }
                }
                r.help = online_bots ? "Players and bots share 7 places. Joining players replace bots. Left/Right changes the count. Enter opens bot setup."
                                     : "Use Left/Right to change the number of bots. Press Enter to set up individual bots.";
                if (page.help.empty() || r.focused) page.help = r.help;
            }
    }
    if (page.page != kEditCodename || LoadedCodename().empty()) g_rename.on = false;
    // NF_RENAME_TYPE (tests): these keys typed as a rename begins ('<' Backspace, '|' Enter)
    if (static const char* test_keys = std::getenv("NF_RENAME_TYPE"); test_keys && *test_keys && g_rename.on) {
        for (const char* k = test_keys; *k; k++) CodenameKey(*k == '<' ? '\b' : *k == '|' ? '\n' : *k == '~' ? '\x1b' : *k);
        test_keys = nullptr;
    }
    const bool renaming = g_rename.on;
    bool rename_save = false;
    const std::vector<ModernRow> rename_rows = renaming ? page.rows : std::vector<ModernRow>();
    if (renaming) {
        page.entry = true;
        page.title = "Rename Codename";
        page.entry_text = g_rename.text;
        page.rows.clear(), page.focus = -1, page.texts.clear(), page.tabs.clear();
        page.prompt = "[A-Z 0-9] Type [Backspace] Delete [Enter] Save [Esc] Cancel";
        page.help = !g_rename.note.empty()
                        ? g_rename.note
                        : "The new name for " + g_rename.old_name + ", saved with all of its progress and settings. The save "
                          "under the old name is moved to the hdd\\codename-backups folder.";
        if (menu_theme == 1) page.texts = {"New codename: " + g_rename.text + "_", "Enter saves it, Esc cancels"};
        char c;
        while (!rename_save && g_rename.on && CodenameNextKey(c)) rename_save = RenameKey(c);
        page.entry_text = g_rename.text;
    } else if (page.page == kEditCodename && !LoadedCodename().empty()) {
        page.prompt += "  [F2] Rename";
    }
    // the codename list (Edit Codename, 0x4000001B) on Default: it cannot be renamed either
    if (page.page == 0x4000001B && page.help.rfind("Select the default game settings", 0) == 0)
        page.help += " The Default profile cannot be renamed.";
    const bool keyboard = page.page == kCodenameKeyboard;
    const bool rename_keys = g_rename.on || frame_now < g_rename.keys_until;  // the keys kept from the game meanwhile
    CodenameTypingSet(keyboard || rename_keys, rename_keys);
    if (keyboard) {
        page.entry = true;
        for (uint32_t a = kCodenameBuffer; a < kCodenameBuffer + 32; a++) {
            const uint8_t c = U8(a);
            if (!c) break;
            if (c >= 0x20 && c < 0x7F) page.entry_text += char(c);
        }
        page.rows.clear(), page.focus = -1, page.texts.clear();
        page.prompt = "[A-Z 0-9] Type [Backspace] Delete [Enter] Save [Esc] Back";
        page.help = "Type the codename on the keyboard: up to 8 letters, numbers and spaces. Backspace deletes the last letter, "
                    "Enter saves the codename, Esc goes back without it.";
        if (menu_theme == 1) page.texts = {"Codename: " + page.entry_text + "_", "Enter saves it, Backspace deletes, Esc goes back"};
        // NF_CODENAME_TYPE (tests): keys typed as the page comes up, '<' Backspace and '|' Enter
        static const char* test_keys = std::getenv("NF_CODENAME_TYPE");
        if (test_keys && *test_keys) {
            for (const char* k = test_keys; *k; k++) CodenameKey(*k == '<' ? '\b' : *k == '|' ? '\n' : *k);
            test_keys = nullptr;
        }
        static int64_t next_key = 0;
        char c = 0;
        if (NowMs() >= next_key && CodenameNextKey(c) && c != '\x1b') {
            std::vector<const Seen*> special;
            const Seen* key = nullptr;
            const char want = char(std::toupper(static_cast<unsigned char>(c)));
            for (const Seen& v : seen) {
                if (v.id != kCodenameKey || v.type != 1) continue;
                if (v.text.empty()) special.push_back(&v);
                else if (v.text.size() == 1 && v.text[0] == want) key = &v;
            }
            std::sort(special.begin(), special.end(), [](auto a, auto b) { return a->x < b->x; });
            if (special.size() == 3) {
                if (c == '\b') key = special[0];
                else if (c == ' ') key = special[1];
                else if (c == '\n') key = special[2];
            }
            if (key) {
                const uint32_t eax = ctx.eax;
                if (key->w != focused) kernel::CallGuest(ctx, kSetWidget, {Context(), 0x22, 0, key->w});
                ctx.eax = eax;
                ModernMenuPress(input::kA);
                next_key = NowMs() + 170;
            }
        }
    }
    if (rename_save) {
        // the new name the loaded codename's and its list entry's, then the page's Save Codename (the list's entry
        // labelled so: focused, then A)
        const std::string to = g_rename.text, from = g_rename.old_name;
        char* loaded = &kernel::G<char>(kLoadedName);
        std::memset(loaded, 0, kNameMost + 1);
        std::memcpy(loaded, to.data(), std::min(to.size(), kNameMost));
        for (uint32_t k = 0, n = std::min(R32(kSaveNameCount), 0x1002u); k < n; k++) {
            char* e = &kernel::G<char>(kSaveNames + k * 9);
            if (std::string(e, strnlen(e, 9)) != from) continue;
            std::memset(e, 0, 9);
            std::memcpy(e, to.data(), std::min(to.size(), kNameMost));
        }
        if (const uint32_t e = ListedName(from)) {
            std::memset(&kernel::G<char>(e), 0, 0x20);
            std::memcpy(&kernel::G<char>(e), to.data(), std::min(to.size(), kNameMost));
        }
        g_rename.on = false;
        g_rename.pending = true, g_rename.from = from, g_rename.to = to, g_rename.until = frame_now + 30000;
        g_rename.next_check = frame_now + 500;
        RenameMoveOld();
        g_rename.save_list = 0;
        for (const ModernRow& r : rename_rows)
            if (r.list && r.label.find("Save") != std::string::npos) {
                g_rename.save_list = r.id, g_rename.save_steps = r.list_step;
                break;
            }
        g_rename.save_at = frame_now + 300;
        g_rename.keys_until = g_rename.save_at + 140 * (std::min(std::abs(g_rename.save_steps), 8) + 1) + 300;
        LOGR("nightfire: codename \"%s\" renamed \"%s\"%s", from.c_str(), to.c_str(),
             g_rename.save_list ? ", saving" : ": no Save Codename on the page (saved when the codename is next saved)");
    }
    if (g_rename.save_at && frame_now >= g_rename.save_at) {  // Save Codename: focused, then A
        if (page.page == kEditCodename && g_rename.save_list) {
            if (g_rename.save_list != focused_id) MenuFocus(ctx, 0, pw, g_rename.save_list);
            for (int k = 0; k < std::abs(g_rename.save_steps) && k < 8; k++)
                ModernMenuPress(g_rename.save_steps > 0 ? input::kDown : input::kUp);
            ModernMenuPress(input::kA);
        }
        g_rename.save_at = 0;
    }
    // up: rows to press, the split screen's agents, or a page of text with tabs, a button line or a message box's
    // words; the title screen ("Press START", its copyright lines) and the other pages to wait through keep the game's
    // own drawing
    page.up = !ClassicPage(page.page) && (page.entry || !page.rows.empty() || page.agents.size() >= 2 || !page.tabs.empty() ||
                                          (!page.texts.empty() && (!page.prompt.empty() || message)));
    if (dump) {  // the rows made, as they change
        static std::string last_rows;
        std::string all;
        for (const ModernRow& r : page.rows) all += " [" + r.label + (r.value.empty() ? "" : ": " + r.value) + (r.focused ? "*" : "") + "]";
        if (all != last_rows) last_rows = all, LOGR("nightfire: rows of %08X:%s", page.page, all.c_str());
        static std::string last_help;
        std::string helps;
        for (const ModernRow& r : page.rows) helps += " [" + r.label + ": " + r.help.substr(0, 40) + "]";
        if (helps != last_help) last_help = helps, LOGR("nightfire: help of %08X:%s", page.page, helps.c_str());
    }
    const int64_t now = NowMs();
    if (page.up) {
        g_modern_pages.insert(page.page), g_last_up = page, g_last_up_ms = now;
        ModernMenuPublish(page);
    } else if (!ClassicPage(page.page) && g_last_up.up && now - g_last_up_ms < 400) {
        ModernMenuPublish(g_last_up);  // a page opening or closing (its widgets hidden a moment): the last one kept
    } else {
        ModernMenuPublish(page);
    }

    // NF_TEST_TAB=<n> (tests): on the pause screen, 2 s in, tab n focused at once (its button given the focus)
    if (static const char* tt = std::getenv("NF_TEST_TAB"); tt && *tt && page.page == 0x4000004B) {
        static int frames = 0;
        if (++frames == 120) {
            std::vector<const Seen*> tabs;
            for (const Seen& v : seen)
                if (v.id == 0x10000028 && v.type == 1) tabs.push_back(&v);
            std::sort(tabs.begin(), tabs.end(), [](auto a, auto b) { return a->x < b->x; });
            const size_t k = size_t(std::atoi(tt));
            if (k < tabs.size()) {
                const uint32_t eax = ctx.eax;
                kernel::CallGuest(ctx, kSetWidget, {Context(), 0x22, 0, tabs[k]->w});
                ctx.eax = eax;
                LOGR("nightfire: test tab %zu focused", k);
            }
        }
    }
    // NF_DUMP_SLOTS (tests): the fighters' slots (0x25FE38, 0x30 each: a name, +0x24 the character) on the debriefing
    if (static const bool ds = std::getenv("NF_DUMP_SLOTS") != nullptr; ds && page.page == 0x40000033) {
        static bool done = false;
        if (!done) {
            done = true;
            for (uint32_t i = 0; i < 12; i++) {
                const uint32_t e = 0x25FE38 + i * 0x30;
                LOGR("nightfire: slot %u: \"%s\" +1C %08X +20 %08X +24 %08X +28 %08X +2C %08X", i, Text(e, 0x1C).c_str(), R32(e + 0x1C),
                     R32(e + 0x20), R32(e + 0x24), R32(e + 0x28), R32(e + 0x2C));
            }
            for (uint32_t i = 0; i < 6; i++) {
                const uint32_t b = 0x245282 + i * 0x12;
                LOGR("nightfire: bot record %u: playing %u team %u character %u", i, U8(b + 0xE), U8(b + 0xF), U8(b + 0x10));
            }
            LOGR("nightfire: bots %u (0x245281), humans %u, total bots %u", U8(0x245281), R32(0x260044), R32(0x260048));
        }
    }
    // NF_DUMP_LIST (tests): a type 6 list's fields, as they change
    if (static const bool dl = std::getenv("NF_DUMP_LIST") != nullptr; dl)
        for (const Seen& v : seen)
            if (v.type == 6) {
                static std::string last;
                char b[256];
                std::snprintf(b, sizeof b, "%08X: 500 %08X 560 %08X 270 %08X 278 %08X 27C %08X 564 %08X 568 %08X 2C0 %08X first %08X",
                              v.id, R32(v.w + 0x500), R32(v.w + 0x560), R32(v.w + 0x270), R32(v.w + 0x278), R32(v.w + 0x27C),
                              R32(v.w + 0x564), R32(v.w + 0x568), R32(v.w + 0x2C0), ListFirst(v.w));
                if (last != b) last = b, LOGR("nightfire: list %s", b);
            }
    // NF_TEST_CLICK=<page hex>:<step> (tests): on that page, 2 s after it opens, a click on the focused list's entry that
    // many steps away (as the UI sends it)
    if (static const char* tc = std::getenv("NF_TEST_CLICK"); tc && *tc) {
        static int frames = 0;
        static bool done = false;
        const char* colon = std::strchr(tc, ':');
        if (!done && colon && page.page == std::strtoul(tc, nullptr, 16) && ++frames == 120) {
            done = true;
            ModernAction t{focused_id, int(input::kA), page.page, true, std::atoi(colon + 1)};
            LOGR("nightfire: test click: %08X, %d steps", focused_id, t.list_step);
            ModernMenuQueue(t);
        }
    }

    // the UI's clicks, for this page
    ModernAction a;
    while (ModernMenuAction(a)) {
        if (a.page != page.page) continue;
        if (a.kick_peer > 0) {
            if (host) LanKick(a.kick_peer, a.kick_address);
            continue;
        }
        if (g_rename.on) {  // renaming: Back (the right button, the footer's) cancels, the rows are hidden
            if (a.control == input::kB) g_rename.on = false;
            continue;
        }
        if (page.page == kScenarioOptions && a.id == bots_row && a.list && a.list_step == bots_step &&
            (a.control == input::kLeft || a.control == input::kRight)) {
            adjust_bots(a.control == input::kRight ? 1 : -1);
            continue;
        }
        if (host && SharedLobby() && page.page == 0x40000049 && (a.id == kSetupRow || a.id == kLobbyAction)) {
            FocusLobbySetup(a.id == kSetupRow);
            if (a.control == input::kA) ModernMenuPress(input::kA);
            continue;
        }
        if (a.id == kCharacterRow) {  // the lobby's character arrows
            if (a.portrait >= 0) LobbyPickCharacter(a.portrait);
            else if (a.control == input::kLeft || a.control == input::kRight) LobbyCharacter(a.control == input::kRight ? 1 : -1);
            continue;
        }
        if (a.id == kReplayRow) {  // the debriefing's Replay: Y, as its button line says
            if (a.control == input::kA) ModernMenuPress(input::kY);
            continue;
        }
        if (a.id == kRenameRow) {
            if (a.control == input::kA) RenameStart();
            continue;
        }
        // On the native Controls tab, up/down cycle layouts; left/right change tabs.
        if (page.page == 0x4000004B && page.tab == 2 && a.id == 0x10000028) {
            if (a.control == input::kLeft) a.control = input::kUp;
            else if (a.control == input::kRight || a.control == input::kA) a.control = input::kDown;
        }
        if (a.id && a.id != focused_id) MenuFocus(ctx, 0, pw, a.id);
        // a scrolling list's entry (type 10: Edit Codename's, the codenames', Select Difficulty's): its current one set
        // at once (+0x130, kept within +0x128 to +0x12C, as message 0x40 reads it), not walked to a press at a time.
        // A linked list's (type 6: the pause screen's) alike: its current entry +0x560 and that entry's place, the
        // byte +0x56B; one with headers or gaps (entries the cursor passes by) is walked
        if (a.list && a.list_step) {
            uint32_t w = 0, w6 = 0;
            for (const Seen& v : seen) {
                if (v.id == a.id && v.type == 10) w = v.w;
                if (v.id == a.id && v.type == 6) w6 = v.w;
            }
            if (!w && w6) {
                std::vector<uint32_t> at;
                bool gaps = false;
                for (uint32_t it = ListFirst(w6); it && at.size() < 64 && mem::IsCommitted(it + 0x2C8); it = R32(it))
                    at.push_back(it), gaps |= U8(it + 0x2C8) != 0;
                const uint32_t cur_entry = R32(w6 + 0x560);
                const int cur = int(std::find(at.begin(), at.end(), cur_entry) - at.begin()), to = cur + a.list_step;
                if (!gaps && cur < int(at.size()) && U8(w6 + 0x56B) == cur && to >= 0 && to < int(at.size())) {
                    W32(w6 + 0x560, at[size_t(to)]);
                    kernel::G<uint8_t>(w6 + 0x56B) = uint8_t(to);
                    a.list_step = 0;
                }
            }
            if (w) {
                const int lo = int(R32(w + 0x128)), hi = int(R32(w + 0x12C));
                const int cur = std::clamp(int(R32(w + 0x130)), lo, hi), to = std::clamp(cur + a.list_step, lo, hi);
                if (hi >= lo && hi - lo < 1000) {
                    W32(w + 0x130, uint32_t(to));
                    a.list_step = 0;
                }
            }
        }
        if (a.list && a.control >= 0) {  // a list's entry: up or down to it first
            if (std::abs(a.list_step) > 1) ModernMenuWalk(page.page);
            for (int k = 0; k < std::abs(a.list_step) && k < 8; k++) ModernMenuPress(a.list_step > 0 ? input::kDown : input::kUp);
        }
        if (a.control >= 0) ModernMenuPress(a.control);
    }
}

}  // namespace nf
