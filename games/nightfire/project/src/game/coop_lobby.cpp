// Story co-op's lobby. Two PCs meet here before any game runs: the host opens it (listed on the master server as "Coop",
// answering the same "who hosts?" question the multiplayer games do), the other PC joins from the list, both see who is
// in and who is ready, the host picks the mission, difficulty and friendly fire, kicks, and starts once the other player
// is ready. It runs on its own UDP socket on the game's port (the multiplayer's is not open meanwhile), on a thread of its
// own; the Online page (online_page.cpp, opened from the multiplayer menu: no hotkey) draws it and calls the CoopLobby
// functions.
//
// Starting: the host sends "starting" until the other PC answers (or 3 s pass: the start is then cancelled), both close
// the lobby's socket and relaunch into the lockstep network game (core/netplay.h; XBE_NETPLAY=host:<port> or
// <address>:<port>) with XBE_COOP_LOBBY=1 and the chosen mission, difficulty and friendly fire in the environment.
// The relaunched copies then play the same menus: the host's controller drives both (the title and codename pages are
// walked by CoopAutoStart as presses of the host's), and once the main menu is up, on a frame both copies agree on, the
// mission's start is run the way its menu does (see StartMission), so both begin the same mission together.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "app/app.h"
#include "common/nightfire.h"
#include "core/http.h"
#include "core/input.h"
#include "core/log.h"
#include "core/netplay.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace {
// ---- the protocol ----------------------------------------------------------------------------------------------------
constexpr uint32_t kMagic = 0x5043464E;  // "NFCP"
constexpr uint32_t kQueryMagic = 0x324C464E, kOldQueryMagic = 0x314C464E;  // "NFL2", "NFL1": lan_play.cpp's "who hosts?"
constexpr uint8_t kQuery = 9, kServer = 10;
enum : uint8_t { kJoin = 1, kState = 2, kBye = 3 };
constexpr uint8_t kVersion = 3;
enum : uint8_t { kYouJoined = 1, kYouBadVersion = 253, kYouFull = 254, kYouKicked = 255 };
enum : uint8_t { kFlagFriendlyFire = 1, kFlagStarting = 2, kFlagClosing = 4 };
constexpr int kNameLength = 16;
constexpr int64_t kClientTimeout = 5000, kHostTimeout = 6000, kStartTimeout = 3000;

struct JoinPacket {  // the joining PC, every 250 ms: its place, its name, whether it is ready, the character it picked
    uint32_t magic;
    uint8_t type, version, ready, flags;  // flags: 1 the start was seen
    char name[kNameLength];
    uint8_t character, pad[3];  // character: 255 the mission's own Bond
};
struct StatePacket {  // the host, every 300 ms (100 ms while starting)
    uint32_t magic;
    uint8_t type, version, you, flags;
    uint8_t mission, difficulty, ready[2], present[2], character[2];  // character: 255 the mission's own Bond
    char names[2][kNameLength];
    uint32_t level;
};
static_assert(sizeof(JoinPacket) == 28 && sizeof(StatePacket) == 52, "the lobby's packets are fixed");

struct QueryHeader {  // lan_play.cpp's Header and ServerInfo, which the master server and the LAN search read
    uint32_t magic;
    uint8_t type, peer, count, pad;
    uint32_t time;
};
struct QueryInfo {
    char host[24];
    char map[24];
    uint8_t players, pad;  // pad 1: a co-op lobby
    uint16_t port;
};
static_assert(sizeof(QueryHeader) == 12 && sizeof(QueryInfo) == 52, "the answer to a search is 64 bytes");

struct Mission {
    uint32_t level;
    int index;  // its row in the game's mission table (0x17C58C, 24 bytes a row; the achievements' order)
    const char* name;
};
// the on-foot missions: the driving ones belong to the other executable, which has no network play
constexpr Mission kMissions[] = {
    {0x07000005, 1, "The Exchange"}, {0x07000001, 4, "Double Cross"}, {0x07000009, 5, "Night Shift"},
    {0x0700000C, 6, "Chain Reaction"}, {0x07000011, 7, "Phoenix Fire"}, {0x07000014, 10, "Countdown"},
    {0x0700001B, 11, "Equinox"},
};
constexpr int kMissionCount = int(sizeof kMissions / sizeof kMissions[0]);

int64_t Now() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration_cast<milliseconds>(steady_clock::now() - t0).count();
}

// a name for the wire: printable, at most 15 bytes, never cut inside a UTF-8 character
void PutName(char (&to)[kNameLength], const std::string& from) {
    std::memset(to, 0, sizeof to);
    size_t n = 0;
    for (unsigned char c : from) {
        if (c < 32 || c == 127) continue;
        if (n >= sizeof to - 1) break;
        to[n++] = char(c);
    }
    while (n > 0 && (static_cast<unsigned char>(to[n - 1]) & 0xC0) == 0x80) to[--n] = 0;  // a cut character's tail
    if (n > 0 && (static_cast<unsigned char>(to[n - 1]) & 0xC0) == 0xC0) to[--n] = 0;      // a lone lead byte
}
std::string GetName(const char (&from)[kNameLength]) {
    char copy[kNameLength + 1] = {};
    std::memcpy(copy, from, kNameLength);
    return copy;
}

