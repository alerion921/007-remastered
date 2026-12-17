// LAN play (work in progress): client/server over UDP, the host the authority. Each copy plays its own players itself
// (their movement is the game's own, at once: nothing to predict or wait for) and sends their state to the host 30
// times a second; the host sends everyone's state back to every copy 30 times a second. Another copy's players are
// the match's bot characters, driven from the network instead of by their AI ("puppets"), drawn 100 ms in the past
// between the two states around that time (interpolation; at most 250 ms past the newest it is predicted from the last three
// states: velocity and acceleration, and the turn rate), so
// they move smoothly whatever the packets' timing. The clients keep the host's clock (pings, half the round trip).
// Each state carries the time its copy took it (the host's clock), and each remote player's delay follows how late
// its states arrive (their mean lag plus three times their jitter, 60 to 350 ms; eased a little each state), so a
// player two hops away over the internet is drawn as smoothly as one on the same network. A correction (the real
// state after an extrapolated guess) is eased in over a few frames rather than jumped to.
// Lag compensation is the shooter's: a copy's own shot hits what its player saw (the puppets, drawn in the past), and
// the hit goes to the victim's copy; one that arrives there more than 400 ms after it was fired is dropped (no being
// shot long after reaching cover). Hits, deaths and shots are acknowledged and sent again until they are (at most 3 s).
// Each state carries its player's view pitch and crouch (the actor's +0x838, +0x89C): a puppet's upper body aims
// along the view (the game's own aim target, 0x12220) and a crouched one's body is lowered with its knees bent in its
// pose (src/game/foot_ik.cpp; the bots have no plain crouch: their posture ids are AI actions, dives and rolls), so
// the shots' hit zones, its bones, are where its player is: a chest-high shot passes over a crouched player.
// NF_LAN_SIM=delay,jitter,loss (ms, ms, %; diagnostic) holds and drops this copy's outgoing packets as a slow network
// would. lan_test / lan_test2 (files in the game's folder, diagnostic) switch NF_LAN_TEST's test while it runs.
//
// A multiplayer match (0xA25F0) makes the humans (up to 4, [0x260044]) and the bots ([0x260048], clamped to 6): bot
// i is score slot 4+i, its character object at 0x262814 + i*0x30 (the score table 0x262738, 0x30 a slot, +0x1C the
// object). Each frame 0x2DD00 calls a character's think by its class (object +0xDB): 3 a player's (0xAD520), 2 an
// NPC's or bot's (0x31530, cdecl: the object). A puppet's think runs (a bot's body is spawned and animated by its AI:
// skipped, none was drawn) with no target (0x37C10) and no shots (the projectile spawner 0x211F0, cdecl: the shooter,
// ...; 0 none made: a bot's animation fires through it whatever its target); then its position (object +0x24,
// +0x28, +0x2C, metres, +0x28 up) and heading (+0x40, radians) are set from the network. In a LAN match the bots are
// the other copies' players (as many as were connected when it started, at most 6).
//
// Joining a match already running: the host keeps the match's roster (the lobby's list at its start, everyone in
// score slot order) and sends it while the match runs. A player who joins then takes the place of one of the host's
// AI bots: the host makes that bot slot its puppet, the other copies move their puppet of that bot to the new player
// (its name in the score table), and the new copy, waiting in the lobby, starts the same match with the roster's
// players as its bots and its own player as the bot's character and team. With no AI bot left the new player waits
// in the lobby for the next match. The match's clock (0x262928 seconds played, 0x26292C the limit) goes with the
// roster: every client keeps the host's. Its scores and the bot's character are not carried over. Empty lobby seats are never spawned.
//
// NF_LAN=host hosts (UDP port 27787, NF_LAN_PORT another); NF_LAN=<address> joins that host. NF_LAN_TRACE=1 logs
// player 1's and the puppets' places every 5 s.
#include <algorithm>
#include <atomic>
#include <memory>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

// Winsock on Windows; elsewhere sdk/runtime/compat's names on POSIX sockets
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#ifndef _WIN32
#include <unistd.h>  // gethostname
#endif

#include "app/app.h"
#include "core/http.h"
#include "core/input.h"
#include "common/nightfire.h"
#include "gpu/style.h"
#include "game/menu_page.h"
#include "game/lan_slots.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace {
using kernel::R32;
using kernel::W32;

constexpr uint32_t kHumans = 0x260044, kBots = 0x260048;
constexpr uint32_t kScores = 0x262738, kSlotSize = 0x30, kSlotObject = 0x1C;
constexpr uint32_t kPos = 0x24, kYaw = 0x40;
constexpr int kFirstBot = 4, kMostBots = nf::slots::kBotSlots;
constexpr uint8_t kOpen = nf::slots::kEmpty;  // a vacant lobby seat, never spawned
// the MP block's player slots (names, C strings), the join page's records (+0 joined, +4 team, +8 character), the
// bot setup (0x245280 its own bots, 0x245281 how many, records of 0x12: +0 name, +0xF team, +0x10 character)
constexpr uint32_t kSlots = 0x25FE38, kJoined = 0x245240, kJoinSize = 0x10, kJoinTeam = 4, kJoinCharacter = 8;
constexpr uint32_t kCodenameLoaded = 0x17D550, kCodename = 0x17D558;  // the join page names players so when >= 2
constexpr uint32_t kOwnBots = 0x245280, kBotCount = 0x245281, kBotRecords = 0x245282, kBotRecordSize = 0x12;

float GetF(uint32_t va) {
    float f;
    std::memcpy(&f, &kernel::G<uint32_t>(va), 4);
    return f;
}
void SetF(uint32_t va, float f) { std::memcpy(&kernel::G<uint32_t>(va), &f, 4); }

uint32_t SlotObject(int slot) { return R32(kScores + uint32_t(slot) * kSlotSize + kSlotObject); }
// a guest address the game has memory at (n bytes from it on). A player's object and its actor are freed as a match
// ends while a frame may still read them through the score slots: an actor at 0xFF590100 as a round ended was read
// and the game closed (every match end, 2026-12-14). Every per-frame read of an object or actor goes through these
bool Mapped(uint32_t va, uint32_t n = 4) {
    return va >= 0x10000 && mem::IsCommitted(va) && mem::IsCommitted(va + n - 1);
}
uint32_t ActorOf(uint32_t obj) {
    if (!Mapped(obj + 0xBC)) return 0;
    const uint32_t actor = R32(obj + 0xBC);
    return Mapped(actor, 0x900) ? actor : 0;
}

// the score slot whose character obj is, else -1
int SlotOf(uint32_t obj) {
    for (int s = 0; s < 10; s++)
        if (obj && SlotObject(s) == obj) return s;
    return -1;
}

// ---- the network --------------------------------------------------------------------------------------------------

constexpr uint32_t kMagic = 0x324C464E;  // "NFL2" (1.5.14: acknowledged events with their time; NFL1 copies differ)
constexpr uint32_t kOldMagic = 0x314C464E;  // "NFL1": only its "who hosts?" is answered (a master server's check)
enum : uint8_t { kHello = 1, kWelcome, kState, kSnap, kPing, kPong, kInfo, kLobby, kQuery, kServer, kEvent, kRoster, kAck, kFull, kRemoved, kBye };
constexpr uint16_t kOtherPort = 47610;  // the default of the builds between (13 to 14 Dec 2026): their hosts are found too
constexpr int kRate = 30;                // states and snapshots a second
constexpr float kDelayMin = 60, kDelayMax = 350;  // ms in the past remote players are drawn (each by its own lag)
constexpr int64_t kExtrapolate = 250;    // ms past the newest state they are carried on
constexpr int64_t kResend = 120, kGiveUp = 3000;  // an event not acknowledged: sent again this often, until
constexpr int64_t kMaxHitAge = 400;      // ms: a hit older than this when it reaches the victim's copy is dropped
constexpr uint32_t kViewPitch = 0x838, kEyeDrop = 0x89C;  // a player's actor: its view's pitch, its crouch's eye drop
constexpr uint32_t kBotPosture = 0x466;  // a bot's data: the posture it plays (0x341C0 sets it)
// a puppet's look as its player has it, for the pose hook (nf::LanCrouch) and its aim; the game's thread only
struct Look {
    float crouch = 0;
    int64_t when = 0;     // last set (a slot no longer a puppet keeps none)
    uint32_t target = 0;  // the guest's vec3 its upper body aims at (0x12220)
};
std::unordered_map<uint32_t, Look> g_looks;
float g_strafe[10] = {};  // a puppet's sideways way relative to its body (radians; 0 forward or still): its legs
// lag compensation: our own players' (and, on the host, its AI bots') places over the last second, by the host's clock,
// to rewind to when a hit says what its shooter saw
struct Past {
    int64_t time;
    float pos[3], crouch;
};
std::map<uint8_t, std::deque<Past>> g_past;  // by the player's index, a bot's by its slot; under g_lock
constexpr int64_t kPastKeep = 1500;
constexpr int64_t kTimeout = 10000;      // ms without a packet: a client gone (a Wi-Fi hiccup or a long load is not)

struct Body {
    float pos[3], yaw;
    float pitch = 0;   // the view's (a quarter turn up is 1: the actor's +0x838)
    float crouch = 0;  // metres the eye is lowered by crouching (the actor's +0x89C; 0 standing, about 0.45 down)
    uint16_t posture = 0;  // the host's AI bot's posture id (its data's +0x466: crouches, dives, rolls), 0 a player
    uint16_t pad = 0;
};
struct Entry {          // one player's state on the wire
    uint8_t peer, local;
    uint16_t valid;     // in a match (else only there: its copy in the menus)
    uint32_t time;      // the host's clock (ms) at which it was taken or arrived
    Body body;
};
struct Named {          // a player in the lobby: who and as what
    uint8_t peer, local;
    uint8_t character;   // the join record's +8 (an index into the characters 0x17CB98, 0x18 each)
    uint8_t team;        // the join record's +4 (1 the first team)
    char name[16];
    bool operator==(const Named&) const = default;
};
constexpr uint32_t kSettings = 0x260030, kSettingsSize = 0x40;  // the match's options (the MP block's, 0x260030-6F)
struct Event {          // a hit on another copy's player, or a death; relayed by the host to every copy
    uint32_t id;        // the origin's count (with its peer: repeats dropped)
    uint8_t kind;       // kHit or kDeath
    uint8_t origin;     // the copy that sent it
    uint8_t victim_peer, victim_local;
    uint8_t killer_peer, killer_local;  // 0xFF none (a fall, a suicide)
    uint16_t weapon;    // the shooter's weapon index
    uint8_t node[0x40]; // the hit's record from +8 (damage, time, directions, type, zone); its contact at +0x30
    uint32_t time;      // the host's clock when it happened (ms)
    uint32_t view_time; // a hit: the host's clock at which its shooter saw the victim (the puppet's drawn time)
};
enum : uint8_t { kHitEvent = 1, kDeathEvent = 2, kShotEvent = 3 };  // a shot: node holds origin, direction, sound
struct ServerInfo {     // a host's answer to a search (kQuery, broadcast to the port)
    char host[24];      // the PC's name
    char map[24];
    uint8_t players, pad;
    uint16_t port;
};
struct Header {
    uint32_t magic;
    uint8_t type, peer, count, pad;
    uint32_t time;      // the sender's clock; a pong: the ping's, then the host's in the first entry's slot
};

int64_t Now() {
    using namespace std::chrono;
    static const auto t0 = steady_clock::now();
    return duration_cast<milliseconds>(steady_clock::now() - t0).count();
}

struct Sample {
    int64_t time;
    Body body;
};
struct Remote {
    std::deque<Sample> samples;  // oldest first, by the host's clock
    int64_t heard = 0;           // our clock
    float lag = 50, jitter = 15; // how late its states arrive (ms, means), and how much that varies
    float delay = 100;           // ms in the past it is drawn (from the two, eased)
    float err[3] = {};           // a correction still being eased in (metres, drawn = state + err)
    float last[3] = {}, prev[3] = {};  // the two states drawn before (their places)
    bool drawn = false;
    int frames = 0, guessed = 0;  // NF_LAN_TRACE: frames drawn, and of them past the newest state, since its last line
    int64_t traced = 0;
};

std::mutex g_lock;
std::atomic<bool> g_on{false}, g_host{false};
std::atomic<bool> g_ready{false}, g_bind_failed{false};
std::atomic<int> g_me{-1};                // this copy's peer id (the host 0), -1 not yet welcomed
std::atomic<int64_t> g_offset{0};         // the host's clock minus ours
std::vector<std::pair<uint8_t, Body>> g_local;  // this copy's players (0-3) and the host's bots (their slot)
bool g_in_match = false;                  // g_local is theirs (else one player in the menus)
std::map<uint16_t, Remote> g_remotes;     // (peer << 8 | local): other copies' players
std::map<uint16_t, int> g_slot_of;        // a remote's bot slot in this match
int g_reported_player[kMostBots];         // last remote player seen active in each slot this match
std::map<uint16_t, Entry> g_latest;       // the host's: everyone's newest
// the lobby: everyone's names in order (the host's list, sent to all), the host's options and its starts
std::vector<Named> g_local_names;         // this copy's players, from the game's thread
std::map<int, std::vector<Named>> g_infos;  // the host's: each client's
std::vector<Named> g_lobby;
nf::slots::Snapshot g_seats;
bool g_full = false, g_removed = false;
// a client: the host left (its goodbye, kBye, or 15 s without a packet from it after joining): no joining again (a host
// started anew would take this copy in as a ghost), the match ended, back to the main menu (LanFrame)
std::atomic<bool> g_host_left{false};
bool g_was_joined = false, g_left_handled = false;
// a host: the pause menu over the match last seen at this time (0: none), and the match played on since (0: not)
int64_t g_host_pause_at = 0, g_host_play_since = 0;
constexpr int64_t kHostGone = 15000;
constexpr int64_t kRejoin = 5000;  // a client hearing nothing from the host this long asks to join again
uint8_t g_settings[kSettingsSize];
bool g_have_settings = false;
bool g_movement = false;  // host rule under g_lock; clients never write their preference into it
uint32_t g_seen_starts = 0;  // a client's: the host's start count when it came to the lobby
// a client's: the list a start came with is the match's until it is built (the host's later lists have its bots gone from
// them, as they are made in the match): the lobby is not replaced before this time
int64_t g_lobby_hold = 0;
uint32_t g_starts = 0;                    // the host's count of matches started from the lobby
// Ready in the lobby: a client's players mark themselves ready (A there); the host sees who is. The bits go in a tagged
// block after a packet's names (kInfo: this copy's players' bits; kLobby: one bit for each entry of the lobby's list),
// which a copy without it never reads (the names' count bounds what it reads)
constexpr uint32_t kReadyTag = 0x31594452;  // "RDY1"
std::atomic<uint32_t> g_my_ready{0};               // this copy's players ready (bit: the local player)
std::map<int, uint32_t> g_peer_ready;  // the host: each client's players' bits
uint64_t g_lobby_ready = 0;            // a client: the host's lobby list's bits (bit: its index)
std::string g_lobby_hint;              // the lobby's line of keys and who is ready (nf::LobbyHint, the modern menus)
std::atomic<bool> g_send_now{false};
// the host's bot setup (0x245280..0x2452EE: its own bots, how many, six records), as its options left it; the lobby
// and the match put the network's players first, then as many of these as there is room for (six bots in all)
constexpr uint32_t kBotSetup = 0x245280, kBotSetupSize = 2 + 6 * 0x12;
uint8_t g_bot_cfg[kBotSetupSize];
bool g_bot_cfg_saved = false;
// Menu state lives on the game thread. A host can edit options while everyone
// else stays in the lobby with the last applied settings and bot list.
bool g_shared_lobby = false, g_editing_match = false, g_setup_focused = false;
uint32_t g_host_character = 0, g_host_team = 1, g_preferred_bots = 0;
std::atomic<bool> g_launching{false};  // the host's A: the match loads (its bot setup is the match's, not restored)
// while it loads the lobby's list and its seats are the ones that were agreed (all ready): a PC joining or leaving then
// does not change the bots made here from what the other copies make from the list they were sent with the start
size_t g_launch_people = 0;
int64_t g_launch_at = 0;
constexpr int64_t kLaunchGiveUp = 120000;  // a start that never loaded a match is called off after this long
// the match's players and bots made (0xA25F0's first call); the game calls it again as the match ends (before the
// debriefing) and on a replay: those keep them. Cleared as the lobby opens
bool g_match_built = false;
std::string g_server_name, g_map_name;    // the host's PC and the lobby's map (its answer to a search)
uint16_t g_port = 0;
std::atomic<bool> g_quit{false};
std::thread g_thread;
std::deque<Event> g_events_in, g_events_out;  // to apply on the game's thread; to send
std::map<uint32_t, bool> g_events_seen;       // origin << 24 | id
std::deque<uint32_t> g_events_order;          // the same keys as they came: the oldest is the one forgotten first
uint32_t g_event_id = 0;
// joining a running match: the host's roster (its lobby at the match's start; a late player in an AI bot's place)
std::vector<Named> g_roster;           // the host's, and as a client last heard it
uint32_t g_roster_id = 0;              // the match it is for (the host's start count)
int64_t g_roster_heard = -100000;      // a client's: when it last came
std::vector<Named> g_roster_applied;   // this copy's view of the match's players (their puppets' slots follow it)
bool g_roster_pending = false;         // the host's: a match was started, its roster made once it is played
int64_t g_idle_since = -1;            // first frame outside a running match
bool g_late_start = false;             // a client starting a running match: its bots from the roster
uint32_t g_joined_id = ~0u;            // a client's: the match it last started (not joined again)
constexpr uint32_t kPlayed = 0x262928, kLimit = 0x26292C;  // the match's clock: seconds played, the limit (0x9CD09)
float g_clock[2] = {};                 // the host's played and limit (sent with the roster)
int64_t g_clock_sample = -1;          // last game-thread clock sample for this match

SOCKET g_sock = INVALID_SOCKET;
sockaddr_in g_host_addr{};
struct Client {
    sockaddr_in addr;
    int64_t heard;
    uint32_t last_info = 0;
};
std::map<int, Client> g_clients;  // the host's, by peer id
std::vector<sockaddr_in> g_banned;  // the host's: PCs put out of the match (nf::LanKick)
int64_t g_heard_host = 0;         // a client's: the host's last packet

// a packet out: at once, or held and maybe dropped (NF_LAN_SIM=delay,jitter,loss: a slow network, diagnostic)
struct Held {
    int64_t due;
    sockaddr_in to;
    std::string data;
};
std::deque<Held> g_held;
std::mutex g_held_lock;
struct Sim {
    int delay = 0, jitter = 0, loss = 0;
    bool on = false;
};
const Sim& SimOf() {
    static const Sim sim = [] {
        Sim m;
        if (const char* e = std::getenv("NF_LAN_SIM"); e && *e) {
            std::sscanf(e, "%d,%d,%d", &m.delay, &m.jitter, &m.loss);
            m.on = true;
            LOGR("nightfire: LAN: simulated network: %d ms, jitter %d ms, %d%% lost", m.delay, m.jitter, m.loss);
        }
        return m;
    }();
    return sim;
}
void Out(const sockaddr_in& to, const char* data, int size) {
    const Sim& sim = SimOf();
    if (!sim.on) {
        sendto(g_sock, data, size, 0, (const sockaddr*)&to, sizeof to);
        return;
    }
    static uint32_t seed = 0x5EED;
    auto random = [&] { seed = seed * 1664525u + 1013904223u; return int((seed >> 8) % 1000); };
    if (random() < sim.loss * 10) return;
    std::lock_guard<std::mutex> lock(g_held_lock);
    g_held.push_back({Now() + sim.delay + (sim.jitter ? random() % (sim.jitter + 1) : 0), to, std::string(data, size)});
}
void SendHeld() {
    std::lock_guard<std::mutex> lock(g_held_lock);
    const int64_t now = Now();
    for (auto it = g_held.begin(); it != g_held.end();)  // jitter reorders them, as a network can
        if (it->due <= now) {
            sendto(g_sock, it->data.data(), int(it->data.size()), 0, (const sockaddr*)&it->to, sizeof it->to);
            it = g_held.erase(it);
        } else {
            ++it;
        }
}

void Send(const sockaddr_in& to, uint8_t type, const std::vector<Entry>& entries, uint32_t time) {
    char buf[sizeof(Header) + 40 * sizeof(Entry)];  // (40 entries are more than 1200 bytes)
    Header h{kMagic, type, uint8_t(g_me.load() < 0 ? 0 : g_me.load()), uint8_t(std::min<size_t>(entries.size(), 40)),
             0, time};
    std::memcpy(buf, &h, sizeof h);
    std::memcpy(buf + sizeof h, entries.data(), h.count * sizeof(Entry));
    Out(to, buf, int(sizeof h + h.count * sizeof(Entry)));
}

void SendRaw(const sockaddr_in& to, uint8_t type, const void* body, size_t size, uint8_t count) {
    char buf[1400];
    Header h{kMagic, type, uint8_t(g_me.load() < 0 ? 0 : g_me.load()), count, 0, uint32_t(Now())};
    size = std::min(size, sizeof buf - sizeof h);
    std::memcpy(buf, &h, sizeof h);
    std::memcpy(buf + sizeof h, body, size);
    Out(to, buf, int(sizeof h + size));
}

// events sent until acknowledged (each destination its own), at most kGiveUp
struct Unacked {
    Event e;
    sockaddr_in to;
    int64_t next, until;
};
std::vector<Unacked> g_unacked;  // under g_lock
uint32_t KeyOf(const Event& e) { return uint32_t(e.origin) << 24 | (e.id & 0xFFFFFF); }
bool Same(const sockaddr_in& a, const sockaddr_in& b) { return a.sin_addr.s_addr == b.sin_addr.s_addr && a.sin_port == b.sin_port; }
// a client: its host gone (g_lock held)
void HostLeft(const char* why) {
    g_host_left = true;
    g_me = -1;
    g_my_ready = 0;
    g_lobby_ready = 0;
    g_seats = {};
    g_lobby.clear();
    LOGR("nightfire: LAN: %s: back to the main menu", why);
    nf::ShowNotice("The host left the game", "Returning to the main menu.", 6000);
}
void Reliable(const sockaddr_in& to, const Event& e) {
    SendRaw(to, kEvent, &e, sizeof e, 1);
    g_unacked.push_back({e, to, Now() + kResend, Now() + kGiveUp});
}
void Resend() {
    const int64_t now = Now();
    for (auto it = g_unacked.begin(); it != g_unacked.end();) {
        if (now >= it->until) {
            static int said = 0;
            if (said++ < 10) LOGR("nightfire: LAN: event %08X never acknowledged: given up", KeyOf(it->e));
            it = g_unacked.erase(it);
            continue;
        }
        if (now >= it->next) {
            SendRaw(it->to, kEvent, &it->e, sizeof it->e, 1);
            it->next = now + kResend;
            static int said = 0;
            if (said++ < 10) LOGR("nightfire: LAN: event %08X sent again", KeyOf(it->e));
        }
        ++it;
    }
}

