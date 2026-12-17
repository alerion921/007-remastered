#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string>

#ifndef XBE_HEADLESS  // the headless harness has no settings file (nor toml++)
#include <toml++/toml.hpp>
#endif

#include "gpu/movie_pack.h"
#include "kernel/kernel.h"
#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "core/netplay.h"
#include "gpu/style.h"
#include "nightfire.h"

namespace nf {
bool skip_intro = false;
bool skip_paris = true;
bool hide_hud = false;
bool hit_flash = true;
bool aim_down_sights = true;
bool view_motion = true;
bool tight_movement = false;
uint32_t mp_bots = 6;        // the AI bots a multiplayer game has (src/game/modern_menu_frame.cpp)
bool sprint_toggle = false;  // Shift switches sprint on and off instead of being held (src/game/controls.cpp)
bool foot_ik = true;
bool sight_tuner = false;
bool ragdolls = false;
bool pickup_physics = true;
uint32_t game_port = kGamePort;
bool coop = false;
bool coop_friendly_fire = false;
bool coop_side = false;
bool coop_leash = true;
bool coop_respawn = true;
uint32_t controller_scheme = 0;
uint32_t fov_percent = 100;
uint32_t draw_distance = 100;
extern bool modern_buttons;  // src/common/buttons.cpp

float Ultrawide() {
    static const float forced = [] {  // NF_ULTRAWIDE=k headless (no settings or screen): the 3D k times wider
        const char* e = std::getenv("NF_ULTRAWIDE");
        return e && *e ? float(std::atof(e)) : 0.0f;
    }();
    if (!app::Widescreen()) return 1.0f;
    float k = forced > 0 ? forced : std::max(app::FrameAspect(), 16.0f / 9.0f) / (16.0f / 9.0f);
    static bool said = false;
    if (k > 1.0f + 1e-3f && !said) {
        said = true;
        LOGR("nightfire: 3D views widened %.3f times for the %.3f:1 frame", k, app::FrameAspect());
    }
    return k;
}

// this PC's picture and network play settings (both exes' settings file; used by default.xbe: src/game/own_view.cpp,
// hud.cpp, mouse.cpp)
bool own_view = true;            // network co-op: this PC's own player full screen
bool show_radar = true;          // the radar in the picture
bool name_tags = false;          // the names over the other players (off by default)
uint32_t name_tag_size = 60;     // their size, percent of the HUD text's
uint32_t scope_sensitivity = 100;  // the mouse through a scope

float FovScale() {
    uint32_t pct = std::clamp<uint32_t>(fov_percent, 50, 150);
    static uint32_t said = 100;
    if (said != pct) {
        said = pct;
        LOGR("nightfire: field of view %u%% of the game's", pct);
    }
    return float(pct) / 100;
}
}  // namespace nf