// ---- the shared state (the game's thread, the UI's thread, the lobby's thread) -------------------------------------
struct Launch {
    bool host = false;
    uint32_t ip = 0;
    uint16_t port = 0;
    uint32_t level = 0;
    int difficulty = 2;
    bool friendly_fire = false;
    int character[2] = {-1, -1};
    bool same_pc = false;  // both copies run on this PC (a test): each keeps its window, not the full screen
};

std::mutex g_lock;  // everything below
nf::CoopLobbyInfo g_info;
std::string g_name = "Player";  // this PC's player's name
bool g_want_ready = false, g_kick = false, g_start = false, g_publish = false;
int g_want_character = -1;  // a joining PC: the character its player picked (-1 the mission's own Bond)
int64_t g_character_at = -100000;  // when it was picked: the host's answer is waited for before it overrules the pick
uint32_t g_ip = 0;  // a joining PC: the host's address
enum Request { kNone, kHostRequest, kJoinRequest } g_request = kNone;
bool g_launch_ready = false;
Launch g_launch;

std::mutex g_control;  // the thread's start and stop (the lobby's thread never takes it: it is joined under it)
std::thread g_thread;
std::atomic<bool> g_stop{false};

// ---- the master server ----------------------------------------------------------------------------------------------
struct Listing {
    std::atomic<bool> on{true}, finished{false};
};
std::mutex g_listing_lock;
std::shared_ptr<Listing> g_listing;  // g_listing_lock