// a name into a match's bot record (kBotRecords, 0x12 bytes each). The record is the bot's settings, not a name:
// byte 4 is its health (0x64 = 100 in a bot set up in the menus), and the name written over them gave a puppet the
// health of its name's fifth letter: one of four letters or fewer ("Open", "Bob") had none, and its puppet was never
// spawned (frozen at its spawn on the other copies). Short names are padded with spaces to five letters.
void PutName(uint32_t rec, const char* name, size_t most = 14) {
    const size_t n = strnlen(name, most);
    std::memcpy(&kernel::G<char>(rec), name, n);
    for (size_t k = n; k < 5; k++) kernel::G<char>(rec + uint32_t(k)) = ' ';
}

size_t ConnectedPlayers();

// the host's AI bots (its bot setup, or the game's count without one), as many as fit after `others` players from
// the network: their score slots follow those players'
std::vector<Named> HostBots(size_t others) {
    std::vector<Named> bots;
    if (!g_bot_cfg_saved) return bots;
    // Reserve a seat even for clients still picking names. Count all local
    // players too, so a guest on the host cannot overflow another PC's six slots.
    const size_t mine = std::max<size_t>(1, g_local_names.size()) + others;
    const size_t people = std::max(g_launching ? g_launch_people : ConnectedPlayers(), mine);
    const size_t want = g_bot_cfg[1], room = nf::slots::BotLimit(int(people));
    for (size_t i = 0; i < std::min(want, room); i++) {
        const uint8_t* rec = g_bot_cfg + 2 + i * 0x12;
        Named n{0, uint8_t(kFirstBot + others + i), rec[0x10], uint8_t(rec[0xF] == 1 ? 1 : 2), {}};
        std::snprintf(n.name, sizeof n.name, "Bot %zu", i + 1);  // (its record is its settings, no name)
        bots.push_back(n);
    }
    return bots;
}

// the host's lobby: its own players, then each client's, then its AI bots in the room left
std::vector<Named> LobbyList() {
    std::vector<Named> all;
    for (Named n : g_local_names) n.peer = 0, all.push_back(n);
    size_t others = 0;
    for (auto& [peer, names] : g_infos)
        if (g_clients.count(peer))
            for (Named n : names) n.peer = uint8_t(peer), all.push_back(n), others++;
    static const int fake_n = [] {
        const char* e = std::getenv("NF_LAN_FAKE");
        return e ? std::atoi(e) : 0;
    }();
    others += size_t(fake_n);
    std::vector<Named> bots = HostBots(others);
    static const int fake = [] {  // NF_LAN_FAKE=N (diagnostic): N made-up players in the lobby, alternate teams
        const char* e = std::getenv("NF_LAN_FAKE");
        return e ? std::atoi(e) : 0;
    }();
    for (int i = 0; i < fake; i++) {
        Named n{uint8_t(200 + i), 0, uint8_t(i % 8), uint8_t(i % 2 ? 2 : 1), {}};
        std::snprintf(n.name, sizeof n.name, "Test %d", i + 1);
        all.push_back(n);
    }
    all.insert(all.end(), bots.begin(), bots.end());
    // Empty seats have no corresponding character in the running match.
    int used = int(others + bots.size()), here = int(g_local_names.size());
    int open = std::max(0, nf::slots::BotLimit(std::max(1, here)) - used);
    for (int i = 0; i < open; i++) {
        Named n{kOpen, uint8_t(kFirstBot + used + i), 0, uint8_t(i % 2 ? 2 : 1), "Open"};
        all.push_back(n);
    }
    return all;
}
// The host also reserves a place for each connected PC still choosing a codename.
// Never put these reservations in the game's player list or spawn them as players.
nf::slots::Seats AssignSlots() {
    std::vector<nf::slots::Key> people{{0, 0}}, bots;
    const auto& names = g_in_match && !g_roster.empty() ? g_roster : g_lobby;
    for (const auto& n : names) {
        if (n.peer == kOpen) continue;
        nf::slots::Key key{n.peer, n.local};
        if (key.bot()) bots.push_back(key);
        else if (n.local < 4) people.push_back(key);
    }
    if (g_host) {
        for (const auto& [peer, _] : g_clients) people.push_back({uint8_t(peer), 0});
    }
    return nf::slots::Assign(g_seats.seats, people, bots);
}

size_t ConnectedPlayers() {
    size_t count = std::max<size_t>(1, g_local_names.size());
    for (const auto& [peer, _] : g_clients) {
        auto names = g_infos.find(peer);
        count += names == g_infos.end() ? 1 : std::max<size_t>(1, names->second.size());
    }
    return count;
}

// Called under g_lock. A connected client still picking a codename also
// blocks Start. Local players, bots and empty seats never need to confirm.
using nf::slots::Readiness;
Readiness HostReadiness() {
    Readiness result;
    for (const auto& [peer, client] : g_clients) {
        const auto it = g_infos.find(peer);
        const auto bits = g_peer_ready.find(peer);
        uint32_t required = 0;
        if (it != g_infos.end())
            for (const Named& player : it->second)
                if (player.local < 4) required |= 1u << player.local;
        result.add_client(required, bits == g_peer_ready.end() ? 0 : bits->second);
    }
    return result;
}

void SendLobby() {
    if (g_launching && Now() - g_launch_at > kLaunchGiveUp) g_launching = false;
    if (!g_launching) g_lobby = LobbyList();
    std::vector<uint8_t> body(kSettingsSize + 4);
    std::memcpy(body.data(), g_settings, kSettingsSize);
    std::memcpy(body.data() + kSettingsSize, &g_starts, 4);
    size_t n = std::min<size_t>(g_lobby.size(), 40);
    body.insert(body.end(), (const uint8_t*)g_lobby.data(), (const uint8_t*)(g_lobby.data() + n));
    // Optional rule tail follows the names, preserving the native settings block and old packet offsets.
    const uint32_t rules = g_movement ? 1u : 0u;
    const auto* rule_bytes = reinterpret_cast<const uint8_t*>(&rules);
    body.insert(body.end(), rule_bytes, rule_bytes + sizeof rules);
    g_seats.seats = AssignSlots();
    ++g_seats.sequence;
    const auto* seats = reinterpret_cast<const uint8_t*>(&g_seats);
    body.insert(body.end(), seats, seats + sizeof g_seats);
    uint64_t ready = 0;
    for (size_t i = 0; i < n && i < 64; i++) {
        const Named& m = g_lobby[i];
        if (m.peer == 0 || m.peer == kOpen || m.local >= 4) continue;
        auto it = g_peer_ready.find(m.peer);
        if (it != g_peer_ready.end() && (it->second >> m.local & 1)) ready |= 1ull << i;
    }
    const uint32_t tag = kReadyTag;
    body.insert(body.end(), (const uint8_t*)&tag, (const uint8_t*)&tag + 4);
    body.insert(body.end(), (const uint8_t*)&ready, (const uint8_t*)&ready + 8);
    for (auto& [id, c] : g_clients) SendRaw(c.addr, kLobby, body.data(), body.size(), uint8_t(n));
}

void Store(const Entry& e) {  // a remote player's state, by the host's clock
    if (e.peer == g_me.load()) return;
    Remote& r = g_remotes[uint16_t(e.peer << 8 | e.local)];
    r.heard = Now();
    if (!e.valid) return;
    auto& s = r.samples;
    if (!s.empty() && int64_t(e.time) <= s.back().time) return;  // old or repeated
    s.push_back({int64_t(e.time), e.body});
    while (s.size() > 32) s.pop_front();
    // how late it came (the host's clock now against when it was taken), and the delay that keeps a state or two ahead
    const float lag = float(Now() + g_offset.load() - int64_t(e.time));
    if (lag > -100 && lag < 2000) {
        r.jitter += (std::abs(lag - r.lag) - r.jitter) / 16;
        r.lag += (lag - r.lag) / 16;
        const float want = std::clamp(r.lag + 3 * r.jitter + 1000.0f / kRate, kDelayMin, kDelayMax);
        r.delay += std::clamp(want - r.delay, -1.5f, 1.5f);  // a little each state: no jump in the drawn time
    }
}

void Receive() {
    char buf[1500];
    sockaddr_in from{};
    int len = sizeof from;
    for (;;) {
        len = sizeof from;
        int n = recvfrom(g_sock, buf, sizeof buf, 0, (sockaddr*)&from, &len);
        if (n < 0) {
            const int e = WSAGetLastError();
            // Windows: an earlier send's "port unreachable" comes back as WSAECONNRESET on the next read; it is not
            // this read's datagram (SIO_UDP_CONNRESET is also off): skipped, not taken as the end of what waits
            if (e == WSAECONNRESET) continue;
            if (e == WSAEMSGSIZE) continue;  // too big for this game's packets: that datagram is gone, what follows is read
            static int said = 0;
            if (e != WSAEWOULDBLOCK && said++ < 5) LOGR("nightfire: LAN: receive error %d", e);
            return;
        }
        // what arrives from outside this PC that is not this game's, logged a few times: a master server's check that
        // is not understood, or something else on the port (what reaches the game at all, when hosting online fails)
        auto stray = [&](const char* why) {
            static int said = 0;
            uint32_t magic = 0;
            std::memcpy(&magic, buf, std::min<size_t>(4, size_t(std::max(n, 0))));
            if (said++ < 12)
                LOGR("nightfire: LAN: %s from %s:%u, %d bytes, starts %08X type %u", why, inet_ntoa(from.sin_addr),
                     unsigned(ntohs(from.sin_port)), n, magic, n > 4 ? unsigned(uint8_t(buf[4])) : 0u);
        };
        if (n < int(sizeof(Header))) {
            stray("a short packet");
            continue;
        }
        Header h;
        std::memcpy(&h, buf, sizeof h);
        // "who hosts?": this protocol's, or the one before's ("NFL1"), which the master server at
        // masterserver.dankelsoft.dk still sends to see whether a listed game is reachable: answered in the same
        // words (the answer's layout is the same), or that master never lists this game
        const bool old_query = h.magic == kOldMagic && h.type == kQuery;
        if (h.magic != kMagic && !old_query) {
            stray("a packet not this game's");
            continue;
        }
        if (h.type == kQuery) {
            if (!g_host) continue;
            ServerInfo info{};
            std::lock_guard<std::mutex> lock(g_lock);
            std::strncpy(info.host, g_server_name.c_str(), sizeof info.host - 1);
            std::strncpy(info.map, g_map_name.c_str(), sizeof info.map - 1);
            info.players = uint8_t(ConnectedPlayers()), info.port = g_port;
            if (old_query) {
                char out[sizeof(Header) + sizeof info];
                Header r{kOldMagic, kServer, 0, 1, 0, uint32_t(Now())};
                std::memcpy(out, &r, sizeof r);
                std::memcpy(out + sizeof r, &info, sizeof info);
                Out(from, out, int(sizeof out));
                static int said = 0;
                if (said++ < 3) LOGR("nightfire: LAN: answered an NFL1 query from %s (a master server checking this game)", inet_ntoa(from.sin_addr));
            } else {
                SendRaw(from, kServer, &info, sizeof info, 1);
                static int said = 0;
                if (said++ < 3 && from.sin_addr.s_addr != htonl(INADDR_LOOPBACK))
                    LOGR("nightfire: LAN: answered a query from %s", inet_ntoa(from.sin_addr));
            }
            continue;
        }
        if (h.type == kBye) {  // leaving on purpose: the host drops a client at once; a client's host is gone
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_host) {
                for (auto& [id, c] : g_clients)
                    if (Same(c.addr, from)) c.heard = -1000000;  // dropped by the loop's timeout, as it drops a silent one
            } else if (Same(from, g_host_addr) && g_was_joined && !g_host_left) {
                HostLeft("the host left");
            }
            continue;
        }
        if (h.type == kFull || h.type == kRemoved) {
            std::lock_guard<std::mutex> lock(g_lock);
            if (!g_host && !g_removed && (g_me < 0 || h.type == kRemoved) && from.sin_addr.s_addr == g_host_addr.sin_addr.s_addr &&
                from.sin_port == g_host_addr.sin_port) {
                g_full = h.type == kFull;
                g_removed = h.type == kRemoved;
                if (g_removed) {
                    nf::ShowNotice("Removed by the host", "Returning to the main menu.", 6000);
                    g_me = -1;
                    g_events_out.clear();
                    g_unacked.clear();
                    g_my_ready = 0;
                    g_lobby_ready = 0;
                    g_seats = {};
                    g_lobby.clear();
                    g_roster.clear();
                    LOGR("nightfire: LAN: removed by the host");
                }
            }
            continue;
        }
        if (h.type == kEvent) {
            if (n < int(sizeof h + sizeof(Event))) continue;
            Event e;
            std::memcpy(&e, buf + sizeof h, sizeof e);
            std::lock_guard<std::mutex> lock(g_lock);
            // only the other end of this session sends events: the host's clients as themselves, and the host to a
            // client (a stray packet or another seat's origin must not hit or kill a player)
            if (g_host) {
                bool known = false;
                for (auto& [id, c] : g_clients) known |= Same(c.addr, from) && id == int(e.origin);
                if (!known) continue;
            } else if (g_removed || g_me.load() < 0 || !Same(from, g_host_addr)) {
                continue;
            }
            uint32_t key = KeyOf(e);
            SendRaw(from, kAck, &key, sizeof key, 1);  // every copy of it: the one acknowledged may be lost
            if (g_events_seen.count(key)) continue;
            g_events_seen[key] = true;
            g_events_order.push_back(key);
            if (g_events_order.size() > 4096) g_events_seen.erase(g_events_order.front()), g_events_order.pop_front();
            if (g_host) g_events_out.push_back(e);  // to the other clients too
            g_events_in.push_back(e);
            continue;
        }
        if (h.type == kAck) {
            if (n < int(sizeof h + 4)) continue;
            uint32_t key;
            std::memcpy(&key, buf + sizeof h, 4);
            std::lock_guard<std::mutex> lock(g_lock);
            g_unacked.erase(std::remove_if(g_unacked.begin(), g_unacked.end(),
                                           [&](const Unacked& u) { return KeyOf(u.e) == key && Same(u.to, from); }),
                            g_unacked.end());
            continue;
        }
        if (h.type == kRoster) {
            if (g_host || n < int(sizeof h + 12 + h.count * sizeof(Named))) continue;
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_removed || g_me < 0 || !Same(from, g_host_addr)) continue;
            std::memcpy(&g_roster_id, buf + sizeof h, 4);
            std::memcpy(g_clock, buf + sizeof h + 4, 8);
            g_roster.assign(h.count, Named{});
            std::memcpy(g_roster.data(), buf + sizeof h + 12, h.count * sizeof(Named));
            for (Named& m : g_roster) m.name[15] = 0;
            g_roster_heard = Now();
            continue;
        }
        if (h.type == kInfo || h.type == kLobby) {
            std::lock_guard<std::mutex> lock(g_lock);
            const char* p = buf + sizeof h;
            size_t head = h.type == kLobby ? kSettingsSize + 4 : 0;
            if (n < int(sizeof h + head + h.count * sizeof(Named))) continue;
            std::vector<Named> names(h.count);
            std::memcpy(names.data(), p + head, h.count * sizeof(Named));
            for (Named& m : names) m.name[15] = 0;
            if (h.type == kInfo && g_host) {
                auto c = g_clients.find(h.peer);
                if (c == g_clients.end() || c->second.addr.sin_port != from.sin_port ||
                    c->second.addr.sin_addr.s_addr != from.sin_addr.s_addr) continue;
                c->second.heard = Now();
                // A delayed Ready datagram must not undo a newer Not ready.
                if (c->second.last_info && int32_t(h.time - c->second.last_info) <= 0) continue;
                c->second.last_info = h.time;
                if (g_infos[h.peer] != names) g_send_now = true;  // relay character changes immediately
                g_infos[h.peer] = names;
                const size_t at = sizeof h + h.count * sizeof(Named);
                uint32_t tail[2] = {0, 0};
                if (size_t(n) >= at + sizeof tail) std::memcpy(tail, buf + at, sizeof tail);
                const uint32_t ready = tail[0] == kReadyTag ? tail[1] & 15u : 0;
                if (g_peer_ready[h.peer] != ready) {
                    g_peer_ready[h.peer] = ready;
                    g_send_now = true;
                    LOGR("nightfire: LAN lobby: client %u ready mask %u", h.peer, ready);
                }
            } else if (h.type == kLobby && !g_host && !g_removed && g_me >= 0) {
                if (from.sin_addr.s_addr != g_host_addr.sin_addr.s_addr || from.sin_port != g_host_addr.sin_port) continue;
                const size_t tail = sizeof h + head + h.count * sizeof(Named);
                uint32_t rules = 0;
                if (size_t(n) >= tail + sizeof rules) std::memcpy(&rules, buf + tail, sizeof rules);
                nf::slots::Snapshot update;
                if (size_t(n) >= tail + sizeof rules + sizeof update) {
                    std::memcpy(&update, buf + tail + sizeof rules, sizeof update);
                    if (update.magic == g_seats.magic) {
                        if (g_seats.sequence && int32_t(update.sequence - g_seats.sequence) <= 0) continue;
                        g_seats = update;
                    }
                }
                g_movement = (rules & 1) != 0;
                {
                    const size_t at = tail + sizeof rules + sizeof(nf::slots::Snapshot);
                    uint32_t tag = 0;
                    if (size_t(n) >= at + 12) std::memcpy(&tag, buf + at, 4);
                    if (tag == kReadyTag) std::memcpy(&g_lobby_ready, buf + at + 4, 8);
                    else g_lobby_ready = 0;
                }
                g_heard_host = Now();
                std::memcpy(g_settings, p, kSettingsSize);
                const uint32_t starts_was = g_starts;
                std::memcpy(&g_starts, p + kSettingsSize, 4);
                if (g_have_settings && g_starts != starts_was) g_lobby_hold = Now() + 45000;
                // A client admitted after waiting for a full lobby may first
                // hear an old start. Wait for its actual place in the live
                // roster before joining that match.
                if (!g_have_settings) g_seen_starts = g_starts;
                g_have_settings = true;
                if (Now() >= g_lobby_hold) g_lobby = names;
                if (!g_seats.sequence) g_seats.seats = AssignSlots();  // previous hosts sent names only
            }
            continue;
        }
        if (n < int(sizeof h + h.count * sizeof(Entry))) continue;
        std::vector<Entry> es(h.count);
        std::memcpy(es.data(), buf + sizeof h, h.count * sizeof(Entry));
        int64_t now = Now();
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_host) {
            int peer = h.peer;
            if (h.type == kHello) {
                bool banned = false;  // a PC the host put out of the match (LanKick): not let in again
                for (const sockaddr_in& b : g_banned) banned |= b.sin_addr.s_addr == from.sin_addr.s_addr && b.sin_port == from.sin_port;
                if (banned) {
                    Header removed{kMagic, kRemoved, 0, 0, 0, uint32_t(now)};
                    Out(from, (const char*)&removed, sizeof removed);
                    continue;
                }
                peer = 0;
                for (auto& [id, c] : g_clients)
                    if (c.addr.sin_addr.s_addr == from.sin_addr.s_addr && c.addr.sin_port == from.sin_port) peer = id;
                if (!peer) {
                    if (ConnectedPlayers() >= nf::slots::kCapacity) {
                        Header full{kMagic, kFull, 0, 0, 0, uint32_t(now)};
                        Out(from, (const char*)&full, sizeof full);
                        continue;
                    }
                    g_send_now = true;
                    peer = 1;
                    while (g_clients.count(peer)) peer++;
                    LOGR("nightfire: LAN: client %d joined (%s:%u)", peer, inet_ntoa(from.sin_addr), ntohs(from.sin_port));
                    g_clients[peer] = {from, now};
                    // a peer id is reused: the events of the client that had it must not make the new one's look repeated
                    for (auto it = g_events_seen.begin(); it != g_events_seen.end();)
                        it = (it->first >> 24) == uint32_t(peer) ? g_events_seen.erase(it) : std::next(it);
                    g_events_order.erase(std::remove_if(g_events_order.begin(), g_events_order.end(),
                                                        [&](uint32_t k) { return (k >> 24) == uint32_t(peer); }),
                                         g_events_order.end());
                } else {
                    g_clients[peer].heard = now;
                }
                Header w{kMagic, kWelcome, uint8_t(peer), 0, 0, uint32_t(now)};
                Out(from, (const char*)&w, sizeof w);
                continue;
            }
            auto c = g_clients.find(peer);
            if (c == g_clients.end() || c->second.addr.sin_port != from.sin_port ||
                c->second.addr.sin_addr.s_addr != from.sin_addr.s_addr) continue;
            c->second.heard = now;
            if (h.type == kPing) {
                Entry e{};
                e.time = uint32_t(now);
                Send(from, kPong, {e}, h.time);
            } else if (h.type == kState) {
                for (Entry e : es) {
                    if (e.local >= 4) continue;  // a client sends its players (0-3), never bots
                    // the client's own time (the host's clock as it keeps it), unless it is far off
                    const int64_t t = int64_t(e.time);
                    e.peer = uint8_t(peer), e.time = uint32_t(t > now + 50 || t < now - 2000 ? now : t);
                    g_latest[uint16_t(e.peer << 8 | e.local)] = e;
                    Store(e);
                }
            }
        } else {
            if (from.sin_addr.s_addr != g_host_addr.sin_addr.s_addr || from.sin_port != g_host_addr.sin_port) continue;
            if (g_removed || g_host_left) continue;
            g_heard_host = now;
            if (h.type == kWelcome && g_me.load() != h.peer) {
                g_me = h.peer;
                g_was_joined = true;
                g_have_settings = false;
                g_lobby_hold = 0;
                g_full = g_removed = false;
                g_offset = int64_t(h.time) - now;
                LOGR("nightfire: LAN: joined the host as client %d", h.peer);
            } else if (h.type == kPong && h.count) {
                int64_t rtt = now - int64_t(h.time), offset = int64_t(es[0].time) - (int64_t(h.time) + rtt / 2);
                g_offset = g_offset.load() + (offset - g_offset.load()) / 8;  // smoothed
                static int n = 0;
                if (++n % 10 == 1) LOGR("nightfire: LAN: round trip %lld ms", (long long)rtt);
            } else if (h.type == kSnap) {
                for (const Entry& e : es) Store(e);
            }
        }
    }
}

