#pragma once
// NightFire's own settings and the hooks the two executables share (default.xbe: title, menus and the on-foot
// levels; Driving.xbe: EA's front end and the driving levels)
#include <cstdint>

#include <string>
#include <vector>

#include "core/achievements.h"
#include "core/input.h"

struct X86Context;

namespace nf {
extern const bool kDriving;  // Driving.xbe's exe (src/driving/hooks.cpp), default.xbe's false (src/game/hooks.cpp)
extern bool skip_intro;
extern uint32_t controller_scheme;  // original on-foot layout, 0 NightFire through 7 Classic Bond
extern bool rounded_font;  // the fonts drawn from Sour Gummy Black, not the game's letters (src/common/fonts.cpp)
// modern menus (src/common/modern_menu.cpp draws them, src/game/modern_menu_frame.cpp reads the game's page): the
// game's menu pages drawn anew over its background movie
extern bool modern_menus;
constexpr uint32_t menu_theme = 0;  // NightFire's ember and gold
enum ModernKind { kModernButton, kModernChoice, kModernSlider, kModernList };
struct ModernRow {
    uint32_t id = 0;
    int kind = kModernButton;
    std::string label, value;
    uint32_t slider_value = 0, slider_max = 0;
    bool list = false;  // one of a list's shown entries: list_step from the list's current one
    int list_step = 0;
    bool focused = false, disabled = false;
    int map_preview = -1;  // index in the game's multiplayer map table
    std::string help;  // what it does (the Info box's line while the pointer is over it), empty unknown
};
constexpr int kCharacterCount = 29;
constexpr uint32_t kMapTable = 0x17C6A0;
constexpr int kMapCount = 8;
constexpr uint32_t kCharacterRow = 0x1000FCA1;  // the network lobby selector
void ReservePortraits();
void ReadPortraits();
bool UpdatePortraitAtlas();
struct LanSlot {
    int number = 0, peer = -1, local = -1;
    std::string name;
    int character_id = -1;
    std::string character;  // the character it plays (the lobby, the slots panel)
    bool ready = false;  // marked ready in the lobby
    bool playing = false;  // on the live roster, not just connected
    int team = -1;  // in team lobbies
    std::string kick_address;  // host only, on a remote PC's main slot
    bool open() const { return peer < 0; }
    bool bot() const { return peer == 0 && local >= 4; }
    bool mine(int me) const { return !open() && !bot() && peer == me; }
    std::string ready_label(int me) const {
        if (playing) return "Playing";
        return std::string(mine(me) ? "You / " : "") + (ready ? "Ready" : "Not ready");
    }
    std::string role(int me) const {
        if (open()) return "Open";
        if (bot()) return "AI";
        if (local > 0) return (mine(me) ? "Local " : "Guest ") + std::to_string(local + 1);
        if (peer == 0) return mine(me) ? "Host / You" : "Host";
        return std::string(mine(me) ? "You" : "Connected") + (ready ? " / Ready" : "");
    }
};
inline std::string SlotSummary(const std::vector<LanSlot>& slots, bool in_match = false) {
    int players = 0, bots = 0;
    for (const auto& slot : slots) {
        if (slot.bot()) ++bots;
        else if (!slot.open()) ++players;
    }
    // An empty seat cannot spawn mid-match. A new player can take over a live bot.
    const int available = in_match ? bots : int(slots.size()) - players;
    return std::to_string(players) + "/" + std::to_string(slots.size()) + " PLAYERS  /  " +
           std::to_string(bots) + " AI  /  " + (available ? std::to_string(available) + " CAN JOIN" :
                                               in_match && players < int(slots.size()) ? "NEXT ROUND" : "FULL");
}
struct ModernPage {
    bool up = false;
    uint32_t page = 0;  // the page's id
    std::string title, help, prompt;  // prompt: the page's button line ("~A Select  ~B Back")
    std::vector<std::string> tabs;     // a row of tabs (the pause screen's: Mission, Objectives ...), left / right moves
    int tab = -1;                      // the current one
    std::vector<std::string> texts;    // a page of text (objectives, a score): its lines, top down
    std::vector<std::string> agents;   // the split screen's Agent 1 to 4 panels (Join Game): their names
    std::vector<LanSlot> slots;  // Netplay only, numbered by the host
    int me = -1;
    std::string waiting;
    bool next_round = false;
    unsigned local_ports = 1;
    int preview_id = -1;  // selected character, independent of language
    std::string preview_name;
    std::vector<std::string> match_details;  // map, scenario, rules in the online lobby
    std::vector<ModernRow> rows;
    int focus = -1;
    bool entry = false;      // a name typed on the PC's keyboard (the codename keyboard, 0x40000020)
    std::string entry_text;  // the name so far
};
struct ModernAction {
    uint32_t id;    // the row to focus, 0 none
    int control;    // then this pressed (input::kA, kB, kLeft, kRight), -1 none
    uint32_t page;  // the page it was meant for
    bool list = false;  // a list's entry: the list moved list_step first (down presses, up when negative)
    int list_step = 0;
    int portrait = -1;  // direct choice from the lobby portrait grid
    int kick_peer = -1;
    std::string kick_address;
};
void ModernMenuPublish(const ModernPage& page);  // the game's thread, each frame in the menus
bool ModernMenuAction(ModernAction& a);          // the game's thread: the UI's next click
void ModernMenuQueue(const ModernAction& a);     // a click, as the UI's (tests)
void ModernMenuWalk(uint32_t page);              // several presses for one click: the page shown as it was until played
void ModernMenuPress(int control);               // a press for the polled pad
bool ModernMenuActive();                         // modern menus on and a page up
int ModernFocusedKind();                         // the focused row's ModernKind, -1 none
bool ModernHidesClassic();                       // default.xbe: the game's own widgets not drawn (hud.cpp)
void ModernMenuPad(input::Pad& p);               // the presses played (MenuMouse)
void ModernMenuDpad(uint16_t buttons);           // the polled d-pad (MenuMouse): its Left / Right presses, for values of ours
bool ModernLobbyMove();
int ModernDpadStep();                            // the game's thread: a d-pad Left (-1) or Right (1) pressed since, 0 none
bool ModernMenuWheel(int notches);               // the wheel over a value: changes it (true taken)
bool ModernMenuKey(uint32_t vk, bool repeat);    // 1-9, Home, End, Page Up / Down in the menus (true taken)
// the codename keyboard (Enter New Codename): the PC's keys typed there, played as the page's own keys by the game's
// thread (src/game/modern_menu_frame.cpp); '\b' deletes, ' ' a space, '\n' saves
void CodenameKey(char c);          // the window's thread (MenuMessage) or the UI's
bool CodenameNextKey(char& c);     // the game's thread: the next key typed
void CodenameTypingSet(bool on, bool renaming = false);  // the game's thread: the page up or not (or a rename)
bool CodenameTyping();             // the page up (modern menus): the keys type
bool CodenameRenaming();
void CodenameRenameStart();         // the game's thread: Rename Codename chosen (Edit Codename's list)
bool CodenameRenamable();           // a codename with a save loaded (not Default)           // a rename typed (Edit Codename): Esc cancels it, not Back
bool TitlePicture(uint32_t header);              // modern menus: the title screen and logos blue
void TitleLog(uint32_t header);                  // NF_TITLE_LOG: the menus' big pictures (menu_colors.cpp)
void ModernMenuFonts(void* hwnd);                // GameInfo::window
void ModernMenuUi(double fps);                   // GameInfo::ui
void ModernMenuFrame(X86Context& ctx);           // default.xbe's game thread (Driving.xbe: none)
void ModernListSeen(uint32_t widget, uint32_t table);  // a table list drawn (0x7F680): its entries readable
extern bool skip_paris;  // a new game's START goes to the menus, not into Paris (src/game/start.cpp)
extern bool hide_hud;  // no HUD, for screenshots (src/game/hud.cpp, src/driving/hud.cpp)
// the weapon bar (src/common/weapon_bar.cpp): the weapons carried along the bottom of the screen, the one held lit
struct WeaponBarItem {
    int slot = 0;  // its number key (1 to 9; more not numbered)
    std::string name;
    bool held = false;
};
extern bool weapon_bar;                                 // shown (a setting; on unless turned off)
extern bool weapon_keys;  // the keys 1 to 9 pick the weapon or gadget numbered so on the bar (a setting)
void SetWeaponBar(std::vector<WeaponBarItem> items);
// a notice in the middle of the screen for ms (any thread), drawn by NoticeUi over the game and the menus
// (src/common/notice.cpp)
void ShowNotice(const std::string& title, const std::string& text, int ms);
void NoticeUi();  // the game's thread, each frame on foot (src/game/weapon_keys.cpp)
void WeaponBarUi();                                     // the UI's: drawn under the menus' ImGui windows
extern bool hit_flash;  // the white screen flash when Bond is hit (src/game/hit_feedback.cpp); on unless turned off
extern bool sprint_toggle;   // Shift toggles sprint (src/game/controls.cpp), held by default
extern bool tight_movement;  // optional firmer on-foot movement, original by default
bool TightMovement();       // effective host rule while networked
void ThrowSpawned(uint32_t entry, uint32_t obj);  // after the round spawner 0x211F0 (src/game/throw.cpp)
void ThrowFrame();                                // player 1's frame
// the online list (src/game/online.cpp): the master server's servers, fetched in the background
struct OnlineServer {
    std::string address;  // dotted
    uint32_t ip = 0;      // network order, for nf::NetJoin
    uint16_t port = 0;
    std::string name, map, mode, version;
    int players = 0, max = 0;
};
void OnlineRefresh();
std::vector<OnlineServer> OnlineServers();
bool OnlineSearching();
bool CoopListing(const OnlineServer& sv);  // a story co-op lobby, not a multiplayer game: its mode, or "(Co-op)" after the host's name
std::string CoopTitle(std::string text);   // a name or label without its " (Co-op)" mark
void TeleportTest();                              // NF_TELEPORT_AHEAD=m (diagnostic): player 1 moved that far ahead, once
void CheatsFrame();                               // the launcher's cheats: god mode and infinite ammo (src/game/cheats.cpp)
bool CollectingTextures();                        // NF_COLLECT_TEXTURES=1 or NF_COLLECT_MOVIES=1 (src/game/texture_collect.cpp)
bool CollectingMovies();                          // NF_COLLECT_MOVIES=1: the menu movies' frames alone
void CollectTextures(X86Context& ctx);            // the pads' frame: the level files' textures, or the movies, dumped
void CollectMovieFrame(uint32_t header);          // texture_bound: a collected movie's frame dumped (menu_colors.cpp)
extern const char* collect_movie;                 // the movie being collected (texture_collect.cpp), else null
void NoteMainMenu();                              // the pads' frame: the main menu seen (src/game/start.cpp)
bool CanChangeMovement();
bool NetGuest();
bool NetMovement(bool& enabled);  // true when a LAN client follows the host
extern bool sight_tuner;     // the sight tuner (debug, src/game/aim.cpp)
extern void (*g_sight_tuner_ui)();  // its panel, drawn from GameUi when set
extern void (*g_online_ui)();  // the F1 Online panel, drawn from GameUi when set (src/game/online_page.cpp)
bool PointerUp();  // a menu or the Online panel up: the mouse a pointer (GameInfo::menu_up)
extern bool foot_ik;         // the characters' feet on the ground on slopes and steps (src/game/foot_ik.cpp)
extern bool ragdolls;        // dead enemies fall limp (src/game/ragdoll.cpp); off by default and in network play
bool RagdollsOn();
bool Ragdoll(X86Context& ctx, uint32_t obj, uint32_t skel, uint32_t parents);  // from the pose hook: a body laid
void RagdollHit(uint32_t obj, uint32_t hit);  // a hit on a character (its killing shot's push)
void AudioFrame(X86Context& ctx);  // 3D sound: the room and the walls, each frame (src/game/audio3d.cpp)
void RagdollTest(X86Context& ctx);             // NF_RAGDOLL_TEST=1: the nearest enemy killed every 4 s
extern bool pickup_physics;  // dropped pickups fly, bounce, tumble and rest (src/game/pickup_physics.cpp); off in network play
void PickupBlast(const float pos[3], float radius);  // an explosion (fx.cpp): the pickups near it thrown
void PickupTest(X86Context& ctx);              // NF_PICKUP_TEST=<weapon>: that weapon dropped before player 1 every 4 s
extern bool own_view;        // network co-op: this PC's own player full screen (src/game/own_view.cpp)
extern bool show_radar;      // the radar in the picture
extern bool name_tags;       // the names over the other players
extern uint32_t name_tag_size;  // their size, percent
float OwnViewSquash(uint32_t camera);  // the D3D projection's aspect factor for this camera in the own view
void RadarPicture(uint32_t header);       // GameInfo::texture_bound: the radar known by its bytes (src/game/hud.cpp)
std::vector<uint32_t> RadarPictures();    // the radar's pictures as bound now
extern bool coop;            // story co-op: a second player on controller 2, split screen (src/game/coop_test.cpp)
extern bool coop_side;      // story co-op: the views side by side (else one above the other)
extern bool coop_leash;     // story co-op: player 2 brought back beside player 1 when far
extern bool coop_respawn;   // story co-op: player 2 respawns beside player 1 (else dies as player 1 would)
extern bool coop_friendly_fire;  // story co-op: the players' shots hurt each other (src/game/hit_feedback.cpp)
// the rules in effect: the host's in a network game, else the settings above (src/game/movement.cpp)
bool CoopFriendlyFire();
bool CoopLeash();
bool CoopRespawn();
bool CoopSide();
int CoopSplit();             // 0 one view, 1 two one above the other, 2 side by side (in a level now)
void CoopHud(uint32_t actor, bool after);  // a player's HUD in its own view (src/game/coop.cpp; around 0xB6190)
void CoopFrame(X86Context& ctx);           // co-op's frame: the guns' views, player 2's respawn and leash
void CoopNpc(uint32_t obj);  // an NPC's think (NF_COOP_ANIMS=1: the animations its body plays, logged)
bool CoopAim(uint32_t npc);  // before an NPC's think: true when the players' table was swapped so it aims at player 2
void CoopAimDone();          // after the think: the table put back (only when CoopAim said true)
void CoopWeaponCheck(X86Context& ctx);
void InjectMpAnims(X86Context& ctx);  // a story level: the multiplayer's player animations put in (src/game/mp_anims.cpp)
bool CoopMpAnims();
void CoopHits(uint32_t obj);          // a player's hit list (after 0xAB450): the other co-op player's rounds                   // this level has them  // once a level: whether each player's body can show its weapon (logged)
extern bool view_motion;     // subtle weapon sway and head bob (src/game/sway.cpp)
void GunSway(int player, uint32_t gun, float keep);
void WeaponKeys(X86Context& ctx, uint32_t obj);  // 1-9 pick a weapon (src/game/weapon_keys.cpp)
extern bool aim_down_sights;  // L raises the gun and zooms in, not the game's manual aim (src/game/aim.cpp)
bool ViewTurn(float& yaw, float& pitch, float& tan_half_fov);  // GameInfo::view_turn (src/game/mouse.cpp)
extern uint32_t draw_distance;  // how far the fog and the far plane reach, percent of the game's (src/game/distance.cpp)
void FarPlane();                // the culling far plane moved out by it (after 0xDB5C0)
extern uint32_t scope_sensitivity;  // percent: the mouse through a scope, 100 the picture as fast as unzoomed (mouse.cpp)
extern uint32_t fov_percent;  // the 3D views' field of view, percent of the game's (src/game/view.cpp, src/driving/view.cpp)
float Ultrawide();            // how much wider than 16:9 the frame is shown, 1 on a 16:9 or 4:3 screen
float FovScale();             // fov_percent as a factor, 0.5 to 1.5
// a menu has the controller (each exe's hooks.cpp): the mouse then plays A, B and the d-pad (MenuMouse)
bool MenuUp();
uint32_t MenuContext();  // default.xbe: the menu context of the player at this PC (0x25F1D0 + 0x1D8 a seat; player 1's unless online co-op in a level)
bool PartnerMenuUp();    // default.xbe (src/game): online co-op, the other seat's menu is up in this copy (their pause menu)
bool MenuMovie(uint32_t header);  // menu_colors: the background movies blue (src/common/menu_colors.cpp)
uint32_t MenuMovieMode();         // what MenuMovie last did to a frame: 0 nothing, 1 blue, 3 blue with Bond kept
void RecolorMovie(uint32_t* bgra, uint32_t w, uint32_t h, uint32_t mode);  // the same on a movie pack's picture
// the menu up's widgets as its menu file lays them out (640 x 480, the console's 2D) and the one focused, for the
// mouse (default.xbe: src/game/pc_settings_item.cpp; Driving.xbe's EA menus have none: false)
struct MenuWidget {
    uint32_t id, type;
    int16_t x, y, w, h;
    uint32_t entries;  // a list's text entries in the file (the pause screen's choices), 0 for others
};
uint32_t FrontPage();
bool MenuGeometry(uint32_t& page, std::vector<MenuWidget>& widgets, uint32_t& focused);
void MenuCursor(int size, std::vector<uint32_t>& bgra, int& hot_x, int& hot_y);  // GameInfo::menu_cursor
std::vector<achievements::Def> AchievementSet();  // src/common/achievement_set.cpp
void MenuMouse(int port, input::Pad& p);
bool MenuMessage(void*, uint32_t msg, uintptr_t key, intptr_t flags, intptr_t*);
bool TakeOnlineKey();
void MouseAsStick();
float SprintFactor(int player);  // default.xbe: Shift held, a walk's speed times it (src/game/controls.cpp)
void AimDownSights(uint32_t count);  // default.xbe: after its pad reader (src/game/aim.cpp)
bool AimingDownSights();  // player 1, or the gun still on its way back
void AimFireTest(X86Context& ctx);
void CameraShake(int player, float metres);  // a hit on a player: the camera shakes (src/game/sway.cpp)  // NF_ADS_FIRE=1 (diagnostic, src/game/aim.cpp)
// LAN play from the menus (src/game/lan_play.cpp): hosts found on this network, hosting, joining, leaving
struct LanServer {
    std::string label;  // "PC - map, players"
    uint32_t ip;        // network order
    uint16_t port;
    bool coop = false;  // a story co-op lobby (src/game/coop_lobby.cpp), not a multiplayer game
};
void NetSearch(bool on);
std::vector<LanServer> NetServers();
inline constexpr uint16_t kGamePort = 27787;  // multiplayer, story co-op, the master server's listings (F1 changes it)
extern uint32_t game_port;
void NetHost(bool publish);
bool ParseIp(const std::string& text, uint32_t& ip);
std::string OnlineStatus();
std::string ListingStatus();
struct DirectRequest {
    enum Action { Host, Join, HostCoop, JoinCoop, Disconnect } action;
    std::string address;
    uint32_t ip;
    uint16_t port;
    bool publish;
};
bool DirectMenuReady();
void RequestDirect(DirectRequest request);
bool OnlinePanelOpen();
void OnlineOpen(bool open);  // the Online page (src/game/online_page.cpp) opened or closed
unsigned LocalPorts();
void NetJoin(uint32_t ip, uint16_t port);
void NetStop();
bool NetOn();
// the name this PC's player goes by in multiplayer: typed on the Multiplayer page, else the codename last chosen,
// else the Windows user's (src/game/lan_play.cpp; kept in multiplayer_name.txt)
std::string MultiplayerName();
void LobbyPickCharacter(int id);
void LobbyCharacter(int step);  // the lobby: this PC's player's character, the next (1) or the one before (-1)
void SetMultiplayerName(const std::string& name);
extern uint32_t mp_bots;  // the AI bots a multiplayer game has, 0 to 6 (src/game/modern_menu_frame.cpp)
float LanCrouch(uint32_t obj);  // a LAN puppet's crouch: its body lowered by this in the pose (src/game/foot_ik.cpp)
struct LanPeerInfo {
    int peer = 0;
    std::string name, address;
    int silent_ms = 0;  // since the host last heard it
};
struct LanState {
    bool on = false, host = false, ready = false, failed = false;
    int me = -1;
    uint16_t port = 0;
    std::vector<LanPeerInfo> peers;  // host-only connection details
    std::vector<LanSlot> slots;  // same numbers on host and clients
    bool full = false, removed = false, in_match = false;
    bool host_left = false;  // a client: the host left (or went silent), the game going back to the main menu
    bool next_round = false;  // a client waiting for a place in a running match
    int players = 0;         // host only, includes pending connections
    bool can_start = false;  // host only, every connected remote player has marked ready
    const char* waiting() const {
        if (removed) return "Removed by the host";
        if (failed) return "UDP connection failed";
        if (full) return "Game full";
        return host ? "Opening the game..." : "Waiting for the host...";
    }
};
std::string LobbyHint();  // the online lobby's keys and who is ready, while it is open (else empty)
LanState LanStatus();     // LAN play now (src/game/lan_play.cpp), for the F1 Online page
bool LanKick(int peer, const std::string& address);   // the host: that client's PC out of the match, not let in again
void LanFrame(X86Context& ctx);  // default.xbe: each frame, this copy's players for LAN play (src/game/lan_play.cpp)
bool LanPuppet(uint32_t obj);
int LanDamage(uint32_t pair, uint32_t hit);  // before 0x3D900: 0 the game's, 1 refused
void BloodHit(X86Context& ctx, uint32_t victim, uint32_t hit);
void LanHitMark(int player, bool head);      // src/game/hit_feedback.cpp  // a character another copy's player drives (src/game/lan_play.cpp)
// LAN play's check that the copies compute the same game (core/netplay.h): default.xbe's players (src/game/netplay.cpp)
uint64_t NetStateHash();
bool PlayerFree();  // default.xbe: Bond under the player's own control (not a keypad, a missile, a cutscene)
bool PlayerScoped(int player);
bool Zoomed();
float NetworkMouseScale();
void ScopeZoom(int notches);  // default.xbe: the wheel's notches through a scope, up nearer (src/game/mouse.cpp)  // default.xbe: player 1 looking through a scope or sight, zoomed in (src/game/mouse.cpp)
int GunStyle();
bool ButtonPictures(uint32_t header, uint32_t palette);  // GameInfo::texture_bound (src/common/buttons.cpp)
void RefreshButtons();  // each poll
void FontPicture(uint32_t header);  // GameInfo::texture_bound (src/common/fonts.cpp)
bool MenuKeys();  // the menu up shows Enter and Backspace for A and B (not a level's pause, whose controls page
                  // names the keys played)       // Driving.xbe on a mounted gun: its controller style (0-7); -1 in the car, on foot, in a menu  // default.xbe: after its pad reader (src/game/mouse.cpp)  // GameInfo::pad  // no EA and MGM logo movies at boot (HideFile)
// an NPC's or bot's think ran for this character object (lan_play.cpp's 0x31530 hook): it leaves footprints in the
// snow too (lights.cpp)
void NoteWalker(uint32_t obj);

// PC extras (src/common/pc_extras.cpp, both exes): the screenshot key and its note, the performance overlay; the keys'
// Windows virtual key codes (0 none), settings
extern bool perf_overlay;        // the corner panel: frames a second, frame time graph, GPU time, render size
extern uint32_t screenshot_key;  // F12: a PNG of the frame in Screenshots beside the exe
extern uint32_t photo_key;       // F10: photo mode (default.xbe)
extern uint32_t restart_key;     // the mission restarted at once (default.xbe), none by default
extern uint32_t ads_zoom;        // aim down sights' zoom, percent (130: the view's angle divided by 1.3; src/game/aim.cpp)
std::string KeyName(uint32_t vk);  // "F12", "Mouse Left"; "-" for none
void TakeScreenshot();             // the next frame, as shown
void GameUi(double fps);           // GameInfo::ui: the modern menus, then the above
// photo mode (src/game/photo_mode.cpp; Driving.xbe's do nothing)
bool PhotoActive();
bool PhotoPad(input::Pad& p);      // the pad hook: true when the pad was kept from the game
void PhotoEnter(X86Context& ctx);  // the pause screen's PHOTO MODE
void PhotoFrame(X86Context& ctx);  // the game's thread, each frame
void PhotoBeforePass(X86Context& ctx);            // around the frame's 3D and 2D pass (0xDAC20)
void PhotoAfterPass();
void PhotoUi();                    // its panel (GameInfo::ui)
// the quick restart key and Discord's presence (src/game/quick_keys.cpp), the game's thread each frame
void QuickFrame(X86Context& ctx);
void QueuePress(int control);           // a press of ours on controller 1 (Driving.xbe's do nothing)
void QueuedPresses(input::Pad& p);      // MenuMouse: them played
bool RestartChosen(X86Context& ctx, uint32_t list);  // A on the pause screen's RESTART: its question answered yes at once
bool Suicide(uint32_t player);  // the pause screen's SUICIDE in a match: the local player dies as the game has it (the respawn is the game's)
bool MultiplayerMatch();       // a multiplayer match is on (bots or split screen, or a network game), not a mission (default.xbe)
uint32_t PauseRestartLabel();  // the pause choices' RESTART text handle, 0 until a level's pause page has been read (src/game/pc_settings_item.cpp)
const char* MissionName(uint32_t level);  // src/common/achievement_set.cpp: "The Exchange", null for none

// Story co-op's lobby (src/game/coop_lobby.cpp): found beside the multiplayer games (the master server lists it as "Coop"),
// the host picks the mission, difficulty and friendly fire, each player readies up, the host kicks and starts. Its own
// small UDP protocol runs on the game's port until the host starts: both PCs then restart into the lockstep network
// game (core/netplay.h) and the host's mission is started for both on the same frame (CoopAutoStart).
struct CoopSlot {
    std::string name;
    bool present = false, ready = false, host = false, me = false;
    int character = -1;  // the character that player picked: a multiplayer character's index, -1 the mission's own Bond
};
struct CoopLobbyInfo {
    bool active = false;     // the lobby is up (the Online page shows it)
    bool host = false;
    bool connected = false;  // a joining PC: the host answered
    bool ended = false;      // over (kicked, the host left, no answer, the port busy): the message says why; Back leaves
    bool removed = false;    // a joined player: the host removed it (a kick)
    bool starting = false;   // the game restarting for the mission
    bool can_start = false;  // the host: the other player is in and ready
    bool friendly_fire = false;
    int mission = 0;         // CoopMissionName's index
    int difficulty = 2;      // 1 Operative, 2 Agent, 3 00 Agent
    uint16_t port = 0;
    std::string message;     // what the lobby says now
    std::string listing;     // the master server's answer (a host)
    CoopSlot slots[2];       // the host, then the joined player
};
bool CoopLobbyActive();
CoopLobbyInfo CoopLobby();
void CoopLobbyHost(uint16_t port, bool publish);  // open a lobby on that UDP port (the multiplayer's game_port by default)
void CoopLobbyJoin(uint32_t ip, uint16_t port);  // join a host's (ip in network order)
void CoopLobbyLeave();
void CoopLobbyReady(bool ready);
void CoopLobbyMission(int step);
void CoopLobbyDifficulty(int step);
void CoopLobbyCharacter(int slot, int step);  // a player's own character (the host's slot 0, a joined player's slot 1): the next (1) or the one before (-1)
int CoopCharacter(int player);                // online co-op: the character that player picked in the lobby, -1 the mission's own
std::string CharacterName(int id);            // a multiplayer character's name, empty until the front end has loaded them
void CoopLobbyFriendlyFire(bool on);
void CoopLobbyName(const std::string& name);
void CoopLobbyKick();
void CoopLobbyStart();
void CoopLobbyFrame(X86Context& ctx);  // the game's thread, each frame (LanFrame): the lobby's requests, the restart
void CoopAutoStart(X86Context& ctx);   // the pad reader's hook: the restarted game's menus walked and the mission started
int CoopMissionCount();
const char* CoopMissionName(int index);
bool OnlineCoop();  // story co-op between PCs is running (the copies in lockstep)
bool NoPhoto();     // photo mode is not offered: a multiplayer match, or online co-op (it would stop one copy's frames)
// an environment variable of this process, which a relaunch (kernel::Relaunch) hands on; value null removes it
// (src/common/env.cpp)
void SetEnv(const char* name, const char* value);
void CoopEnvClear();  // (src/game/coop_lobby.cpp) the network game's and the lobby's settings removed before a relaunch out of it

}  // namespace nf