void StartListing(uint16_t port) {
    if (app::Get().master_url.empty() || app::LocalTest()) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_info.listing = "Direct connections only";
        return;
    }
    auto listing = std::make_shared<Listing>();
    {
        std::lock_guard<std::mutex> lock(g_listing_lock);
        g_listing = listing;
    }
    const std::string base = app::Get().master_url;
    const std::string args = "&game=nightfire&port=" + std::to_string(port);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_info.listing = "Listing on the master server...";
    }
    std::thread([listing, base, args, port] {
        std::string body;
        int64_t next = 0;
        bool sent = false;
        while (listing->on.load()) {
            if (Now() >= next) {
                next = Now() + 30000;
                sent = true;
                body.clear();
                const bool ok = http::Get(base + "?a=announce" + args + "&max=2&mode=Coop&v=1.5.14", &body);
                const auto field = body.find("\"listed\"");
                const auto colon = field == std::string::npos ? field : body.find(':', field + 8);
                const auto value = colon == std::string::npos ? colon : body.find_first_not_of(" \r\n\t", colon + 1);
                std::string result;
                if (!ok) result = "Master server request failed";
                else if (value != std::string::npos && body.compare(value, 4, "true") == 0) result = "Listed on the master server";
                else if (body.find("no answer from") != std::string::npos)
                    result = "Not listed. The master got no UDP reply on port " + std::to_string(port) + ".";
                else result = "Listing unconfirmed. Check the master server configuration.";
                LOGR("nightfire: co-op lobby: %s (UDP %u)", result.c_str(), port);
                if (listing->on.load()) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    g_info.listing = result;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        if (sent) http::Get(base + "?a=remove" + args, &body);
        listing->finished = true;
    }).detach();
}
// the listing taken down; wait_ms: how long to wait for the master to be told (a restart must not leave it listed)
void StopListing(int wait_ms) {
    std::shared_ptr<Listing> listing;
    {
        std::lock_guard<std::mutex> lock(g_listing_lock);
        listing.swap(g_listing);
    }
    if (!listing) return;
    listing->on = false;
    for (int waited = 0; waited < wait_ms && !listing->finished.load(); waited += 20)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
}

// ---- sockets ----------------------------------------------------------------------------------------------------------
bool Same(const sockaddr_in& a, const sockaddr_in& b) {
    return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port;
}
void Send(SOCKET s, const sockaddr_in& to, const void* data, size_t size) {
    sendto(s, static_cast<const char*>(data), int(size), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to);
}
std::string Dotted(uint32_t ip) {
    char text[32] = {};
    in_addr a{};
    a.s_addr = ip;
    inet_ntop(AF_INET, &a, text, sizeof text);
    return text;
}
// the other player's PC is this one (two copies on one machine, a test): the loopback or one of this PC's addresses
bool OnThisPC(uint32_t ip) {
    const std::string text = Dotted(ip);
    if (text.rfind("127.", 0) == 0) return true;
    for (const std::string& mine : netplay::LocalAddresses())
        if (mine == text) return true;
    return false;
}

SOCKET Open(bool host, uint16_t port) {
    static const bool wsa = [] {
        WSADATA w;
        return WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }();
    (void)wsa;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    sockaddr_in me{};
    me.sin_family = AF_INET;
    me.sin_addr.s_addr = htonl(INADDR_ANY);
    me.sin_port = htons(host ? port : 0);
    // a few seconds' grace: the multiplayer game's socket, or a restarted copy's, can still be letting go of the port
    for (int i = 0; bind(s, reinterpret_cast<sockaddr*>(&me), sizeof me) != 0; i++) {
        if (i >= 12 || g_stop.load()) {
            LOGR("nightfire: co-op lobby: UDP port %u could not be opened (%d)", port, WSAGetLastError());
            closesocket(s);
            return INVALID_SOCKET;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    constexpr DWORD kUdpConnReset = 0x9800000C;  // SIO_UDP_CONNRESET: no read error for an earlier send's "port unreachable"
    BOOL report = FALSE;
    DWORD bytes = 0;
    WSAIoctl(s, kUdpConnReset, &report, sizeof report, nullptr, 0, &bytes, nullptr, nullptr);
    return s;
}

// one datagram: false when none waits
bool Receive(SOCKET s, char* buf, int capacity, int& size, sockaddr_in& from) {
    for (;;) {
        int len = sizeof from;
        size = recvfrom(s, buf, capacity, 0, reinterpret_cast<sockaddr*>(&from), &len);
        if (size >= 0) return true;
        const int e = WSAGetLastError();
        if (e == WSAECONNRESET || e == WSAEMSGSIZE) continue;
        return false;
    }
}

void Finish(const char* message, bool ended = true) {  // the thread ends here; the page keeps the message
    std::lock_guard<std::mutex> lock(g_lock);
    g_info.message = message;
    g_info.ended = ended;
    g_info.starting = false;
}

// ---- the host's side ---------------------------------------------------------------------------------------------
StatePacket BuildState(uint8_t you, bool closing) {  // g_lock held
    StatePacket p{};
    p.magic = kMagic, p.type = kState, p.version = kVersion, p.you = you;
    p.flags = uint8_t((g_info.friendly_fire ? kFlagFriendlyFire : 0) | (g_info.starting ? kFlagStarting : 0) |
                      (closing ? kFlagClosing : 0));
    p.mission = uint8_t(g_info.mission), p.difficulty = uint8_t(g_info.difficulty);
    for (int i = 0; i < 2; i++) {
        p.ready[i] = g_info.slots[i].ready, p.present[i] = g_info.slots[i].present;
        p.character[i] = g_info.slots[i].character < 0 ? 255 : uint8_t(g_info.slots[i].character);
        PutName(p.names[i], g_info.slots[i].name);
    }
    p.level = kMissions[std::clamp(g_info.mission, 0, kMissionCount - 1)].level;
    return p;
}

void AnswerQuery(SOCKET s, const sockaddr_in& from, const QueryHeader& asked, uint16_t port) {
    QueryInfo info{};
    {
        std::lock_guard<std::mutex> lock(g_lock);
        // the host's name carries "(Co-op)": a master server that drops the listing's mode still shows what it is
        std::string who = g_info.slots[0].name.substr(0, 15) + " (Co-op)";
        std::strncpy(info.host, who.c_str(), sizeof info.host - 1);
        std::strncpy(info.map, kMissions[std::clamp(g_info.mission, 0, kMissionCount - 1)].name, sizeof info.map - 1);
        info.players = uint8_t((g_info.slots[0].present ? 1 : 0) + (g_info.slots[1].present ? 1 : 0));
    }
    info.pad = 1;
    info.port = port;
    char out[sizeof(QueryHeader) + sizeof info];
    QueryHeader reply{asked.magic, kServer, 0, 1, 0, uint32_t(Now())};
    std::memcpy(out, &reply, sizeof reply);
    std::memcpy(out + sizeof reply, &info, sizeof info);
    Send(s, from, out, sizeof out);
}

void HostLoop(SOCKET s, uint16_t port) {
    sockaddr_in peer{};
    bool present = false, acked = false;
    int64_t heard = 0, next_state = 0, started_at = 0;
    std::vector<uint32_t> banned;
    bool launched = false;
    LOGR("nightfire: co-op lobby: hosting on UDP port %u", port);
    for (;;) {
        if (g_stop.load()) break;
        const int64_t now = Now();
        char buf[256];
        int size = 0;
        sockaddr_in from{};
        while (Receive(s, buf, sizeof buf, size, from)) {
            if (size >= int(sizeof(QueryHeader))) {
                QueryHeader q;
                std::memcpy(&q, buf, sizeof q);
                if ((q.magic == kQueryMagic || q.magic == kOldQueryMagic) && q.type == kQuery) {
                    AnswerQuery(s, from, q, port);
                    continue;
                }
            }
            uint32_t magic = 0;
            if (size >= 5) std::memcpy(&magic, buf, 4);
            if (magic != kMagic) continue;
            if (buf[4] == kBye) {
                if (present && Same(from, peer)) {
                    std::lock_guard<std::mutex> lock(g_lock);
                    LOGR("nightfire: co-op lobby: %s left", g_info.slots[1].name.c_str());
                    g_info.message = g_info.slots[1].name + " left the lobby";
                    g_info.slots[1] = {};
                    g_info.starting = false;
                    present = acked = false;
                }
                continue;
            }
            if (buf[4] != kJoin || size != int(sizeof(JoinPacket))) continue;
            JoinPacket j;
            std::memcpy(&j, buf, sizeof j);
            if (j.version != kVersion) {
                StatePacket p{};
                p.magic = kMagic, p.type = kState, p.version = kVersion, p.you = kYouBadVersion;
                Send(s, from, &p, sizeof p);
                continue;
            }
            if (std::find(banned.begin(), banned.end(), from.sin_addr.s_addr) != banned.end()) {
                StatePacket p{};
                p.magic = kMagic, p.type = kState, p.version = kVersion, p.you = kYouKicked;
                Send(s, from, &p, sizeof p);
                continue;
            }
            if (present && !Same(from, peer)) {
                StatePacket p{};
                p.magic = kMagic, p.type = kState, p.version = kVersion, p.you = kYouFull;
                Send(s, from, &p, sizeof p);
                continue;
            }
            std::lock_guard<std::mutex> lock(g_lock);
            if (!present) {
                if (g_info.starting) continue;
                present = true, acked = false, peer = from;
                g_info.slots[1] = {};
                g_info.slots[1].present = true;
                g_info.slots[1].name = GetName(j.name);
                g_info.message = g_info.slots[1].name + " joined";
                LOGR("nightfire: co-op lobby: %s joined from %s", g_info.slots[1].name.c_str(), Dotted(from.sin_addr.s_addr).c_str());
                next_state = 0;
            }
            heard = now;
            if (!g_info.starting) {
                g_info.slots[1].ready = j.ready != 0;
                // the joined player's own pick, unless the host's player has that character
                const int picked = j.character < nf::kCharacterCount ? int(j.character) : -1;
                if (picked < 0 || picked != g_info.slots[0].character) g_info.slots[1].character = picked;
            }
            g_info.slots[1].name = GetName(j.name);
            if (j.flags & 1 && g_info.starting) acked = true;
        }

        {
            std::unique_lock<std::mutex> lock(g_lock);
            if (present && now - heard > kClientTimeout) {
                LOGR("nightfire: co-op lobby: %s stopped answering", g_info.slots[1].name.c_str());
                g_info.message = g_info.slots[1].name + " lost the connection";
                g_info.slots[1] = {};
                g_info.starting = false;
                present = acked = false;
            }
            if (g_kick) {
                g_kick = false;
                if (present) {
                    StatePacket p = BuildState(kYouKicked, false);
                    p.you = kYouKicked;
                    for (int i = 0; i < 3; i++) Send(s, peer, &p, sizeof p);
                    banned.push_back(peer.sin_addr.s_addr);
                    LOGR("nightfire: co-op lobby: %s kicked", g_info.slots[1].name.c_str());
                    g_info.message = g_info.slots[1].name + " was kicked";
                    g_info.slots[1] = {};
                    g_info.starting = false;
                    present = acked = false;
                }
            }
            if (g_start) {
                g_start = false;
                if (present && g_info.slots[1].ready && !g_info.starting) {
                    g_info.starting = true;
                    g_info.message = "Starting the game...";
                    acked = false, started_at = now, next_state = 0;
                    LOGR("nightfire: co-op lobby: starting %s on difficulty %d", kMissions[g_info.mission].name, g_info.difficulty);
                }
            }
            g_info.can_start = present && g_info.slots[1].ready && !g_info.starting;
            g_info.connected = true;
            if (g_info.starting && present && acked) {
                g_launch = {true, 0, port, kMissions[g_info.mission].level, g_info.difficulty, g_info.friendly_fire,
                            {g_info.slots[0].character, g_info.slots[1].character}, OnThisPC(peer.sin_addr.s_addr)};
                g_launch_ready = true;
                launched = true;
                lock.unlock();
                // the answer's last states: the other PC acts on the first it hears
                break;
            }
            if (g_info.starting && now - started_at > kStartTimeout) {
                LOGR("nightfire: co-op lobby: the start was not answered");
                g_info.starting = false;
                g_info.message = g_info.slots[1].name + " did not answer. Start again.";
            }
            if (present && now >= next_state) {
                next_state = now + (g_info.starting ? 100 : 300);
                const StatePacket p = BuildState(kYouJoined, false);
                lock.unlock();
                Send(s, peer, &p, sizeof p);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!launched) {  // closing: the other PC is told, a few times
        StatePacket p;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            p = BuildState(kYouJoined, true);
        }
        if (present)
            for (int i = 0; i < 3; i++) {
                Send(s, peer, &p, sizeof p);
                std::this_thread::sleep_for(std::chrono::milliseconds(15));
            }
    }
}

// ---- the joining PC's side ---------------------------------------------------------------------------------------
void ClientLoop(SOCKET s, uint32_t ip, uint16_t port) {
    sockaddr_in host{};
    host.sin_family = AF_INET;
    host.sin_addr.s_addr = ip;
    host.sin_port = htons(port);
    const int64_t begun = Now();
    int64_t heard = 0, next_send = 0;
    bool saw_start = false;
    LOGR("nightfire: co-op lobby: joining %s:%u", Dotted(ip).c_str(), port);
    auto send_join = [&](uint8_t flags) {
        JoinPacket j{};
        j.magic = kMagic, j.type = kJoin, j.version = kVersion, j.flags = flags;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            j.ready = g_want_ready;
            j.character = g_want_character < 0 ? 255 : uint8_t(g_want_character);
            PutName(j.name, g_name);
        }
        Send(s, host, &j, sizeof j);
    };
    for (;;) {
        if (g_stop.load()) {
            JoinPacket bye{};
            bye.magic = kMagic, bye.type = kBye, bye.version = kVersion;
            for (int i = 0; i < 3; i++) Send(s, host, &bye, sizeof bye);
            return;
        }
        const int64_t now = Now();
        char buf[256];
        int size = 0;
        sockaddr_in from{};
        while (Receive(s, buf, sizeof buf, size, from)) {
            if (!Same(from, host) || size != int(sizeof(StatePacket))) continue;
            StatePacket p;
            std::memcpy(&p, buf, sizeof p);
            if (p.magic != kMagic || p.type != kState) continue;
            if (p.you == kYouBadVersion) return Finish("The host runs a different version of the game");
            if (p.you == kYouFull) return Finish("The lobby is full");
            if (p.you == kYouKicked) {
                {
                    std::lock_guard<std::mutex> lock(g_lock);
                    g_info.removed = true;
                }
                return Finish("The host removed you from the lobby");
            }
            if (p.version != kVersion || p.you != kYouJoined) continue;
            if (p.flags & kFlagClosing) return Finish("The host closed the lobby");
            heard = now;
            std::lock_guard<std::mutex> lock(g_lock);
            g_info.connected = true;
            g_info.message.clear();
            g_info.mission = std::clamp<int>(p.mission, 0, kMissionCount - 1);
            g_info.difficulty = std::clamp<int>(p.difficulty, 1, 3);
            g_info.friendly_fire = (p.flags & kFlagFriendlyFire) != 0;
            for (int i = 0; i < 2; i++) {
                g_info.slots[i].present = p.present[i] != 0;
                g_info.slots[i].ready = i == 0 || p.ready[i] != 0;
                g_info.slots[i].name = GetName(p.names[i]);
                g_info.slots[i].host = i == 0;
                g_info.slots[i].me = i == 1;
                g_info.slots[i].character = p.character[i] < nf::kCharacterCount ? int(p.character[i]) : -1;
            }
            if (g_info.slots[1].present) g_info.slots[1].ready = p.ready[1] != 0;
            // this player's own pick stands for a moment (the host has not heard it yet), then the host's answer rules
            if (now - g_character_at >= 800) g_want_character = g_info.slots[1].character;
            else g_info.slots[1].character = g_want_character;
            if (p.flags & kFlagStarting) {
                saw_start = true;
                // the host's own picture of the characters: both copies must start with the same
                const auto wire = [](uint8_t c) { return c < nf::kCharacterCount ? int(c) : -1; };
                g_launch = {false, ip, port, p.level, g_info.difficulty, g_info.friendly_fire,
                            {wire(p.character[0]), wire(p.character[1])}, OnThisPC(ip)};
                g_info.starting = true;
                g_info.message = "Starting the game...";
            }
        }
        if (saw_start) {  // answered a few times (it can be lost), then the restart
            for (int i = 0; i < 8; i++) {
                send_join(1);
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
            }
            std::lock_guard<std::mutex> lock(g_lock);
            g_launch_ready = true;
            return;
        }
        if (now >= next_send) {
            next_send = now + 250;
            send_join(0);
        }
        if (heard == 0 && now - begun > kHostTimeout)
            return Finish("No answer from the host. Check its address, its port and that it is hosting.");
        if (heard != 0 && now - heard > kHostTimeout) return Finish("Lost the connection to the host");
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

void Run(bool host, uint32_t ip, uint16_t port, bool publish) {
    SOCKET s = Open(host, port);
    if (s == INVALID_SOCKET) {
        Finish(host ? "That port is busy (is a multiplayer game or another copy running?). Press Back and try again."
                    : "Could not open a network connection");
    } else {
        if (host) {
            {
                std::lock_guard<std::mutex> lock(g_lock);
                g_info.connected = true;
                g_info.message = "Waiting for the other player...";
            }
            if (publish && !g_stop.load()) {
                StartListing(port);
            } else {
                std::lock_guard<std::mutex> lock(g_lock);
                g_info.listing = "Direct connections only";
            }
            HostLoop(s, port);
        } else {
            ClientLoop(s, ip, port);
        }
        closesocket(s);
    }
}

// the lobby's thread stopped (g_control held)
void StopThread() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
    g_stop = false;
}

void ResetInfo(bool host, uint16_t port, const char* message) {  // g_lock held
    g_info = {};
    g_info.active = true;
    g_info.host = host;
    g_info.port = port;
    g_info.message = message;
    g_info.difficulty = 2;
    g_want_ready = false, g_kick = false, g_start = false;
    g_want_character = -1, g_character_at = -100000;
    g_launch_ready = false;
    for (int i = 0; i < 2; i++) g_info.slots[i].me = host ? i == 0 : i == 1, g_info.slots[i].host = i == 0;
}
}  // namespace

// ---- the page's side -----------------------------------------------------------------------------------------------
namespace nf {
bool CoopLobbyActive() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_info.active;
}

CoopLobbyInfo CoopLobby() {
    std::lock_guard<std::mutex> lock(g_lock);
    CoopLobbyInfo out = g_info;
    if (!out.host && out.slots[1].present) out.slots[1].ready = g_want_ready;  // the click shows at once
    return out;
}

int CoopMissionCount() { return kMissionCount; }
const char* CoopMissionName(int index) { return kMissions[std::clamp(index, 0, kMissionCount - 1)].name; }

void CoopLobbyHost(uint16_t port, bool publish) {
    CoopLobbyLeave();
    std::lock_guard<std::mutex> lock(g_lock);
    ResetInfo(true, port ? port : uint16_t(game_port), "Opening the lobby...");
    g_publish = publish;
    g_request = kHostRequest;
}

void CoopLobbyJoin(uint32_t ip, uint16_t port) {
    CoopLobbyLeave();
    std::lock_guard<std::mutex> lock(g_lock);
    ResetInfo(false, port, "Joining...");
    g_ip = ip;
    g_request = kJoinRequest;
}

void CoopLobbyLeave() {
    std::lock_guard<std::mutex> control(g_control);
    StopThread();
    StopListing(400);  // the page's thread waits: keep it short
    std::lock_guard<std::mutex> lock(g_lock);
    const bool was = g_info.active;
    g_info = {};
    g_request = kNone;
    g_launch_ready = false;
    g_want_ready = g_kick = g_start = false;
    if (was) LOGR("nightfire: co-op lobby: left");
}

void CoopLobbyReady(bool ready) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_info.active && !g_info.host && !g_info.starting) g_want_ready = ready;
}

void CoopLobbyMission(int step) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_info.active || !g_info.host || g_info.starting || g_info.ended) return;
    g_info.mission = ((g_info.mission + step) % kMissionCount + kMissionCount) % kMissionCount;
}