void Loop() {
    int64_t next = Now(), last_ping = 0, last_hello = -10000, last_lobby = 0;
    while (!g_quit) {
        Receive();
        SendHeld();
        int64_t now = Now();
        {
            std::lock_guard<std::mutex> lock(g_lock);
            Resend();
        }
        if (now >= next) {
            next += 1000 / kRate;
            if (next < now) next = now;
            std::lock_guard<std::mutex> lock(g_lock);
            std::vector<Entry> mine;
            for (size_t i = 0; i < g_local.size(); i++) {
                Entry e{};
                e.peer = uint8_t(std::max(0, g_me.load())), e.local = g_local[i].first, e.time = uint32_t(now + g_offset);
                e.body = g_local[i].second, e.valid = g_in_match;
                mine.push_back(e);
            }
            if (g_host) {
                for (auto it = g_clients.begin(); it != g_clients.end();) {
                    if (now - it->second.heard > kTimeout) {
                        if (it->second.heard <= -1000000) LOGR("nightfire: LAN: client %d left (it said goodbye)", it->first);
                        else LOGR("nightfire: LAN: client %d left (nothing from it for %lld ms)", it->first, (long long)(now - it->second.heard));
                        for (auto l = g_latest.begin(); l != g_latest.end();)
                            l = (l->first >> 8) == it->first ? g_latest.erase(l) : std::next(l);
                        g_peer_ready.erase(it->first);
                        g_infos.erase(it->first);
                        g_send_now = true;
                        it = g_clients.erase(it);
                    } else {
                        ++it;
                    }
                }
                if (now - last_lobby > 500 || g_send_now.exchange(false)) {
                    last_lobby = now, SendLobby();
                    // A loading stall can last several sends. Never present an old clock as a fresh sample.
                    if (g_in_match && !g_roster.empty() && g_clock_sample >= 0 && now - g_clock_sample < 250) {
                        std::vector<uint8_t> body(12);
                        std::memcpy(body.data(), &g_roster_id, 4);
                        std::memcpy(body.data() + 4, g_clock, 8);
                        size_t k = std::min<size_t>(g_roster.size(), 40);
                        body.insert(body.end(), (const uint8_t*)g_roster.data(), (const uint8_t*)(g_roster.data() + k));
                        for (auto& [id, c] : g_clients) SendRaw(c.addr, kRoster, body.data(), body.size(), uint8_t(k));
                    }
                }
                for (const Event& e : g_events_out)
                    for (auto& [id, c] : g_clients)
                        if (id != e.origin) Reliable(c.addr, e);
                g_events_out.clear();
                std::vector<Entry> all = mine;
                for (auto& [k, e] : g_latest) all.push_back(e);
                for (auto& [id, c] : g_clients) Send(c.addr, kSnap, all, uint32_t(now));
            } else if (g_was_joined && !g_host_left && now - g_heard_host > kHostGone) {
                HostLeft("nothing from the host for 15 s");
            } else if (g_host_left) {
                // gone: nothing sent to it
            } else if (g_me.load() >= 0 && now - g_heard_host > kRejoin) {
                LOGR("nightfire: LAN: nothing from the host for %lld ms: joining again", (long long)(now - g_heard_host));
                g_me = -1;
                g_events_out.clear();  // made under the id this copy had: too old when they would reach the host
                g_unacked.clear();
                g_my_ready = 0;
                g_lobby_ready = 0;
                g_seats = {};
                g_lobby.clear();
            } else if (g_me.load() < 0) {
                if (!g_removed && now - last_hello > 500) last_hello = now, Send(g_host_addr, kHello, {}, uint32_t(now));
            } else {
                Send(g_host_addr, kState, mine, uint32_t(now));
                for (const Event& e : g_events_out) Reliable(g_host_addr, e);
                g_events_out.clear();
                if (now - last_lobby > 500 || g_send_now.exchange(false)) {
                    last_lobby = now;
                    std::vector<uint8_t> info((const uint8_t*)g_local_names.data(),
                                              (const uint8_t*)(g_local_names.data() + g_local_names.size()));
                    const uint32_t tail[2] = {kReadyTag, g_my_ready};
                    info.insert(info.end(), (const uint8_t*)tail, (const uint8_t*)tail + sizeof tail);
                    SendRaw(g_host_addr, kInfo, info.data(), info.size(), uint8_t(g_local_names.size()));
                }
                if (now - last_ping > 500) last_ping = now, Send(g_host_addr, kPing, {}, uint32_t(now));
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    // leaving: a goodbye (kBye), so the others drop this copy now instead of after their timeouts. Sent three times:
    // UDP drops packets, and a client missing the only one would play on in a match whose host is gone for 15 s
    const uint8_t bye = 0;
    for (int i = 0; i < 3; i++) {
        if (i) std::this_thread::sleep_for(std::chrono::milliseconds(25));
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_host)
            for (auto& [id, c] : g_clients) SendRaw(c.addr, kBye, &bye, 1, 0);
        else if (g_me.load() >= 0)
            SendRaw(g_host_addr, kBye, &bye, 1, 0);
    }
}

// a session: hosting (the port) or joining (the host's address); ended by End (the menus: Netplay)
bool Begin(bool host, uint32_t ip, uint16_t port) {
    static bool wsa = [] {
        WSADATA w;
        return WSAStartup(MAKEWORD(2, 2), &w) == 0;
    }();
    (void)wsa;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_remotes.clear(), g_latest.clear(), g_infos.clear(), g_lobby.clear(), g_clients.clear(), g_slot_of.clear();
        g_seats = {};
        g_full = g_removed = false;
        g_host_left = false, g_was_joined = false, g_left_handled = false;
        g_host_pause_at = g_host_play_since = 0;
        g_banned.clear();
        g_local_names.clear();
        g_my_ready = 0;
        g_lobby_ready = 0;
        g_peer_ready.clear();
        g_lobby_hint.clear();
        g_in_match = false;
        g_have_settings = false, g_starts = 0, g_heard_host = Now();
        g_roster.clear(), g_roster_applied.clear(), g_roster_pending = false, g_idle_since = g_clock_sample = -1;
        g_roster_heard = -100000, g_late_start = false, g_joined_id = ~0u, g_lobby_hold = 0;
        g_events_in.clear(), g_events_out.clear(), g_events_seen.clear(), g_events_order.clear(), g_unacked.clear();
        g_event_id = uint32_t(Now()) & 0xFFFFFF;  // a new copy's events do not start where the last one's did
        char name[64] = {};
#ifdef _WIN32
        DWORD n = sizeof name;
        if (!GetComputerNameA(name, &n)) std::strcpy(name, "NightFire");
#else
        if (gethostname(name, sizeof name - 1) != 0 || !name[0]) std::strcpy(name, "NightFire");
#endif
        g_server_name = name;
    }
    g_host = host, g_me = host ? 0 : -1;
    g_shared_lobby = g_editing_match = g_setup_focused = false;
    g_bot_cfg_saved = g_launching = g_match_built = false;
    g_ready = false;
    g_bind_failed = false;
    { std::lock_guard<std::mutex> lock(g_lock); g_port = port; }
    g_host_addr = {};
    g_host_addr.sin_family = AF_INET;
    g_host_addr.sin_port = htons(port);
    g_host_addr.sin_addr.s_addr = ip;
    g_quit = false;
    g_on = true;
    g_thread = std::thread([port] {
        // the port is retried a while: the game relaunches itself (the copy before still has it as it hands over)
        SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in me{};
        me.sin_family = AF_INET;
        me.sin_addr.s_addr = htonl(app::LocalTest() ? INADDR_LOOPBACK : INADDR_ANY);
        me.sin_port = htons(g_host ? port : 0);
        for (int i = 0; bind(sock, (sockaddr*)&me, sizeof me) != 0; i++) {
            if (i == 60 || g_quit) {
                LOGR("nightfire: LAN: UDP port %u could not be opened (%d)", port, WSAGetLastError());
                g_bind_failed = true;
                if (app::LocalTest()) app::Quit();
                closesocket(sock);
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
        u_long nb = 1;
        ioctlsocket(sock, FIONBIO, &nb);
#ifdef _WIN32
        // no WSAECONNRESET on reads for a "port unreachable" an earlier send got back (a client gone, a search)
        {
            constexpr DWORD kUdpConnReset = 0x9800000C;  // SIO_UDP_CONNRESET (mstcpip.h)
            BOOL report = FALSE;
            DWORD bytes = 0;
            WSAIoctl(sock, kUdpConnReset, &report, sizeof report, nullptr, 0, &bytes, nullptr, nullptr);
        }
#endif
        g_sock = sock;
        g_ready = true;
        LOGR("nightfire: LAN: UDP %u open on every address of this PC (%s)", port, g_host ? "hosting" : "joining");
        char addr[32] = {};
        inet_ntop(AF_INET, &g_host_addr.sin_addr, addr, sizeof addr);
        if (g_host) LOGR("nightfire: LAN: hosting on UDP port %u", port);
        else LOGR("nightfire: LAN: joining %s:%u", addr, port);
        Loop();
        g_sock = INVALID_SOCKET;
        closesocket(sock);
    });
    return true;
}

void ClearPending();  // (below, with the combat code)
void End() {
    if (!g_on) return;
    g_quit = true;
    if (g_thread.joinable()) g_thread.join();
    g_on = false, g_host = false, g_me = -1;
    g_ready = false;
    {  // nothing of the match is kept: its objects are gone and its players are no more
        std::lock_guard<std::mutex> lock(g_lock);
        g_in_match = g_match_built = false;
        g_slot_of.clear(), g_remotes.clear(), g_latest.clear(), g_past.clear();
        g_roster.clear(), g_roster_applied.clear();
        g_events_in.clear(), g_events_out.clear(), g_unacked.clear();
        ClearPending();
    }
    LOGR("nightfire: LAN: session ended");
}

// NF_LAN=host or NF_LAN=<address> at the start (diagnostics; the menus' Netplay otherwise)
void Start() {
    static bool started = false;
    if (started) return;
    started = true;
    const char* e = std::getenv("NF_LAN");
    if (!e || !*e) return;
    uint16_t port = uint16_t(nf::game_port);
    if (const char* p = std::getenv("NF_LAN_PORT"); p && *p) port = uint16_t(std::atoi(p));
    bool host = std::strcmp(e, "host") == 0;
    uint32_t ip = 0;
    if (!host && inet_pton(AF_INET, e, &ip) != 1) {
        LOGR("nightfire: LAN: '%s' is not an address", e);
        return;
    }
    Begin(host, ip, port);
}

// ---- the search: hosts on this network (a broadcast to the port, and this PC), from the Netplay page --------------
struct Server {
    ServerInfo info;
    uint32_t ip;
    int64_t heard;
};
std::vector<Server> g_servers;
std::mutex g_servers_lock;              // g_servers: the game's thread searches, the Multiplayer page (UI) reads
std::atomic<bool> g_searching{false};

void Search() {
    static SOCKET s = INVALID_SOCKET;
    static int64_t last = -10000;
    if (!g_searching) {
        if (s != INVALID_SOCKET) closesocket(s), s = INVALID_SOCKET;
        return;
    }
    if (s == INVALID_SOCKET) {
        WSADATA w;
        WSAStartup(MAKEWORD(2, 2), &w);
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        int yes = 1;  // Windows' BOOL
        setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&yes, sizeof yes);
        sockaddr_in me{};
        me.sin_family = AF_INET;
        bind(s, (sockaddr*)&me, sizeof me);
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        { std::lock_guard<std::mutex> servers(g_servers_lock); g_servers.clear(); }
        last = -10000;
    }
    int64_t now = Now();
    if (now - last > 1000) {
        last = now;
        Header h{kMagic, kQuery, 0, 0, 0, uint32_t(now)};
        sockaddr_in to{};
        to.sin_family = AF_INET;
        for (const uint16_t port : {uint16_t(nf::game_port), kOtherPort}) {
            to.sin_port = htons(port);
            for (uint32_t ip : {htonl(INADDR_BROADCAST), htonl(INADDR_LOOPBACK)}) {
                to.sin_addr.s_addr = ip;
                sendto(s, (const char*)&h, sizeof h, 0, (const sockaddr*)&to, sizeof to);
            }
            if (nf::game_port == kOtherPort) break;
        }
    }
    char buf[256];
    sockaddr_in from{};
    int len = sizeof from;
    std::lock_guard<std::mutex> servers(g_servers_lock);
    for (int n; (n = recvfrom(s, buf, sizeof buf, 0, (sockaddr*)&from, &len)) >= int(sizeof(Header) + sizeof(ServerInfo));) {
        Header h;
        std::memcpy(&h, buf, sizeof h);
        if (h.magic != kMagic || h.type != kServer) continue;
        Server sv{};
        std::memcpy(&sv.info, buf + sizeof h, sizeof sv.info);
        sv.info.host[23] = sv.info.map[23] = 0;
        // this PC's own answer comes from the loopback and its network address: one entry, by port and name
        sv.ip = from.sin_addr.s_addr, sv.heard = now;
        bool known = false;
        for (Server& o : g_servers)
            if (o.info.port == sv.info.port && !std::strcmp(o.info.host, sv.info.host)) o.info = sv.info, o.heard = now, known = true;
        if (!known) {
            g_servers.push_back(sv);
            char a[32] = {};
            inet_ntop(AF_INET, &from.sin_addr, a, sizeof a);
            LOGR("nightfire: LAN: found %s at %s:%u (%s, %u players)", sv.info.host, a, sv.info.port, sv.info.map,
                 sv.info.players);
        }
    }
    g_servers.erase(std::remove_if(g_servers.begin(), g_servers.end(), [&](const Server& o) { return now - o.heard > 3500; }),
                    g_servers.end());
}

// a remote player's place at a time (the host's clock): between the samples around it
bool Interpolate(const std::deque<Sample>& s, int64_t t, Body& out) {
    if (s.empty()) return false;
    if (t <= s.front().time) return out = s.front().body, true;
    for (size_t i = 1; i < s.size(); i++) {
        if (s[i].time < t) continue;
        const Sample &a = s[i - 1], &b = s[i];
        float f = float(t - a.time) / float(std::max<int64_t>(1, b.time - a.time));
        for (int k = 0; k < 3; k++) out.pos[k] = a.body.pos[k] + (b.body.pos[k] - a.body.pos[k]) * f;
        float d = std::remainder(b.body.yaw - a.body.yaw, 6.2831853f);
        out.yaw = a.body.yaw + d * f;
        out.pitch = a.body.pitch + (b.body.pitch - a.body.pitch) * f;
        out.crouch = a.body.crouch + (b.body.crouch - a.body.crouch) * f;
        out.posture = b.body.posture;
        return true;
    }
    // past the newest: predicted from the last three states (velocity and its change, so a turn or a stop is followed
    // as it began), the velocity eased to nothing by kExtrapolate (a guess that runs on is worse than a pause), the
    // turn carried at its rate too; a state that is far off the curve (a teleport, a respawn) is not extrapolated
    const Sample& b = s.back();
    out = b.body;
    if (s.size() < 2) return true;
    const Sample& a = s[s.size() - 2];
    const float dt = float(std::max<int64_t>(1, b.time - a.time)) / 1000.0f;  // seconds between the last two
    const float ahead = float(std::min<int64_t>(t - b.time, kExtrapolate)) / 1000.0f;
    float v[3], acc[3] = {};
    for (int k = 0; k < 3; k++) v[k] = (b.body.pos[k] - a.body.pos[k]) / dt;
    if (s.size() >= 3) {
        const Sample& c = s[s.size() - 3];
        const float dt0 = float(std::max<int64_t>(1, a.time - c.time)) / 1000.0f;
        for (int k = 0; k < 3; k++) {
            const float v0 = (a.body.pos[k] - c.body.pos[k]) / dt0;
            acc[k] = std::clamp((v[k] - v0) / (0.5f * (dt + dt0)), -8.0f, 8.0f);  // m/s2, capped
        }
    }
    // the place carried on: v*t + a*t^2/2 (a clean turn or a stop is followed; measured against a circle and a stop, 15 cm
    // ahead: 0.007 m, against 0.04 m for a straight line; with noise on the positions it does worse, so it is the
    // game's own exact positions, late, that this works on)
    for (int k = 0; k < 3; k++) out.pos[k] += v[k] * ahead + 0.5f * acc[k] * ahead * ahead;
    // the turn: its rate from the last two, carried over the same time
    const float dyaw = std::remainder(b.body.yaw - a.body.yaw, 6.2831853f) / dt;
    out.yaw = b.body.yaw + dyaw * ahead;
    return true;
}

// a remote player's place drawn now: at its own delay, a correction eased in (the real state after a guess past the
// newest: the jump spread over a few frames); a respawn or a teleport (3 m and more) at once
bool Place(Remote& r, Body& out) {
    static const int fixed = [] { const char* e = std::getenv("NF_LAN_DELAY"); return e && *e ? std::atoi(e) : 0; }();
    if (fixed) r.delay = float(fixed);  // NF_LAN_DELAY=ms (diagnostic): one delay for all, as before 1.5.14 (100)
    const int64_t t = Now() + g_offset.load() - int64_t(r.delay);
    if (!Interpolate(r.samples, t, out)) return false;
    // NF_LAN_TRACE=1: every 5 s, the share of frames drawn past the newest state (guessed: the stutter) and the lag
    static const bool trace = [] { const char* e = std::getenv("NF_LAN_TRACE"); return e && *e == '1'; }();
    r.frames++, r.guessed += t > r.samples.back().time;
    if (trace && Now() >= r.traced + 5000) {
        r.traced = Now();
        LOGR("nightfire: LAN: remote drawn %.0f ms behind (lag %.0f, jitter %.0f), %d of %d frames past the newest; "
             "crouch %.2f, pitch %.2f, posture %02X", r.delay, r.lag, r.jitter, r.guessed, r.frames, out.crouch, out.pitch,
             out.posture);
        r.frames = r.guessed = 0;
    }
    if (r.drawn) {
        float jump[3], size = 0;
        for (int k = 0; k < 3; k++) {
            jump[k] = out.pos[k] - (r.last[k] + (r.last[k] - r.prev[k]));  // against carrying on as it went
            size += jump[k] * jump[k];
        }
        if (size > 9) {
            for (float& e : r.err) e = 0;
        } else if (size > 0.0025f) {  // 5 cm: more than its own speeding up or slowing down in a frame
            for (int k = 0; k < 3; k++) r.err[k] -= jump[k];
        }
    }
    for (int k = 0; k < 3; k++) {
        r.prev[k] = r.drawn ? r.last[k] : out.pos[k];
        r.last[k] = out.pos[k];
        r.err[k] *= 0.85f;
        out.pos[k] += r.err[k];
    }
    r.drawn = true;
    return true;
}

void TestFrame();  // below
void Unlocks();
void Queue(Event e);
bool g_replaying = false;  // a remote shot being fired from its puppet (0x211F0 lets it)
void Inject(X86Context& ctx, uint32_t obj);
void HitBot(X86Context& ctx, uint32_t obj);
void CollectHits(X86Context& ctx, uint32_t obj);
struct NetHitter {
    int slot = -1;
    int64_t when = -100000;
};
NetHitter g_net_hitter[16];  // the host's bots: who from the network hit each last (0xA1FC0 credits no one for it)
void ApplyEvents(X86Context& ctx);
void WatchDeaths();
// a puppet's posture: standing, walking, running, sprinting by its speed (m/s); ours asked, the AI's refused
std::atomic<bool> g_own_posture{false};
int Posture(float speed) { return speed < 0.4f ? 0x0A : speed < 2.2f ? 0x08 : speed < 3.4f ? 0x1E : 0x1F; }
// a match being played (0xA25F0 started one; the bot think ran lately)
std::atomic<int64_t> g_match_seen{-100000};
bool MatchOn() { return Now() - g_match_seen.load() < 1000; }

// a player's name as shown: as sent, numbered if an earlier player in the lobby has the same ("Julie", "Julie 2")
std::string ShownName(const Named& m, size_t place) {
    std::string n(m.name, strnlen(m.name, 15));
    int same = 0;
    for (size_t i = 0; i < place && i < g_lobby.size(); i++)
        same += std::string(g_lobby[i].name, strnlen(g_lobby[i].name, 15)) == n ? 1 : 0;
    if (same) n = n.substr(0, 12) + " " + std::to_string(same + 1);
    return n;
}

// this PC's player name in multiplayer: the codename chosen (each codename loaded becomes it), or a name typed on the
// Multiplayer page (kept until another codename is chosen), kept in multiplayer_name.txt beside the game (its second
// line "typed" for a typed one); else settings.toml's player_name, else the Windows user's name
std::mutex g_name_lock;
std::string g_mp_name;  // empty: not read yet
bool g_name_typed = false;
std::string DefaultName() {
    std::string n;
    if (FILE* f = std::fopen("settings.toml", "r")) {
        char line[256];
        while (std::fgets(line, sizeof line, f)) {
            std::string l = line;
            if (l.rfind("player_name", 0) != 0) continue;
            size_t a = l.find('"'), b = l.rfind('"');
            if (a != std::string::npos && b > a) n = l.substr(a + 1, b - a - 1);
        }
        std::fclose(f);
    }
    if (n.empty()) {
#ifdef _WIN32
        char user[64] = {};
        DWORD size = sizeof user;
        if (GetUserNameA(user, &size)) n = user;
#else
        if (const char* user = std::getenv("USER"); user && *user) n = user;
#endif
    }
    if (n.empty()) n = "Bond";
    return n.substr(0, 15);
}
std::string CleanName(std::string n) {
    std::string out;
    for (char c : n)
        if (c >= 0x20 && c < 0x7F) out += c;
    while (!out.empty() && out.back() == ' ') out.pop_back();
    while (!out.empty() && out.front() == ' ') out.erase(out.begin());
    return out.substr(0, 15);
}
void ReadName() {  // g_name_lock held
    if (!g_mp_name.empty()) return;
    if (FILE* f = std::fopen("multiplayer_name.txt", "r")) {
        char line[64] = {};
        if (std::fgets(line, sizeof line, f)) g_mp_name = CleanName(line);
        char second[64] = {};
        g_name_typed = !g_mp_name.empty() && std::fgets(second, sizeof second, f) && std::strncmp(second, "typed", 5) == 0;
        std::fclose(f);
    }
    if (g_mp_name.empty()) g_mp_name = DefaultName();
}
std::string PlayerName() {
    std::lock_guard<std::mutex> lock(g_name_lock);
    ReadName();
    return g_mp_name;
}
void SaveName(const std::string& n, bool typed) {
    {
        std::lock_guard<std::mutex> lock(g_name_lock);
        ReadName();
        if (n.empty() || (n == g_mp_name && typed == g_name_typed)) return;
        g_mp_name = n, g_name_typed = typed;
    }
    if (FILE* f = std::fopen("multiplayer_name.txt", "w")) std::fputs((n + (typed ? "\ntyped\n" : "\n")).c_str(), f), std::fclose(f);
    LOGR("nightfire: multiplayer name: %s%s", n.c_str(), typed ? " (typed)" : " (the codename)");
}
// a codename chosen (loaded): it becomes the multiplayer name. The one loaded first (the game starting) does not
// replace a name typed since; a change of codename does
void NoteCodename() {
    static std::string seen;
    if (R32(kCodenameLoaded) < 2) return;
    const std::string c = CleanName(std::string(&kernel::G<char>(kCodename), strnlen(&kernel::G<char>(kCodename), 15)));
    if (c.empty() || c == seen) return;
    const bool first = seen.empty();
    seen = c;
    if (first) {
        std::lock_guard<std::mutex> lock(g_name_lock);
        ReadName();
        if (g_name_typed) return;
    }
    SaveName(c, false);
}
// the characters' names (the list 0x17C8E0: 24 bytes an entry, +4 its label's handle for GetText 0x6D460, +0xC its
// character), read on the game's thread
std::vector<std::string> g_character_names;
void ReadCharacterNames(X86Context& ctx) {
    if (!g_character_names.empty()) return;
    std::vector<std::string> names(nf::kCharacterCount);
    const uint32_t eax = ctx.eax;
    for (uint32_t i = 0; i < nf::kCharacterCount; i++) {
        const uint32_t e = 0x17C8E0 + i * 24, handle = R32(e + 4), c = R32(e + 0xC);
        if (!handle || handle == ~0u || c >= names.size()) continue;
        const uint32_t t = kernel::CallGuest(ctx, 0x6D460, {handle, 0});
        std::string n;
        for (uint32_t k = 0; t && k < 40 && mem::IsCommitted(t + k); k++) {
            const char ch = kernel::G<char>(t + k);
            if (!ch) break;
            n += ch;
        }
        names[c] = n;
    }
    ctx.eax = eax;
    if (std::count_if(names.begin(), names.end(), [](const std::string& n) { return !n.empty(); }) < 20) return;  // not yet
    std::lock_guard<std::mutex> lock(g_lock);
    g_character_names = names;
}
size_t Place(const Named& m) {
    for (size_t i = 0; i < g_lobby.size(); i++)
        if (g_lobby[i].peer == m.peer && g_lobby[i].local == m.local) return i;
    return 0;
}

// the lobby's players from other copies, in its order (the host's list; before it came, those heard from)
std::vector<Named> Remotes() {
    std::vector<Named> out;
    for (const Named& m : g_lobby)
        if (m.peer != g_me.load()) out.push_back(m);
    if (g_lobby.empty())
        for (auto& [k, r] : g_remotes)
            if (Now() - r.heard < 2000) out.push_back(Named{uint8_t(k >> 8), uint8_t(k & 0xFF), 0, 1, "Player"});
    return out;
}

// a human's team (the join record's: 1 the first) as a bot record's (1 the first, 0 the second: 0x897E2)
uint8_t BotTeam(uint8_t team) { return team == 1 ? 1 : 0; }

int PuppetKey(int slot) {  // the remote driving bot slot, else -1
    for (auto& [k, s] : g_slot_of)
        if (s == slot) return k;
    return -1;
}

std::vector<Named> RosterOthers() {  // the running match's players but this copy's, in its order
    std::vector<Named> out;
    for (const Named& m : g_roster)
        if (m.peer != g_me.load()) out.push_back(m);
    return out;
}

void SlotName(int slot, const Named& m) {  // a score slot's name (its puppet's player)
    char* name = &kernel::G<char>(kSlots + uint32_t(slot) * kSlotSize);
    std::memset(name, 0, 16);
    std::memcpy(name, m.name, strnlen(m.name, 15));
}

// each frame (g_lock held): in a match, the host gives a player who joined it an AI bot's place and the clients move
// their puppet of that bot to the new player
void RosterFrame(bool in_match) {
    if (!in_match) {
        // MatchOn expires during a long first frame (e.g. compiling shaders). Wait for
        // sustained inactivity after the game resumes before discarding the roster.
        if (g_host && g_clock_sample >= 0) {
            if (g_idle_since < 0) g_idle_since = Now();
            if (Now() - g_idle_since >= 500) {
                g_roster.clear();
                g_clock_sample = -1;
            }
        }
        return;
    }
    g_idle_since = -1;
    auto key = [](const Named& m) { return uint16_t(m.peer << 8 | m.local); };
    if (g_host) {
        if (g_roster.empty()) return;
        if (!g_in_match || g_clock_sample < 0) g_send_now = true;
        g_clock[0] = GetF(kPlayed), g_clock[1] = GetF(kLimit), g_clock_sample = Now();
        // a player who left (its copy gone): its slot an AI bot again, the host's (its AI runs, its state sent as the
        // host's bot's: the clients move their puppet of it to that, as for a join)
        for (Named& m : g_roster) {
            if (m.peer == 0 || m.peer == kOpen || g_clients.count(m.peer)) continue;
            auto it = g_slot_of.find(key(m));
            if (it == g_slot_of.end()) continue;
            int slot = it->second;
            g_slot_of.erase(it);
            g_remotes.erase(key(m));
            LOGR("nightfire: LAN: client %d's player %d left the match: an AI bot takes slot %d", m.peer, m.local + 1, slot);
            Named bot{0, uint8_t(slot), m.character, m.team, {}};
            std::snprintf(bot.name, sizeof bot.name, "Bot %d", slot - kFirstBot + 1);
            m = bot;
            SlotName(slot, m);
            g_send_now = true;
        }
        for (auto& [peer, names] : g_infos) {
            if (!g_clients.count(peer)) continue;
            for (const Named& n : names) {
                Named r = n;
                r.peer = uint8_t(peer);
                uint16_t k = key(r);
                if (std::any_of(g_roster.begin(), g_roster.end(), [&](const Named& m) { return key(m) == k; })) continue;
                int j = -1;
                for (int pass = 0; pass < 2 && j < 0; pass++)  // an open place, else an AI bot's
                    for (size_t i = 0; i < g_roster.size() && j < 0; i++)
                        if (g_roster[i].peer == (pass ? 0 : kOpen) && g_roster[i].local >= kFirstBot &&
                            g_roster[i].local < 10 && SlotObject(g_roster[i].local))
                            j = int(i);
                static std::map<uint16_t, bool> said_full;
                if (j < 0) {
                    if (!said_full[k])
                        said_full[k] = true,
                        LOGR("nightfire: LAN: client %d's player %d waits for the next match (no AI bot to replace)",
                             peer, n.local + 1);
                    continue;
                }
                int slot = g_roster[j].local;
                bool was_open = g_roster[j].peer == kOpen;
                g_slot_of.erase(key(g_roster[j]));  // an open place's
                r.character = g_roster[j].character, r.team = g_roster[j].team;
                g_roster[j] = r;
                g_slot_of[k] = slot;
                g_remotes[k].samples.clear();
                SlotName(slot, r);
                g_send_now = true;
                LOGR("nightfire: LAN: client %d's player %d joins the match running, in slot %d (%s)", peer,
                     n.local + 1, slot, was_open ? "an open place" : "an AI bot's");
            }
        }
        return;
    }
    if (Now() - g_roster_heard > 1500 || g_roster_id != g_joined_id) return;
    // The host's clock at the last roster update, advanced to the current frame.
    const float played = g_clock[0] + float(Now() - g_roster_heard) / 1000.0f;
    const float drift = std::fabs(GetF(kPlayed) - played);
    if (app::LocalTest()) {
        static int64_t checked = -5000;
        if (played > 2 && Now() - checked >= 5000) {
            checked = Now();
            LOGR("nightfire: LAN test: clock difference %.0f ms at %.1f s", drift * 1000, played);
        }
    }
    if (drift > (app::LocalTest() ? 0.1f : 1.0f) || GetF(kLimit) != g_clock[1]) {
        static bool said = false;
        if (!said) said = true, LOGR("nightfire: LAN: the match's clock set to the host's (%.0f of %.0f s)", played, g_clock[1]);
        SetF(kPlayed, played), SetF(kLimit, g_clock[1]);
    }
    // the lists can differ in length (a seat made or dropped since the match's start): the places both have are moved
    // and the host's is taken as the one this copy follows from here, as a return here would leave it as it was for good
    const size_t common = std::min(g_roster.size(), g_roster_applied.size());
    for (size_t i = 0; i < common; i++) {
        uint16_t was = key(g_roster_applied[i]), now = key(g_roster[i]);
        if (was == now || g_roster[i].peer == g_me.load() || g_slot_of.count(now)) continue;
        auto it = g_slot_of.find(was);
        if (it == g_slot_of.end()) continue;
        int slot = it->second;
        g_slot_of.erase(it);
        g_slot_of[now] = slot;
        SlotName(slot, g_roster[i]);
        if ((now >> 8) == 0 && (now & 0xFF) >= kFirstBot && (was >> 8) != kOpen)
            LOGR("nightfire: LAN: client %d's player %d left the match: the host's AI bot in slot %d", was >> 8,
                 (was & 0xFF) + 1, slot);
        else
            LOGR("nightfire: LAN: client %d's player %d joined the match, in slot %d", now >> 8, (now & 0xFF) + 1, slot);
    }
    g_roster_applied = g_roster;
}
}  // namespace

namespace {
void LobbyFrame(X86Context& ctx);
}

namespace nf {
void NetSearch(bool on) { g_searching = on; }
std::vector<LanServer> NetServers() {
    std::vector<LanServer> out;
    std::lock_guard<std::mutex> servers(g_servers_lock);
    for (const Server& sv : g_servers) {
        std::string label = sv.info.host;  // "PC - map, 2 players": the map once chosen, the players once joined
        if (sv.info.map[0] && std::strcmp(sv.info.map, "?")) label += std::string(" - ") + sv.info.map;
        if (sv.info.players)
            label += (sv.info.map[0] && std::strcmp(sv.info.map, "?") ? ", " : " - ") + std::to_string(sv.info.players) +
                     (sv.info.players == 1 ? " player" : " players");
        out.push_back({label, sv.ip, sv.info.port, sv.info.pad == 1});  // pad 1: a co-op lobby's answer
    }
    return out;
}
// Online list (Settings::publish_server): while a host runs with it on, the master server is told every 30 s that this
// PC's game is open (its port, map and players; the master asks the game itself, so only a reachable game is listed),
// and told to remove it when the host stops. On a background thread: a request can take up to 8 s.
namespace {
struct Publishing {
    std::atomic<bool> on{true};
    std::mutex lock;
    std::string status = "Waiting for the UDP socket";
};
std::shared_ptr<Publishing> g_publishing;  // accessed under g_lock
void StopPublishing() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_publishing) g_publishing->on = false;
    g_publishing.reset();
}
void StartPublishing(uint16_t port) {
    if (app::Get().master_url.empty() || app::LocalTest()) return;
    auto session = std::make_shared<Publishing>();
    { std::lock_guard<std::mutex> lock(g_lock); g_publishing = session; }
    const std::string base = app::Get().master_url;
    const std::string args = "&game=nightfire&port=" + std::to_string(port);
    std::thread([session, base, args, port] {
        std::string body;
        int64_t next = 0;
        bool sent = false;
        while (session->on.load()) {
            if (g_ready && Now() >= next) {
                next = Now() + 30000;
                sent = true;
                body.clear();
                const bool ok = http::Get(base + "?a=announce" + args + "&max=" + std::to_string(nf::slots::kCapacity) + "&v=1.5.14", &body);
                // The API also uses HTTP 200 for a failed UDP probe. Only listed=true confirms reachability.
                const auto field = body.find("\"listed\"");
                const auto colon = field == std::string::npos ? field : body.find(':', field + 8);
                const auto value = colon == std::string::npos ? colon : body.find_first_not_of(" \r\n\t", colon + 1);
                std::string result;
                if (!ok) result = "Master server request failed";
                else if (value != std::string::npos && body.compare(value, 4, "true") == 0) result = "Listed on the master server";
                else if (body.find("no answer from") != std::string::npos)
                    result = "Not listed. The master got no UDP reply on port " + std::to_string(port) + ".";
                else result = "Listing unconfirmed. Check the master server configuration.";
                LOGR("nightfire: online list: %s (UDP %u)", result.c_str(), port);
                std::lock_guard<std::mutex> lock(session->lock);
                session->status = result;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
        if (sent) http::Get(base + "?a=remove" + args, &body);
    }).detach();
}
}  // namespace

std::string ListingStatus() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_publishing) return "Direct connections only";
    std::lock_guard<std::mutex> status(g_publishing->lock);
    return g_publishing->status;
}
void NetHost(bool publish) {
    NetStop();
    Begin(true, 0, uint16_t(game_port));
    if (publish) StartPublishing(uint16_t(game_port));
}
void NetJoin(uint32_t ip, uint16_t port) {
    NetStop();
    Begin(false, ip, port);
}
void NetStop() {
    StopPublishing();
    End();
}
bool NetOn() { return g_on; }
bool NetGuest() { return g_on && !g_host; }
bool NetMovement(bool& enabled) {
    if (!NetGuest()) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    enabled = g_have_settings && g_movement;
    return true;
}

