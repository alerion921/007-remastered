// The Online page (F1, or ONLINE beside Back in the NightFire menus): direct multiplayer and story co-op, drawn as a
// page of the NightFire theme (src/common/nightfire_theme.h) over whatever is on the screen, the game seeing none of
// the keyboard or mouse meanwhile (MenuMouse). Rows: the game (multiplayer or story co-op), the host's address and
// the UDP port (text boxes: typed, pasted with Ctrl+V; a pasted 1.2.3.4:27787 fills both), listing on the master
// server, Host and Join; while connected the state, Disconnect, the players (the host's Kick: pressed twice), and the
// addresses to give the others (a click copies one); last, what changes only this PC's picture in online games.
// The keyboard: Up / Down and Tab move, Enter and Space press, Left / Right change, Esc closes; in a text box the
// letters are its own and Enter goes on. Requests are consumed from the game's menu frame, never from this thread.
#if defined(_WIN32) || defined(NF_F1_PREVIEW)  // (the preview: .local/f1prev)
#include <imgui.h>
#include <imgui_internal.h>  // ClearActiveID, GetActiveID
#include "common/nightfire_theme.h"
#endif
#include <atomic>
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

#include "common/nightfire.h"
#include "app/app.h"
#include "core/input.h"
#include "core/netplay.h"