void CoopLobbyDifficulty(int step) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_info.active || !g_info.host || g_info.starting || g_info.ended) return;
    g_info.difficulty = std::clamp(g_info.difficulty + step, 1, 3);
}

// each player picks their own character: -1 (the mission's own Bond), then the multiplayer characters 0 to 28, round
// again; two players do not get the same character. A joined player's pick goes to the host, which tells both PCs
void CoopLobbyCharacter(int slot, int step) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_info.active || g_info.starting || g_info.ended || slot != (g_info.host ? 0 : 1) || !g_info.slots[slot].present) return;
    const int other = g_info.slots[1 - slot].character;
    int next = g_info.slots[slot].character;
    for (int tries = 0; tries <= kCharacterCount + 1; tries++) {
        next += step < 0 ? -1 : 1;
        if (next < -1) next = kCharacterCount - 1;
        if (next >= kCharacterCount) next = -1;
        if (next < 0 || next != other) break;
    }
    g_info.slots[slot].character = next;
    if (!g_info.host) g_want_character = next, g_character_at = Now();
}

void CoopLobbyFriendlyFire(bool on) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_info.active && g_info.host && !g_info.starting && !g_info.ended) g_info.friendly_fire = on;
}

void CoopLobbyName(const std::string& name) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_name = name.empty() ? "Player" : name;
    if (g_info.active) {
        const int me = g_info.host ? 0 : 1;
        if (g_info.slots[me].present || g_info.host) g_info.slots[me].name = g_name;
    }
}