// a character driven from the network (its weapon is not the game's to fire: src/game/aim.cpp skips its update)
// a puppet's crouch (metres its body is lowered by in the pose, src/game/foot_ik.cpp), 0 for anyone else
float LanCrouch(uint32_t obj) {  // (no lock: the pose can be made while the think's hook holds it)
    if (!g_on) return 0;
    auto it = g_looks.find(obj);
    return it == g_looks.end() || Now() - it->second.when > 200 ? 0 : it->second.crouch;  // a puppet this moment
}

bool LanPuppet(uint32_t obj) {
    if (!g_on) return false;
    int slot = SlotOf(obj);
    if (slot < kFirstBot) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    return PuppetKey(slot) >= 0;
}

// each frame, after 0xDE720 read the controls (src/game/controls.cpp): this copy's players' state for the network
void HostLeftFrame(X86Context& ctx);
void LanFrame(X86Context& ctx) {
    HostLeftFrame(ctx);
    Start();
    NoteCodename();
    if (nf::MenuUp()) ReadCharacterNames(ctx);
    if (g_on) {
        static int last_rule = -1;
        const int rule = nf::TightMovement() ? 1 : 0;
        if (last_rule != rule) {
            last_rule = rule;
            LOGR("nightfire: LAN movement: host rule %s (%s)", rule ? "tighter" : "original", g_host ? "host" : "client");
        }
    }
    Search();
    CoopLobbyFrame(ctx);
    NetplayPageFrame(ctx);
    LobbyFrame(ctx);
    if (g_on) ApplyEvents(ctx), WatchDeaths(), TestFrame();
    Unlocks();
    if (g_on && g_host && !g_editing_match) {  // the map's name for searches (the maps' table 0x17C6A0: 0x18 each, +4 its text, +0xC its id)
        static uint32_t shown = ~0u;
        uint32_t map = R32(0x260040);
        if (map != shown) {
            shown = map;
            std::string name = "?";
            for (uint32_t i = 0; i < 8; i++)
                if (R32(0x17C6A0 + i * 0x18 + 0xC) == map) {
                    uint32_t eax = ctx.eax, text = kernel::CallGuest(ctx, 0x6D460, {R32(0x17C6A0 + i * 0x18 + 4), 0});
                    ctx.eax = eax;
                    if (text) name.assign(&kernel::G<char>(text), strnlen(&kernel::G<char>(text), 23));
                }
            std::lock_guard<std::mutex> lock(g_lock);
            g_map_name = name;
        }
    }
    if (!g_on) return;
    uint32_t humans = std::min<uint32_t>(R32(kHumans), 4);
    std::vector<std::pair<uint8_t, Body>> local;
    bool in_match = MatchOn();
    auto body = [](uint32_t obj, bool player = false) {
        Body b;
        if (!Mapped(obj, 0x100)) return b;
        for (int k = 0; k < 3; k++) b.pos[k] = GetF(obj + kPos + k * 4);
        b.yaw = GetF(obj + kYaw);
        if (uint32_t actor = ActorOf(obj); !player && actor) b.posture = kernel::G<uint16_t>(actor + kBotPosture);
        if (uint32_t actor = ActorOf(obj); player && actor) {
            b.pitch = std::clamp(GetF(actor + kViewPitch), -1.0f, 1.0f);
            b.crouch = std::clamp(GetF(actor + kEyeDrop), 0.0f, 0.6f);
            if (!std::isfinite(b.pitch)) b.pitch = 0;
            if (!std::isfinite(b.crouch)) b.crouch = 0;
        }
        return b;
    };
    for (uint32_t i = 0; in_match && i < humans; i++) {
        uint32_t obj = SlotObject(int(i));
        if (!obj || !Mapped(obj, 0x100)) break;
        local.push_back({uint8_t(i), body(obj, true)});
    }
    in_match = !local.empty();
    if (in_match && g_host)  // the host's AI bots: the clients' puppets
        for (int sl = kFirstBot; sl < 10; sl++)
            if (uint32_t obj = SlotObject(sl); obj && !LanPuppet(obj)) local.push_back({uint8_t(sl), body(obj)});
    static const bool trace = [] {
        const char* e = std::getenv("NF_LAN_TRACE");
        return e && *e == '1';
    }();
    static int64_t traced = 0;
    if (trace && in_match && g_host && Now() - traced > 5000) {  // the host's AI bots' places
        traced = Now();
        std::string line;
        char buf[64];
        for (auto& [sl, b] : local)
            if (sl >= kFirstBot)
                std::snprintf(buf, sizeof buf, " %d:%.1f,%.1f posture %02X", sl, b.pos[0], b.pos[2], b.posture), line += buf;
        LOGR("nightfire: LAN: the host's AI bots%s", line.c_str());
    }
    if (!in_match)
        for (uint32_t i = 0; i < std::max<uint32_t>(humans, 1); i++) local.push_back({uint8_t(i), Body{}});
    std::vector<Named> names;
    for (uint32_t i = 0; i < 4; i++) {
        if (!kernel::G<uint8_t>(kJoined + i * kJoinSize)) continue;
        Named n{};
        n.local = uint8_t(i);
        n.character = uint8_t(R32(kJoined + i * kJoinSize + kJoinCharacter));
        n.team = uint8_t(R32(kJoined + i * kJoinSize + kJoinTeam));
        // the name: the codename loaded (the game's own), else this PC's player name; 2, 3, 4 after it for the others
        std::string base = PlayerName();
        std::string mine = i ? base.substr(0, 13) + " " + std::to_string(i + 1) : base;
        std::memcpy(n.name, mine.data(), std::min<size_t>(mine.size(), 15));
        // the slot (the lists, the match) as the lobby shows it: numbered after an earlier player of the same name
        n.peer = uint8_t(std::max(0, g_me.load()));
        {
            std::lock_guard<std::mutex> lock(g_lock);
            for (size_t k = 0; k < g_lobby.size(); k++)
                if (g_lobby[k].peer == n.peer && g_lobby[k].local == n.local) mine = ShownName(n, k);
        }
        char* slot = &kernel::G<char>(kSlots + i * kSlotSize);
        if (std::strncmp(slot, mine.c_str(), 16)) std::memset(slot, 0, 16), std::memcpy(slot, mine.data(), mine.size());
        names.push_back(n);
    }
    std::lock_guard<std::mutex> lock(g_lock);
    RosterFrame(in_match);
    if (in_match) {
        const int64_t t = Now() + g_offset.load();
        for (auto& [id, b] : local) {
            auto& h = g_past[id];
            if (h.empty() || t > h.back().time) h.push_back({t, {b.pos[0], b.pos[1], b.pos[2]}, b.crouch});
            while (!h.empty() && t - h.front().time > kPastKeep) h.pop_front();
        }
    } else {
        g_past.clear();
    }
    g_local = local;
    g_in_match = in_match;
    // Quick Game briefly writes default characters into the join records.
    if (!g_editing_match && names != g_local_names) {
        g_local_names = names;
        g_send_now = true;
    }
    if (g_host) {
        if (g_movement != nf::tight_movement) g_send_now = true;
        g_movement = nf::tight_movement;
        if (!g_editing_match) std::memcpy(g_settings, &kernel::G<uint8_t>(kSettings), kSettingsSize);
        g_have_settings = true;
    }
}
}  // namespace nf

namespace {
void ClearPending();
}
X86_EXTERN_FUNC(__imp__sub_000A25F0);
X86_FUNC(sub_000A25F0) {  // a multiplayer match starts: the bots are the other copies' players
    Start();
    if (g_on && g_match_built && !g_late_start) {
        // the match ending (the debriefing next) or replayed: its fighters as they were. Made again here with the
        // host's bot setup spent, the bots were none, and the debriefing listed the players' empty slots ("(null) 2")
        // and the host's name again in their place
        LOGR("nightfire: LAN match: the players and bots kept (the match ends or is replayed)");
        return __imp__sub_000A25F0(ctx, base);
    }
    if (g_on) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_slot_of.clear();
        // the last match's remote players' states and hits not yet applied are not this match's
        for (auto& [key, r] : g_remotes) {
            r.samples.clear();
            r.drawn = false;
            std::fill(std::begin(r.err), std::end(r.err), 0.0f);
        }
        ClearPending();
        std::fill_n(g_reported_player, kMostBots, -1);
        int n = 0;
        std::vector<Named> others = g_late_start ? RosterOthers() : Remotes();
        for (const Named& m : others) {
            if (n >= kMostBots) break;
            if (m.peer == kOpen) continue;  // open places are not spawned, here or on the clients (last in the list: the slots still agree)
            uint32_t rec = kBotRecords + uint32_t(n) * kBotRecordSize;  // its look and team in the match (0xA27D1)
            std::string shown = g_late_start ? std::string(m.name, strnlen(m.name, 15)) : ShownName(m, Place(m));
            std::memset(&kernel::G<uint8_t>(rec), 0, 0xF);
            PutName(rec, shown.c_str());
            kernel::G<uint8_t>(rec + 0xF) = BotTeam(m.team);
            kernel::G<uint8_t>(rec + 0x10) = m.character;
            g_slot_of[uint16_t(m.peer << 8 | m.local)] = kFirstBot + n++;
        }
        if (g_host)
            LOGR("nightfire: LAN match: the host's bot setup %s, %u wanted, %zu fit", g_bot_cfg_saved ? "kept" : "not kept",
                 g_bot_cfg[1], HostBots(size_t(n)).size());
        if (g_host) {  // its AI bots after them, as many as fit: each with its own settings record from its setup
            int k = 0;
            for (const Named& m : HostBots(size_t(n))) {
                uint32_t rec = kBotRecords + uint32_t(n) * kBotRecordSize;
                std::memcpy(&kernel::G<uint8_t>(rec), g_bot_cfg + 2 + k++ * kBotRecordSize, kBotRecordSize);
                kernel::G<uint8_t>(rec + 0xF) = BotTeam(m.team);
                kernel::G<uint8_t>(rec + 0x10) = m.character;
                n++;
            }
        }
        // The open places are not spawned: as hidden bots they stood in the match unseen, unhurt and on the radar (the
        // "invisible players" and extra radar dots of 2026-12-14). A player joining a match running takes an AI bot's
        // slot, or waits for the next match (Roster's join, which looks for a slot with an object)
        g_launching = false, g_bot_cfg_saved = false, g_match_built = true;
        if (g_host) g_roster = g_lobby, g_roster_id = g_starts, g_clock_sample = g_idle_since = -1;  // for those joining it later
        else g_roster_applied = g_late_start ? g_roster : g_lobby, g_joined_id = g_late_start ? g_roster_id : g_starts, g_lobby_hold = 0;
        kernel::G<uint8_t>(kOwnBots) = 1;
        kernel::G<uint8_t>(kBotCount) = uint8_t(n);
        W32(kBots, uint32_t(n));
        // Open slots are placeholders for late joins. Do not report them as extra players or bots.
        int remote = 0, open = 0;
        for (const auto& [key, slot] : g_slot_of) {
            if ((key >> 8) == kOpen) open++;
            else if ((key & 255) < kFirstBot) remote++;
        }
        LOGR("nightfire: LAN match: %u players here, %d from the network, %d AI bots, %d open slots",
             R32(kHumans), remote, n - remote - open, open);
        std::string map;
        for (auto& [k, sl] : g_slot_of) map += " " + std::to_string(k >> 8) + ":" + std::to_string(k & 0xFF) + "=" + std::to_string(sl);
        LOGR("nightfire: LAN match: puppets (peer:player=slot)%s", map.c_str());
    }
    __imp__sub_000A25F0(ctx, base);
    if (g_on) {  // the puppets go by their players' names
        std::lock_guard<std::mutex> lock(g_lock);
        for (const Named& m : g_late_start ? RosterOthers() : Remotes()) {
            auto it = g_slot_of.find(uint16_t(m.peer << 8 | m.local));
            if (it == g_slot_of.end()) continue;
            char* name = &kernel::G<char>(kSlots + uint32_t(it->second) * kSlotSize);
            std::string shown = g_late_start ? std::string(m.name, strnlen(m.name, 15)) : ShownName(m, Place(m));
            std::memset(name, 0, 16);
            std::memcpy(name, shown.data(), std::min<size_t>(shown.size(), 15));
        }
        for (auto& [k, sl] : g_slot_of)  // an open place nameless (a team game shows a teammate's name over it)
            if ((k >> 8) == kOpen) std::memset(&kernel::G<char>(kSlots + uint32_t(sl) * kSlotSize), 0, 16);
        // the AI bots by their characters' names (0x7EB90, as the debriefing shows them), not "Bot 3": the same in the
        // kills' messages, the scores and the debriefing's result line
        const uint32_t in_match = std::min<uint32_t>(kernel::G<uint8_t>(kBotCount), kMostBots);  // (the rest are not in it)
        for (uint32_t sl = kFirstBot; sl < kFirstBot + in_match; sl++) {
            char* name = &kernel::G<char>(kSlots + sl * kSlotSize);
            if (std::strncmp(name, "Bot ", 4) != 0) continue;
            const uint32_t character = R32(kSlots + sl * kSlotSize + 0x24);
            if (character > 0x1C) continue;
            const uint32_t eax = ctx.eax;
            const uint32_t text = kernel::CallGuest(ctx, 0x7EB90, {character});
            ctx.eax = eax;
            std::string shown;
            for (uint32_t i = 0; text && i < 15 && mem::IsCommitted(text + i) && kernel::G<char>(text + i); i++) shown += kernel::G<char>(text + i);
            if (shown.empty()) continue;
            std::memset(name, 0, 16);
            std::memcpy(name, shown.data(), shown.size());
        }
        g_late_start = false;
    }
}