namespace {
std::atomic<bool> g_open{false};
#if defined(_WIN32) || defined(NF_F1_PREVIEW)  // (the preview: .local/f1prev)
using namespace nf::theme;

// a row of the page: a section's heading, a line of text, a button, a choice (left / right), a text box
enum class Section { Join, Host, Masters, Session, All };
enum Kind { kHeading, kLine, kButton, kChoice, kField };
struct Item {
    Kind kind;
    std::string label, value, help;
    bool enabled = true;
    std::function<void(int)> act;  // a button: act(0); a choice: act(-1) or act(+1)
    char* text = nullptr;          // a field's text, its size, its characters (digits; digits, dots and a colon)
    size_t size = 0;
    bool digits_only = false;
    ImU32 tint = 0;  // a line's colour, 0 the usual
    bool free_text = false;     // a field of any characters (a name, a web address)
    const char* hint = nullptr;  // a field's text while empty
    bool fills_port = false;    // the host address: a pasted ":port" goes to the next field
    int portrait = -1;  // occupied multiplayer slot
};

int g_focus = 0;               // the focused item, of those that take the focus
int g_followed = -1;         // the row the view last scrolled to (the view follows the focus as it moves)
bool g_focus_field = false;    // the focus just moved onto a text field: the keyboard goes there
std::string g_kick_address;
int g_kick_peer = -1;          // a Kick pressed once: pressed again within 4 s it disconnects that PC
double g_kick_until = 0;
bool g_release = false;        // closed by a key or button still held: the game sees none of it until let go
std::string g_note;            // what the last action said (copied an address, ...)
double g_note_until = 0;

bool Focusable(const Item& it) { return it.kind == kButton || it.kind == kChoice || it.kind == kField; }

// a text box's characters (digits; digits, dots and a colon), and the address box's ":port" moved into the port box
struct FieldUse {
    bool free;  // any printable character
    bool digits;
    char* port;  // the address box: the port box's text, else null
    size_t port_size;
};
int FieldCallback(ImGuiInputTextCallbackData* d) {
    const FieldUse& u = *static_cast<FieldUse*>(d->UserData);
    if (d->EventFlag == ImGuiInputTextFlags_CallbackCharFilter) {
        const ImWchar c = d->EventChar;
        if (u.free) return c >= 0x20 && c < 0x7F && c != '|' ? 0 : 1;  // ('|' parts a saved name from its address)
        if (c >= '0' && c <= '9') return 0;
        if (!u.digits && (c == '.' || c == ':')) return 0;
        return 1;  // anything else left out
    }
    if (d->EventFlag == ImGuiInputTextFlags_CallbackEdit && u.port) {
        const char* colon = std::strchr(d->Buf, ':');
        if (colon) {
            const int at = int(colon - d->Buf);
            if (colon[1]) std::snprintf(u.port, u.port_size, "%.*s", int(u.port_size - 1), colon + 1);
            d->DeleteChars(at, d->BufTextLen - at);
        }
    }
    return 0;
}

std::vector<std::string> ShareAddresses(uint16_t port) {
    std::vector<std::string> out;
    bool known = false;
    const std::string pub = netplay::PublicAddress(&known);
    if (known && !pub.empty()) out.push_back(pub + ":" + std::to_string(port) + "   internet (forward UDP " + std::to_string(port) + ")");
    else out.push_back(known ? "internet: unknown (no STUN answer)" : "internet: looking it up...");
    for (const std::string& a : netplay::LocalAddresses()) {
        const bool vpn = a.rfind("100.", 0) == 0 && std::atoi(a.c_str() + 4) >= 64 && std::atoi(a.c_str() + 4) < 128;
        out.push_back(a + ":" + std::to_string(port) + (vpn ? "   VPN / Tailscale" : "   this network"));
    }
    return out;
}

// ---- the server browser: the games on the chosen master server's list and on this network, each joined with a
// click; the master servers to choose from kept in the settings (master_servers, "name|address": the launcher's
// Servers page shows and edits the same list), added, edited and removed here
constexpr const char* kOriginalName = "Dankelsoft (original)";
constexpr const char* kOriginalUrl = "https://masterserver.dankelsoft.dk/api.php";
struct Master {
    std::string name, url;
};
// an address as the launcher takes it: http:// when no scheme is given, /api.php when no path
std::string MasterUrl(std::string t) {
    while (!t.empty() && t.back() == ' ') t.pop_back();
    while (!t.empty() && t.front() == ' ') t.erase(t.begin());
    if (t.empty()) return {};
    if (t.find("://") == std::string::npos) t = "http://" + t;
    if (t.rfind("http://", 0) != 0 && t.rfind("https://", 0) != 0) return {};
    const size_t host = t.find("://") + 3, slash = t.find('/', host);
    if (slash == std::string::npos) t += "/api.php";
    else if (slash == t.size() - 1) t += "api.php";
    return t;
}
std::string MasterLabel(const std::string& url) {
    const size_t host = url.find("://");
    std::string h = host == std::string::npos ? url : url.substr(host + 3);
    return h.substr(0, h.find('/'));
}
std::vector<Master> Masters() {
    std::vector<Master> out;
    for (const std::string& e : app::Get().master_servers) {
        const size_t bar = e.find('|');
        if (bar == std::string::npos) continue;
        out.push_back({e.substr(0, bar), e.substr(bar + 1)});
    }
    if (out.empty()) out.push_back({kOriginalName, kOriginalUrl});
    // the one in use, if it is not in the list (the launcher's own master on this PC: 127.0.0.1)
    const std::string cur = app::Get().master_url;
    if (!cur.empty() && std::none_of(out.begin(), out.end(), [&](const Master& m) { return m.url == cur; }))
        out.insert(out.begin(), {cur.find("127.0.0.1") != std::string::npos ? "This PC's master server" : MasterLabel(cur), cur});
    return out;
}
void SaveMasters(const std::vector<Master>& list, const std::string& use) {
    {
        std::lock_guard<std::recursive_mutex> lock(app::UiLock());
        app::Settings& st = app::Get();
        st.master_servers.clear();
        for (const Master& m : list)
            if (m.url.find("127.0.0.1") == std::string::npos) st.master_servers.push_back(m.name + "|" + m.url);
        st.master_url = use;
    }
    app::Save();
    nf::OnlineRefresh();
}
int g_master_edit = 0;   // 1 adding a master server, 2 editing the one chosen
char g_master_name[48]{}, g_master_url[200]{};
double g_remove_until = 0;  // Remove pressed once: again within 4 s removes it

char g_name[16]{};
bool g_join_by_ip = false;
bool g_name_read = false;  // the page opened: the field shows the name in use

void JoinLobby(uint32_t ip, uint16_t port) {
    nf::CoopLobbyJoin(ip, port);
    g_focus = 0, g_followed = -1, g_focus_field = false, g_kick_peer = -1;
}
void LeaveLobby() {
    nf::CoopLobbyLeave();
    g_focus = 0, g_followed = -1, g_focus_field = false, g_kick_peer = -1;
    // the lists to join from again (the lobby had them stopped)
    if (!app::LocalTest() && !netplay::Active() && !nf::NetOn()) nf::OnlineRefresh(), nf::NetSearch(true);
}

void Browser(std::vector<Item>& v, const std::function<void(std::string, ImU32)>& line, Section section) {
    const bool ready = nf::DirectMenuReady();
    using R = nf::DirectRequest;
    // the name this PC plays under: the codename chosen last, or what is typed here (kept when the box is left)
    if (!g_name_read) std::snprintf(g_name, sizeof g_name, "%s", nf::MultiplayerName().c_str()), g_name_read = true;
    if (ImGui::GetActiveID() != ImGui::GetID("##Your name") && *g_name && nf::MultiplayerName() != g_name)
        nf::SetMultiplayerName(g_name);
    if (section != Section::Masters) {
        if (section == Section::All) v.push_back({kHeading, "You"});
        Item name{kField, "Your name", "", "The name others see in multiplayer: the codename you chose last, or type another here."};
        name.text = g_name, name.size = sizeof g_name, name.free_text = true, name.hint = "your name";
        v.push_back(name);
    }
    if (section == Section::Host) return;
    if (section == Section::Join) {
        v.push_back({kChoice, "Join via", g_join_by_ip ? "IP address" : "Server browser",
                     "Find a game in the browser or enter the host's IP address and UDP port.", true,
                     [](int) { g_join_by_ip = !g_join_by_ip; }});
        if (g_join_by_ip) return;
    }
    std::vector<Master> list = Masters();
    const std::string cur = app::Get().master_url;
    int at = 0;
    for (int i = 0; i < int(list.size()); i++)
        if (list[i].url == cur) at = i;
    if (section == Section::All) v.push_back({kHeading, "Server browser"});
    v.push_back({kChoice, "Master server", list[size_t(at)].name,
                 "The list of games to show: Left / Right (or a click) chooses another master server. " + list[size_t(at)].url, true,
                 [list, at](int d) {
                     const int n = int(list.size());
                     SaveMasters(list, list[size_t(((at + d) % n + n) % n)].url);
                 }});
    if (section != Section::Masters) {
        v.push_back({kButton, "Refresh", nf::OnlineStatus(), "Fetch this master server's list again.", true, [](int) { nf::OnlineRefresh(); }});
        // its games: the name and map, the players and the mode; a click joins
        v.push_back({kHeading, "Online games"});
        const auto online = nf::OnlineServers();
        if (online.empty()) line(nf::OnlineSearching() ? "Fetching the list..." : nf::OnlineStatus(), kMuted);
        for (const nf::OnlineServer& sv : online) {
            const bool coop = nf::CoopListing(sv);
            const std::string title = coop ? nf::CoopTitle(sv.name) : sv.name;
            std::string label = title.empty() ? sv.address : title;
            if (!sv.map.empty()) label += "  -  " + sv.map;
            std::string value = std::to_string(sv.players) + (coop ? "/2" : sv.max > 0 ? "/" + std::to_string(sv.max) : "") +
                                (coop ? "  Co-op" : sv.mode.empty() ? "" : "  " + sv.mode) + "   Join";
            if (coop) {
                v.push_back({kButton, label, value,
                             "Join " + (title.empty() ? sv.address : title) + "'s story co-op lobby at " + sv.address + ":" +
                                 std::to_string(sv.port) + ". You choose your name and ready up; the host picks the mission.",
                             true, [sv](int) { JoinLobby(sv.ip, sv.port); }});
                continue;
            }
            v.push_back({kButton, label, value,
                         "Join " + (sv.name.empty() ? sv.address : sv.name) + " at " + sv.address + ":" + std::to_string(sv.port) +
                             (sv.map.empty() ? "" : ", " + sv.map) + (sv.version.empty() ? "" : ", version " + sv.version) +
                             ". Its UDP port must be open on its router.",
                         ready, [sv](int) {
                             nf::RequestDirect({R::Join, sv.address, sv.ip, sv.port, false});
                             g_open = false, g_release = true;
                         }});
        }
        // the games on this network (the game's own search: a broadcast and this PC)
        v.push_back({kHeading, "Games on this network"});
        const auto found = nf::NetServers();
        if (found.empty()) line("Searching this network...", kMuted);
        for (const nf::LanServer& sv : found) {
            char a[24];
            std::snprintf(a, sizeof a, "%u.%u.%u.%u", sv.ip & 0xFF, sv.ip >> 8 & 0xFF, sv.ip >> 16 & 0xFF, sv.ip >> 24);
            const std::string where = a;
            if (sv.coop) {
                v.push_back({kButton, nf::CoopTitle(sv.label), "Co-op   Join",
                             "Join this story co-op lobby on your network (" + where + ":" + std::to_string(sv.port) + ").", true,
                             [sv](int) { JoinLobby(sv.ip, sv.port); }});
                continue;
            }
            v.push_back({kButton, sv.label, "Join", "Join this game on your network (" + where + ":" + std::to_string(sv.port) + ").", ready,
                         [sv, where](int) {
                             nf::RequestDirect({R::Join, where, sv.ip, sv.port, false});
                             g_open = false, g_release = true;
                         }});
        }
        if (!ready) line("Join or host from the main menu (or this page opened from it).", kMuted);
    }
    if (section == Section::Join) return;
    v.push_back({kHeading, "Master servers"});
    if (g_master_edit) {
        Item name{kField, "Name", "", "What it is called in the list."};
        name.text = g_master_name, name.size = sizeof g_master_name, name.free_text = true, name.hint = "for example My server";
        v.push_back(name);
        Item url{kField, "Address", "", "The master server's address: 1.2.3.4:27787, a name, or its api.php address."};
        url.text = g_master_url, url.size = sizeof g_master_url, url.free_text = true, url.hint = "for example 84.212.10.5:27787";
        v.push_back(url);
        const std::string fixed = MasterUrl(g_master_url);
        if (*g_master_url && fixed.empty()) line("That is not a web address (http:// or https://).", kFlame);
        v.push_back({kButton, g_master_edit == 1 ? "Add it" : "Save changes", "", "Keep it in the list and show its games.",
                     !fixed.empty(), [list, at, fixed](int) {
                         std::vector<Master> next = list;
                         std::string name = g_master_name;
                         if (name.empty()) name = MasterLabel(fixed);
                         if (g_master_edit == 2) next[size_t(at)] = {name, fixed};
                         else if (std::none_of(next.begin(), next.end(), [&](const Master& m) { return m.url == fixed; }))
                             next.push_back({name, fixed});
                         SaveMasters(next, fixed);
                         g_master_edit = 0;
                     }});
        v.push_back({kButton, "Cancel", "", "Leave the list as it is.", true, [](int) { g_master_edit = 0; }});
    } else {
        v.push_back({kButton, "Add a master server", "", "Another list of games: a friend's master server, or one on the internet.", true,
                     [](int) {
                         g_master_edit = 1, g_master_name[0] = 0, g_master_url[0] = 0;
                     }});
        v.push_back({kButton, "Edit this master server", "", "Its name or address.", list[size_t(at)].url.find("127.0.0.1") == std::string::npos,
                     [list, at](int) {
                         g_master_edit = 2;
                         std::snprintf(g_master_name, sizeof g_master_name, "%s", list[size_t(at)].name.c_str());
                         std::snprintf(g_master_url, sizeof g_master_url, "%s", list[size_t(at)].url.c_str());
                     }});
        const bool armed = ImGui::GetTime() < g_remove_until;
        v.push_back({kButton, "Remove this master server", armed ? "Press again to remove" : "",
                     "Take it off the list (the original can be added again by its address).", list.size() > 1,
                     [list, at, armed](int) {
                         if (!armed) {
                             g_remove_until = ImGui::GetTime() + 4;
                             return;
                         }
                         std::vector<Master> next = list;
                         next.erase(next.begin() + at);
                         g_remove_until = 0;
                         SaveMasters(next, next[size_t(std::min(at, int(next.size()) - 1))].url);
                     }});
        if (armed) v.back().tint = kFlame;
    }
}

// story co-op's lobby (src/game/coop_lobby.cpp): the players and who is ready, the mission, difficulty and friendly fire
void Lobby(std::vector<Item>& v, const std::function<void(std::string, ImU32)>& line, bool& has_share, uint16_t& share_port) {
    const nf::CoopLobbyInfo c = nf::CoopLobby();
    const bool busy = c.starting || c.ended;
    const nf::CoopSlot& other = c.slots[1];
    v.push_back({kHeading, c.host ? "Co-op lobby  /  you host" : "Co-op lobby"});
    if (c.ended) line(c.message, kFlame);
    else if (c.starting) line("Starting the mission...", kGold);
    else if (c.host && !other.present) line(c.message.empty() ? "Waiting for the other player..." : c.message, kMuted);
    else if (c.host && !other.ready) line("Waiting for " + other.name + " to get ready", kMuted);
    else if (c.host) line("Everyone is ready. Press Start.", kGold);
    else if (!c.connected) line(c.message.empty() ? "Joining..." : c.message, kMuted);
    else if (!other.ready) line("Press Ready when you are", kMuted);
    else line("Ready. Waiting for the host to start", kGold);

    v.push_back({kHeading, "Players"});
    const double now = ImGui::GetTime();
    for (int i = 0; i < 2; i++) {
        const nf::CoopSlot& s = c.slots[i];
        const std::string number = std::to_string(i + 1) + "  ";
        if (!s.present) {
            Item it{kLine, number + "Open", ""};
            it.tint = kMuted;
            v.push_back(it);
            continue;
        }
        const std::string status = s.host ? "Host" : s.ready ? "Ready" : "Not ready";
        if (c.host && i == 1) {
            const bool armed = g_kick_peer == 0 && g_kick_address == "coop" && now < g_kick_until;
            v.push_back({kButton, number + s.name, armed ? "Press again to remove" : status + "   Kick",
                         "Kick: remove this player from the lobby; they cannot join again until you open a new one.", !c.starting,
                         [armed, now](int) {
                             if (armed) nf::CoopLobbyKick(), g_kick_peer = -1;
                             else g_kick_peer = 0, g_kick_address = "coop", g_kick_until = now + 4;
                         }});
            if (armed) v.back().tint = kFlame;
        } else {
            v.push_back({kLine, number + s.name + (s.me ? "  (you)" : ""), status});
        }
    }

    // who plays whom: each player picks their own (a multiplayer character a mission does not carry plays as Bond)
    const auto characterName = [](int id) -> std::string {
        if (id < 0) return "Mission's Bond";
        const std::string n = nf::CharacterName(id);
        return n.empty() ? "Character " + std::to_string(id + 1) : n;
    };
    v.push_back({kHeading, "Characters"});
    for (int i = 0; i < 2; i++) {
        const nf::CoopSlot& s = c.slots[i];
        if (!s.present) continue;
        const std::string label = std::to_string(i + 1) + "  " + s.name;
        if (s.me) {
            v.push_back({kChoice, label + "  (you)", characterName(s.character),
                         "The character you play. Left / Right (or a click) changes it. A character the mission does not "
                         "carry plays as Bond.",
                         !busy, [i](int d) { nf::CoopLobbyCharacter(i, d); }});
        } else {
            v.push_back({kLine, label, characterName(s.character)});
        }
        if (nf::menu_theme != 1) v.back().portrait = s.character;
    }

    v.push_back({kHeading, "Mission"});
    const std::string mission = nf::CoopMissionName(c.mission);
    const char* difficulty = c.difficulty <= 1 ? "Operative" : c.difficulty == 2 ? "Agent" : "00 Agent";
    if (c.host) {
        v.push_back({kChoice, "Mission", mission, "The mission both players start. Left / Right (or a click) changes it.", !busy,
                     [](int d) { nf::CoopLobbyMission(d); }});
        v.push_back({kChoice, "Difficulty", difficulty, "The difficulty both players play on.", !busy,
                     [](int d) { nf::CoopLobbyDifficulty(d); }});
        v.push_back({kChoice, "Friendly fire", c.friendly_fire ? "On" : "Off",
                     "On: the players' shots hurt each other. Off: they pass through.", !busy,
                     [on = c.friendly_fire](int) { nf::CoopLobbyFriendlyFire(!on); }});
    } else {
        v.push_back({kLine, "Mission", mission});
        v.push_back({kLine, "Difficulty", difficulty});
        v.push_back({kLine, "Friendly fire", c.friendly_fire ? "On" : "Off"});
        line("The host chooses the mission and difficulty.", kMuted);
    }

    // the name this PC plays under (the codename chosen last, or what is typed here)
    if (!g_name_read) std::snprintf(g_name, sizeof g_name, "%s", nf::MultiplayerName().c_str()), g_name_read = true;
    if (ImGui::GetActiveID() != ImGui::GetID("##Your name") && *g_name && nf::MultiplayerName() != g_name)
        nf::SetMultiplayerName(g_name);
    nf::CoopLobbyName(g_name);
    v.push_back({kHeading, "You"});
    Item name{kField, "Your name", "", "The name the other player sees."};
    name.text = g_name, name.size = sizeof g_name, name.free_text = true, name.hint = "your name";
    v.push_back(name);

    if (c.host) {
        v.push_back({kButton, "Start mission", c.can_start || busy ? "" : "Waiting for a ready player",
                     "Start the mission for both players. Both copies of the game restart for it, then the mission begins.", c.can_start,
                     [](int) { nf::CoopLobbyStart(); }});
    } else {
        const bool ready = other.ready;
        v.push_back({kButton, ready ? "Not ready" : "Ready", "",
                     ready ? "Take your ready back." : "Tell the host you are ready. The host starts the mission once everyone is.",
                     c.connected && !busy, [ready](int) { nf::CoopLobbyReady(!ready); }});
    }
    v.push_back({kButton, "Leave lobby", "", "Close the lobby and go back to the lists.", !c.starting, [](int) { LeaveLobby(); }});
    line("Both PCs need a saved profile: choose a codename in the main menu first.", kMuted);
    if (c.host) {
        if (!c.listing.empty()) line(c.listing, kMuted);
        has_share = true, share_port = c.port;
    }
}

std::vector<Item> Build(const nf::LanState& lan, bool& has_share, uint16_t& share_port, Section section) {
    static bool story = false, publish = false, list_coop = true;
    static char address[48]{}, port[12]{};
    static bool init = false;
    if (!init) {
        const auto& saved = app::Get().join_ip;
        std::snprintf(address, sizeof address, "%s", saved.substr(0, saved.find(':')).c_str());
        std::snprintf(port, sizeof port, "%u", nf::game_port);
        init = true;
    }
    std::vector<Item> v;
    auto line = [&](std::string t, ImU32 tint = 0) { v.push_back({kLine, std::move(t)}); v.back().tint = tint; };
    has_share = false;
    using R = nf::DirectRequest;
    if (nf::CoopLobbyActive()) {
        Lobby(v, line, has_share, share_port);
        return v;
    }
    if (app::LocalTest()) {
        v.push_back({kHeading, "Local test"});
        line(std::string(app::TestRole() == app::LocalRole::Host ? "Host" : "Client") + " on 127.0.0.1");
        if (netplay::Active()) {
            const int64_t agreed = netplay::LastAgreedFrame();
            line(agreed >= 0 ? "Last matching game state: frame " + std::to_string(agreed) : "Waiting for a game state check...");
        }
    }
    if (lan.on) {
        v.push_back({kHeading, lan.host ? "Multiplayer host" : "Multiplayer client"});
        if (lan.failed) line("The UDP socket failed: another program may be using this port.", kFlame);
        else if (lan.removed) line("Removed by the host. Go back to the main menu before joining again.", kFlame);
        else if (lan.full) line("The game is full. Waiting for a slot to open.", kFlame);
        else if (!lan.ready) line("Opening UDP port " + std::to_string(lan.port) + "...");
        else if (lan.host) line("Listening on UDP " + std::to_string(lan.port));
        else line(std::string(lan.me > 0 ? "Connected" : "Waiting for the host") + " on UDP " + std::to_string(lan.port));
        if (lan.host && !app::LocalTest()) {
            line(nf::ListingStatus(), kMuted);
            has_share = true, share_port = lan.port;
        }
        if (!app::LocalTest() && nf::DirectMenuReady())
            v.push_back({kButton, "Disconnect", "", "Leave this game (the host ends it for everyone).", true,
                         [](int) { nf::RequestDirect({nf::DirectRequest::Disconnect, {}, 0, 0, false}); }});
        if (app::LocalTest() && !lan.removed && !lan.full) {
            const bool joined = lan.host ? !lan.peers.empty() : lan.me > 0;
            if (!joined) line("Waiting for the other window...");
            else if (nf::FrontPage() == 0x40000002) line("Connected. Select Multiplayer in each window.");
        }
        if (!lan.slots.empty()) {
            const int open = int(std::count_if(lan.slots.begin(), lan.slots.end(), [](auto& s) { return s.open(); }));
            v.push_back({kHeading, section == Section::All ? "Players  /  " + std::to_string(open) + " open of " +
                         std::to_string(lan.slots.size()) : nf::SlotSummary(lan.slots, lan.in_match || lan.next_round)});
            const double now = ImGui::GetTime();
            for (const auto& slot : lan.slots) {
                char num[8];
                std::snprintf(num, sizeof num, "%02d  ", slot.number);
                const auto peer = std::find_if(lan.peers.begin(), lan.peers.end(), [&](auto& p) { return p.peer == slot.peer; });
                const bool show_ready = nf::menu_theme != 1 && !lan.in_match && slot.peer > 0;
                std::string status = show_ready ? slot.ready_label(lan.me) : slot.role(lan.me);
                if (nf::menu_theme != 1 && lan.in_match && !slot.playing && slot.peer > 0) status = "Next round";
                if (peer != lan.peers.end() && peer->silent_ms > 1500) {
                    char t[32];
                    std::snprintf(t, sizeof t, "Silent %.1f s", peer->silent_ms / 1000.0);
                    status = t;
                }
                const std::string name = std::string(num) + (slot.open() ? "Open" : slot.name);
                if (lan.host && peer != lan.peers.end() && slot.local == 0) {
                    const bool armed = g_kick_peer == peer->peer && g_kick_address == peer->address && now < g_kick_until;
                    const int id = peer->peer;
                    const std::string addr = peer->address;
                    v.push_back({kButton, name, armed ? "Press again to remove" : status + "   Kick",
                                 "Kick: this PC's players out of the match; it cannot join again until the host restarts.", true,
                                 [id, addr, armed, now](int) {
                                     if (armed) nf::LanKick(id, addr), g_kick_peer = -1;
                                     else g_kick_peer = id, g_kick_address = addr, g_kick_until = now + 4;
                                 }});
                    if (armed) v.back().tint = kFlame;
                } else {
                    Item it{kLine, name, slot.open() ? "" : status};
                    it.tint = slot.open() ? kMuted : 0;
                    v.push_back(it);
                }
                if (nf::menu_theme != 1) v.back().portrait = slot.character_id;
            }
        } else if (lan.ready && !lan.full && !lan.removed) {
            line("Waiting for player slots...", kMuted);
        }
    }
    if (netplay::Active()) {
        v.push_back({kHeading, "Network co-op"});
        line("Player " + std::to_string(netplay::Me() + 1) + " of " + std::to_string(netplay::Players()) +
             (netplay::Me() == 0 ? "  (this PC hosts)" : ""));
        if (netplay::Desynced()) line("The PCs' games have drifted apart.", kFlame);
        if (!app::LocalTest() && netplay::Me() == 0) has_share = true, share_port = netplay::SessionPort();
    }
    const bool offline = !app::LocalTest() && !lan.on && !netplay::Active();
    if (offline) Browser(v, line, section);
    const bool hosting = section == Section::All || section == Section::Host;
    const bool joining = section == Section::All || (section == Section::Join && g_join_by_ip);
    if (offline && (hosting || joining)) {
        v.push_back({kHeading, section == Section::All ? "Advanced: direct connection" :
                               hosting ? "Create a lobby" : "Direct connection"});
        v.push_back({kChoice, "Game", story ? "Story co-op" : "Multiplayer",
                     "Up to 7 players share the match with AI bots. Story co-op lets two people play missions together.", true,
                     [](int) { story = !story; }});
        if (joining) {
            Item ip{kField, "Host address", "", "Paste the host's IPv4 address. Including the port, as in 1.2.3.4:27787, fills both fields."};
            ip.text = address, ip.size = sizeof address, ip.fills_port = true;
            v.push_back(ip);
        }
        Item pt{kField, "UDP port", "", "The same on the host and every client; the host forwards it in the router. 27787 is the default."};
        pt.text = port, pt.size = sizeof port, pt.digits_only = true;
        v.push_back(pt);
        // a pasted "ip:port" fills both
        if (char* c = std::strchr(address, ':')) {
            if (c[1]) std::snprintf(port, sizeof port, "%.11s", c + 1);
            *c = 0;
        }
        unsigned number = 0;
        const std::string text(port);
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), number);
        const bool valid = parsed.ec == std::errc{} && parsed.ptr == text.data() + text.size() && number > 0 && number <= 65535;
        uint32_t ip_value = 0;
        const bool has_ip = nf::ParseIp(address, ip_value);
        if (hosting && !story) {
            v.push_back({kChoice, "List on master server", publish ? "On" : "Off",
                         "Others see this game in the launcher's server browser while you host. Needs the port open from the internet.",
                         true, [](int) { publish = !publish; }});
        }
        if (hosting && story) {
            v.push_back({kChoice, "List on master server", list_coop ? "On" : "Off",
                         "Others see this co-op lobby in the Join list, marked Co-op. Needs the port open from the internet.",
                         true, [](int) { list_coop = !list_coop; }});
        }
        const bool ready = nf::DirectMenuReady();
        const bool listing = hosting && (story ? list_coop : publish);
        const bool can_list = !listing || (number >= 1000 && !app::Get().master_url.empty());
        const bool lobby_ready = !app::LocalTest() && !netplay::Active() && !nf::NetOn();
        if (!valid) line("Enter a UDP port from 1 to 65535.", kFlame);
        else if (joining && *address && !has_ip) line("Enter four numbers, for example 192.168.1.24.", kFlame);
        if (!can_list) line("Listing needs a master server and a port of 1000 or more.", kFlame);
        if (!ready && !story) line("Host or join from the main menu or Multiplayer. You can fill this in first.", kMuted);
        if (story) line("Co-op opens a lobby here: pick the mission, ready up, then both PCs restart into it.", kMuted);
        const uint16_t p16 = uint16_t(number);
        const std::string addr(address);
        if (hosting)
            v.push_back({kButton, story ? "Host co-op lobby" : "Host game", "",
                     story ? "Open a co-op lobby on this PC. The other player joins it, you pick the mission and start."
                           : "Open the lobby. Choose your character and set up the match while players join.",
                     (story ? lobby_ready : ready) && valid && can_list, [=](int) {
                         if (story) {
                             nf::CoopLobbyHost(p16, list_coop);
                             g_focus = 0, g_followed = -1, g_focus_field = false;
                             return;
                         }
                         nf::RequestDirect({R::Host, {}, 0, p16, publish});
                         g_open = false, g_release = true;
                     }});
        if (joining)
            v.push_back({kButton, story ? "Join co-op lobby" : "Join by IP", "", "Join the host at the address and port above.",
                     (story ? lobby_ready : ready) && valid && has_ip, [=](int) {
                         if (story) {
                             JoinLobby(ip_value, p16);
                             return;
                         }
                         nf::RequestDirect({R::Join, addr, ip_value, p16, false});
                         g_open = false, g_release = true;
                     }});
    }
    return v;
}