void CoopLobbyKick() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_info.active && g_info.host && g_info.slots[1].present) g_kick = true;
}

void CoopLobbyStart() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_info.active && g_info.host && g_info.can_start && !g_info.starting) g_start = true;
}

// the game's thread, each frame: the lobby opened or joined as asked, and the restart once the other PC knows
void CoopLobbyFrame(X86Context&) {
    Request request;
    bool launch;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        request = g_request;
        g_request = kNone;
        launch = g_launch_ready;
    }
    if (request != kNone) {
        std::lock_guard<std::mutex> control(g_control);
        if (app::LocalTest() || netplay::Active()) {
            std::lock_guard<std::mutex> lock(g_lock);
            g_info.message = "Co-op is already running in this game. Restart the game to open another lobby.";
            g_info.ended = true;
        } else if (CoopLobbyActive()) {  // (not left meanwhile)
            NetSearch(false);
            NetStop();  // the multiplayer's socket out of the way of the lobby's
            StopThread();
            bool host;
            uint32_t ip;
            uint16_t port;
            bool publish;
            {
                std::lock_guard<std::mutex> lock(g_lock);
                host = request == kHostRequest, ip = g_ip, port = g_info.port, publish = g_publish;
                g_name = MultiplayerName();
                if (g_name.empty()) g_name = "Player";
                g_info.slots[host ? 0 : 1].name = g_name;
                if (host) g_info.slots[0].present = true, g_info.slots[0].ready = true;
            }
            g_thread = std::thread(Run, host, ip, port, publish);
        }
    }
    if (!launch) return;
    Launch l;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        l = g_launch;
        g_launch_ready = false;
    }
    {
        std::lock_guard<std::mutex> control(g_control);
        StopThread();
        StopListing(1500);
    }
    const std::string spec = (l.host ? std::string("host") : Dotted(l.ip)) + ":" + std::to_string(l.port);
    char level[16], difficulty[4], characters[16];
    std::snprintf(level, sizeof level, "%08X", l.level);
    std::snprintf(difficulty, sizeof difficulty, "%d", l.difficulty);
    std::snprintf(characters, sizeof characters, "%d,%d", l.character[0], l.character[1]);
    netplay::StopFindingHosts();
    NetSearch(false);
    NetStop();
    SetEnv("XBE_NETPLAY", spec.c_str());
    SetEnv("XBE_NETPLAY_PLAYERS", "2");
    SetEnv("XBE_NETPLAY_MET", "1");  // the restarted copy's lobby is not listed again: the players are met
    SetEnv("XBE_COOP_LOBBY", "1");
    SetEnv("XBE_COOP_LEVEL", level);
    SetEnv("XBE_COOP_DIFF", difficulty);
    SetEnv("XBE_COOP_FF", l.friendly_fire ? "1" : "0");
    SetEnv("XBE_COOP_CHAR", characters);
    SetEnv("XBE_COOP_SAMEPC", l.same_pc ? "1" : "0");
    LOGR("nightfire: co-op lobby: restarting for the mission (%s, level %s, difficulty %s, friendly fire %d, characters %s)",
         spec.c_str(), level, difficulty, l.friendly_fire, characters);
    kernel::Relaunch("Nightfire");
}