X86_EXTERN_FUNC(__imp__sub_000AD520);
X86_FUNC(sub_000AD520) {  // a player's think (cdecl: the object): a match is on while it runs for a score slot
    if (g_on && SlotOf(R32(ctx.esp + 4)) >= 0) g_match_seen = Now();
    __imp__sub_000AD520(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00031530);
X86_FUNC(sub_00031530) {  // an NPC's or bot's think (cdecl: the object)
    uint32_t obj = R32(ctx.esp + 4);
    // diagnostic: NF_WATER_TEST=bots holds the bots still (looking at a level's water with no one shooting)
    static const bool hold = [] { const char* e = std::getenv("NF_WATER_TEST"); return e && !std::strcmp(e, "bots"); }();
    if (hold) { ctx.esp += 4; return; }  // its return (cdecl: the caller takes the argument off)
    if (gpu::Style().weather) nf::NoteWalker(obj);
    nf::CoopNpc(obj);
    int slot = g_on ? SlotOf(obj) : -1;
    float speed = 0, move_yaw = 0, fwd_speed = 0, side_speed = 0;
    uint32_t remote_posture = 0;  // a host's AI bot's own (its puppet plays the same)
    int key0 = -1;
    if (slot >= kFirstBot) {
        std::lock_guard<std::mutex> lock(g_lock);
        key0 = PuppetKey(slot);
        Body now, before;
        int64_t t = key0 >= 0 ? Now() + g_offset - int64_t(g_remotes[uint16_t(key0)].delay) : 0;
        if (key0 >= 0 && Interpolate(g_remotes[uint16_t(key0)].samples, t, now) &&
            Interpolate(g_remotes[uint16_t(key0)].samples, t - 100, before)) {
            float dx = now.pos[0] - before.pos[0], dz = now.pos[2] - before.pos[2];
            speed = std::sqrt(dx * dx + dz * dz) / 0.1f;
            move_yaw = std::atan2(dx, dz);
            remote_posture = now.posture;
            // the way it moves, along and across its body (its drawn heading, the view): the legs' walk and strafe
            const float body = now.yaw, along = dx * std::sin(body) + dz * std::cos(body);
            const float across = dx * std::cos(body) - dz * std::sin(body);
            fwd_speed = along / 0.1f, side_speed = across / 0.1f;
        }
    }
    if (key0 >= 0) CollectHits(ctx, obj);
    const uint32_t act = ActorOf(obj);
    bool dead = key0 >= 0 && act && GetF(act + 0x90) <= 0;  // its death playing
    if (key0 >= 0 && act && !dead && std::fabs(side_speed) > 0.6f * std::fabs(fwd_speed) && speed >= 0.4f) {
        // a strafe: the locomotion driver (0x18BB0, cdecl: the object, its node, |fwd|, fwd, rate, side, rate) with
        // the side speed, as a player's walk passes it (its strafe overlay is multiplayer's: the LAN match's)
        const uint32_t inst = R32(obj + 0xB8);
        const uint32_t node = inst ? R32(act + 0x820) : 0;
        if (node) {
            uint32_t eax = ctx.eax;
            const float r1 = 0.1f * GetF(0x17C100), r2 = 0.075f * GetF(0x17C100);  // the game's own rates
            static int64_t logged = 0;
            if (Now() - logged > 3000) logged = Now(), LOGR("nightfire: LAN: strafe %d: fwd %.2f side %.2f, rates %.4f %.4f",
                                                             slot, fwd_speed, side_speed, r1, r2);
            kernel::CallGuest(ctx, 0x18BB0, {obj, node, std::bit_cast<uint32_t>(std::fabs(fwd_speed)),
                              std::bit_cast<uint32_t>(fwd_speed), std::bit_cast<uint32_t>(r1),
                              std::bit_cast<uint32_t>(side_speed), std::bit_cast<uint32_t>(r2)});
            ctx.eax = eax;
        }
    }
    if (key0 >= 0 && act && !dead) {  // its legs: the posture for its speed, played by the think's last step
        static uint32_t pair = mem::AllocHostContiguous(8, 16);
        W32(pair, obj), W32(pair + 4, act);
        uint32_t eax = ctx.eax;
        uint32_t id = remote_posture ? remote_posture : uint32_t(Posture(speed));
        // lan_posture (diagnostic): a file in the game's folder with a posture id (hex) every puppet is held in
        static uint32_t forced = 0;
        static int64_t read_at = 0;
        if (Now() - read_at > 1000) {
            read_at = Now(), forced = 0;
            if (FILE* f = std::fopen("lan_posture", "r")) {
                unsigned v = 0;
                if (std::fscanf(f, "%x", &v) == 1) forced = v;
                std::fclose(f);
            }
        }
        if (forced) id = forced;
        g_own_posture = true;
        kernel::CallGuest(ctx, 0x341C0, {id, 0, 0, 0, 0, 0, pair});
        g_own_posture = false;
        ctx.eax = eax;
    }
    const bool aimed = nf::CoopAim(obj);  // story co-op: an NPC nearer player 2 aims at it (the table swapped for the think)
    __imp__sub_00031530(ctx, base);
    if (aimed) nf::CoopAimDone();
    if (slot >= kFirstBot && key0 < 0) HitBot(ctx, obj);  // the host's own bot hit from the network: its next think
    if (slot < kFirstBot) return;
    // a puppet: the AI's own frame ran (it spawns the body and animates it; 0x37C10 gives it no target), then moved
    std::lock_guard<std::mutex> lock(g_lock);
    int key = PuppetKey(slot);
    static const bool puppet_trace = [] { const char* e = std::getenv("NF_LAN_TRACE"); return e && *e == '1'; }();
    if (puppet_trace) {  // each puppet slot's state, every 5 s
        static int64_t at[10] = {};
        if (slot < 10 && Now() >= at[slot] + 5000) {
            at[slot] = Now();
            const Remote* r = key >= 0 && g_remotes.count(uint16_t(key)) ? &g_remotes[uint16_t(key)] : nullptr;
            LOGR("nightfire: LAN: puppet slot %d: key %d:%d, %s, %zu states, newest %lld ms old", slot, key >> 8, key & 0xFF,
                 dead ? "dead" : "alive", r ? r->samples.size() : size_t(0),
                 r && !r->samples.empty() ? (long long)(Now() + g_offset.load() - r->samples.back().time) : -1LL);
        }
    }
    if (key < 0 || dead) return;
    Body b;
    if ((key >> 8) == kOpen) {  // an open place: kept out of sight, high above the map's middle
        SetF(obj + kPos, 0), SetF(obj + kPos + 4, 400.0f), SetF(obj + kPos + 8, 0);
        return;
    }
    if (!Place(g_remotes[uint16_t(key)], b)) return;
    for (int k = 0; k < 3; k++) SetF(obj + kPos + k * 4, b.pos[k]);
    // the body faces its view (b.yaw); a puppet moving more sideways than forward is walked as a strafe: its legs take
    // the way it goes, the body still the view. Forward moves keep the heading (bots only run forward, as before).
    const float heading = b.yaw;
    SetF(obj + kYaw, heading);
    if (speed >= 0.4f) {
        float rel = std::remainder(move_yaw - heading, 6.2831853f);  // the way it goes, from where it faces
        g_strafe[slot] = std::fabs(rel) > 1.2f ? rel : 0.0f;
        if (b.posture == 0 && std::fabs(rel) <= 1.2f) SetF(obj + kYaw, move_yaw);  // forward: as it always was
    } else {
        g_strafe[slot] = 0.0f;
    }
    // its player's view: the upper body aimed along it (the game's own aim, 0x12220 as a player's at 0xACA77: the
    // target, the range 1000, the speed 0.2, bone 5; the spine turns to it in the pose, 0x15060), a point 20 m out
    // from its eyes (the object's place is its middle, the eyes about 0.45 above, lower by its crouch)
    if (!b.posture) {  // a player's (a host's AI bot's own posture plays its moves: no view or crouch)
        Look& look = g_looks[obj];
        look.crouch = b.crouch, look.when = Now();
        if (!look.target) look.target = mem::AllocHostContiguous(16, 16);
        const float up = b.pitch * 1.5707964f;
        const float eye[3] = {b.pos[0], b.pos[1] + 0.45f - b.crouch, b.pos[2]};
        SetF(look.target, eye[0] + std::sin(b.yaw) * std::cos(up) * 20);
        SetF(look.target + 4, eye[1] + std::sin(up) * 20);
        SetF(look.target + 8, eye[2] + std::cos(b.yaw) * std::cos(up) * 20);
        kernel::CallGuest(ctx, 0x12220, {obj, look.target, std::bit_cast<uint32_t>(1000.0f), std::bit_cast<uint32_t>(0.2f), 0, 5});
    }
    // A replicated AI can be the first slot updated on a client. Only report
    // actual remote players and do so once for each active slot (verify-local).
    if ((key & 0xFF) < kFirstBot && g_reported_player[slot - kFirstBot] != key) {
        g_reported_player[slot - kFirstBot] = key;
        LOGR("nightfire: LAN: slot %d is client %d's player %d", slot, key >> 8, (key & 0xFF) + 1);
    }
    static const bool trace = [] {
        const char* e = std::getenv("NF_LAN_TRACE");
        return e && *e == '1';
    }();
    static int n = 0;
    if (trace && ++n % 300 == 1) {
        uint32_t me = SlotObject(0);
        LOGR("nightfire: LAN: here %.2f %.2f %.2f, slot %d (client %d) %.2f %.2f %.2f yaw %.2f", me ? GetF(me + kPos) : 0,
             me ? GetF(me + kPos + 4) : 0, me ? GetF(me + kPos + 8) : 0, slot, key >> 8, b.pos[0], b.pos[1], b.pos[2],
             b.yaw);
    }
}

// a bot's choice of target (0x37C10, cdecl: the actor; MP only): a puppet has none, as a dead bot's (0x37A10(actor,
// 0) drops the one it had): its AI's frame still runs (spawning, animation) but never aims or fires
X86_EXTERN_FUNC(__imp__sub_00037C10);
X86_FUNC(sub_00037C10) {
    uint32_t actor = R32(ctx.esp + 4);
    int slot = g_on && actor ? SlotOf(R32(actor + 0x0C)) : -1;
    bool puppet = false;
    if (slot >= kFirstBot) {
        std::lock_guard<std::mutex> lock(g_lock);
        puppet = PuppetKey(slot) >= 0;
    }
    if (puppet) {
        if (R32(actor + 0x148)) kernel::CallGuest(ctx, 0x37A10, {actor, 0});
        ctx.eax = 0;
        ctx.esp += 4;
        return;
    }
    __imp__sub_00037C10(ctx, base);
}

// a projectile fired (0x211F0, cdecl: -1, the owner, the shooter, the weapon entry, origin*, direction*, sound; the
// object made, 0 none, the bots' fire event at 0x18302
// then plays no flash or sound): none from a puppet, whose shots are its own copy's
X86_EXTERN_FUNC(__imp__sub_000211F0);
X86_FUNC(sub_000211F0) {
    uint32_t shooter = R32(ctx.esp + 8);  // (-1, the owner: data +0x24, the shooter, ...): 0x2128F reads [esp+0x34]
    if (!g_replaying && nf::LanPuppet(shooter)) {
        ctx.eax = 0;
        ctx.esp += 4;
        return;
    }
    // (?, owner, shooter, weapon entry, origin*, direction*, sound): one of ours fired, the others see it
    uint32_t entry = R32(ctx.esp + 0x10), origin = R32(ctx.esp + 0x14), dir = R32(ctx.esp + 0x18);
    uint32_t snd = R32(ctx.esp + 0x1C) & 0xFFFF;
    int slot = g_on && !g_replaying ? SlotOf(shooter) : -1;
    static const bool trace = std::getenv("NF_SHOT_TRACE") != nullptr;  // diagnostic: player 1's shots against the view
    if (trace && shooter && dir && R32(shooter + 0xBC) && kernel::G<int8_t>(R32(shooter + 0xBC) + 0x8DE) == 0) {
        float d[3], yaw, pitch;
        std::memcpy(d, kernel::HostPtr(dir), 12);
        std::memcpy(&yaw, kernel::HostPtr(shooter + 0x40), 4);
        std::memcpy(&pitch, kernel::HostPtr(R32(shooter + 0xBC) + 0x838), 4);
        float o[3] = {0, 0, 0};
        if (origin) std::memcpy(o, kernel::HostPtr(origin), 12);
        LOGR("nightfire: shot: dir %+.4f %+.4f %+.4f (yaw %.2f deg, up %.2f deg), view yaw %.2f deg, pitch %.2f deg, "
             "origin %.3f %.3f %.3f, eye %.3f %.3f %.3f", d[0], d[1], d[2], std::atan2(d[0], d[2]) * 57.29578f,
             std::asin(std::clamp(d[1], -1.0f, 1.0f)) * 57.29578f, yaw * 57.29578f, pitch * 57.29578f, o[0], o[1], o[2],
             GetF(shooter + kPos), GetF(shooter + kPos + 4) + 1.5f, GetF(shooter + kPos + 8));
    }
    __imp__sub_000211F0(ctx, base);
    if (trace && shooter && dir && R32(shooter + 0xBC) && kernel::G<int8_t>(R32(shooter + 0xBC) + 0x8DE) == 0 && ctx.eax) {
        // the round as the spawner made it: its direction (data +0, spread included) against the one given
        const uint32_t data = R32(ctx.eax + 0xBC);
        float given[3], made[3];
        std::memcpy(given, kernel::HostPtr(dir), 12);
        std::memcpy(made, kernel::HostPtr(data), 12);
        const float dot = given[0] * made[0] + given[1] * made[1] + given[2] * made[2];
        const float len = std::sqrt(made[0] * made[0] + made[1] * made[1] + made[2] * made[2]);
        LOGR("nightfire: shot made: dir %+.4f %+.4f %+.4f, %.3f deg off the given (length %.3f), weapon %u", made[0], made[1],
             made[2], std::acos(std::clamp(dot / std::max(len, 1e-6f), -1.0f, 1.0f)) * 57.29578f, len,
             (entry - 0x18CFA0) / 0x10C);
    }
    nf::ThrowSpawned(entry, ctx.eax);
    if (slot < 0 || !origin || !dir || entry < 0x18CFA0) return;
    if (slot >= kFirstBot && (!g_host || nf::LanPuppet(shooter))) return;  // the host's bots' rounds go out too
    Event e{};
    e.kind = kShotEvent, e.killer_peer = uint8_t(std::max(0, g_me.load())), e.killer_local = uint8_t(slot);
    e.victim_peer = e.victim_local = 0xFF;
    e.weapon = uint16_t((entry - 0x18CFA0) / 0x10C);
    std::memcpy(e.node, kernel::HostPtr(origin), 12);
    std::memcpy(e.node + 12, kernel::HostPtr(dir), 12);
    std::memcpy(e.node + 24, &snd, 2);
    Queue(e);
}

// ---- the lobby: the multiplayer summary page (40000049, 0x891E0) ---------------------------------------------------
// The pages' messages: 0x4C opened (filled), 0x50 each frame, 0x4B A, 0x63 B, 0x4D closed. Its fill (message 0x4C) lists the joined players (names) and the bots (the bot setup's records), the map, the
// scenario, the weapons and the limits; A (0x4B, 0x8985C) starts the match: saves the block, sets the humans and the
// level ([0x1F6588] from 0x260040) and loads it. In LAN play it is the lobby: its bots are the other copies' players
// (their names written over the list's rows), a client shows the host's options (copied in before the fill) and its
// A toggles ready. The NightFire menu opens this page directly on both PCs.
// The host can leave it for match setup without stopping the session.
namespace {
constexpr uint32_t kLobbyPage = 0x40000049, kHumanCount = 0x260044, kBotTotal = 0x260048;
constexpr uint32_t kScenarioPage = 0x4000001A, kMainMenu = 0x40000002, kPausePage = 0x4000004B;
constexpr uint32_t kTeams = 0x20000000;
constexpr uint32_t kLocalJoin = 0x40000019, kLocalCharacters = 0x40000051, kOptions = 0x40000012;
uint32_t g_refill = 0;       // the lobby to fill again (its player + 1)
std::string g_shown;         // the lobby as last filled (names, options), to fill again when it changes
enum class Page { kOther, kJoin, kScenario, kLobby } g_page = Page::kOther;  // the page open (0x4C to 0x4D)

// Unlike the console's Continue check, this runs against the actual roster,
// including only the bots that still fit. Called with g_lock held.
std::string StartBlock() {
    if (!g_shared_lobby || !g_host) return {};
    if (g_bind_failed) return "Could not open the host port. Leave and choose another UDP port.";
    if (!g_ready) return "Opening the host port...";
    int players = 0, good = 0;
    for (const auto& who : g_lobby) {
        if (who.peer == kOpen) continue;
        ++players;
        if (who.team == 1) ++good;
    }
    if (players < 2) return "Waiting for another player. You can also add AI bots in Match setup.";
    if ((R32(0x26003C) & kTeams) && (!good || good == players))
        return "Both teams need a player. Press Space to change teams.";
    return {};
}

void ApplyHost() {  // a client: the host's options (its own humans and bots kept)
    if (g_host || !g_have_settings) return;
    uint32_t humans = R32(kHumanCount), bots = R32(kBotTotal);
    std::memcpy(&kernel::G<uint8_t>(kSettings), g_settings, kSettingsSize);
    W32(kHumanCount, humans), W32(kBotTotal, bots);
}

// the lobby's other players in the players' two lists (the fill's: team 1's at 0x10000237 / 35 / 38, the other
// team's at 0x10000239 / 36 / 3A, four rows each, their rows used counted at 0x25E95B and 0x25E95A): by team in a
// team game, else the first list then the second; the rest as bots (the bot list shows a face, no name)
constexpr uint32_t kListRows = 4;
struct PlayerList {
    uint32_t name, face, score, used;
};
constexpr PlayerList kLists[2] = {{0x10000237, 0x10000235, 0x10000238, 0x25E95B},
                                  {0x10000239, 0x10000236, 0x1000023A, 0x25E95A}};
constexpr uint32_t kListSet = 0x728F0, kCharacters = 0x17CB98, kSecondHeader = 0x1000023E;
struct Listed {
    Named who;
    std::string name;
    int list;
};
std::vector<Named> LobbyBots(std::vector<Listed>& listed) {
    std::vector<Named> rs, bots;
    for (const Named& m : g_lobby)  // everyone but this copy's players: the network's, and the host's bots
        if ((m.peer != g_me.load() || m.local >= kFirstBot) && m.peer != kOpen) rs.push_back(m);
    if (rs.size() > size_t(kMostBots)) rs.resize(kMostBots);
    listed.clear();
    bool teams = R32(0x26003C) & kTeams;
    uint32_t used[2] = {0, 0};
    for (uint32_t i = 0; i < 4; i++)
        if (kernel::G<uint8_t>(kJoined + i * kJoinSize))
            used[teams && R32(kJoined + i * kJoinSize + kJoinTeam) != 1 ? 1 : 0]++;
    for (const Named& m : rs) {
        if (m.local >= kFirstBot) {  // an AI bot: the bot list
            bots.push_back(m);
            continue;
        }
        int list = teams ? (m.team == 1 ? 0 : 1) : (used[0] < kListRows ? 0 : 1);
        if (used[list] < kListRows) used[list]++, listed.push_back({m, ShownName(m, Place(m)), list});
        else bots.push_back(m);
    }
    kernel::G<uint8_t>(kOwnBots) = 1;
    kernel::G<uint8_t>(kBotCount) = uint8_t(bots.size());
    for (size_t i = 0; i < bots.size(); i++) {
        uint32_t rec = kBotRecords + uint32_t(i) * kBotRecordSize;
        std::memset(&kernel::G<uint8_t>(rec), 0, 0xF);
        PutName(rec, bots[i].name);
        kernel::G<uint8_t>(rec + 0xF) = BotTeam(bots[i].team);
        kernel::G<uint8_t>(rec + 0x10) = bots[i].character;
    }
    return bots;
}

std::string Shown() {
    std::string k = g_have_settings ? "s" : "";
    for (const Named& m : g_lobby) k += std::string(m.name) + char('0' + m.team) + char('A' + m.character) + "|";
    if (!g_host && g_have_settings) k.append((const char*)g_settings, kSettingsSize);
    return k;
}
}  // namespace

namespace {
// the lobby's own keys, each frame it is open (message 0x50): Left / Right this player's character (all 29: network play
// unlocks them), Space its team in a team game; and its line of keys with who is ready (the help box, and
// nf::LobbyHint for the modern menus). A client's A marks it ready (the hook below); the host's starts the match
using nf::kCharacterCount;  // the characters' list 0x17C8E0: its entries' +0xC, 0 to 28
std::atomic<int> g_char_pick{-1};
std::atomic<int> g_char_step{0};  // a click on the modern lobby's character arrows (nf::LobbyCharacter)
void LobbyKeys(X86Context& ctx, uint32_t player) {
    if (player >= 4) return;
    static bool was[3] = {};
    const bool ok = input::KeyboardPlays() && !app::KeyCaptureBusy() && !nf::OnlinePanelOpen();
    // In the modern lobby the arrow keys already arrive through the polled D-pad.
    const bool arrows = ok && !nf::ModernMenuActive();
    const bool held[3] = {arrows && input::KeyHeld(0x25), arrows && input::KeyHeld(0x27), ok && input::KeyHeld(0x20)};
    bool pressed[3];
    for (int k = 0; k < 3; k++) pressed[k] = held[k] && !was[k], was[k] = held[k];
    const int pick = player == 0 ? g_char_pick.exchange(-1) : -1;
    if (player == 0)
        if (const int step = g_char_step.exchange(0)) pressed[step > 0 ? 1 : 0] = true;
    const uint32_t rec = kJoined + player * kJoinSize;
    const bool joined = kernel::G<uint8_t>(rec) != 0, teams = (R32(0x26003C) & kTeams) != 0;
    if (joined && (pick >= 0 || pressed[0] || pressed[1])) {
        const uint32_t old = R32(rec + kJoinCharacter) % kCharacterCount;
        const uint32_t c = pick >= 0 ? uint32_t(pick) : (old + (pressed[1] ? 1 : kCharacterCount - 1)) % kCharacterCount;
        W32(rec + kJoinCharacter, c);
        g_refill = player + 1;
        LOGR("nightfire: LAN lobby: player %u's character %u", player + 1, c);
    }
    if (joined && pressed[2] && teams) {
        const uint32_t at = rec + kJoinTeam, team = R32(at) == 1 ? 0 : 1;
        W32(at, team);
        g_send_now = true, g_refill = player + 1;
        LOGR("nightfire: LAN lobby: player %u changes team (%u)", player + 1, team);
    }
    // who is ready: the network's players (the host's own start it)
    Readiness count;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_host) {
            count = HostReadiness();
            if (ConnectedPlayers() > nf::slots::kCapacity) {
                g_lobby_hint = "Too many local guests. Remove a guest or disconnect a player.";
                return;
            }
        } else {
            for (size_t i = 0; i < g_lobby.size(); i++) {
                const Named& m = g_lobby[i];
                if (m.peer == 0 || m.peer == kOpen || m.local >= 4) continue;
                count.people++;
                count.ready += m.peer == g_me.load() ? (g_my_ready >> m.local & 1) != 0
                                                    : (i < 64 && (g_lobby_ready >> i & 1));
            }
        }
    }
    std::string line = count.people ? std::to_string(count.ready) + " of " + std::to_string(count.people) + " ready. " : "";
    if (g_shared_lobby) {
        if (g_host && !count.people) line = "Lobby open. Players can join while you set up the match.";
        else if (g_host) line += count.all() ? "You can start the match." : "Waiting for everyone to ready up.";
        else if (g_me < 0) line = "Waiting for the host.";
        else line += (g_my_ready >> player & 1) ? "Waiting for the host to start." : "Pick a character, then ready up.";
        if (teams && g_me >= 0) line += " Space changes team.";
    } else {
        if (g_host) line += count.all() ? "~A Start the match" : "Everyone must be ready.";
        else if (g_me < 0) line = "Disconnected.   ~B Leave";
        else line += (g_my_ready >> player & 1) ? "~A Cancel ready" : "~A Ready";
        if (g_me >= 0) {
            line += "   ~H Character";
            if (teams) line += "   Space: Team";
            line += g_host ? "   ~B Back" : "   ~B Leave";
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (line == g_lobby_hint) return;
        g_lobby_hint = line;
    }
    uint32_t eax = ctx.eax;
    nf::MenuHelp(ctx, player, line.c_str());
    ctx.eax = eax;
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_000891E0);
X86_FUNC(sub_000891E0) {  // the summary page's messages (player, ?, ?, message, ...)
    uint32_t player = R32(ctx.esp + 4), msg = R32(ctx.esp + 0x10);
    if (g_on && msg == 0x4C) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_match_built = false;  // the next match is made afresh
        if (g_shared_lobby && g_host && g_editing_match) {
            // Quick Game also returns here and normally randomizes the host's character.
            W32(kJoined + kJoinCharacter, g_host_character);
            W32(kJoined + kJoinTeam, g_host_team);
            g_editing_match = false;
            g_bot_cfg_saved = false;
            g_setup_focused = false;
        }
        if (g_page != Page::kLobby) g_seen_starts = g_starts;  // a refill must not consume a pending start
        g_page = Page::kLobby;
        if (g_host && !g_bot_cfg_saved) {  // the host's bots as its options left them (the lobby writes its own)
            std::memcpy(g_bot_cfg, kernel::HostPtr(kBotSetup), kBotSetupSize);
            if (!g_bot_cfg[0]) g_bot_cfg[1] = uint8_t(std::min<uint32_t>(R32(kBotTotal), kMostBots));
            g_bot_cfg_saved = true, g_send_now = true;
            LOGR("nightfire: LAN lobby: the host's options have %u AI bots", g_bot_cfg[1]);
        }
    }
    if (g_on && msg == 0x4D && g_page == Page::kLobby) {
        g_char_pick = -1, g_char_step = 0;
        g_page = Page::kOther;
        std::lock_guard<std::mutex> lock(g_lock);
        g_lobby_hint.clear();
        if (!g_host) g_my_ready = 0, g_send_now = true;
        if (g_host && g_bot_cfg_saved && !g_launching) {  // back to the options: theirs again
            std::memcpy(kernel::HostPtr(kBotSetup), g_bot_cfg, kBotSetupSize);
            if (!g_editing_match) g_bot_cfg_saved = false;
        }
    }
    if (!g_on || g_page != Page::kLobby) return __imp__sub_000891E0(ctx, base);
    auto fill = [&] {
        std::vector<Named> bots;
        std::vector<Listed> listed;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            ApplyHost();
            bots = LobbyBots(listed);
            g_shown = Shown();
        }
        W32(ctx.esp + 0x10, 0x4C);
        __imp__sub_000891E0(ctx, base);
        W32(ctx.esp + 0x10, msg);
        // as the fill shows a joined player (0x89375): the name, the score line, the face (the character's)
        uint32_t eax = ctx.eax;
        bool second = false;
        for (const Listed& l : listed) {
            const PlayerList& pl = kLists[l.list];
            uint32_t row = kernel::G<uint8_t>(pl.used);
            if (row >= kListRows) continue;
            kernel::G<uint8_t>(pl.used) = uint8_t(row + 1);
            second |= l.list == 1;
            auto set = [&](uint32_t id, uint32_t m, uint32_t a) { kernel::CallGuest(ctx, kListSet, {player, id, row, m, a, 0}); };
            set(pl.name, 0x2B, 2);
            set(pl.name, 0x18, nf::MenuString(l.name.c_str()));
            set(pl.score, 0x2B, 2);
            set(pl.score, 0x18, nf::MenuString("+0"));
            set(pl.face, 0x2B, 2);
            if (l.who.character < kCharacterCount)
                set(pl.face, 0x24, R32(kCharacters + uint32_t(l.who.character) * 0x18));
        }
        // the second list's panel shown (its title stays the second team's: text there crashed the game)
        if (second && !(R32(0x26003C) & kTeams)) nf::MenuSet(ctx, player, kSecondHeader, 0x2B, 2);
        ctx.eax = eax;
        static size_t said = ~size_t(0);
        if (said != listed.size() + bots.size()) {
            said = listed.size() + bots.size();
            LOGR("nightfire: LAN lobby: %zu players from the network (%zu named in the players' lists), %s",
                 listed.size() + bots.size(), listed.size(), g_host ? "the host" : "a client");
        }
        return;
    };
    if (msg == 0x4C) return fill();
    bool start = false, refill = false;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        start = !g_host && g_me >= 0 && g_starts != g_seen_starts;
        refill = Shown() != g_shown;
        if (start) g_seen_starts = g_starts;
        // a match running that has a place for this copy's players: started here too, they as the bots they replace
        if (!start && !g_host && g_have_settings && Now() - g_roster_heard < 1500 && g_roster_id != g_joined_id &&
            std::any_of(g_roster.begin(), g_roster.end(), [](const Named& m) { return m.peer == g_me.load(); })) {
            for (const Named& m : g_roster)
                if (m.peer == g_me.load() && m.local < 4) {
                    W32(kJoined + m.local * kJoinSize + kJoinTeam, m.team);
                    W32(kJoined + m.local * kJoinSize + kJoinCharacter, m.character);
                }
            start = g_late_start = true;
            LOGR("nightfire: LAN lobby: joining the match running");
        }
    }
    if (start) {  // the host started the match: this copy too, with its options
        {
            std::lock_guard<std::mutex> lock(g_lock);
            ApplyHost();
        }
        g_my_ready = 0, g_send_now = true;  // ready again for the next match
        LOGR("nightfire: LAN lobby: the host started the match (map %08X)", R32(0x260040));
        W32(ctx.esp + 0x10, 0x4B);
        __imp__sub_000891E0(ctx, base);
        W32(ctx.esp + 0x10, msg);
        return;
    }
    if (refill) g_refill = player + 1;  // filled again from the frame (nf::LanFrame), not inside the menu's update
    if (msg == 0x50) LobbyKeys(ctx, player);
    if (msg == 0x63 && (g_shared_lobby || !g_host)) {
        g_my_ready = 0, g_send_now = true;
        nf::MenuGoTo(ctx, player, kMainMenu);
        if (g_shared_lobby && !app::LocalTest()) nf::NetStop();
        ctx.eax = 1;
        ctx.esp += 4;
        return;
    }
    if (msg == 0x4B) {
        if (g_shared_lobby && g_host && g_setup_focused) {
            g_host_character = R32(kJoined + kJoinCharacter);
            g_host_team = R32(kJoined + kJoinTeam);
            g_preferred_bots = nf::mp_bots;
            g_editing_match = true;
            nf::MenuGoTo(ctx, player, kScenarioPage);
            ctx.eax = 1;
            ctx.esp += 4;
            return;
        }
        if (!g_host) {  // a client's A: ready, or not ready any more (only the host starts; Space changes the team)
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_me >= 0 && player < 4 && kernel::G<uint8_t>(kJoined + player * kJoinSize)) {
                g_my_ready ^= 1u << player;
                g_send_now = true;  // (no refill: the page's lists show no ready state, its help line follows each frame)
                LOGR("nightfire: LAN lobby: a client's player %u is %s", player + 1, (g_my_ready >> player & 1) ? "ready" : "not ready");
            }
            ctx.eax = 1;
            ctx.esp += 4;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(g_lock);
            // Guard the game's actual Start message for keyboard, pad and mouse.
            const auto count = HostReadiness();
            if (!count.all() || ConnectedPlayers() > nf::slots::kCapacity || !StartBlock().empty()) {
                LOGR("nightfire: LAN lobby: start blocked (%d of %d ready)", count.ready, count.people);
                ctx.eax = 1;
                ctx.esp += 4;
                return;
            }
            g_launch_people = ConnectedPlayers();
            g_lobby = LobbyList();  // the list the start goes out with, and the match is made from
            g_launch_at = Now();
            g_launching = true;
            g_starts++;
            g_seen_starts = g_starts;
            g_peer_ready.clear();  // ready again for the next match
        }
        g_send_now = true;
        LOGR("nightfire: LAN lobby: the host starts the match (map %08X)", R32(0x260040));
    }
    __imp__sub_000891E0(ctx, base);
}