namespace {
bool g_lobby_forced = false;     // the co-op lobby started this run, with co-op and its own full screen forced on
bool g_lobby_settings[2] = {};   // what the player's settings had for those two (SaveKeys writes them back, not the forced)
bool g_lobby_borderless = false; // the window the player keeps in a window was made borderless for this run (SaveKeys writes it back)
// after the settings load: the harness's environment overrides them; each setting in effect is logged
void Init() {
    // Discord Rich Presence: this game's application on Discord's developer portal (a setting of the same name overrides it)
    if (app::Get().discord_app_id.empty()) app::Get().discord_app_id = "1568872521061765140";
    if (const char* e = std::getenv("NF_SKIP_INTRO"); e && *e) nf::skip_intro = *e == '1';
    if (const char* e = std::getenv("NF_SKIP_PARIS"); e && *e) nf::skip_paris = *e == '1';
    if (const char* e = std::getenv("NF_FOV"); e && *e) nf::fov_percent = uint32_t(std::atoi(e));
    if (const char* e = std::getenv("NF_HIDE_HUD"); e && *e) nf::hide_hud = *e == '1';
    if (const char* e = std::getenv("NF_ADS"); e && *e) nf::aim_down_sights = *e == '1';
    if (const char* e = std::getenv("NF_IK"); e && *e) nf::foot_ik = *e == '1';
    if (const char* e = std::getenv("NF_RAGDOLL"); e && *e) nf::ragdolls = *e == '1';
    if (const char* e = std::getenv("NF_PICKUP_PHYSICS"); e && *e) nf::pickup_physics = *e == '1';
    if (const char* e = std::getenv("NF_DRAW"); e && *e) nf::draw_distance = uint32_t(std::atoi(e));
    if (const char* e = std::getenv("NF_ROUNDED_FONT"); e && *e) nf::rounded_font = *e == '1';
    // every achievement's condition parses (a typo would leave it never met)
    for (const achievements::Def& d : app::kGame.achievements)
        if (std::string e = achievements::Check(d.condition); !e.empty())
            LOGE("nightfire: achievement %s: %s", d.id, e.c_str());
    // 27787 again: a settings file saved by the builds that defaulted to 47610 is moved back to it
    if (nf::game_port < 1 || nf::game_port > 65535 || nf::game_port == 47610) nf::game_port = nf::kGamePort;
    netplay::SetDefaultPort(uint16_t(nf::game_port));
    if (app::LocalTest()) {
        nf::coop = netplay::Configured();
#ifdef _WIN32
        _putenv_s("NF_LAN", nf::coop ? "" : (app::TestRole() == app::LocalRole::Host ? "host" : "127.0.0.1"));
        _putenv_s("NF_LAN_PORT", "37787");
#endif
        nf::skip_intro = nf::skip_paris = true;
        if (nf::coop) nf::own_view = true;
    }
    // the co-op lobby (src/game/coop_lobby.cpp) started this run: story co-op with each PC's own full screen, the
    // host's friendly fire choice from the lobby (not saved to the settings)
    const char* lobby = std::getenv("XBE_COOP_LOBBY");
    const bool coop_lobby = lobby && *lobby == '1';
    bool lobby_fire = nf::coop_friendly_fire;
    if (coop_lobby) {
        g_lobby_forced = true, g_lobby_settings[0] = nf::coop, g_lobby_settings[1] = nf::own_view;
        nf::coop = nf::own_view = true;
        // a co-op played over the network fills this PC's screen with its own player's view: a windowed setting goes
        // borderless for the run (not when both copies are on this PC, a test, where each keeps its window)
        const char* same = std::getenv("XBE_COOP_SAMEPC");
        if (!app::LocalTest() && !(same && *same == '1') && app::Get().display_mode == app::DisplayMode::Windowed) {
            app::Get().display_mode = app::DisplayMode::Borderless;
            g_lobby_borderless = true;
        }
        if (const char* e = std::getenv("XBE_COOP_FF"); e && *e) lobby_fire = *e == '1';
        LOGR("nightfire: co-op lobby start: friendly fire %s", lobby_fire ? "on" : "off");
    }
    netplay::SetStateHash(nf::NetStateHash);
    if (const char* e = std::getenv("NF_TIGHT_MOVEMENT"); e && *e) nf::tight_movement = *e == '1';
    // the host's rules, which the client takes from the handshake (nf::CoopFriendlyFire and the others read them)
    netplay::SetSessionRules((nf::tight_movement ? 1u : 0u) | (lobby_fire ? 2u : 0u) | (nf::coop_leash ? 4u : 0u) |
                             (nf::coop_respawn ? 8u : 0u) | (nf::coop_side ? 16u : 0u));
    // the water shader's surfaces (texture pack keys; found with XBE_WATER_TEST): Phoenix Base's pit, a 64x64 grey
    // ripple animated through 12 pictures (more frames are followed as they change in place)
    static constexpr uint64_t kWater[] = {
        0x6fc863232e14d8ee, 0x422cf5356530ab90, 0x040dc3feb5fb3a5b, 0xc970eb5147f9ca28,
        0x325c7dc7d0b126d1, 0xee54d538fa8e079e, 0xcb871baab76822d4, 0x4b0c9f589c19e6fc,
        0xa3c651a2bb9ee016, 0x60133cf7b5953d83, 0x8d1eaa1843c69a11, 0x8a5a696b74fb6145};
    gpu::AddWaterTextures(kWater, std::size(kWater));
    if (nf::skip_intro) LOGR("nightfire: the intro logos are skipped (skip_intro)");
    if (nf::hide_hud) LOGR("nightfire: the HUD is hidden (hide_hud)");
}

// skip_intro: default.xbe's EA (07370048) and MGM (07380048) logo movies reported missing, which the game passes
// over; the language select's background (07350048) and the story's movies stay. Not while collecting (the movie
// pack takes them too)
bool HideFile(const std::string& path) {
    static const bool collecting = std::getenv("NF_COLLECT_MOVIES") != nullptr;
    if (!nf::skip_intro || collecting) return false;
    std::string n;
    for (char c : path) n += char(std::tolower(static_cast<unsigned char>(c)));
    // the two logos before the title, and the movie after a codename is chosen (page 0x40000043, 25 s before the main
    // menu: what players call the intro; hidden, the page goes on to the main menu as the logos' does to the title)
    for (const char* logo : {"\\25_fps\\07370048.xmv", "\\25_fps\\07380048.xmv", "\\25_fps\\073b0048.xmv",   // PAL
                             "\\30_fps\\07370048.xmv", "\\30_fps\\07380048.xmv", "\\30_fps\\073b0048.xmv"})  // USA
        if (n.size() >= std::char_traits<char>::length(logo) &&
            n.compare(n.size() - std::char_traits<char>::length(logo), std::string::npos, logo) == 0)
            return true;
    return false;
}

// keyboard and mouse (Windows virtual key codes: this file builds for the headless harness too)
constexpr uint16_t kMouseLeft = 0x01, kMouseRight = 0x02, kMouseMiddle = 0x04, kTab = 0x09, kEnter = 0x0D,
                   kEscape = 0x1B, kSpace = 0x20, kArrowLeft = 0x25, kArrowUp = 0x26, kArrowRight = 0x27, kArrowDown = 0x28,
                   kLeftShift = 0xA0, kLeftCtrl = 0xA2, kBackspace = 0x08;
// on foot (default.xbe): a PC shooter's layout for the game's NightFire controller style (the keyboard plays as it:
// src/game/controls.cpp), as its controls page lists it: A crouch, X reload/action, Y jump, B next weapon, White alt.
// fire, Black next gadget, L manual aim, R fire, Back vision mode, the d-pad's left and right cycle the weapon (the
// mouse wheel too: src/common/menu_mouse.cpp), up and down the gadget and the zoom; the mouse looks and aims

std::array<uint16_t, 2> ShooterKeys(int c) {
    using namespace input;
    switch (c) {
        case kLSUp: return {'W', 0};
        case kLSDown: return {'S', 0};
        case kLSLeft: return {'A', 0};
        case kLSRight: return {'D', 0};
        case kRT: return {kMouseLeft, 0};    // fire
        case kLT: return {kMouseRight, 0};   // manual aim
        case kA: return {'C', kLeftCtrl};    // crouch (Enter selects in the menus: menu_mouse.cpp)
        case kX: return {'E', 'R'};          // action, reload
        case kY: return {kSpace, 0};         // jump
        case kLThumb: return {kLeftShift, 0};  // sprint (src/game/controls.cpp; unused on foot by the game)
        case kB: return {'Q', kBackspace};   // next weapon; back in the menus
        case kWhite: return {kMouseMiddle, 'F'};  // alt. fire
        case kBlack: return {'G', 0};        // next gadget
        case kBack: return {'V', kTab};      // vision mode
        case kUp: return {kArrowUp, 0};      // the d-pad: gadget and zoom up and down, the weapon left and right
        case kDown: return {kArrowDown, 0};
        case kLeft: return {kArrowLeft, 0};
        case kRight: return {kArrowRight, 0};  // 1 to 9 pick a weapon (src/game/weapon_keys.cpp)
        case kStart: return {kEscape, 'P'};
        default: return {0, 0};
    }
}
// driving (Driving.xbe), the car's controls page (Driving Config): R gas, L brake/reverse, the left stick steers, A
// fire, B handbrake, Y camera, X gadget, the d-pad's left and right and Black/White cycle the weapon (the mouse wheel
// too), the right stick's click looks back. On a mounted gun (Paris, Alpine Escape) the mouse aims, its buttons fire
// and zoom and R reloads instead (src/common/menu_mouse.cpp, src/driving/mouse.cpp)
std::array<uint16_t, 2> DrivingKeys(int c) {
    using namespace input;
    switch (c) {
        case kRT: return {'W', 0};                   // gas
        case kLT: return {'S', 0};                   // brake, reverse
        case kLSLeft: return {'A', kArrowLeft};      // steer
        case kLSRight: return {'D', kArrowRight};
        case kLSUp: return {kArrowUp, kLeftShift};   // pitch (Deep Descent's dive) and the menus
        case kLSDown: return {kArrowDown, kLeftCtrl};
        case kA: return {kMouseLeft, kEnter};        // fire; select in the menus
        case kB: return {kSpace, kBackspace};        // handbrake; back in the menus
        case kX: return {kMouseRight, 'E'};          // the gadget
        case kY: return {'C', 0};                    // the camera
        case kBlack: return {'Q', 0};                // the next weapon
        case kWhite: return {'Z', 0};                // the weapon before
        case kRThumb: return {'V', kMouseMiddle};    // look back
        case kLeft: return {'1', 0};                 // the d-pad: the weapon
        case kRight: return {'2', 0};
        case kUp: return {'3', 0};
        case kDown: return {'4', 0};
        case kStart: return {kEscape, 'P'};
        case kBack: return {kTab, 0};
        default: return {0, 0};
    }
}
std::array<uint16_t, 2> Keys(int c) { return nf::kDriving ? DrivingKeys(c) : ShooterKeys(c); }

#ifndef XBE_HEADLESS  // the settings file (the headless harness has none)
// One settings file for both exes, each with its own keys: the runtime reads and writes [keys] as this exe's (only
// what differs from its defaults); Driving.xbe's are kept as [driving_keys] instead, and each exe writes the other's
// table back as it read it (EoN's way)
constexpr const char* kOtherKeys[2] = {"driving_keys", "keys"};  // by kDriving: the table this exe keeps unread
toml::table g_other_keys;

void LoadKeys(const void* table) {
    const toml::table& t = *static_cast<const toml::table*>(table);
    const toml::table* other = t[kOtherKeys[nf::kDriving]].as_table();
    g_other_keys = other ? *other : toml::table{};
    if (!nf::kDriving) return;
    // the runtime took [keys], default.xbe's, as these: the driving defaults and [driving_keys] instead
    app::Settings& s = app::Get();
    for (int c = 0; c < input::kControls && c < int(s.keys.size()); c++) s.keys[c] = DrivingKeys(c);
    if (const toml::table* mine = t["driving_keys"].as_table())
        for (auto& [name, v] : *mine) {
            int c = input::ControlByName(std::string(name.str()).c_str());
            const toml::array* a = v.as_array();
            if (c < 0 || c >= int(s.keys.size()) || !a) continue;
            s.keys[c] = {0, 0};
            for (size_t i = 0; i < 2 && i < a->size(); i++) s.keys[c][i] = app::KeyFromName((*a)[i].value_or(std::string()));
        }
}

void SaveKeys(void* table) {
    toml::table& t = *static_cast<toml::table*>(table);
    // a run the co-op lobby started has co-op and its own full screen forced on: not what the player's settings say
    if (g_lobby_forced) {
        t.insert_or_assign("coop", g_lobby_settings[0]);
        t.insert_or_assign("own_view", g_lobby_settings[1]);
        if (g_lobby_borderless && app::Get().display_mode == app::DisplayMode::Borderless)
            t.insert_or_assign("display_mode", "windowed");
    }
    if (nf::kDriving) {
        // the runtime wrote this exe's as [keys]
        if (toml::table* mine = t["keys"].as_table()) {
            toml::table copy = *mine;
            t.erase("keys");
            t.insert("driving_keys", copy);
        }
    }
    if (!g_other_keys.empty()) t.insert_or_assign(kOtherKeys[nf::kDriving], g_other_keys);
}
#else
constexpr void (*LoadKeys)(const void*) = nullptr;
constexpr void (*SaveKeys)(void*) = nullptr;
#endif
}  // namespace