bool OnlineCoop() { return netplay::Active() && coop; }
bool NoPhoto() { return MultiplayerMatch() || OnlineCoop(); }

// the character the host chose for a player (XBE_COOP_CHAR "a,b" from the lobby): -1 the mission's own Bond
int CoopCharacter(int player) {
    int pick[2] = {-1, -1};
    if (player < 0 || player > 1 || !OnlineCoop()) return -1;
    if (const char* e = std::getenv("XBE_COOP_CHAR"); e && *e) std::sscanf(e, "%d,%d", &pick[0], &pick[1]);
    return pick[player] >= 0 && pick[player] < kCharacterCount ? pick[player] : -1;
}

// leaving the network game by a restart: the settings the lobby handed over (XBE_COOP_LOBBY forces co-op on) and the lockstep's
void CoopEnvClear() {
    for (const char* name : {"XBE_NETPLAY", "XBE_NETPLAY_PLAYERS", "XBE_NETPLAY_MET", "XBE_COOP_LOBBY", "XBE_COOP_LEVEL",
                             "XBE_COOP_DIFF", "XBE_COOP_FF", "XBE_COOP_CHAR", "XBE_COOP_SAMEPC"})
        SetEnv(name, nullptr);
}
}  // namespace nf

// ---- the restarted game: the menus walked, the mission started ---------------------------------------------------
namespace {
constexpr uint32_t kNextLevel = 0x1F6588, kDifficulty = 0x1F65A8, kFrontEnd = 0x7000048;
constexpr uint32_t kTitlePage = 0x40000009, kMainMenuPage = 0x40000002, kPausePage = 0x4000004B;
constexpr uint32_t kMissionTable = 0x17C58C, kMissionRow = 24, kMissionRows = 12;

// A mission chosen as the main menu's Start does (recompiled 0x?? in x86_recomp.12.cpp, the handler after the menu's
// choice): the level from the table, one human, one character, not a multiplayer match, then the level's load (0xBDDF0), the
// fade (0x6ABF0), the player's start (0x942B0) and the menu's closing (0xC5030). The handler's own checks of which
// missions are unlocked are not run: the host's choice stands.
bool StartMission(X86Context& ctx, const Mission& m) {
    int row = -1;
    for (uint32_t i = 0; i < kMissionRows; i++)
        if ((kernel::R32(kMissionTable + i * kMissionRow) & 0xFF0FFFFF) == m.level) {
            row = int(i);
            break;
        }
    if (row < 0) {
        row = m.index;
        LOGR("nightfire: co-op lobby: %s is not in the mission table; row %d assumed", m.name, row);
    }
    const uint32_t level = kernel::R32(kMissionTable + uint32_t(row) * kMissionRow);
    const uint32_t eax = ctx.eax, ecx = ctx.ecx, edx = ctx.edx;
    kernel::W32(kNextLevel, level);
    kernel::W32(0x260018, 0);
    kernel::W32(0x260044, 1);
    kernel::W32(0x26002C, 1);
    kernel::W32(0x260024, 0);
    kernel::W32(0x1F65C8, 0);
    kernel::CallGuest(ctx, 0x72F30, {});
    // the menu handler stores the port that confirmed (0x72F30's result), never a mission row: seat i plays pad i
    for (uint32_t i = 0; i < 4; i++) kernel::G<uint8_t>(0x1FE826 + 0x158 * i) = uint8_t(i);
    kernel::CallGuest(ctx, 0xBDDF0, {level, 0, 0});
    kernel::CallGuest(ctx, 0x6ABF0, {7, 0x42A00000, 0xFF});
    kernel::CallGuest(ctx, 0x942B0, {0});
    kernel::CallGuest(ctx, 0xC5030, {1});
    ctx.eax = eax, ctx.ecx = ecx, ctx.edx = edx;
    return true;
}

struct AutoStart {
    bool enabled = false, done = false;
    uint32_t level = 0;
    int difficulty = 2;
    uint32_t page = ~0u;
    int page_presses = 0, presses = 0;
    uint64_t last_press = 0;
    uint64_t waiting_since = 0;
};
}  // namespace