// Ravine clears all bots when packing the setup (0x75F27). During Continue
// only, count the temporary records for real network players. The game's
// ordinary minimum-player and team checks still run, with no AI on this map.
static uint8_t g_check_players = 0;
X86_EXTERN_FUNC(__imp__sub_00075DD0);
X86_FUNC(sub_00075DD0) {
    __imp__sub_00075DD0(ctx, base);
    if (g_check_players && R32(0x260040) == 0x0700004B) {
        kernel::G<uint8_t>(kBotCount) = g_check_players;
        W32(kBotTotal, g_check_players);
    }
}

// With the local character page skipped, still let the game's options page
// initialize its list on entry from Select Map. Subpages keep their focus.
X86_EXTERN_FUNC(__imp__sub_00088E00);
X86_FUNC(sub_00088E00) {
    if (g_on && g_editing_match && R32(ctx.esp + 0x10) == 0x4C && R32(ctx.esp + 0x18) == 0x40000013)
        W32(ctx.esp + 0x18, kLocalCharacters);
    __imp__sub_00088E00(ctx, base);
}

// the scenario options page's messages (0x88EA0; its Continue, 0x89006, counts the players and bots of each team from
// the join records and the bot setup, and refuses a team game with an empty team): the host's A with the network's
// players counted as bots of their teams (added to the bot setup for the call, then the setup put back)
X86_EXTERN_FUNC(__imp__sub_00088EA0);
X86_FUNC(sub_00088EA0) {
    if (!g_on || !g_host || R32(ctx.esp + 0x10) != 0x4B) return __imp__sub_00088EA0(ctx, base);
    if (g_shared_lobby && g_editing_match) {
        // Continue on Scenario Options now applies the setup, even while
        // waiting for a second player. The start gate above validates the
        // actual roster after people have joined and chosen their teams.
        const uint32_t list = R32(ctx.esp + 8);
        if (list && R32(list + 0x18) == 0x100000F4 && R32(list + 0x130) == 0) {
            kernel::CallGuest(ctx, 0x75DD0, {});
            W32(kHumanCount, 1);
            nf::MenuGoTo(ctx, R32(ctx.esp + 4), kLobbyPage);
            ctx.eax = 1;
            ctx.esp += 4;
            return;
        }
        return __imp__sub_00088EA0(ctx, base);
    }
    // kept: the bot setup, the bots' count and their score slots' names (0x75DD0 packs the records in use, +0xE set,
    // and copies their names there)
    constexpr uint32_t kBotNames = kSlots + kFirstBot * kSlotSize, kBotNamesSize = kMostBots * kSlotSize;
    std::vector<uint8_t> keep(kBotSetupSize), names(kBotNamesSize);
    std::memcpy(keep.data(), kernel::HostPtr(kBotSetup), kBotSetupSize);
    std::memcpy(names.data(), kernel::HostPtr(kBotNames), kBotNamesSize);
    uint32_t bots = R32(kBotTotal);
    int added = 0;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        uint32_t i = 0;
        for (const Named& m : g_lobby) {
            if (m.peer == 0 || m.peer == kOpen || m.local >= kFirstBot) continue;
            while (i < uint32_t(kMostBots) && kernel::G<uint8_t>(kBotRecords + i * kBotRecordSize + 0xE)) i++;
            if (i >= uint32_t(kMostBots)) break;
            uint32_t rec = kBotRecords + i * kBotRecordSize;
            std::memset(&kernel::G<uint8_t>(rec), 0, kBotRecordSize);
            PutName(rec, m.name, 13);
            kernel::G<uint8_t>(rec + 0xE) = 1;
            // The Continue check at 0x890AD rejects two team-1 entries in free-for-all.
            // Both PCs default to 1. Count remote players as neutral in this temporary
            // list only. Team games still validate the teams chosen in the lobby.
            kernel::G<uint8_t>(rec + 0xF) = (R32(0x26003C) & kTeams) ? BotTeam(m.team) : 0;
            kernel::G<uint8_t>(rec + 0x10) = m.character;
            added++;
        }
    }
    g_check_players = uint8_t(added);
    __imp__sub_00088EA0(ctx, base);
    g_check_players = 0;
    if (added) {
        {  // the lobby opened in the call and kept the setup the game packed then (0x75DD0): the host's own bots
            // first, then the network's players added above; only the host's are its AI bots (the setup from
            // before the call had no count yet, the game makes it in the call: a bot set up there was lost)
            std::lock_guard<std::mutex> lock(g_lock);
            if (g_bot_cfg_saved) {
                g_bot_cfg[1] = uint8_t(std::max(0, int(g_bot_cfg[1]) - added));
                g_send_now = true;
                LOGR("nightfire: LAN lobby: %u of the host's own AI bots", g_bot_cfg[1]);
            }
        }
        std::memcpy(kernel::HostPtr(kBotSetup), keep.data(), kBotSetupSize);
        std::memcpy(kernel::HostPtr(kBotNames), names.data(), kBotNamesSize);
        W32(kBotTotal, bots);
        LOGR("nightfire: LAN: the scenario's Continue with %d players from the network counted", added);
    }
}