// The connected view replaces the browser with the current game. Keep all
// connection fields in Build so switching tabs never clears a typed address.
struct Tab { Section section; const char* label; };
Section Tabs(ImDrawList* dl, ImFont* font, float x, float width, float s, bool session, bool& changed) {
    if (nf::menu_theme == 1) return Section::All;
    static constexpr Tab offline[] = {{Section::Join, "Join"}, {Section::Host, "Host"},
                                      {Section::Masters, "Server lists"}};
    static constexpr Tab online[] = {{Section::Session, "Session"}};
    const auto* tabs = session ? online : offline;
    const int count = session ? int(std::size(online)) : int(std::size(offline));
    static bool connected = false;
    static int selected = 0;
    if (session != connected || ImGui::IsWindowAppearing()) {
        selected = 0;
        connected = session;
        changed = true;
    }
    auto& io = ImGui::GetIO();
    const int old = selected;
    int step = 0;
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) step = io.KeyShift ? -1 : 1;
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) step = -1;
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) step = 1;
    }
    selected = (selected + count + step) % count;
    const float gap = 8*s, pitch = (width + gap) / count;
    auto start = [&](int i) { return ImVec2{x + i * pitch, 216*s}; };
    auto end = [&](int i) { return ImVec2{x + (i + 1) * pitch - gap, 274*s}; };
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
        for (int i = 0; i < count; ++i)
            if (In(io.MousePos, start(i), end(i))) selected = i;
    changed |= selected != old;
    if (changed) {
        if (g_name_read && *g_name && nf::MultiplayerName() != g_name) nf::SetMultiplayerName(g_name);
        ImGui::ClearActiveID();
        g_focus = 0, g_followed = -1, g_focus_field = false;
        g_kick_peer = -1, g_remove_until = 0, g_note_until = 0;
        g_master_edit = 0;
    }
    for (int i = 0; i < count; ++i) {
        const auto a = start(i), b = end(i);
        const bool hot = In(io.MousePos, a, b), active = i == selected;
        if (active) CutGradient(dl, a, b, 10*s, Alpha(kEmber, 220), Tc(123, 48, 10, 200));
        else Cut(dl, a, b, 10*s, hot ? Tc(77, 38, 14, 200) : Tc(22, 14, 9, 200));
        Cut(dl, a, b, 10*s, active ? kFlame : Alpha(kGold, hot ? 175 : 65), 1.5f*s);
        const char* name = tabs[i].label;
        const float size = 31*s * std::min(1.f, (b.x - a.x - 22*s) / std::max(1.f, Width(font, 31*s, name)));
        Text(dl, font, size, {(a.x + b.x - Width(font, size, name))/2, (a.y + b.y - size)/2},
             active ? kPaper : hot ? kGold : kCream, name);
    }
    return tabs[selected].section;
}