void nf::CoopAutoStart(X86Context& ctx) {
    static AutoStart s = [] {
        AutoStart a;
        const char* on = std::getenv("XBE_COOP_LOBBY");
        const char* level = std::getenv("XBE_COOP_LEVEL");
        if (on && *on == '1' && level && *level) {
            a.enabled = true;
            a.level = uint32_t(std::strtoul(level, nullptr, 16));
            if (const char* d = std::getenv("XBE_COOP_DIFF"); d && *d) a.difficulty = std::clamp(std::atoi(d), 1, 3);
        }
        return a;
    }();
    if (!s.enabled || s.done || !netplay::Active() || kernel::R32(kNextLevel) != kFrontEnd) return;
    const uint64_t frame = netplay::FrameCount();
    const uint32_t page = nf::FrontPage();
    if (page != s.page) {
        s.page = page;
        s.page_presses = 0;
        LOGR("nightfire: co-op lobby: front end page %08X at frame %llu", page, (unsigned long long)frame);
    }
    if (page == kMainMenuPage) {
        // the same frame on both copies (a multiple of 30 of the shared frame count), so the start lands together
        if (frame % 30 != 0) return;
        const Mission* m = nullptr;
        for (const Mission& c : kMissions)
            if (c.level == s.level) m = &c;
        s.done = true;
        if (!m) {
            LOGR("nightfire: co-op lobby: level %08X is not offered; pick the mission from the menu", s.level);
            return;
        }
        kernel::W32(kDifficulty, uint32_t(s.difficulty));
        LOGR("nightfire: co-op lobby: starting %s on difficulty %d at frame %llu", m->name, s.difficulty, (unsigned long long)frame);
        StartMission(ctx, *m);
        nf::SetEnv("XBE_COOP_LEVEL", nullptr);
        return;
    }
    // the host's controller is every copy's player 1: only it walks the pages before the main menu (the title's
    // Start, then A where the codename is chosen); the other copy follows
    if (netplay::Me() != 0 || page == 0 || page == kPausePage) return;
    if (frame < s.last_press + 90 || s.presses >= 16) return;
    if (page == kTitlePage) {
        s.last_press = frame, s.presses++;
        nf::QueuePress(input::kStart);
    } else if (s.page_presses < 4) {
        s.last_press = frame, s.presses++, s.page_presses++;
        nf::QueuePress(input::kA);
    }
}