namespace {
// the lobby filled again (its options or players changed): its fill message from outside the menu's update
void LobbyFrame(X86Context& ctx) {
    if (!g_refill) return;
    uint32_t player = g_refill - 1;
    g_refill = 0;
    if (g_page != Page::kLobby) return;
    uint32_t eax = ctx.eax;
    kernel::CallGuest(ctx, 0x891E0, {player, 0, 0, 0x4C, 0, 0});
    ctx.eax = eax;
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_00087880);
X86_FUNC(sub_00087880) {  // the join page's messages
    if (g_on && R32(ctx.esp + 0x10) == 0x4C) g_page = Page::kJoin;
    __imp__sub_00087880(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_000873B0);
X86_FUNC(sub_000873B0) {  // the scenario list's messages
    if (g_on && R32(ctx.esp + 0x10) == 0x4C) g_page = Page::kScenario;
    __imp__sub_000873B0(ctx, base);
}

// a page change (0x92C40, cdecl: the player's menu context, 0x44 to a page, the page, 0): a client's join page goes on
// to the lobby, not the scenario list (0x87D07; only the host chooses)
// ---- the host gone (a client): its match ended by its clock, then back to the main menu and the session ended
// ---- and this copy gone from the match (Quit from the pause menu): the session ended, the host told
void nf::HostLeftFrame(X86Context& ctx) {
    if (!g_on) return;
    const uint32_t page = nf::MenuUp() ? nf::FrontPage() : 0;
    // The host quitting the match from its pause menu: the server is this copy, so it ends with the match. Seen as the
    // pause menu over the match followed by another menu (the debriefing, the lobby, the main menu) and not the
    // settings, or by the main menu after one. The match played on for a while is no leaving (its clock ending it
    // brings the debriefing the same way), and a host at the main menu with a match made is caught below.
    if (g_host && !app::LocalTest()) {
        const int64_t now = Now();
        const bool settings = (page >> 8) == 0x4000FCu;
        if (page == kPausePage && (g_match_built || g_in_match || MatchOn())) {
            g_host_pause_at = now, g_host_play_since = 0;
        } else if (settings && g_host_pause_at) {
            g_host_pause_at = now, g_host_play_since = 0;
        } else if (!page && MatchOn()) {
            if (!g_host_play_since) g_host_play_since = now;
            if (now - g_host_play_since > 2500) g_host_pause_at = 0;
        } else {
            g_host_play_since = 0;
        }
        const bool ended = GetF(kLimit) > 0 && GetF(kPlayed) >= GetF(kLimit);
        if (g_host_pause_at && page && page != kPausePage && !settings &&
            (page == kMainMenu || (!ended && now - g_host_pause_at < 30000))) {
            g_host_pause_at = g_host_play_since = 0;
            g_in_match = false;
            g_match_built = false;
            LOGR("nightfire: LAN: the host quit the match: the server shuts down and the players are told");
            const uint32_t eax = ctx.eax;
            if (page != kMainMenu) nf::MenuGoTo(ctx, 0, kMainMenu);
            ctx.eax = eax;
            nf::NetStop();
            return;
        }
    }
    // The main menu with a match made: this copy left it. Its session stops here (kBye: the others give its place up
    // at once, not after a timeout) and nothing of the match is read once its world is gone.
    if (page == kMainMenu && (g_match_built || g_in_match) && !app::LocalTest()) {
        g_in_match = false;
        g_match_built = false;
        LOGR("nightfire: LAN: this copy left the match: the session ends");
        nf::NetStop();
        return;
    }
    // a client put out by the host (LanKick), from the running match or from the lobby, goes on as the host leaving
    // does: the match ends here, or the lobby is left for the main menu
    const bool removed = !g_host && g_removed;
    if (g_host || g_left_handled || (!g_host_left && !removed)) return;
    if (page && page != kPausePage) {  // a menu (the debriefing, the lobby; not the pause menu over the match)
        g_left_handled = true;
        g_in_match = false;
        g_match_built = false;
        const uint32_t eax = ctx.eax;
        nf::MenuGoTo(ctx, 0, kMainMenu);
        ctx.eax = eax;
        nf::NetStop();
        return;
    }
    if (R32(0x260018)) {  // in the match: its time up now (no time limit: one of a second), so it ends as a match does
        if (R32(0x260038) == 0xFFFFFFFFu) W32(0x260038, 1);
        SetF(kLimit, 1.0f);
        SetF(kPlayed, 2.0f);
    }
}

// ---- no pause in a network match ---------------------------------------------------------------------------------
// 0x6AFB0(-1): the world stands still (in multiplayer when every local player has the pause menu up: [0x262738] a
// player). In a network match the other PCs play on, so this copy must too: its player in the pause menu stays in the
// world (hit, killed, the clock running) as a split screen player in the pause menu is, and nothing drifts apart
X86_EXTERN_FUNC(__imp__sub_0006AFB0);
X86_FUNC(sub_0006AFB0) {
    // (a window of seconds, not MatchOn's one: once the world has really stopped nothing runs to renew it, and a
    // hitch while the pause menu opens would leave this copy frozen for good while the others play on)
    if (g_on && (g_in_match || Now() - g_match_seen.load() < 10000) && kernel::G<int16_t>(ctx.esp + 4) == -1) {
        ctx.eax = 0;
        ctx.esp += 4;
        return;
    }
    // online story co-op: the pause menu does not stop this copy's world either (the partner plays on)
    if (nf::OnlineCoop() && kernel::R32(0x1F6588) != 0x7000048) {
        const int16_t who = kernel::G<int16_t>(ctx.esp + 4);
        if (who == -1) {
            ctx.eax = 0;
            ctx.esp += 4;
            return;
        }
        // one player's pause sets every player's flag (0x6AF70), and a flagged player's controls are skipped
        // (0xAD520): the partner of one in the menu stood still. Only the player with the menu up stays stopped
        if (who >= 0 && who < 4) {
            constexpr uint32_t kPausedSlots = 0x262738, kSlotSize = 0x30, kContexts = 0x25F1D0, kContextSize = 0x1D8;
            bool partner_menu = false;
            for (int seat = 0; seat < 4; seat++)
                if (seat != who && R32(kContexts + uint32_t(seat) * kContextSize + 0x1BC) != 0) partner_menu = true;
            const bool own_menu = R32(kContexts + uint32_t(who) * kContextSize + 0x1BC) != 0;
            const bool flagged = kernel::G<uint8_t>(kPausedSlots + uint32_t(who) * kSlotSize) != 0;
            ctx.eax = flagged && (own_menu || !partner_menu) ? 1 : 0;
            ctx.esp += 4;
            return;
        }
    }
    __imp__sub_0006AFB0(ctx, base);
}

X86_EXTERN_FUNC(__imp__sub_00092C40);
X86_FUNC(sub_00092C40) {
    // the debriefing's Continue (after a match) goes to the scenario list: in the shared lobby, back to the lobby
    // (only the host's Match setup goes to the list, with the match being edited)
    if (g_on && g_shared_lobby && !g_editing_match && R32(ctx.esp + 8) == 0x44 && R32(ctx.esp + 12) == kScenarioPage) {
        W32(ctx.esp + 12, kLobbyPage);
        LOGR("nightfire: LAN lobby: back to the lobby after the match");
    }
    if (g_on && g_shared_lobby && R32(ctx.esp + 8) == 0x44) {
        const uint32_t next = R32(ctx.esp + 12), flags = R32(ctx.esp + 16);
        if (g_editing_match && next == kLocalCharacters) W32(ctx.esp + 12, kOptions);
        if (next == kLobbyPage && (flags & 1) && g_editing_match) {
            // Back pops the existing lobby (0x9347E). Discard the draft,
            // including any changes the bot editor saved while it was open.
            {
                std::lock_guard<std::mutex> lock(g_lock);
                std::memcpy(kernel::HostPtr(kSettings), g_settings, kSettingsSize);
                std::memcpy(kernel::HostPtr(kBotSetup), g_bot_cfg, kBotSetupSize);
            }
            W32(0x1F6588, R32(0x260040));
            if (nf::mp_bots != g_preferred_bots) {
                nf::mp_bots = g_preferred_bots;
                app::Save();
            }
            LOGR("nightfire: LAN lobby: setup cancelled");
        } else if (next == kLobbyPage && !(flags & 1)) {
            // Make the lobby a root like Main Menu. Back sends Leave (0x63)
            // and repeated trips through setup do not build up stale pages.
            const uint32_t eax = ctx.eax;
            kernel::CallGuest(ctx, 0x92BC0, {R32(ctx.esp + 4)});
            ctx.eax = eax;
            W32(ctx.esp + 16, flags | 1);
        }
    }
    if (g_on && !g_host && g_page == Page::kJoin && R32(ctx.esp + 8) == 0x44 && R32(ctx.esp + 12) == kScenarioPage) {
        W32(ctx.esp + 12, kLobbyPage);
        LOGR("nightfire: LAN lobby: a client goes from the join page to the lobby");
    }
    __imp__sub_00092C40(ctx, base);
}

// ---- combat over the network ---------------------------------------------------------------------------------------
// Each copy's players are its own: their health, deaths and respawns are the game's there. A shot of ours that hits a
// puppet (its hit record, 0x3D900 from the bot's hit list +0xAC) is not applied here: the record goes to the victim's
// copy, which puts it in its player's hit list (0x29560: list, time, contact, source) with a stand-in projectile
// whose shooter is the shooter's puppet there (the projectile's data +0x24 the shooter, +0x38 the weapon; class 5),
// so the game's own player update (0xADD00 / 0xADE00 / 0xAC0A0) takes the health and, on a death, 0xA1FC0 credits the
// shooter (the hit list's sources) and shows "Defeated by". A copy whose player died tells every copy (the score
// slot's deaths +0x08 went up; its killer's slot +0x28), which count it in their score table as the game does, so
// kills, deaths and scores agree on every copy. Puppets take no damage (their death is not played yet: the puppet
// goes where its player respawns). The records go in after the player's collisions (0xAB450), before 0xAE39F walks
// the list: the list is emptied and filled again in the player's update.
namespace {
constexpr uint32_t kHitList = 0xAC, kAddHit = 0x29560, kProjClass = 5;
constexpr uint32_t kDeaths = 0x08, kKiller = 0x28;
// records to put in a character's hit list just before its own update (the lists are emptied each frame before)
struct Pending {
    uint32_t source, time;
    uint8_t node[0x40];
};
std::map<uint32_t, std::vector<Pending>> g_pending;
void ClearPending() { g_pending.clear(); }

// a stand-in projectile for a shooter (one each, made once)
uint32_t StandIn(uint32_t shooter, uint32_t weapon_entry) {
    static std::map<uint32_t, uint32_t> made;
    uint32_t& p = made[shooter];
    if (!p) {
        p = mem::AllocHostContiguous(0x200, 16);
        std::memset(kernel::HostPtr(p), 0, 0x200);
        kernel::G<uint8_t>(p + 0xDB) = kProjClass;
        W32(p + 0xBC, p + 0x100);  // its data, after it
    }
    W32(p + 0x100 + 0x24, shooter);
    W32(p + 0x100 + 0x38, weapon_entry);
    for (int k = 0; k < 3; k++) W32(p + kPos + k * 4, R32(shooter + kPos + k * 4));
    return p;
}

uint32_t WeaponEntry(uint32_t obj) {
    uint32_t state = obj && Mapped(obj + 0xB8) ? R32(obj + 0xB8) : 0;
    int idx = Mapped(state + 0x52, 1) ? kernel::G<int8_t>(state + 0x52) : 0;
    return 0x18CFA0 + uint32_t(std::max(0, idx)) * 0x10C;
}

// a character object that is still alive (as a match ends, the score slots name freed objects for a while), else 0
uint32_t Live(uint32_t obj) { return obj && Mapped(obj, 0x100) && ActorOf(obj) ? obj : 0; }

// the object of a player (peer, local) in this copy's match: ours, or its puppet
uint32_t ObjectOf(uint8_t peer, uint8_t local) {
    if (peer == g_me.load()) return local < 10 ? Live(SlotObject(local)) : 0;
    auto it = g_slot_of.find(uint16_t(peer << 8 | local));
    return it == g_slot_of.end() || it->second < 0 || it->second >= 10 ? 0 : Live(SlotObject(it->second));
}
// a score slot's player (peer, local), false if none
// the host's clock at which we draw a victim's puppet now (what a shot of ours at it was aimed at); now when none
uint32_t ViewTime(int vslot) {
    std::lock_guard<std::mutex> lock(g_lock);
    int64_t t = Now() + g_offset.load();
    for (auto& [k, s] : g_slot_of)
        if (s == vslot) {
            if (auto it = g_remotes.find(k); it != g_remotes.end()) t -= int64_t(it->second.delay);
            break;
        }
    return uint32_t(t);
}

bool WhoIs(int slot, uint8_t& peer, uint8_t& local) {
    if (slot >= 0 && slot < kFirstBot) return peer = uint8_t(std::max(0, g_me.load())), local = uint8_t(slot), true;
    int key = PuppetKey(slot);
    if (key < 0) {  // the host's own AI bot: by its slot
        if (!g_host || slot < kFirstBot || slot >= 10 || !SlotObject(slot)) return false;
        return peer = 0, local = uint8_t(slot), true;
    }
    peer = uint8_t(key >> 8), local = uint8_t(key & 0xFF);
    return true;
}

void Queue(Event e) {  // ours: applied here as well when it is for this copy (the host's own, a client's to itself)
    const int me = g_me.load();
    if (me < 0) return;  // not seated: the host would take its origin for the host's own
    e.origin = uint8_t(me), e.id = ++g_event_id, e.time = uint32_t(Now() + g_offset.load());
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_events_out.size() >= 256) g_events_out.erase(g_events_out.begin());  // nothing is sending: the newest are kept
    g_events_out.push_back(e);
}

// a replayed shot's muzzle flash, as a bot's fire event makes it after the projectile (0x18307): the gun's muzzle
// (0x13630: its node, 0x13070: its place), a light in the weapon's colour (entry +0x54, its size +0x58; 0x6D530) and,
// unless the weapon has none (entry +0x68 & 0x2000), the flash sprite 0x2000039 turned at random (0xCD140)
void MuzzleFlash(X86Context& ctx, uint32_t obj, uint32_t entry, uint32_t origin) {
    static uint32_t buf = mem::AllocHostContiguous(0x100, 16);
    uint32_t pos = buf + 0x10, rot = buf + 0x20, mat = buf + 0x40;
    int node = int(kernel::CallGuest(ctx, 0x13630, {obj, 0, buf + 4, buf}));
    if (node >= 0) kernel::CallGuest(ctx, 0x13070, {obj, uint32_t(node), 1, pos, mat});
    else std::memcpy(kernel::HostPtr(pos), kernel::HostPtr(origin), 12);
    uint32_t color = R32(entry + 0x54);
    kernel::CallGuest(ctx, 0x6D530, {pos, color >> 16, color >> 8, color & 0xFF, R32(entry + 0x58), 0, 3, 1,
                                     0x40000000, 0, 0, 0, 0xFFFF});
    if (R32(entry + 0x68) & 0x2000) return;
    SetF(rot, 0), SetF(rot + 4, 0), SetF(rot + 8, float(std::rand()) / float(RAND_MAX) * 6.2831853f);
    kernel::CallGuest(ctx, 0xCD140, {R32(obj + 0x20), pos, rot, 0, 0x3D4CCCCD, 0x3DCCCCCD, 0x2000039, 7, 0x48403080, 1,
                                     0x80, 0x40C90FDB});
}

// a puppet whose player died on its copy: killed here too, as a bot dies (HitBot: no health at actor +0x90, then the
// message 0x42), so its AI plays the death and later respawns it (it stays where it fell meanwhile: the bot think's
// hook). The death is the victim copy's, already counted (ApplyEvents): the score slot's numbers are kept as they are
// for a while (the game would count the bot's death again, as its own)
struct Kept {
    uint8_t score[0x1C];
    int16_t killer;
    int64_t until;
};
std::map<int, Kept> g_kept;
void KillPuppet(X86Context& ctx, uint32_t obj, int slot) {
    static uint32_t h = mem::AllocHostContiguous(16, 16);
    if (!(kernel::CallGuest(ctx, 0x2FAC0, {obj, h}) & 0xFF)) {
        LOGR("nightfire: LAN: puppet slot %d: no handle", slot);
        return;
    }
    uint32_t actor = R32(h + 4);
    if (!actor || !Mapped(actor, 0x100) || GetF(actor + 0x90) <= 0) {
        LOGR("nightfire: LAN: puppet slot %d: actor %08X health %.1f", slot, actor,
             actor && Mapped(actor, 0x100) ? GetF(actor + 0x90) : 0.0f);
        return;
    }
    SetF(actor + 0x90, 0);
    kernel::CallGuest(ctx, 0x4E320, {R32(h + 0xC), 0x42, 0});
    static int said = 0;
    if (said++ < 10) LOGR("nightfire: LAN: puppet slot %d killed (its player died)", slot);
}
void KeepScores() {
    for (auto it = g_kept.begin(); it != g_kept.end();) {
        uint32_t v = kScores + uint32_t(it->first) * kSlotSize;
        if (std::memcmp(kernel::HostPtr(v), it->second.score, 0x1C) ||
            kernel::G<int16_t>(v + kKiller) != it->second.killer) {
            std::memcpy(kernel::HostPtr(v), it->second.score, 0x1C);
            kernel::G<int16_t>(v + kKiller) = it->second.killer;
        }
        it = Now() > it->second.until ? g_kept.erase(it) : std::next(it);
    }
}

// NF_LAN_BADHIT=1 (diagnostic): every hit of ours sent with its contact 6 m off, as a cheat or a stale aim would make it
void BadHitTest(Event& e) {
    static const bool on = [] { const char* e2 = std::getenv("NF_LAN_BADHIT"); return e2 && *e2 == '1'; }();
    if (!on) return;
    float x;
    std::memcpy(&x, e.node + 0x30, 4);
    x += 6.0f;
    std::memcpy(e.node + 0x30, &x, 4);
}

// lag compensation: does a hit's contact lie on our player (or the host's bot) as it was when its shooter saw it?
// The player's place then is read from the history; the contact must be within the body there: horizontally within
// kBodyRadius, vertically from the feet up to the head (lower by a crouch). A player with no history (just spawned)
// or a hit too old to rewind is taken as it is. NF_LAN_LAGCOMP=0 turns it off.
constexpr int64_t kSlack = 250;  // ms either side of the view time a hit may match
constexpr float kBodyRadius = 1.0f, kFeet = -1.4f, kHead = 0.7f;  // metres from the object's place (honest hits: within 0.4 out, -0.9..-0.4 up; head +0.5)
bool HitPlausible(const Event& e) {
    static const bool on = [] { const char* v = std::getenv("NF_LAN_LAGCOMP"); return !(v && *v == '0'); }();
    if (!on) return true;
    std::lock_guard<std::mutex> lock(g_lock);
    auto it = g_past.find(e.victim_local);
    if (it == g_past.end() || it->second.size() < 2) return true;
    const auto& h = it->second;
    const int64_t t = int64_t(e.view_time), now = Now() + g_offset.load();
    if (t < h.front().time || t > now + 100) return true;  // beyond what is kept (or a clock off): not judged
    float c[3];
    std::memcpy(c, e.node + 0x30, 12);
    if (!std::isfinite(c[0]) || !std::isfinite(c[1]) || !std::isfinite(c[2])) return true;
    // the body's place at the view time (interpolated), and the closest it came to the contact within kSlack of it
    // (the clocks of two copies agree only to a few tens of ms, and the shooter's puppet is eased and extrapolated)
    Past at = h.back();
    for (size_t i = 1; i < h.size(); i++)
        if (h[i].time >= t) {
            const Past &a = h[i - 1], &b = h[i];
            const float f = float(t - a.time) / float(std::max<int64_t>(1, b.time - a.time));
            for (int k = 0; k < 3; k++) at.pos[k] = a.pos[k] + (b.pos[k] - a.pos[k]) * f;
            at.crouch = a.crouch + (b.crouch - a.crouch) * f;
            break;
        }
    float horizontal = std::hypot(c[0] - at.pos[0], c[2] - at.pos[2]), dy = c[1] - at.pos[1];
    int64_t seen_at = t;
    for (const Past& p : h) {
        if (std::abs(p.time - t) > kSlack) continue;
        const float d = std::hypot(c[0] - p.pos[0], c[2] - p.pos[2]);
        if (d < horizontal) horizontal = d, dy = c[1] - p.pos[1], at.crouch = p.crouch, seen_at = p.time;
    }
    const bool ok = horizontal <= kBodyRadius && dy >= kFeet && dy <= kHead - at.crouch;
    static int said = 0;
    if (said++ < 40 || !ok)
        LOGR("nightfire: LAN: hit on %u rewound %lld ms: contact %.2f out, %.2f up (crouch %.2f, body there %+lld ms): %s",
             e.victim_local, (long long)(now - t), horizontal, dy, at.crouch, (long long)(seen_at - t),
             ok ? "kept" : "DROPPED, not on the body then");
    return ok;
}

void ApplyEvents(X86Context& ctx) {
    KeepScores();
    std::deque<Event> in;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        in.swap(g_events_in);
    }
    for (const Event& e : in) {
        // the weapon becomes a guest address (the table 0x18CFA0, 0x10C an entry, an int8 index in the game): one past
        // it, from a broken or hostile packet (the host's port is public when published), would hand the game's shot
        // and hit code a pointer into anything
        if (e.weapon >= 0x80) continue;
        uint32_t victim = ObjectOf(e.victim_peer, e.victim_local);
        uint32_t killer = e.killer_peer == 0xFF ? 0 : ObjectOf(e.killer_peer, e.killer_local);
        if (!victim && e.kind != kShotEvent) continue;
        uint32_t eax = ctx.eax;
        if (e.kind == kHitEvent && e.victim_peer == g_me.load()) {
            if (!killer) continue;
            if (!HitPlausible(e)) continue;
            if (const int64_t age = Now() + g_offset.load() - int64_t(e.time); age > kMaxHitAge) {
                static int said = 0;
                if (said++ < 10) LOGR("nightfire: LAN: a hit by %u:%u came %lld ms late: dropped", e.killer_peer,
                                      e.killer_local, (long long)age);
                continue;
            }
            uint32_t src = StandIn(killer, 0x18CFA0 + uint32_t(e.weapon) * 0x10C), time;
            std::memcpy(&time, e.node + 4, 4);  // the record's +0xC
            Pending p{src, time, {}};
            std::memcpy(p.node, e.node, 0x40);
            g_pending[victim].push_back(p);  // a player: after its collisions (0xAB450); a bot: before its think
            static int said = 0;
            float dmg;
            std::memcpy(&dmg, e.node, 4);
            uint32_t data = R32(victim + 0xBC);
            if (said++ < 20) LOGR("nightfire: LAN: hit by %u:%u (%.1f damage, zone %u), health %.1f", e.killer_peer,
                                  e.killer_local, dmg, unsigned(e.node[0x3E]) | unsigned(e.node[0x3F]) << 8,
                                  data && Mapped(data, 0x828) ? GetF(data + 0x824) : -1.0f);
        } else if (e.kind == kShotEvent && e.killer_peer != g_me.load()) {
            // another copy's player fired: the same round from its puppet (its tracer and sound; it does no harm here)
            uint32_t shooter = killer;
            if (!shooter) continue;
            static uint32_t vec = mem::AllocHostContiguous(32, 16);
            std::memcpy(kernel::HostPtr(vec), e.node, 24);
            uint16_t snd;
            std::memcpy(&snd, e.node + 24, 2);
            g_replaying = true;
            uint32_t entry = 0x18CFA0 + uint32_t(e.weapon) * 0x10C;
            uint32_t made = kernel::CallGuest(ctx, 0x211F0, {0xFFFFFFFF, shooter, shooter, entry, vec, vec + 12, snd});
            g_replaying = false;
            if (made) MuzzleFlash(ctx, shooter, entry, vec);
            static const char* flash_shots = std::getenv("NF_FLASH_SHOTS");  // diagnostic: a picture of each flash
            static int flashes = 0;
            uint32_t me = Live(SlotObject(0));
            float dx = me ? GetF(me + kPos) - GetF(shooter + kPos) : 99, dz = me ? GetF(me + kPos + 8) - GetF(shooter + kPos + 8) : 99;
            if (made && flash_shots && flashes < 8 && dx * dx + dz * dz < 100)  // the shooter within 10 m
                if (FILE* sf = std::fopen("shot", "w"))
                    std::fprintf(sf, "%s\\flash_%d.png\n", flash_shots, ++flashes), std::fclose(sf);
            static int said = 0;
            if (said++ < 5) LOGR("nightfire: LAN: shot replayed from slot %d (weapon %u): projectile %08X", SlotOf(shooter), e.weapon, made);
        } else if (e.kind == kDeathEvent && e.victim_peer != g_me.load()) {
            // the scores as the victim's copy counted them (0xA2211-0xA230E): the killer's kills, streak and score,
            // the victim's deaths and killer; a death of one's own costs a kill and a point
            int vslot = SlotOf(victim), kslot = killer ? SlotOf(killer) : -1;
            if (vslot < 0) continue;
            uint32_t v = kScores + uint32_t(vslot) * kSlotSize;
            W32(v + kDeaths, R32(v + kDeaths) + 1);
            kernel::G<int16_t>(v + kKiller) = int16_t(kslot);
            bool points = R32(0x260028) == 0;
            if (kslot >= 0 && kslot != vslot) {
                uint32_t k = kScores + uint32_t(kslot) * kSlotSize;
                W32(k + 0x04, R32(k + 0x04) + 1), W32(k + 0x10, R32(k + 0x10) + 1);
                if (points) SetF(k + 0x18, GetF(k + 0x18) + 1);
            } else {
                W32(v + 0x04, R32(v + 0x04) - 1), W32(v + 0x10, 0);
                if (points) SetF(v + 0x18, GetF(v + 0x18) - 1);
            }
            LOGR("nightfire: LAN: %u:%u died (slot %d, by slot %d)", e.victim_peer, e.victim_local, vslot, kslot);
            if (vslot >= kFirstBot && nf::LanPuppet(victim)) {
                Kept k{};
                std::memcpy(k.score, kernel::HostPtr(v), 0x1C);
                k.killer = kernel::G<int16_t>(v + kKiller);
                k.until = Now() + 4000;
                g_kept[vslot] = k;
                KillPuppet(ctx, victim, vslot);
            }
        }
        ctx.eax = eax;
    }
}

// a character's pending records into its hit list (from its update's hook, before the update)
void Inject(X86Context& ctx, uint32_t obj) {
    auto it = g_pending.find(obj);
    if (it == g_pending.end()) return;
    uint32_t eax = ctx.eax;
    for (const Pending& p : it->second) {
        uint32_t node = kernel::CallGuest(ctx, kAddHit, {obj + kHitList, p.time, 0, p.source});
        if (node) std::memcpy(kernel::HostPtr(node + 8), p.node, 0x40);
    }
    ctx.eax = eax;
    g_pending.erase(it);
}

// a hit from the network on the host's AI bot, after its think: in its hit list (a death's credit reads the sources
// there) and through the bots' damage as their hit handler does (0x5DCE8): 0x3D900 with the bot's handle (0x2FAC0:
// object, actor, [object+0x20], actor+0xEC), then at no health the message 0x42 (0x4E320: handle +0xC, 0x42, 0)
void HitBot(X86Context& ctx, uint32_t obj) {
    auto it = g_pending.find(obj);
    if (it == g_pending.end()) return;
    static uint32_t h = mem::AllocHostContiguous(16, 16);
    uint32_t eax = ctx.eax;
    if (kernel::CallGuest(ctx, 0x2FAC0, {obj, h}) & 0xFF)
        for (const Pending& p : it->second) {
            uint32_t node = kernel::CallGuest(ctx, kAddHit, {obj + kHitList, p.time, 0, p.source});
            if (!node) continue;
            std::memcpy(kernel::HostPtr(node + 8), p.node, 0x40);
            uint32_t actor = R32(h + 4);
            if (!Mapped(actor, 0x100)) continue;
            float before = GetF(actor + 0x90);
            kernel::CallGuest(ctx, 0x3D900, {h, node, 0x3F800000});
            float after = GetF(actor + 0x90);
            if (before > 0 && after <= 0) kernel::CallGuest(ctx, 0x4E320, {R32(h + 0xC), 0x42, 0});
            uint32_t sd = R32(p.source + 0xBC);  // its shooter (a puppet here): the kill's if the bot dies of it
            g_net_hitter[SlotOf(obj) & 15] = {SlotOf(sd ? R32(sd + 0x24) : 0), Now()};
            static int said = 0;
            if (said++ < 5) LOGR("nightfire: LAN: bot slot %d hit from the network: health %.1f -> %.1f", SlotOf(obj), before, after);
        }
    ctx.eax = eax;
    g_pending.erase(it);
}

// our rounds in a puppet's hit list (before its think; a bot's list is handled by its AI's messages, which a puppet's
// AI did not always take): each to the victim's copy, its damage zeroed here; our player's shot shows its hit mark
void CollectHits(X86Context& ctx, uint32_t obj) {
    int vslot = SlotOf(obj);
    uint8_t vpeer, vlocal;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!WhoIs(vslot, vpeer, vlocal)) return;
    }
    for (uint32_t n = R32(obj + kHitList), guard = 0; n && guard < 64; n = R32(n + 4), guard++) {
        uint32_t src = R32(n + 0x4C);
        if (!src || kernel::G<uint8_t>(src + 0xDB) != kProjClass || R32(src + 0xBC) == src + 0x100) continue;
        if (!(GetF(n + 8) > 0)) continue;  // sent already, or harmless
        uint32_t pdata = R32(src + 0xBC), shooter = pdata ? R32(pdata + 0x24) : 0;
        int sslot = SlotOf(shooter);
        uint8_t kpeer, klocal;
        bool ours = sslot >= 0 && !nf::LanPuppet(shooter);  // (it locks)
        if (ours) {
            std::lock_guard<std::mutex> lock(g_lock);
            ours = WhoIs(sslot, kpeer, klocal);
        }
        if (ours) {
            Event e{};
            e.kind = kHitEvent, e.victim_peer = vpeer, e.victim_local = vlocal;
            e.killer_peer = kpeer, e.killer_local = klocal;
            uint32_t entry = pdata ? R32(pdata + 0x38) : 0;
            e.weapon = uint16_t(entry >= 0x18CFA0 ? (entry - 0x18CFA0) / 0x10C : 0);
            std::memcpy(e.node, kernel::HostPtr(n + 8), 0x40);
            e.view_time = ViewTime(vslot);
            BadHitTest(e);
            Queue(e);
            nf::BloodHit(ctx, obj, n);
            if (sslot < kFirstBot) nf::LanHitMark(sslot, kernel::G<uint16_t>(n + 0x46) == 5);
            static int said = 0;
            if (said++ < 5) LOGR("nightfire: LAN: our slot %d hit %u:%u: sent to its copy", sslot, vpeer, vlocal);
        }
        SetF(n + 8, 0);
    }
}