// GameInfo::texture_bound: the fonts (src/common/fonts.cpp), the button pictures (src/common/buttons.cpp)
// The menu movies (YUY2 frames): collected for the HD pack, or shown from it (gpu::MovieShow, recoloured as MenuMovie
// recolours the game's frame)
bool TextureBound(uint32_t header, uint32_t palette) {
    nf::FontPicture(header);
    nf::RadarPicture(header);
    nf::TitleLog(header);
    const bool yuy2 = header && (kernel::R32(header + 12) >> 8 & 0xFF) == 0x24;
    if (yuy2) nf::CollectMovieFrame(header);
    static const bool collecting = std::getenv("NF_COLLECT_MOVIES") != nullptr;
    const uint64_t movie = yuy2 && !collecting ? gpu::MovieKey(header) : 0;  // before MenuMovie turns it
    const bool turned = nf::MenuMovie(header);
    if (movie) gpu::MovieShow(header, movie, nf::MenuMovieMode(), nf::RecolorMovie);
    if (turned || nf::TitlePicture(header)) return true;
    return nf::ButtonPictures(header, palette);
}

// the on-screen touch buttons (Android): on foot the controls page's layout (A crouch, X action/reload, Y jump, B next
// weapon, Black next gadget, L aim, R fire, Back vision), driving the car's (R gas, L brake, A fire, B handbrake, Y
// camera, X gadget, Black next weapon); A and B select and go back in the menus
static std::vector<app::TouchButton> TouchButtons() {
    using namespace input;
    if (nf::kDriving)
        return {{kRT, "Gas", "OK", 0.17f, 0.30f, 0.11f},    {kLT, "Brake", nullptr, 0.40f, 0.14f, 0.08f},
                {kA, "Fire", "OK", 0.17f, 0.60f, 0.075f},   {kB, "Handbrake", "Back", 0.38f, 0.36f, 0.06f},
                {kY, "Cam", nullptr, 0.06f, 0.76f, 0.045f}, {kX, "Gadget", nullptr, 0.06f, 0.48f, 0.05f},
                {kBlack, "Weapon", nullptr, 0.30f, 0.62f, 0.05f}, {kStart, "Pause", nullptr, 0.06f, 0.93f, 0.04f}};
    return {{kRT, "Fire", nullptr, 0.18f, 0.32f, 0.11f},   {kLT, "Aim", nullptr, 0.18f, 0.60f, 0.07f},
            {kY, "Jump", nullptr, 0.38f, 0.30f, 0.065f},   {kA, "Crouch", "OK", 0.38f, 0.10f, 0.065f},
            {kX, "Use", nullptr, 0.06f, 0.50f, 0.055f},    {kB, "Weapon", "Back", 0.06f, 0.14f, 0.06f},
            {kBlack, "Gadget", nullptr, 0.30f, 0.62f, 0.05f}, {kBack, "Vision", nullptr, 0.17f, 0.93f, 0.04f},
            {kStart, "Pause", nullptr, 0.06f, 0.93f, 0.04f}};
}

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"007: NightFire",          // window and splash
    .short_title = L"NightFire",          // message boxes
    .name = L"Nightfire",                 // window classes, crash dumps, handover event
    .log = "nightfire",                   // log file prefix
    .settings = "settings.toml",          // settings file beside the exe
    .splash = L"splash",                  // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe and Driving.xbe with their folders beside them.",
    .images = {{"default.xbe", "Nightfire"}, {"driving.xbe", "NightfireDriving"}},
                                          // each recompiled xbe and its exe, for title launches
    .options = {{"tight_movement", &nf::tight_movement, nullptr, "Tighter movement",
                 "Quicker starts and direction changes, less floaty jumps. Original jump height. Applies in single-player; the multiplayer host decides for everyone."},
                {"controller_scheme", nullptr, &nf::controller_scheme, "Controller scheme",
                 "Original on-foot layout: 0 NightFire (default), 1 Moonraker, 2 Octopussy, 3 Goldfinger, 4 Dr. No, 5 Thunderball, 6 GoldenEye, 7 Classic Bond."},
                {"skip_intro", &nf::skip_intro, nullptr, "Skip intro movies",
                 "Starts without the EA and MGM logo movies"},
                {"skip_paris", &nf::skip_paris, nullptr, "Menus at start, not Paris",
                 "START at the title opens the menus; Paris is then started from the single player missions."},
                {"hide_hud", &nf::hide_hud, nullptr, "Hide the HUD", "For screenshots; at once, on foot and driving. The menus and pause screens stay."},
                {"weapon_bar", &nf::weapon_bar, nullptr, "Weapon bar",
                 "The weapons and gadgets Bond carries along the bottom of the screen, numbered as the keys 1 to 9 pick them; the one held lit."},
                {"weapon_keys", &nf::weapon_keys, nullptr, "Number keys pick weapons",
                 "The keys 1 to 9 take the weapon or gadget with that number on the weapon bar."},
                {"hit_flash", &nf::hit_flash, nullptr, "Hit flash",
                 "The white screen flash when Bond is hit. On by default; off for those it troubles."},
                {"mp_bots", nullptr, &nf::mp_bots, "Multiplayer AI bots",
                 "Choose 0 to 6 AI bots. Online matches have seven places shared by players and bots. Players take priority."},
                {"sprint_toggle", &nf::sprint_toggle, nullptr, "Sprint toggles",
                 "Shift switches sprint on (it ends when you stop moving forward, crouch or press Shift again) instead of being held."},
                {"view_motion", &nf::view_motion, nullptr, "Weapon sway and head bob",
                 "A very light bob as you walk and the gun lagging a little behind the view's turn (the original has none)."},
                {"game_port", nullptr, &nf::game_port, "Game port (UDP)", "NightFire multiplayer and story co-op. Change in the Multiplayer menu."},
                {"coop", &nf::coop, nullptr, "Story co-op (split screen)",
                 "A second player in the story missions on the same screen, on controller 2. From the next mission."},
                {"coop_friendly_fire", &nf::coop_friendly_fire, nullptr, "Co-op friendly fire",
                 "In story co-op the players' shots hurt each other."},
                {"coop_side", &nf::coop_side, nullptr, "Co-op side by side", "The two views side by side, not one above the other."},
                {"own_view", &nf::own_view, nullptr, "Network co-op: own full screen view",
                 "In story co-op over the network each PC shows only its own player, over the whole screen, with the HUD at "
                 "its own size. Off shows the split screen as on one PC."},
                {"show_radar", &nf::show_radar, nullptr, "Radar (minimap)", "The radar on the screen. Off hides it on this PC only."},
                {"scope_sensitivity", nullptr, &nf::scope_sensitivity, "Scoped mouse sensitivity (%)",
                 "The mouse through a scope or sight (the sniper rifles, the rocket launcher). 100 moves the picture as fast "
                 "as unzoomed; lower is slower (25 was the original feel). On top of Mouse sensitivity."},
                {"name_tags", &nf::name_tags, nullptr, "Name tags",
                 "The names over the other players (off by default). Changes this PC only."},
                {"name_tag_size", nullptr, &nf::name_tag_size, "Name tag size (%)",
                 "The name tags' size, percent of the HUD text's; they stay over the player."},
                {"coop_leash", &nf::coop_leash, nullptr, "Co-op keep together", "Player 2 brought back beside player 1 when far away."},
                {"coop_respawn", &nf::coop_respawn, nullptr, "Co-op respawn", "Player 2 comes back beside player 1 after dying."},
                {"sight_tuner", &nf::sight_tuner, nullptr, "Sight tuner (debug)",
                 "Aiming held on: PageUp/PageDown change the weapon, the arrow keys move it (Shift finer), Enter saves each weapon's place, Delete resets it."},
                {"foot_ik", &nf::foot_ik, nullptr, "Feet on the ground",
                 "Characters' legs bend so each foot stands on the ground under it, on slopes and steps (the original's float or sink)."},
                {"ragdolls", &nf::ragdolls, nullptr, "Ragdolls",
                 "Enemies go limp when they die and fall with their weight and the shot's push, onto the ground and against walls, instead of the death animations. Off in network play."},
                {"pickup_physics", &nf::pickup_physics, nullptr, "Pickup physics",
                 "Dropped weapons and ammo are tossed out, bounce, slide and tumble before they lie flat; walking into one you cannot take pushes it, explosions throw them. Off in network play."},
                {"aim_down_sights", &nf::aim_down_sights, nullptr, "Aim down sights",
                 "L (the right mouse button) raises the gun and zooms in a little, instead of the game's manual aim and its red crosshair. Scopes stay as they are."},
                {"rounded_font", &nf::rounded_font, nullptr, "Rounded font",
                 "The text in Sour Gummy Black, a rounded font, instead of the game's own letters. At the next start."},
                {"draw_distance", nullptr, &nf::draw_distance, "Draw distance (%)",
                 "100 to 300; 100 is the game's. Pushes each level's fog and far edge out (dense-fog levels stay)."},
                {"fov_percent", nullptr, &nf::fov_percent, "Field of view (%)",
                 "50 to 150; 100 is the game's. On foot, driving and in the engine's cutscenes; the scope zooms in proportion."},
                {"perf_overlay", &nf::perf_overlay, nullptr, "Performance overlay",
                 "A corner panel: frames a second, a frame time graph, the GPU's time and the render size."},
                {"ads_zoom", nullptr, &nf::ads_zoom, "Aim zoom (%)",
                 "100 to 200; how far aiming down the sights zooms in (130 the default; scopes keep their own)."},
                {"screenshot_key", nullptr, &nf::screenshot_key, "Screenshot key",
                 "A Windows virtual key code (123 is F12; 0 none). Pictures go to Screenshots beside the exe."},
                {"photo_key", nullptr, &nf::photo_key, "Photo mode key", "A Windows virtual key code (121 is F10; 0 none)."},
                {"restart_key", nullptr, &nf::restart_key, "Restart mission key",
                 "A Windows virtual key code (0 none): the mission restarted at once."}},
    .load = LoadKeys,                     // Driving.xbe's keys apart (DrivingKeys)
    .save = SaveKeys,
    .init = Init,                         // after the settings load, before the window and boot
    .loaded = nullptr,                    // image in memory, before its entry point runs
    .window = nf::ModernMenuFonts,        // the game window is up: the modern menus' fonts
    .message = nf::MenuMessage,           // window messages first; true takes one
    .update_ui_atlas = nf::UpdatePortraitAtlas,
    .ui = nf::GameUi,                     // ImGui drawing each frame: the modern menus, screenshots, overlay
    .pad = nf::MenuMouse,                 // changes a polled pad: the mouse in the menus
    .rumble = nullptr,                    // changes a rumble before it is set
    .achievements = nf::AchievementSet(), // conditions on default.xbe's Results page (src/common/achievement_set.cpp)
    // the USA release (title 0x45410026, region North America): its default.xbe and Driving.xbe differ from the PAL
    // ones in the signature and certificate alone; its certificate makes the console NTSC (pal_console), where it
    // finds its own 30 fps movies and NTSC files. The Europe (En,Fr,De,Es,It,Nl,Sv) disc's are the PAL ones.
    .same_code = {"7e4b8f8a54bacc61a5897ba5245fdd65bddc0752", "8d46a023dfbd5c89d4ee04fe28b24a9620de546a"},
    .squeeze_screen_programs = true,      // ultrawide: Driving.xbe draws its HUD and menus through vertex programs
    .edge_bars = true,                    // ultrawide: the sniper scope's black side bars reach the screen's sides
    .sharpen_2d = true,                   // text and HUD pictures enlarged sharp (Settings::sharp_2d turns it off)
    .hit_feedback = true,                 // src/game/hit_feedback.cpp: a mark and a tick when a shot hits
    .pal_console = true,                  // a PAL disc (region 4): the driving levels ask for NTSC\ files otherwise;
                                          // the USA disc's certificate (region 1) keeps an NTSC console
    .hide_file = HideFile,                // skip_intro
    .mouse_look = true,                   // the mouse looks and aims
    .mouse_direct = true,                 // the view and the mounted guns turn by it directly (src/game/mouse.cpp,
                                          // src/driving/mouse.cpp), not as the right stick
    .net_mouse_scale = nf::NetworkMouseScale,
    .default_keys = Keys,                 // a shooter's keys on foot, a driving layout in Driving.xbe
    .texture_bound = TextureBound,        // the button pictures as the keys, the fonts with smooth edges
    // a frame cap past 60: the game steps 60 a second (its clocks are the console's vertical blanks), so frames in between
    // blended from the step before (sdk gpu/interp.cpp); not in lockstep co-op, whose PCs keep to 60
    .step_interpolation = [] { return !netplay::Active(); },
    // optional, after these: .wheel (what a steering wheel's force feedback follows)
    .menu_up = nf::PointerUp,             // the menus (or the F1 Online panel): the cursor shown, the mouse a pointer (src/common/menu_mouse.cpp)
    .menu_cursor = nf::MenuCursor,        // its picture: the menus' orange pointer
    .vulkan_only = true,                  // the styles and effects are Vulkan's: no Renderer choice
    .settings_window = false,             // no F1 window: the settings are in the game's menus and the launcher
    .view_turn = nf::ViewTurn,            // smooth turning's in-between frames (src/game/mouse.cpp)
    .online = nf::NetOn,                  // a LAN or online match: not stopped by the window losing focus
    .touch_buttons = TouchButtons(),      // Android's on-screen controls
};