// The mission's intro movie (the script's step at 0x6AE49 asks "is control 0x19 down on any pad?"): in online co-op only the
// host's pad skips it, the same on both copies (the lockstep's pad 1 is the host's), so the host can end it and the
// other player cannot cut it short for both. Start and A skip as well as whatever the style gives control 0x19.
X86_EXTERN_FUNC(__imp__sub_0006C9A0);
X86_FUNC(sub_0006C9A0) {  // a control down (player or -1 for any, control, mask)
    constexpr uint32_t kIntroStep = 0x6AE5D, kSkipControl = 0x19, kRecords = 0x1FE7D4;
    if (nf::OnlineCoop() && kernel::R32(ctx.esp) == kIntroStep && kernel::G<int16_t>(ctx.esp + 4) == -1 &&
        kernel::R32(ctx.esp + 8) == kSkipControl) {
        const input::Pad host = netplay::Pad(0);
        const bool skip = (host.buttons & (1u << input::kStart)) || host.analog[0] >= 128 ||
                          (kernel::G<uint8_t>(kRecords + kSkipControl) & uint8_t(kernel::R32(ctx.esp + 12)));
        ctx.eax = skip ? 1 : 0;
        ctx.esp += 4;
        return;
    }
    __imp__sub_0006C9A0(ctx, base);
}

// The characters the players picked (the lobby's XBE_COOP_CHAR): a story level makes each player in 0xACAB0, which gives the
// body its model through 0x11440 (the object, the model id; the multiplayer's players take theirs from the table 0x1637C0,
// 16 bytes a character: +0 the model, +8 its look). A chosen character replaces the mission's own Bond when the level has
// that model loaded (0x6B500 finds a loaded resource, after the level's own renaming in 0x11350); a model the mission
// does not carry would leave the player without a body, so the player stays Bond then, on both copies alike.
X86_EXTERN_FUNC(__imp__sub_00011440);
X86_FUNC(sub_00011440) {
    constexpr uint32_t kPlayerMade = 0xACD01, kCharacters = 0x1637C0, kModelOf = 0x11350, kFindResource = 0x6B500;
    uint32_t actor = 0, look = 0;
    bool swapped = false;
    if (nf::OnlineCoop() && kernel::R32(ctx.esp) == kPlayerMade) {
        const uint32_t obj = kernel::R32(ctx.esp + 4);
        actor = obj && mem::IsCommitted(obj + 0xBC) ? kernel::R32(obj + 0xBC) : 0;
        const int player = actor && mem::IsCommitted(actor + 0x8DF) ? kernel::G<int8_t>(actor + 0x8DE) : -1;
        const int pick = nf::CoopCharacter(player);
        if (pick >= 0) {
            const auto has = [&](int id) {  // this mission carries that multiplayer character's model
                const uint32_t eax = ctx.eax;
                ctx.eax = kernel::R32(kCharacters + uint32_t(id) * 16);
                const uint32_t renamed = kernel::CallGuest(ctx, kModelOf, {});
                ctx.eax = eax;
                return (kernel::R32(kCharacters + uint32_t(id) * 16) >> 24) == 5 && kernel::CallGuest(ctx, kFindResource, {renamed}) != 0;
            };
            const uint32_t entry = kCharacters + uint32_t(pick) * 16, model = kernel::R32(entry);
            const bool loaded = has(pick);
            std::string carried;
            for (int id = 0; id < nf::kCharacterCount; id++)
                if (has(id)) carried += (carried.empty() ? "" : ", ") + std::to_string(id);
            LOGR("nightfire: co-op character: player %d is character %d (model %08X): %s; the mission carries characters: %s",
                 player + 1, pick, model, loaded ? "used" : "not in this mission, the player stays Bond",
                 carried.empty() ? "none" : carried.c_str());
            if (loaded) {
                kernel::W32(ctx.esp + 8, model);
                look = kernel::R32(entry + 8);
                swapped = true;
            }
        }
    }
    __imp__sub_00011440(ctx, base);
    if (swapped) kernel::G<uint8_t>(actor + 0x8F5) = uint8_t(look);
}
