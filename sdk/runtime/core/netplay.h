#pragma once
// LAN play for a title without a network mode of its own: every copy runs the whole game in lockstep, and only the
// controllers travel (UDP). Each frame waits for every player's controller of that frame; the title's clocks count
// frames instead of time, so each copy computes the same game from the same inputs. Player N plays controller N.
//
// Who hosts and who joins: XBE_NETPLAY (the environment, first) or the settings' netplay. "host[:port]" waits for
// XBE_NETPLAY_PLAYERS / netplay_players (2 to 4, default 2) players; "join[:port]" joins the settings' join_ip;
// "address[:port]" joins that host (port 27015 by default). XBE_NETPLAY_DELAY / netplay_delay: frames of input delay
// (default 2). XBE_NETPLAY_SIM=delay,jitter,loss (ms, ms, %; diagnostic) holds and drops this copy's outgoing packets
// as a slow network would. Both copies must start from the same saved data for the menus to match.
#include <cstdint>
#include <string>
#include <vector>

#include "core/input.h"

namespace netplay {

constexpr uint16_t kPort = 27015;  // the host's UDP port without one in XBE_NETPLAY

void SetDefaultPort(uint16_t port);  // optional per-title override for hosting, joining and discovery
uint16_t SessionPort();              // negotiated port, or the configured default before startup
// LAN discovery: a host waiting in its lobby answers a "who hosts?" broadcast on its port
struct FoundHost {
    std::string name;     // the host PC's name
    std::string address;  // its IPv4 address, as heard (dotted)
    uint16_t port = kPort;
    int players = 2, joined = 1;  // the players it waits for, those in (itself counted)
};
// the hosts waiting in their lobby on this network, heard in the last three seconds; the first call starts the search
// (a broadcast each second, on a thread of its own), which runs until StopFindingHosts
std::vector<FoundHost> FindHosts();
void StopFindingHosts();
// this PC's IPv4 addresses on its networks (no loopback), the one with a gateway (the router's network) first
std::vector<std::string> LocalAddresses();
// this PC's address as the internet sees it (a STUN server asked on a thread of its own, the first call starting it);
// known: whether the answer came (an empty one: no server answered). Behind a router, players over the internet reach
// a host at it only with the host's port forwarded to it (or a VPN such as Tailscale: give them that address)
std::string PublicAddress(bool* known = nullptr);

bool Configured();  // XBE_NETPLAY or the settings' netplay set
// before the title starts (a thread of its own): the lobby; false when it failed (playing alone)
bool Start();
// before relaunching into another image: the socket closed (the next process holds the lobby again)
void Stop();
// Title rules selected before Start; the host's snapshot is carried in the handshake (each copy then plays by the
// host's: a title reads SessionRules once Active).
void SetSessionRules(uint32_t rules);
uint32_t SessionRules();
bool Active();
int Players();
int Me();  // this copy's player, 0 the host
// the controller on that port this frame, the same on every copy
input::Pad Pad(int port);
// each player's field of view travels with its controller (a title whose views' angle changes its game state: each
// copy sets every player's camera alike). SetLocalFov: this copy's player's, percent of the title's (0 its own)
void SetLocalFov(uint8_t percent);
uint8_t PortFov(int port);  // that player's this frame, 0 the title's own
// the title's frame ended (Present, paced at rate frames a second): this copy's controller sent, the next frame's of
// every player waited for; the title's clocks then move on by 1/rate of a second
void Frame(uint32_t rate = 60);
uint64_t FrameCount();
// the title's clocks while active, in units of freq a second: the frame's start, plus a little each read on this
// thread (a loop waiting on the clock still sees it move), never going back
uint64_t Clock(uint64_t freq);
// the same, the frame's start alone (what the title reads from memory: the tick count, the kernel's time records)
uint64_t FrameClock(uint64_t freq);
// fn runs on the title's thread as each frame starts (after Frame took every controller): the kernel writes its time
// records there, where every copy's title reads the same
void OnFrame(void (*fn)());
// fn runs once Start has met every player (SessionRules the host's), before the title's first instruction
void OnStart(void (*fn)());
// a title's hash of its game state, compared between the copies once a second (a desync is logged)
void SetStateHash(uint64_t (*hash)());
int64_t LastAgreedFrame();  // -1 until a state hash has matched
bool Desynced();  // the copies' hashes have differed once
// a title whose loading presents frames of its own (a number that is each PC's): it calls Tick once a game frame (its
// main loop), and from the first Tick only the first present after each Tick is a lockstep frame; presents between
// (while a level loads) neither wait for the others nor move the clocks
void Tick();

// The online list (the master server, app::Settings::master_url): the title's id there and the version it reports.
// A host whose settings have publish_server announces its lobby every 30 s while it waits for players (api.php?
// a=announce&game=<id>&port=...; the master asks the lobby itself, the LAN discovery's question) and removes it as the
// lobby closes; only the first lobby of a session (not again after a relaunch into another image).
void SetMasterGame(const char* id, const char* version);
struct OnlineServer {
    std::string address, name, map, mode, version;
    uint16_t port = kPort;
    int players = 0, max = 0;
};
void OnlineRefresh();  // fetch the list again (a thread of its own)
std::vector<OnlineServer> OnlineServers();
bool OnlineSearching();

// restart the whole game (its first image) as a host ("host"), joining an address ("a.b.c.d[:port]"), or alone
// ("off"): every copy then starts from the same boot, the lobby before its first frame
[[noreturn]] void Restart(const std::string& spec);
std::string Spec();  // what this copy was started as: "host", an address, or "" alone

}  // namespace netplay