void Panel() {
    if (nf::TakeOnlineKey()) nf::OnlineOpen(!g_open.load());
    if (!g_open) {
        g_followed = -1;
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (W < 64 || H < 64) return;
    const float s = H / 1080.0f, now = float(ImGui::GetTime());
    const nf::MenuFonts f = nf::ModernFonts();
    ImFont *body = f.body, *title = f.title, *small = f.small, *bold = f.bold;
    const float fb = 34 * s, fs = 26 * s;
    // one window over the whole screen: it takes the mouse and the keyboard (the game sees neither: MenuMouse)
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize({W, H});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0);
    const bool shown = ImGui::Begin("##online", nullptr,
                                    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar(2);
    if (!shown) {
        ImGui::End();
        return;
    }
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({0, 0}, {W, H}, Alpha(kInk, 150));
    const float pw = Backdrop(dl, W, H, now);
    const nf::LanState lan = nf::LanStatus();
    // a joined player whose lobby ended (removed by the host, the host closed it, the connection lost): told so, and back
    // to the lists, not left in a lobby that is gone
    if (nf::CoopLobbyActive()) {
        const nf::CoopLobbyInfo gone = nf::CoopLobby();
        if (gone.ended && !gone.host) {
            nf::ShowNotice(gone.removed ? "Removed by the host" : "Co-op lobby",
                           gone.removed ? "You were removed from the co-op lobby." : gone.message, 6000);
            LeaveLobby();
        }
    }
    const bool lobby = nf::CoopLobbyActive();
    const bool session = app::LocalTest() || lan.on || netplay::Active() || lobby;
    const float x0 = 112 * s, rw = session || nf::menu_theme == 1 ? pw - x0 - 96*s : std::min(960*s, W - x0*2);
    Tracked(dl, bold, fs * 0.92f, {x0, 64 * s}, kEmber, "NIGHTFIRE", 4 * s);
    Tracked(dl, title, 74 * s, {x0 - 3 * s, 98 * s}, kPaper, lobby ? "CO-OP" : "MULTIPLAYER", 3 * s);
    dl->AddRectFilledMultiColor({x0, 188 * s}, {x0 + 220 * s, 192 * s}, kEmber, Alpha(kFlame, 40), Alpha(kFlame, 40), kEmber);

    bool changed = false;
    const Section section = Tabs(dl, bold, x0, rw, s, session, changed);
    bool has_share = false;
    uint16_t share_port = 0;
    std::vector<Item> items = Build(lan, has_share, share_port, section);
    std::vector<int> order;  // the focusable items' indices
    for (int i = 0; i < int(items.size()); i++)
        if (Focusable(items[i])) order.push_back(i);
    if (order.empty()) g_focus = 0;
    else g_focus = std::clamp(g_focus, 0, int(order.size()) - 1);
    const int focused = order.empty() ? -1 : order[g_focus];

    // ---- the keys (a text field being typed into keeps left, right and the letters to itself)
    const bool typing = ImGui::GetIO().WantTextInput;
    auto move = [&](int d) {
        if (order.empty()) return;
        g_focus = (g_focus + d + int(order.size())) % int(order.size());
        g_focus_field = items[order[g_focus]].kind == kField;
        if (!g_focus_field && typing) ImGui::ClearActiveID();
    };
    bool close = false;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape)) close = true;
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) move(1);
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) move(-1);
    if ((!io.KeyCtrl || section == Section::All) && ImGui::IsKeyPressed(ImGuiKey_Tab, false)) move(io.KeyShift ? -1 : 1);
    if (focused >= 0 && !typing) {
        Item& it = items[focused];
        const bool enter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false) ||
                           ImGui::IsKeyPressed(ImGuiKey_Space, false);
        if (it.enabled && it.act) {
            if (it.kind == kButton && enter) it.act(0);
            if (it.kind == kChoice && (enter || ImGui::IsKeyPressed(ImGuiKey_RightArrow))) it.act(1);
            if (it.kind == kChoice && ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) it.act(-1);
        }
        if (it.kind == kField && (enter || ImGui::IsKeyPressed(ImGuiKey_RightArrow))) g_focus_field = true;
    }

    // ---- the rows
    const float top = (section == Section::All ? 228 : 300) * s, foot = H - 92 * s, info_h = 118 * s, bottom = foot - 26 * s - info_h - 18 * s;
    // Keep all seven players and their Kick buttons visible together, even
    // with the host's listing status and Disconnect above the roster.
    const bool roster = section == Section::Session && !lan.slots.empty();
    const float rh = (roster ? 46 : 56)*s, gap = (roster ? 4 : 8)*s, hh = (roster ? 31 : 46)*s;
    const float line_h = (roster ? 32 : 40)*s;
    auto height = [&](const Item& it) { return it.kind == kHeading ? hh : it.kind == kLine ? line_h : rh; };
    float total = 0, focus_y = 0, focus_h = 0;
    for (int i = 0; i < int(items.size()); i++) {
        if (i == focused) focus_y = total, focus_h = height(items[i]);
        total += height(items[i]) + gap;
    }
    static float scroll = 0, want = 0;
    if (changed) scroll = want = 0;
    // the view follows the focus only as the focus moves (the keys, a click): the wheel scrolls it freely, and neither
    // the wheel nor the pointer passing over a row changes which row is focused
    if (focused >= 0 && focused != g_followed) {
        g_followed = focused;
        if (focus_y - want < 0) want = focus_y - (focused > 0 && items[focused - 1].kind == kHeading ? hh + gap : 0);
        if (focus_y + focus_h - want > bottom - top) want = focus_y + focus_h - (bottom - top);
    }
    if (ImGui::IsWindowHovered() && io.MouseWheel != 0) want -= io.MouseWheel * (rh + gap) * 2;
    const float most = std::max(0.0f, total - gap - (bottom - top));
    want = std::clamp(want, 0.0f, most);
    scroll += (want - scroll) * (1 - std::exp(-io.DeltaTime * 16));
    if (std::fabs(want - scroll) < 0.5f) scroll = want;

    const ImVec2 m = io.MousePos;
    const bool click = ImGui::IsMouseClicked(ImGuiMouseButton_Left), right_click = ImGui::IsMouseClicked(ImGuiMouseButton_Right);
    const float vw = std::min(400 * s, rw * 0.46f), aw = 46 * s;
    dl->PushClipRect({0, top - 6 * s}, {W, bottom + 6 * s}, true);
    float y = top - scroll;
    std::string help = focused >= 0 ? items[focused].help : "";
    for (int i = 0; i < int(items.size()); i++) {
        Item& it = items[i];
        const float h = height(it);
        const ImVec2 a{x0, y}, b{x0 + rw, y + h};
        const bool visible = b.y > top - 6 * s && a.y < bottom + 6 * s;
        const bool in = visible && In(m, a, b) && m.y >= top && m.y < bottom;
        const bool foc = i == focused;
        if (in && !it.help.empty()) help = it.help;
        auto playerIcon = [&](float x) {
#ifndef NF_F1_PREVIEW
            const float height = std::min(h - 6*s, 36*s), top = y + (h - height) / 2;
            if (it.portrait >= 0 && nf::DrawPortrait(dl, it.portrait, true, {x, top}, {x + 2*height, top + height}))
                return x + 2*height + 12*s;
#endif
            return x;
        };
        if (it.kind == kHeading) {
            Tracked(dl, bold, 19 * s, {x0, y + h - 26 * s}, kGold, Upper(it.label), 4 * s);
            dl->AddLine({x0, y + h - 2 * s}, {x0 + rw, y + h - 2 * s}, Alpha(kGold, 60), 1 * s);
        } else if (it.kind == kLine) {
            const float tx = playerIcon(x0 + 6*s);
            if (it.portrait >= 0) dl->PushClipRect(a, {b.x - 24*s - Width(small, 25*s, it.value.c_str()), b.y}, true);
            Text(dl, small, 25 * s, {tx, y + (h - 25 * s) * 0.5f}, it.tint ? it.tint : kCream, it.label.c_str(), x0 + rw);
            if (it.portrait >= 0) dl->PopClipRect();
            if (!it.value.empty()) {
                const float w = Width(small, 25 * s, it.value.c_str());
                Text(dl, small, 25 * s, {b.x - 12 * s - w, y + (h - 25 * s) * 0.5f}, kGold, it.value.c_str());
            }
        } else {
            const int slot = int(std::find(order.begin(), order.end(), i) - order.begin());
            if (in && click && slot < int(order.size()) && g_focus != slot) {  // a click focuses the row (as it acts)
                g_focus = slot;
                g_focus_field = false;
            }
            if (foc) {
                CutGradient(dl, a, b, 12 * s, Alpha(kEmber, it.enabled ? 215 : 90), Alpha(kEmber, 26));
                Cut(dl, a, b, 12 * s, Alpha(kFlame, 200), 1.5f * s);
            } else {
                Cut(dl, a, b, 12 * s, in ? Tc(54, 28, 12, 200) : Tc(18, 12, 8, 160));
                Cut(dl, a, b, 12 * s, in ? Alpha(kGold, 150) : Alpha(kCream, 22), 1.2f * s);
            }
            const ImU32 tc = !it.enabled ? Alpha(kMuted, 130) : foc ? kPaper : kCream;
            const float ty = y + (h - fb) * 0.5f - 1 * s;
            if (it.kind == kField) {
                dl->PushClipRect({a.x, a.y}, {b.x - vw - 18 * s, b.y}, true);
                Text(dl, body, fb, {a.x + 24 * s, ty}, tc, it.label.c_str());
                dl->PopClipRect();
                // the box, and ImGui's text input in it (the caret, selection, Ctrl+C / V)
                const ImVec2 fa{b.x - vw - 10 * s, a.y + 8 * s}, fbx{b.x - 10 * s, b.y - 8 * s};
                const std::string id = "##" + it.label;  // no label of ImGui's own beside the box
                const bool active_before = ImGui::GetActiveID() == ImGui::GetID(id.c_str());
                Cut(dl, fa, fbx, 8 * s, Tc(8, 5, 3, 235));
                Cut(dl, fa, fbx, 8 * s, active_before ? kFlame : foc ? Alpha(kGold, 220) : Alpha(kGold, 90), (active_before ? 2 : 1.2f) * s);
                if (visible) {
                    ImGui::PushFont(body);
                    const float reference = section == Section::All ? body->FontSize : ImGui::GetFontSize();
                    ImGui::SetWindowFontScale((fb * 0.86f) / reference);
                    ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
                    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(kPaper));
                    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, ImGui::ColorConvertU32ToFloat4(Alpha(kEmber, 140)));
                    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImGui::ColorConvertU32ToFloat4(Alpha(kMuted, 150)));
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {14 * s, ((fbx.y - fa.y) - fb * 0.86f) * 0.5f});
                    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
                    ImGui::PushItemFlag(ImGuiItemFlags_NoTabStop, true);
                    ImGui::SetCursorScreenPos(fa);
                    ImGui::SetNextItemWidth(fbx.x - fa.x);
                    if (foc && g_focus_field) {
                        ImGui::SetKeyboardFocusHere();
                        g_focus_field = false;
                    }
                    FieldUse use{it.free_text, it.digits_only, nullptr, 0};
                    if (it.fills_port)  // the address box: the next item is the port box
                        for (int k = i + 1; k < int(items.size()); k++)
                            if (items[k].kind == kField) {
                                use.port = items[k].text, use.port_size = items[k].size;
                                break;
                            }
                    const bool done = ImGui::InputTextWithHint(id.c_str(), it.hint ? it.hint : it.digits_only ? "27787" : "for example 84.212.10.4", it.text, it.size,
                                                               ImGuiInputTextFlags_CallbackCharFilter | ImGuiInputTextFlags_CallbackEdit |
                                                                   ImGuiInputTextFlags_EnterReturnsTrue,
                                                               FieldCallback, &use);
                    if (ImGui::IsItemActivated() && slot < int(order.size())) g_focus = slot;
                    if (done) move(1);  // Enter: on to the next row
                    ImGui::PopItemFlag();
                    ImGui::PopStyleVar(2);
                    ImGui::PopStyleColor(4);
                    ImGui::SetWindowFontScale(1);
                    ImGui::PopFont();
                }
            } else {
                // the label clipped short of the value column
                const float value_w = it.kind == kButton && !it.value.empty() ? Width(small, 25 * s, it.value.c_str()) + 70 * s : 40 * s;
                dl->PushClipRect({a.x, a.y}, {it.kind == kChoice ? b.x - vw - 18 * s : b.x - value_w - 12 * s, b.y}, true);
                Text(dl, body, fb, {playerIcon(a.x + 24*s), ty}, tc, it.label.c_str());
                dl->PopClipRect();
                if (it.kind == kChoice) {
                    const float vr = b.x - 10 * s, vl = vr - vw, cy = y + h * 0.5f;
                    const ImVec2 la{vl, a.y + 6 * s}, lb{vl + aw, b.y - 6 * s}, ra{vr - aw, a.y + 6 * s}, rb{vr, b.y - 6 * s};
                    const bool hot_l = in && In(m, la, lb), hot_r = in && In(m, ra, rb);
                    if (hot_l) Cut(dl, la, lb, 6 * s, Alpha(kGold, 60));
                    if (hot_r) Cut(dl, ra, rb, 6 * s, Alpha(kGold, 60));
                    Arrow(dl, {(la.x + lb.x) * 0.5f, cy}, 10 * s, false, hot_l ? kPaper : foc || in ? kGold : Alpha(kGold, 110));
                    Arrow(dl, {(ra.x + rb.x) * 0.5f, cy}, 10 * s, true, hot_r ? kPaper : foc || in ? kGold : Alpha(kGold, 110));
                    float vsize = fb * 0.86f, vwid = Width(body, vsize, it.value.c_str());
                    const float room = ra.x - lb.x - 12 * s;  // a long value smaller, between the arrows
                    if (vwid > room) vsize *= room / vwid, vwid = room;
                    Text(dl, body, vsize, {(lb.x + ra.x - vwid) * 0.5f, cy - vsize * 0.5f - 1 * s}, foc ? kPaper : kGold, it.value.c_str());
                    if (in && click && it.enabled && it.act) it.act(hot_l ? -1 : 1);
                } else {
                    if (!it.value.empty()) {
                        const float w = Width(small, 25 * s, it.value.c_str());
                        Text(dl, small, 25 * s, {b.x - 54 * s - w, y + (h - 25 * s) * 0.5f}, it.tint ? it.tint : foc ? kPaper : kGold, it.value.c_str());
                    }
                    if (foc || in) Arrow(dl, {b.x - 28 * s, y + h * 0.5f}, 10 * s, true, foc ? kPaper : kGold);
                    if (in && click && it.enabled && it.act) it.act(0);
                }
            }
        }
        y += h + gap;
    }
    dl->PopClipRect();
    if (scroll > 1)
        dl->AddRectFilledMultiColor({x0 - 2 * s, top - 6 * s}, {x0 + rw + 2 * s, top + 30 * s}, Alpha(kInk, 200), Alpha(kInk, 200), Alpha(kInk, 0), Alpha(kInk, 0));
    if (scroll < most - 1)
        dl->AddRectFilledMultiColor({x0 - 2 * s, bottom - 30 * s}, {x0 + rw + 2 * s, bottom + 6 * s}, Alpha(kInk, 0), Alpha(kInk, 0), Alpha(kInk, 200), Alpha(kInk, 200));

    // the addresses to give the others, on the right: a click copies one
    if (has_share) {
        const float left = pw + 40 * s, right = std::min(W - 70 * s, left + 760 * s);
        float sy = top;
        Tracked(dl, bold, 19 * s, {left, sy}, kGold, "ADDRESSES TO SHARE", 4 * s);
        sy += 40 * s;
        for (const std::string& line : ShareAddresses(share_port)) {
            const ImVec2 a{left, sy}, b{right, sy + 54 * s};
            const bool in = In(m, a, b);
            Cut(dl, a, b, 10 * s, in ? Tc(54, 28, 12, 220) : Tc(20, 12, 8, 215));
            Cut(dl, a, b, 10 * s, Alpha(kGold, in ? 170 : 70), 1.2f * s);
            const std::string addr = line.substr(0, line.find(' '));
            Text(dl, bold, 26 * s, {a.x + 20 * s, a.y + 14 * s}, kPaper, addr.c_str());
            const std::string rest = line.size() > addr.size() ? line.substr(addr.size()) : "";
            Text(dl, small, 22 * s, {a.x + 20 * s + Width(bold, 26 * s, addr.c_str()), a.y + 17 * s}, kMuted, rest.c_str());
            if (in) Text(dl, small, 20 * s, {b.x - 80 * s, a.y + 18 * s}, kGold, "Copy");
            if (in && click && addr.find(':') != std::string::npos) {
                ImGui::SetClipboardText(addr.c_str());
                g_note = "Copied " + addr, g_note_until = now + 2.5;
            }
            sy += 62 * s;
        }
    }

    // Info: the focused row's help, or the last note
    {
        const float iy = foot - 26 * s - info_h;
        dl->AddRectFilledMultiColor({x0, iy}, {x0 + rw, iy + info_h}, Tc(36, 20, 10, 170), Tc(36, 20, 10, 60), Tc(36, 20, 10, 60), Tc(36, 20, 10, 170));
        dl->AddRectFilled({x0, iy}, {x0 + 3 * s, iy + info_h}, kGold);
        Tracked(dl, bold, 18 * s, {x0 + 22 * s, iy + 14 * s}, kGold, "INFO", 4 * s);
        const std::string t = now < g_note_until ? g_note : help;
        Text(dl, small, 26 * s, {x0 + 22 * s, iy + 42 * s}, kCream, t.c_str(), rw - 44 * s);
    }

    // the footer: Back, then the keys
    dl->AddRectFilled({0, foot}, {W, H}, Alpha(kInk, 225));
    dl->AddRectFilledMultiColor({0, foot}, {W * 0.6f, foot + 2 * s}, kEmber, Alpha(kEmber, 0), Alpha(kEmber, 0), kEmber);
    const ImVec2 ba{x0, foot + 20 * s}, bb{x0 + 168 * s, H - 20 * s};
    const bool on_back = In(m, ba, bb);
    if (on_back) CutGradient(dl, ba, bb, 10 * s, Alpha(kEmber, 230), Alpha(kFlame, 200));
    else Cut(dl, ba, bb, 10 * s, Tc(30, 18, 10, 220));
    Cut(dl, ba, bb, 10 * s, Alpha(kGold, on_back ? 230 : 120), 1.5f * s);
    Arrow(dl, {ba.x + 28 * s, (ba.y + bb.y) * 0.5f}, 9 * s, false, on_back ? kInk : kGold);
    Tracked(dl, bold, fs * 0.85f, {ba.x + 50 * s, (ba.y + bb.y) * 0.5f - fs * 0.45f}, on_back ? kInk : kCream, "BACK", 3 * s);
    Keycaps(dl, bold, small, W, H, (foot + H) * 0.5f, bb.x + 40 * s,
            typing ? "[Enter] Next [Tab] Next [Ctrl+V] Paste [Esc] Close"
                   : section == Section::All ? "[Enter] Select [Up/Down] Move [Left/Right] Change [Tab] Next [Esc] Close"
                   : "[Enter] Select [Up/Down] Move [Left/Right] Change [Ctrl+Tab] Switch tab [Esc] Close");
    if ((on_back && click) || (right_click && !typing)) close = true;
    ImGui::End();
    if (close && lobby) {
        // Back inside a lobby leaves it (the lists again); once the mission is starting it cannot be left
        if (!nf::CoopLobby().starting) LeaveLobby();
        if (typing) ImGui::ClearActiveID();
    } else if (close) {
        g_open = false, g_release = true;
        if (typing) ImGui::ClearActiveID();
    }
}
#endif