// our players' deaths (the score slot's deaths went up): to every copy
void WatchDeaths() {
    static uint32_t deaths[10] = {};
    static bool was_on = false;
    bool on = MatchOn();
    for (int i = 0; i < 10; i++) {
        uint32_t d = R32(kScores + uint32_t(i) * kSlotSize + kDeaths);
        bool ours = i < kFirstBot ? i < int(R32(kHumans)) : g_host && SlotObject(i) && !nf::LanPuppet(SlotObject(i));
        if (on && was_on && SlotObject(i) && d > deaths[i] && ours) {
            Event e{};
            e.kind = kDeathEvent, e.victim_peer = uint8_t(std::max(0, g_me.load())), e.victim_local = uint8_t(i);
            e.killer_peer = e.killer_local = 0xFF;
            int by = kernel::G<int16_t>(kScores + uint32_t(i) * kSlotSize + kKiller);
            NetHitter& nh = g_net_hitter[i];
            if (i >= kFirstBot && (by < 0 || by == i) && nh.slot >= 0 && Now() - nh.when < 2000) {
                // a host's bot killed by a hit from the network, counted as its own death: the kill is the hitter's
                uint32_t v = kScores + uint32_t(i) * kSlotSize, k = kScores + uint32_t(nh.slot) * kSlotSize;
                bool points = R32(0x260028) == 0;
                W32(v + 0x04, R32(v + 0x04) + 1);
                if (points) SetF(v + 0x18, GetF(v + 0x18) + 1), SetF(k + 0x18, GetF(k + 0x18) + 1);
                W32(k + 0x04, R32(k + 0x04) + 1), W32(k + 0x10, R32(k + 0x10) + 1);
                kernel::G<int16_t>(v + kKiller) = int16_t(nh.slot);
                by = nh.slot, nh.slot = -1;
            }
            if (by >= 0 && by != i) WhoIs(by, e.killer_peer, e.killer_local);
            Queue(e);
            LOGR("nightfire: LAN: slot %d died (killer slot %d), told the others", i, by);
        }
        deaths[i] = d;
    }
    was_on = on;
}

// ---- puppets' legs: the bots' posture requests (0x341C0: node, variant, ?, ?, ?, ?, {object, data}*) are refused for
// a puppet; before its think we ask for standing (0x0A), walking (0x08), running (0x1E) or sprinting (0x1F) by its
// speed over the network, and the think's last step (0x35CB0) plays it
}  // namespace

namespace nf {
// from src/game/hit_feedback.cpp before 0x3D900 (the pair {victim, data}, the hit record): 0 the game's, 1 refused,
// 2 refused, a hit of ours on a puppet sent to its copy (the hit mark shown)
int LanDamage(uint32_t pair, uint32_t hit) {
    if (!g_on || !pair || !hit) return 0;
    uint32_t victim = R32(pair);
    int vslot = SlotOf(victim);
    if (vslot < kFirstBot) return 0;
    uint32_t proj = R32(hit + 0x4C);
    if (proj && R32(proj + 0xBC) == proj + 0x100) return 0;  // a stand-in's record: a hit from the network, applied
    uint32_t pdata = proj ? R32(proj + 0xBC) : 0, shooter = pdata ? R32(pdata + 0x24) : 0;
    int sslot = SlotOf(shooter);
    bool shooter_puppet = shooter && nf::LanPuppet(shooter);
    if (!nf::LanPuppet(victim)) return shooter_puppet ? 1 : 0;  // the host's own bot: the game's, but replayed rounds
    return 1;  // a puppet takes nothing here (our rounds' records were sent before its think: CollectHits)
    (void)sslot;
    uint8_t vpeer, vlocal, kpeer, klocal;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!WhoIs(vslot, vpeer, vlocal) || !WhoIs(sslot, kpeer, klocal)) return 1;
    }
    Event e{};
    e.kind = kHitEvent, e.victim_peer = vpeer, e.victim_local = vlocal;
    e.killer_peer = kpeer, e.killer_local = klocal;
    uint32_t entry = pdata ? R32(pdata + 0x38) : 0;
    e.weapon = uint16_t(entry >= 0x18CFA0 ? (entry - 0x18CFA0) / 0x10C : 0);
    std::memcpy(e.node, kernel::HostPtr(hit + 8), 0x40);
    e.view_time = ViewTime(vslot);
    BadHitTest(e);
    Queue(e);
    static int said = 0;
    if (said++ < 5) LOGR("nightfire: LAN: our slot %d hit %u:%u: sent to its copy", sslot, vpeer, vlocal);
    return sslot < kFirstBot ? 2 : 1;  // our player's hit: its mark
}

// the pause screen's SUICIDE in a match (src/game/pc_settings_item.cpp): the local player's own death, through the
// game's own path: a lethal record from the player's own stand-in projectile goes into its hit list just before its
// next update (Inject), so the death, the respawn and the score (a death of one's own costs a point) are the game's,
// and the other copies hear of it from WatchDeaths. false when there is no one to kill (dead already, or none)
bool Suicide(uint32_t player) {
    if (player >= uint32_t(kFirstBot)) return false;
    uint32_t obj = Live(SlotObject(int(player)));
    if (!obj || g_pending.count(obj)) return false;
    uint32_t data = R32(obj + 0xBC);
    if (!Mapped(data, 0x828) || !(GetF(data + 0x824) > 0)) return false;
    Pending p{StandIn(obj, WeaponEntry(obj)), 0x3F800000, {}};
    const float damage = 100000.0f;
    std::memcpy(p.node, &damage, 4);
    std::memcpy(p.node + 4, &p.time, 4);  // the record's +0xC: the hit's place along its ray, 1.0 as a touch
    for (int k = 0; k < 3; k++) std::memcpy(p.node + 8 + k * 4, kernel::HostPtr(obj + kPos + k * 4), 4);  // where
    const uint16_t any_zone = 0xFFFF;  // no zone: the damage as it is (no head or limb scale)
    std::memcpy(p.node + 0x3E, &any_zone, 2);
    g_pending[obj].push_back(p);
    LOGR("nightfire: Suicide: player %u (health %.1f)", player, GetF(data + 0x824));
    return true;
}
}  // namespace nf

X86_EXTERN_FUNC(__imp__sub_000341C0);
X86_FUNC(sub_000341C0) {  // a bot's posture request
    uint32_t pair = R32(ctx.esp + 0x1C);
    if (!g_own_posture && g_on && pair && nf::LanPuppet(R32(pair))) {
        ctx.eax = 0;
        ctx.esp += 4;
        return;
    }
    __imp__sub_000341C0(ctx, base);
}

// NF_LAN_TEST (diagnostics): "aim" turns player 1 to the nearest puppet each frame ("aimbot": of the host's bots); "meet" stands player 1 5 m in
// front of the first puppet, facing it, once a second
namespace {
void TestFrame() {
    static std::string test = [] {
        const char* e = std::getenv("NF_LAN_TEST");
        return std::string(e ? e : "");
    }();
    // lan_test (lan_test2 for --instance 2; diagnostic): a file in the game's folder naming the test, read each
    // second ("off" none)
    static const std::string file = app::Instance() > 1 ? "lan_test" + std::to_string(app::Instance()) : "lan_test";
    static int64_t read_at = 0;
    if (Now() - read_at > 1000) {
        read_at = Now();
        if (FILE* f = std::fopen(file.c_str(), "r")) {
            char name[32] = {};
            if (std::fscanf(f, "%31s", name) == 1) test = std::strcmp(name, "off") ? name : "";
            std::fclose(f);
        }
    }
    if (test.empty() || !MatchOn()) return;
    uint32_t me = SlotObject(0);
    if (!me) return;
    uint32_t best = 0;
    float bd = 1e9f;
    for (int s = kFirstBot; s < 10; s++) {
        uint32_t o = SlotObject(s);
        if (!o || !nf::LanPuppet(o) || (PuppetKey(s) >> 8) == kOpen) continue;  // not an open place
        if ((test == "aimbot" || test == "huntbot") && (PuppetKey(s) & 0xFF) < kFirstBot) continue;  // the host's AI bots only
        float dx = GetF(o + kPos) - GetF(me + kPos), dz = GetF(o + kPos + 8) - GetF(me + kPos + 8);
        if (dx * dx + dz * dz < bd) bd = dx * dx + dz * dz, best = o;
    }
    if (!best) return;
    if (test == "huntbot") {  // before it, 5 m away, once a second; then aimed as "aim"
        static int64_t last = 0;
        if (Now() - last > 1000) {
            last = Now();
            float yaw = GetF(best + kYaw);
            SetF(me + kPos, GetF(best + kPos) + std::sin(yaw) * 5);
            SetF(me + kPos + 4, GetF(best + kPos + 4));
            SetF(me + kPos + 8, GetF(best + kPos + 8) + std::cos(yaw) * 5);
        }
    }
    if (test == "aim" || test == "aimbot" || test == "huntbot") {
        float dx = GetF(best + kPos) - GetF(me + kPos), dz = GetF(best + kPos + 8) - GetF(me + kPos + 8);
        float dy = GetF(best + kPos + 4) - GetF(me + kPos + 4);  // feet to feet: the chest from the eye is about as low
        SetF(me + kYaw, std::atan2(dx, dz));
        if (uint32_t actor = ActorOf(me))  // the pitch: a quarter turn up is 1 (mouse.cpp)
            SetF(actor + 0x838, std::atan2(dy - 0.5f, std::sqrt(dx * dx + dz * dz)) / 1.5707964f), kernel::G<uint8_t>(actor + 0xF0) = 1;
        static int n = 0;
        if (n++ % 120 == 0)
            LOGR("nightfire: LAN test: aim at the puppet %.1f m away, %.1f m up", std::sqrt(dx * dx + dz * dz), dy);
    } else if (test == "meet") {
        static int64_t last = 0;
        if (Now() - last < 1000) return;
        last = Now();
        float yaw = GetF(best + kYaw);
        SetF(me + kPos, GetF(best + kPos) + std::sin(yaw) * 5);
        SetF(me + kPos + 4, GetF(best + kPos + 4));
        SetF(me + kPos + 8, GetF(best + kPos + 8) + std::cos(yaw) * 5);
        SetF(me + kYaw, yaw + 3.14159265f);
    }
}
}  // namespace

// a player's movement and collisions (0xAB450, cdecl: the object; from 0xAE27E): its hit list was emptied and filled
// again here, and 0xAE39F walks it next: the records from the network go in now
X86_EXTERN_FUNC(__imp__sub_000AB450);
X86_FUNC(sub_000AB450) {
    uint32_t obj = R32(ctx.esp + 4);
    __imp__sub_000AB450(ctx, base);
    nf::CoopHits(obj);  // story co-op: the other player's rounds (friendly fire)
    if (g_on) {
        // a round from a puppet (another copy's shot, replayed for its tracer) does nothing: its copy sends the hits
        for (uint32_t n = R32(obj + kHitList), guard = 0; n && guard < 64; n = R32(n + 4), guard++) {
            uint32_t src = R32(n + 0x4C);
            if (!src || kernel::G<uint8_t>(src + 0xDB) != kProjClass || R32(src + 0xBC) == src + 0x100) continue;
            uint32_t data = R32(src + 0xBC);
            if (data && nf::LanPuppet(R32(data + 0x24))) W32(n + 8, 0);
        }
    }
    Inject(ctx, obj);  // (also the pause screen's SUICIDE in a match with bots or split screen: nf::Suicide)
}

// ---- everything unlocked in network play: the game's own "all unlocked" byte (0x25D79E: a locked entry can be chosen,
// 0x874DA, 0x87809 ...) and each entry's own unlock byte in its list (+0x10 of 0x18-byte entries, what the lists draw
// dimmed and call locked: 0x17C580 12, the maps 0x17C6A0 8, 0x17C760 3, the scenarios 0x17C7A8 13, the characters
// 0x17C8E0 29; one run of tables to 0x17CB98) are set while a session is on and put back after. The profile (0x19A10
// saves them, 0x19B05) is saved with the player's own; a profile loaded meanwhile is taken as the player's own.
namespace {
constexpr uint32_t kUnlockAll = 0x25D79E, kUnlockTables = 0x17C580, kUnlockEnd = 0x17CB98, kEntry = 0x18;
bool g_unlocking = false;
std::vector<std::pair<uint32_t, uint8_t>> g_own_unlocks;  // each byte and the player's own value

std::vector<uint32_t> UnlockBytes() {
    std::vector<uint32_t> v = {kUnlockAll};
    for (uint32_t a = kUnlockTables; a < kUnlockEnd; a += kEntry) v.push_back(a + 0x10);
    return v;
}
void PutOwn(bool own) {
    for (auto& [a, v] : g_own_unlocks) kernel::G<uint8_t>(a) = own ? v : 1;
}

void Unlocks() {
    if (g_on) {
        if (!g_unlocking) {
            g_unlocking = true;
            g_own_unlocks.clear();
            for (uint32_t a : UnlockBytes()) g_own_unlocks.push_back({a, kernel::G<uint8_t>(a)});
            LOGR("nightfire: LAN: everything unlocked for network play (%zu entries; the profile keeps its own)",
                 g_own_unlocks.size());
        } else {
            for (auto& [a, v] : g_own_unlocks)  // a profile loaded meanwhile: its own
                if (kernel::G<uint8_t>(a) != 1) v = kernel::G<uint8_t>(a);
        }
        PutOwn(false);
    } else if (g_unlocking) {
        g_unlocking = false;
        PutOwn(true);
        LOGR("nightfire: LAN: unlocks as the profile has them again");
    }
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_00019A10);
X86_FUNC(sub_00019A10) {  // the profile saved: with the player's own unlocks, not network play's
    if (g_unlocking) PutOwn(true);
    __imp__sub_00019A10(ctx, base);
    if (g_unlocking) PutOwn(false);
}

// The F1 Online page's view of LAN play (src/game/online_page.cpp): who is in, and the host putting a PC out
namespace nf {
void OpenNetworkLobby(X86Context& ctx, uint32_t player) {
    if (!g_on || !modern_menus || menu_theme == 1) return MenuGoTo(ctx, player, kLocalJoin);
    g_shared_lobby = true;
    g_editing_match = false;
    g_setup_focused = g_host;
    // The original two local join pages initialize four controller records
    // (0x879E5, 0x88327). Online uses this PC's active name and one confirmed
    // player, with the same default side and zero health handicap.
    std::memset(kernel::HostPtr(kJoined), 0, 4 * kJoinSize);
    for (uint32_t i = 0; i < 4; ++i) {
        kernel::G<uint8_t>(kJoined + kJoinSize * i + 12) = uint8_t(i);
        kernel::G<uint8_t>(0x1FE826 + 0x158 * i) = uint8_t(i);
    }
    kernel::G<uint8_t>(kJoined) = kernel::G<uint8_t>(kJoined + 1) = 1;
    W32(kJoined + kJoinTeam, 1);
    W32(kHumanCount, 1);
    W32(0x17D54C, 0);  // normal menu transitions
    if (g_host) {
        // The first trip to Multiplayer has no selected map. Use the first
        // entry (Skyrail) until the host chooses another one.
        bool valid = false;
        for (int i = 0; i < kMapCount; ++i)
            valid |= R32(kMapTable + i * 0x18 + 12) == R32(0x260040);
        if (!valid) W32(0x260040, R32(kMapTable + 12));
        W32(0x1F6588, R32(0x260040));
        SetBots(ctx, R32(0x260040) == 0x0700004B ? 0 : mp_bots);
    }
    LOGR("nightfire: LAN: opening shared lobby as %s (scenario %08X map %08X)", g_host ? "host" : "client",
         R32(0x26003C), R32(0x260040));
    MenuGoTo(ctx, player, kLobbyPage);
}
bool SharedLobby() { return g_on && g_shared_lobby; }
bool LobbySetupFocused() { return g_setup_focused; }
void FocusLobbySetup(bool setup) { g_setup_focused = setup; }
std::string LobbyStartBlock() {
    std::lock_guard<std::mutex> lock(g_lock);
    return StartBlock();
}
std::string MultiplayerName() { return PlayerName(); }
void LobbyCharacter(int step) { g_char_step = step; }
void LobbyPickCharacter(int id) {
    if (id >= 0 && id < kCharacterCount) g_char_pick = id;
}
std::string CharacterName(int id) {
    std::lock_guard<std::mutex> lock(g_lock);
    return id >= 0 && size_t(id) < g_character_names.size() ? g_character_names[size_t(id)] : std::string();
}
void SetMultiplayerName(const std::string& name) { SaveName(CleanName(name), true); }
std::string LobbyHint() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_on && g_page == Page::kLobby ? g_lobby_hint : std::string();
}
LanState LanStatus() {
    std::lock_guard<std::mutex> lock(g_lock);
    LanState st;
    st.on = g_on, st.host = g_host, st.me = g_me.load(), st.port = g_port;
    st.ready = g_ready;
    st.failed = g_bind_failed;
    if (!st.on) return st;
    st.full = g_full;
    st.removed = g_removed;
    st.host_left = g_host_left;
    st.in_match = g_in_match;
    st.next_round = !g_host && !g_in_match && st.me >= 0 && Now() - g_roster_heard < 1500 &&
                    g_roster_id != g_joined_id && !g_roster.empty();
    if (g_host) {
        st.players = int(ConnectedPlayers());
        st.can_start = st.players <= nf::slots::kCapacity && HostReadiness().all();
    }
    const bool live = (st.in_match || st.next_round) && !g_roster.empty();
    if (st.me >= 0 && (g_seats.sequence || !g_lobby.empty() || live)) {
        uint32_t scenario = 0;
        if (g_have_settings) std::memcpy(&scenario, g_settings + (0x26003C - kSettings), sizeof scenario);
        for (const auto& key : g_seats.seats) {
            LanSlot slot;
            slot.number = int(st.slots.size()) + 1;
            if (key.peer != kOpen) {
                slot.peer = key.peer;
                slot.local = key.local;
                slot.playing = live && std::any_of(g_roster.begin(), g_roster.end(), [&](const Named& m) {
                    return m.peer == key.peer && m.local == key.local;
                });
                const auto& names = slot.playing ? g_roster : g_lobby;
                for (size_t i = 0; i < names.size(); ++i) {
                    if (names[i].peer != key.peer || names[i].local != key.local) continue;
                    slot.name = ShownName(names[i], i);
                    const Named& m = names[i];
                    if (scenario & kTeams) slot.team = m.team;
                    if (m.character < kCharacterCount) slot.character_id = m.character;
                    if (m.character < g_character_names.size()) slot.character = g_character_names[m.character];
                    if (!slot.playing && m.peer != 0 && m.local < 4)  // ready in the lobby (the host's own start it)
                        slot.ready = g_host ? (g_peer_ready.count(m.peer) && (g_peer_ready.at(m.peer) >> m.local & 1))
                                   : m.peer == g_me.load() ? (g_my_ready >> m.local & 1) != 0
                                                           : (i < 64 && (g_lobby_ready >> i & 1));
                    break;
                }
                if (slot.name.empty()) slot.name = key.bot() ? "Bot" : "Player " + std::to_string(slot.number);
            }
            st.slots.push_back(std::move(slot));
        }
    }
    if (g_host) {
        const int64_t now = Now();
        for (const auto& [peer, c] : g_clients) {
            LanPeerInfo p;
            p.peer = peer;
            p.address = std::string(inet_ntoa(c.addr.sin_addr)) + ":" + std::to_string(ntohs(c.addr.sin_port));
            p.silent_ms = int(now - c.heard);
            auto it = g_infos.find(peer);
            if (it != g_infos.end() && !it->second.empty()) p.name = it->second.front().name;
            st.peers.push_back(p);
        }
    }
    return st;
}

bool LanKick(int peer, const std::string& address) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_host || peer <= 0) return false;
    auto c = g_clients.find(peer);
    if (c == g_clients.end()) return false;
    // The player may have left and the same peer number been reused during confirmation.
    const auto& addr = c->second.addr;
    if (address != std::string(inet_ntoa(addr.sin_addr)) + ":" + std::to_string(ntohs(addr.sin_port))) return false;
    g_banned.push_back(c->second.addr);
    Header removed{kMagic, kRemoved, 0, 0, 0, uint32_t(Now())};
    Out(addr, (const char*)&removed, sizeof removed);
    LOGR("nightfire: LAN: client %d put out of the match by the host (%s)", peer, inet_ntoa(c->second.addr.sin_addr));
    for (auto l = g_latest.begin(); l != g_latest.end();) l = (l->first >> 8) == peer ? g_latest.erase(l) : std::next(l);
    g_peer_ready.erase(peer);
    g_infos.erase(peer);
    g_clients.erase(c);
    if (!g_in_match) {
        g_lobby = LobbyList();
        g_seats.seats = AssignSlots();
    }
    g_send_now = true;
    return true;
}
}  // namespace nf