[[maybe_unused]] const bool g_hooked = [] {
#if defined(_WIN32) || defined(NF_F1_PREVIEW)  // (the preview: .local/f1prev)
    nf::g_online_ui = Panel;
#endif
    return true;
}();
}  // namespace

namespace nf {
// open, and for a moment after it closes while the key or button that closed it is still held (Esc would pause the
// game, Enter press A, a click play A on the menu under it)
bool OnlinePanelOpen() {
    if (g_open.load()) return true;
#if defined(_WIN32) || defined(NF_F1_PREVIEW)
    if (g_release) {
        if (input::KeyHeld(0x1B) || input::KeyHeld(0x0D) || input::KeyHeld(0x20) || (input::MouseButtons() & 3)) return true;
        g_release = false;
    }
#endif
    return false;
}
void OnlineOpen(bool open) {
    if (open == g_open.load()) return;
    g_open = open;
#if defined(_WIN32) || defined(NF_F1_PREVIEW)
    if (open) {
        g_focus = 0, g_focus_field = false, g_kick_peer = -1, g_name_read = false;
        // the games to join: this network searched (the game's thread sends the queries) and the online list fetched
        if (!app::LocalTest() && !netplay::Active() && !NetOn() && !CoopLobbyActive()) OnlineRefresh(), NetSearch(true);
    } else {
        g_release = true;
        if (!app::LocalTest() && !NetOn()) NetSearch(false);
    }
#endif
}
bool PointerUp() { return MenuUp() || g_open; }
}  // namespace nf
