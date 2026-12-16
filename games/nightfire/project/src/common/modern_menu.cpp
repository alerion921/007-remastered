// Modern menus (nf::modern_menus): the game's menu pages drawn anew in NightFire's ember and gold over its animated
// background movie. What is shown is the
// game's own page as it is now (src/game/modern_menu_frame.cpp reads its widgets each frame on the game's thread:
// every row's text, value and the focus), so every page works, ours too. The mouse hovers a row (the game's focus
// moves onto it), clicks it (A, or left / right on a value by the arrow clicked), the right button and the Back pill
// go back (B), the wheel scrolls (the d-pad, menu_mouse.cpp); the keyboard and controllers drive the game as they
// always do, and the bars follow its focus. The game's own widgets are not drawn meanwhile (src/game/hud.cpp).
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

#include "common/nightfire.h"
#include "app/app.h"
#include "core/input.h"
#include "core/log.h"

#ifndef XBE_HEADLESS  // ImGui: not in the headless harness
#include <imgui.h>
#include "common/nightfire_theme.h"
#endif

namespace nf {

bool modern_menus = true;

namespace {
std::mutex g_lock;
ModernPage g_page;                 // the page as the game's thread last read it
std::deque<ModernAction> g_actions;  // the UI's clicks, for the game's thread
// presses for the polled pad (ModernMenuPad): a control and how long it is held, then a rest
struct Held {
    int control;
    int64_t until = 0;
};
std::deque<int> g_presses;
std::deque<char> g_typed;              // the codename keyboard's keys typed, for the game's thread
std::atomic<bool> g_typing{false};     // the codename keyboard up
Held g_held{-1};
int64_t g_rest_until = 0;
// what the wheel changes (ModernMenuWheel): the value row under the pointer, set each frame by the UI
uint32_t g_wheel_id = 0, g_wheel_page = 0;
// a walk under way (ModernMenuWalk): its page, and since when
uint32_t g_walk_page = 0;
// the row under the pointer's help line (NightfireUi, last frame): the Info box shows it, else the focused row's
std::string g_hover_help;
int64_t g_walk_since = 0;
// a slider chosen with a click: the wheel changes it while it stays the focused row of its page (else the wheel only
// scrolls, so nothing is changed by scrolling past it)
uint32_t g_grab_id = 0, g_grab_page = 0;
float g_grab_time = 0;
std::atomic<bool> g_ui_keys{false};  // ImGui wants the keyboard (a text box in the F1 or settings window)

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

#ifndef XBE_HEADLESS
ImFont* g_body = nullptr;   // the rows (Bahnschrift, else Segoe UI), made at 40 px and scaled to the screen
ImFont* g_title = nullptr;  // the title, 84 px
ImFont* g_small = nullptr;  // help and hints, 28 px
ImFont* g_bold = nullptr;   // numbers, keycaps and small capitals (Segoe UI Bold, else the rows' face)

// the PS2 cover's blues
constexpr ImU32 Col(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
const ImU32 kNavy = Col(5, 14, 36), kDeep = Col(9, 30, 78), kElectric = Col(40, 120, 255), kCyan = Col(120, 210, 255),
            kIce = Col(205, 228, 255), kWhite = Col(255, 255, 255);

float Lerp(float a, float b, float t) { return a + (b - a) * t; }
#endif
}  // namespace

void ModernMenuPublish(const ModernPage& page) {
    std::lock_guard lock(g_lock);
    // a walk under way (ModernMenuWalk): the page kept as shown (the tab clicked lit) until its presses are played, so
    // the tabs or entries stepped through are not drawn one by one
    if (g_walk_page) {
        const bool playing = !g_actions.empty() || !g_presses.empty() || g_held.control >= 0;
        if (playing && page.page == g_walk_page && NowMs() - g_walk_since < 2000) return;
        g_walk_page = 0;
    }
    g_page = page;
}
void ModernMenuWalk(uint32_t page) {
    std::lock_guard lock(g_lock);
    g_walk_page = page, g_walk_since = NowMs();
}

bool ModernMenuAction(ModernAction& a) {
    std::lock_guard lock(g_lock);
    if (g_actions.empty()) return false;
    a = g_actions.front();
    g_actions.pop_front();
    return true;
}

void ModernMenuQueue(const ModernAction& a) {
    std::lock_guard lock(g_lock);
    if (g_actions.size() < 32) g_actions.push_back(a);
}

void ModernMenuPress(int control) {
    std::lock_guard lock(g_lock);
    if (g_presses.size() < 12) g_presses.push_back(control);
}

void CodenameKey(char c) {
    std::lock_guard lock(g_lock);
    if (g_typed.size() < 32) g_typed.push_back(c);
}
bool CodenameNextKey(char& c) {
    std::lock_guard lock(g_lock);
    if (g_typed.empty()) return false;
    c = g_typed.front();
    g_typed.pop_front();
    return true;
}
std::atomic<bool> g_renaming{false};
void CodenameTypingSet(bool on, bool renaming) {
    g_renaming = renaming;
    if (g_typing.exchange(on) != on && !on) {
        std::lock_guard lock(g_lock);
        g_typed.clear();
    }
}
bool CodenameTyping() { return modern_menus && g_typing.load(); }
bool CodenameRenaming() { return modern_menus && g_renaming.load(); }

bool ModernMenuActive() {
    std::lock_guard lock(g_lock);
    return modern_menus && g_page.up;
}
int ModernFocusedKind() {
    std::lock_guard lock(g_lock);
    if (!modern_menus || !g_page.up) return -1;
    for (const ModernRow& r : g_page.rows)
        if (r.focused) return r.kind;
    return -1;
}

static std::atomic<int> g_dpad_step{0};
static std::atomic<bool> g_lobby_move{false};
static std::atomic<uint16_t> g_lobby_arrows{0};  // short key taps between controller polls

void ModernMenuDpad(uint16_t buttons) {
    static uint16_t was = 0;
    buttons |= g_lobby_arrows.exchange(0);
    const uint16_t vertical = uint16_t(1u << input::kUp | 1u << input::kDown);
    const uint16_t now = buttons & uint16_t(vertical | 1u << input::kLeft | 1u << input::kRight), pressed = now & ~was;
    if (pressed & vertical) g_lobby_move = true;
    was = now;
    if (pressed >> input::kLeft & 1) g_dpad_step = -1;
    if (pressed >> input::kRight & 1) g_dpad_step = 1;
}
bool ModernLobbyMove() { return g_lobby_move.exchange(false); }
int ModernDpadStep() { return g_dpad_step.exchange(0); }

// the queued presses played on the polled pad: each held 70 ms, then 60 ms released (a walk's 45 and 40: steps the
// game takes one a frame or two, faster)
void ModernMenuPad(input::Pad& p) {
    std::lock_guard lock(g_lock);
    int64_t now = NowMs();
    if (g_held.control >= 0 && now < g_held.until) {
        int c = g_held.control;
        if (c < input::kA) p.buttons |= uint16_t(1u << c);
        else p.analog[c - input::kA] = 255;
        return;
    }
    const bool walk = g_walk_page != 0;
    if (g_held.control >= 0) g_held.control = -1, g_rest_until = now + (walk ? 40 : 60);
    if (now < g_rest_until || g_presses.empty()) return;
    g_held = {g_presses.front(), now + (walk ? 45 : 70)};
    g_presses.pop_front();
}

// the wheel over the NightFire menus is the UI's own (it scrolls the page's view, or changes a slider chosen with a
// click: NightfireUi): taken here, so it presses no d-pad (which moved the focus row by row, scrolling the page with
// it, and changed what it reached). The Blue menus keep the d-pad
bool ModernMenuWheel(int notches) {
    std::lock_guard lock(g_lock);
    return notches && modern_menus && g_page.up && menu_theme != 1;
}

// the keys the modern menus add (WM_KEYDOWN, src/common/menu_mouse.cpp MenuMessage): 1 to 9 pick that row (a button
// pressed, a value focused), Home and End the first and last row, Page Up and Down six rows. True when taken
bool ModernMenuKey(uint32_t vk, bool repeat) {
    if (app::KeyCaptureBusy() || OnlinePanelOpen() || g_ui_keys.load()) return false;
    std::lock_guard lock(g_lock);
    const ModernPage& p = g_page;
    const int n = int(p.rows.size());
    if (!modern_menus || !p.up || n == 0) return false;
    if ((vk == 0x25 || vk == 0x27) && p.rows.front().id == kCharacterRow && input::KeyboardPlays()) {
        if (!repeat) g_lobby_arrows.fetch_or(uint16_t(1u << (vk == 0x25 ? input::kLeft : input::kRight)));
        return true;
    }
    auto focus = [&](int i) {
        const ModernRow& r = p.rows[std::clamp(i, 0, n - 1)];
        if (!r.focused) g_actions.push_back({r.id, -1, p.page, false, 0});
    };
    if ((vk >= '1' && vk <= '9') || (vk >= 0x61 && vk <= 0x69)) {  // the number row, the keypad
        if (repeat || p.page == 0x4000004A) return false;            // not on the codename page (a name is typed)
        const int i = int(vk >= 0x61 ? vk - 0x61 : vk - '1');
        if (i >= n || p.rows[i].disabled) return true;
        const ModernRow& r = p.rows[i];
        const bool value = r.kind == kModernChoice || r.kind == kModernSlider;
        g_actions.push_back({r.id, value ? -1 : int(input::kA), p.page, r.list, r.list_step});
        return true;
    }
    switch (vk) {
        case 0x71:  // F2: Rename Codename on Edit Codename's page (src/game/modern_menu_frame.cpp)
            if (p.page != 0x4000001D) return false;
            g_actions.push_back({0x1000FCA0, int(input::kA), p.page, false, 0});
            return true;
        case 0x24: focus(0); return true;                                    // Home
        case 0x23: focus(n - 1); return true;                                // End
        case 0x21: focus((p.focus < 0 ? 0 : p.focus) - 6); return true;      // Page Up
        case 0x22: focus((p.focus < 0 ? 0 : p.focus) + 6); return true;      // Page Down
        default: return false;
    }
}

#ifdef _WIN32
extern "C" __declspec(dllimport) int __stdcall GetSystemMetrics(int);
#endif
// the menus' fonts made at the screen's own size (a 1440p or 4K screen draws them sharp, not 1080p's enlarged):
// the primary screen's height over 1080, 1 to 2.5 (NF_MENU_FONT_SCALE sets it)
float FontBake() {
    float h = 1080;
#ifdef _WIN32
    if (int y = GetSystemMetrics(1); y > 0) h = float(y);  // SM_CYSCREEN
#endif
    if (const char* e = std::getenv("NF_MENU_FONT_SCALE"); e && *e) return std::clamp(float(std::atof(e)), 0.5f, 3.0f);
    return std::clamp(h / 1080.0f, 1.0f, 2.5f);
}

// GameInfo::window: the fonts, before the renderer builds ImGui's atlas (the system's own: nothing shipped). Off
// Windows the common sans faces where the distributions put them; none found, ImGui's own font draws the menus.
void ModernMenuFonts(void*) {
#ifndef XBE_HEADLESS
    ImGuiIO& io = ImGui::GetIO();
    if (!kDriving && modern_menus && menu_theme != 1) ReservePortraits();
    if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();  // the settings window's stays the first
#ifdef _WIN32
    const char* files[] = {"C:\\Windows\\Fonts\\bahnschrift.ttf", "C:\\Windows\\Fonts\\segoeui.ttf"};
#else
    const char* files[] = {
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",    // Debian, Ubuntu
        "/usr/share/fonts/TTF/DejaVuSans.ttf",                // Arch
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",  // Fedora
        "/usr/share/fonts/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/google-noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf"};
#endif
#ifdef _WIN32
    const char* bolds[] = {"C:\\Windows\\Fonts\\segoeuib.ttf", "C:\\Windows\\Fonts\\arialbd.ttf"};
#else
    const char* bolds[] = {"/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
                           "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf", "/usr/share/fonts/dejavu/DejaVuSans-Bold.ttf",
                           "/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf", "/usr/share/fonts/noto/NotoSans-Bold.ttf",
                           "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"};
#endif
    const float k = FontBake();
    auto exists = [](const char* f) {
        FILE* t = std::fopen(f, "rb");
        if (t) std::fclose(t);
        return t != nullptr;
    };
    for (const char* f : files) {
        if (exists(f)) {
            g_body = io.Fonts->AddFontFromFileTTF(f, std::round(40.0f * k));
            g_title = io.Fonts->AddFontFromFileTTF(f, std::round(84.0f * k));
            g_small = io.Fonts->AddFontFromFileTTF(f, std::round(28.0f * k));
            LOGR("nightfire: modern menus' font %s, made at %.2fx (the screen's height)", f, k);
            break;
        }
    }
    for (const char* f : bolds)
        if (exists(f)) {
            g_bold = io.Fonts->AddFontFromFileTTF(f, std::round(40.0f * k));
            break;
        }
#endif
}

#ifndef XBE_HEADLESS
MenuFonts ModernFonts() {
    ImFont* body = g_body ? g_body : ImGui::GetFont();
    return {body, g_title ? g_title : body, g_small ? g_small : body, g_bold ? g_bold : body};
}
#endif

// the game's button marks as keys: ~A Enter, ~B Esc, ~V up / down, ~H left / right, others as their letter
std::string Keys(const std::string& t) {
    std::string o;
    for (size_t i = 0; i < t.size(); i++) {
        char c = t[i];
        if (c != '~' || i + 1 >= t.size()) {
            o += c;
            continue;
        }
        char k = t[++i];
        // a button: the key the menus take for it (Enter A, Esc B: src/common/menu_mouse.cpp), the d-pad as the
        // arrows, X and Y (Edit Codename's Create, Controller Setup's Invert) as the keys bound to them
        auto bound = [](int control, const char* pad) {
            const auto keys = input::ControlKeys(control);
            const uint16_t vk = keys[0] ? keys[0] : keys[1];
            return std::string("[") + (vk ? KeyName(vk) : std::string(pad)) + "]";
        };
        o += k == 'A' ? "[Enter]" : k == 'B' ? "[Esc]" : k == 'V' ? "[Up/Down]" : k == 'H' ? "[Left/Right]"
           : k == 'W' ? "[Arrows]" : k == 'X' ? bound(input::kX, "X") : k == 'Y' ? bound(input::kY, "Y")
           : std::string("[") + k + "]";
    }
    return o;
}

#ifndef XBE_HEADLESS
// Classic uses four fixed, interactive controller panels. Leave every local
// selector and its hit targets intact. Fill unused panels with the other players
// and put remaining slot numbers in the strip above the original button legend.
static void ClassicRoster(const ModernPage& page, float W, float H, ImDrawList* dl, ImFont* font) {
    const float aspect = app::FrameAspect();
    const float height = std::min(H, W / aspect);
    const float width = height * std::min(aspect, app::kGame.hud_aspect);
    const float x = (W - width) * .5f, y = (H - height) * .5f;
    const float sx = width / 640, sy = height / 480;
    const ImU32 gold = IM_COL32(255, 208, 129, 255), muted = IM_COL32(202, 190, 178, 255);
    auto text = [&](float cx, float cy, float size, float limit, ImU32 tint, const std::string& label) {
        const float w = font->CalcTextSizeA(size * sy, 1e6f, 0, label.c_str()).x;
        const float scale = std::min(1.f, limit * sx / std::max(1.f, w));
        const float h = size * sy * scale;
        dl->AddText(font, h, {x + cx * sx - w * scale * .5f, y + cy * sy - h * .5f}, tint, label.c_str());
    };
    // The local player always controls the original top-left pane, on either PC.
    // The slot label above it is the host's number, independent of controller order.
    const LanSlot* cards[4]{};
    std::vector<const LanSlot*> others;
    for (const auto& slot : page.slots) {
        if (slot.mine(page.me) && slot.local >= 0 && slot.local < 4) cards[slot.local] = &slot;
        else others.push_back(&slot);
    }
    size_t next = 0;
    for (int i = 0; i < 4; ++i) {
        bool local = cards[i] || (page.local_ports & (1u << i));
        const float cx = (i % 2) ? 459 : 182, top = (i / 2) ? 253 : 103;
        if (local && !cards[i]) continue;  // connected local pad still choosing a player
        if (!local && next < others.size()) cards[i] = others[next++];
        const auto* seat = cards[i];
        if (!seat && page.waiting.empty()) continue;
        if (!seat) {
            dl->AddRectFilled({x + (cx - 128)*sx, y + top*sy}, {x + (cx + 128)*sx, y + (top + 132)*sy},
                              IM_COL32(24, 10, 10, 255), 12*sy);
            text(cx, top + 65, 18, 228, muted, i == 1 ? page.waiting : "Unavailable");
            continue;
        }
        const std::string number = "SLOT " + std::to_string(seat->number);
        dl->AddRectFilled({x + (cx - 108) * sx, y + top * sy},
                          {x + (cx + 108) * sx, y + (top + 22) * sy}, IM_COL32(9, 5, 5, 255));
        const std::string title = number + (local ? "  /  " + seat->name + "  /  " + seat->role(page.me) : "");
        text(cx, top + 11, 15, 208, local ? gold : muted, title);
        if (local) continue;
        dl->AddRectFilled({x + (cx - 125) * sx, y + (top + 25) * sy},
                          {x + (cx + 125) * sx, y + (top + 128) * sy}, IM_COL32(24, 10, 10, 255), 8 * sy);
        if (seat->open()) {
            text(cx, top + 76, 21, 234, muted, "Open");
        } else {
            text(cx, top + 63, 23, 234, kWhite, seat->name);
            text(cx, top + 89, 16, 230, gold, seat->role(page.me));
        }
    }
    if (next < others.size()) {
        const float step = 540.f / float(others.size() - next);
        dl->AddRectFilled({x + 50 * sx, y + 389 * sy}, {x + 590 * sx, y + 410 * sy}, IM_COL32(10, 5, 5, 230), 6 * sy);
        float cx = 50 + step * .5f;
        for (; next < others.size(); ++next, cx += step) {
            const auto& slot = *others[next];
            text(cx, 399, 14, step - 8, slot.open() ? muted : gold,
                 "Slot " + std::to_string(slot.number) + "   " + (slot.open() ? "Open" : slot.name));
        }
    }
}
#endif

#ifndef XBE_HEADLESS
// ---- the NightFire theme (menu_theme 0): the game's own warm colours (ember orange, gold, cream on near black),
// drawn at the screen's own resolution. A dark panel down the left with a thin ember edge and a few embers rising in
// it; above, the way here (Main Menu / Multiplayer / ...: each earlier page a click back) and the page's title,
// tracked capitals with an ember underline; the rows numbered (1 to 9 pick one from the keyboard), the focused one
// an ember bar with a slow light passing over it; a choice's or slider's value in a column of its own between
// arrows (each arrow a button; the wheel over a value changes it; a slider's track dragged); the page's help in an
// Info box under them; the keys at the bottom as keycaps. Home, End, Page Up and Page Down move the focus.

// The character list and the roster use the same atlas in both menu themes.
// Keep the picker's hit tests on the UI thread and send only the selected ID.
static int CharacterPicker(const ModernPage& page, ImDrawList* dl, ImFont* font, float x, float y, float w,
                           float bottom, float s, bool blocked) {
    using namespace theme;
    if (page.preview_id < 0 || page.preview_id >= kCharacterCount) return -1;
    const bool grid = !page.rows.empty() && page.rows.front().id == kCharacterRow;
    const bool bot = page.page == 0x4000003F;
    const float pitch = std::min({w / 9.8f, (bottom - y) / 5, 82 * s});
    const float side = grid ? pitch * 3.35f : std::min({w - 18 * s, bottom - y - 68 * s, (bot ? 400 : 334) * s});
    if (side < 75 * s) return -1;
    const ImU32 highlight = kGold;
    const float label = 26 * s, pad = 8 * s;
    const float left = grid ? x + pad : x + (w - side) / 2;
    const float top = y + (grid ? (5 * pitch - side - label - 18 * s) / 2 : pad);
    const ImVec2 a{left, top}, b{left + side, top + side};
    const ImVec2 box{a.x - pad, a.y - pad}, end{b.x + pad, b.y + label + 3 * pad};
    Cut(dl, box, end, 12 * s, Alpha(kInk, 220));
    Cut(dl, box, end, 12 * s, Alpha(highlight, 150), 1.5f * s);
    if (!DrawPortrait(dl, page.preview_id, false, a, b)) return -1;
    dl->AddRect(a, b, Alpha(highlight, 100));
    const char* name = page.preview_name.c_str();
    const float size = label * std::min(1.f, side / std::max(1.f, Width(font, label, name)));
    Text(dl, font, size, {left + (side - Width(font, size, name)) / 2, b.y + (label - size) / 2 + pad}, highlight, name);
    if (!grid) return -1;

    const ImVec2 m = ImGui::GetIO().MousePos;
    int hovered = -1;
    const float tile = pitch - 7 * s;
    dl->AddRectFilled({x + w - 6*pitch, y - 7*s}, {x + w + 7*s, y + 5*pitch},
                      Alpha(kInk, 205), 6*s);
    for (int id = 0; id < kCharacterCount; ++id) {
        const ImVec2 p{x + w - (6 - id % 6) * pitch + 7 * s, y + (id / 6) * pitch};
        const ImVec2 q{p.x + tile, p.y + tile};
        if (!DrawPortrait(dl, id, false, p, q)) continue;
        const bool selected = id == page.preview_id, hot = !blocked && In(m, p, q);
        if (hot) hovered = id;
        if (!hot && !selected) dl->AddRectFilled(p, q, Alpha(kInk, 38));
        dl->AddRect(p, q, selected ? highlight : hot ? kWhite : Alpha(highlight, 85), 0, 0,
                    (selected ? 4.0f : hot ? 2.5f : 1.f) * s);
        if (selected) dl->AddTriangleFilled(p, {p.x + 15*s, p.y}, {p.x, p.y + 15*s}, highlight);
    }
    return hovered;
}

static void SlotText(const LanSlot& slot, int me, ImDrawList* dl, ImFont* body, ImFont* small,
                     float left, float right, float cy, float u) {
    using namespace theme;
    const bool mine = slot.mine(me);
    const ImU32 accent = mine ? kCream : kGold;
    auto fit = [&](ImFont* font, float size, float x, float end, ImU32 color, const std::string& label) {
        if (label.empty() || end <= x) return;
        size *= std::min(1.f, (end - x) / std::max(1.f, Width(font, size, label.c_str())));
        Text(dl, font, size, {x, cy - size / 2}, color, label.c_str());
    };
    float x = left + 66 * u;
    if (slot.open()) {
        Text(dl, body, 32*u, {x, cy - 16*u}, kMuted, "Open");
        return;
    }
    const ImVec2 a{x, cy - 24*u}, b{x + 96*u, cy + 24*u};
    if (DrawPortrait(dl, slot.character_id, true, a, b)) {
        dl->AddRect(a, b, Alpha(accent, 115));
        x = b.x + 16*u;
    }
    const float end = right - (slot.kick_address.empty() ? 14 : 126) * u;
    const float role = end - (slot.kick_address.empty() ? 170 : 128) * u;
    const float split = x + (role - x) * .51f;
    fit(body, 32*u, x, split - 12*u, kWhite, slot.name);
    fit(small, 26*u, split, role - 12*u, mine ? kCream : kGold,
        slot.team < 0 ? slot.character : slot.character + (slot.team == 1 ? " / MI6" : " / Phoenix"));
    if (slot.peer > 0) {
        fit(small, 26*u, role, end, slot.ready ? Tc(146, 247, 162) : mine ? kPaper : kFlame, slot.ready_label(me));
    } else {
        fit(small, 26*u, role, end, accent, slot.role(me));
    }
}

static void MatchDetails(const ModernPage& page, ImDrawList* dl, ImFont* font, float left, float right,
                         float y, float u) {
    using namespace theme;
    if (page.match_details.empty()) return;
    const float half = (right - left) / 2;
    dl->AddRectFilled({left, y}, {right, y + 126*u}, Alpha(kInk, 190), 6*u);
    for (size_t i = 0; i < page.match_details.size(); ++i) {
        const char* t = page.match_details[i].c_str();
        float size = 26*u;
        size *= std::min(1.f, (half - 32*u) / std::max(1.f, Width(font, size, t)));
        Text(dl, font, size, {left + (i / 3) * half + 18*u, y + 12*u + (i % 3) * 38*u}, kCream, t);
    }
}

void NightfireUi(const ModernPage& page, float W, float H, ImDrawList* dl, ImFont* body, ImFont* title, ImFont* small,
                 ImFont* bold) {
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float s = H / 1080.0f, now = float(ImGui::GetTime());
    const float fb = 38 * s, fs = 26 * s, ft = 74 * s;
    const ImVec2 m = io.MousePos;
    const bool over_ui = io.WantCaptureMouse;  // the F1 window open over it

    // the way here: each page's title, an earlier one's place cut back to when it comes up again (going back)
    static std::vector<std::pair<uint32_t, std::string>> crumbs;
    static uint32_t crumb_page = 0;
    static float page_t = 1;  // the page's content sliding in (0 to 1)
    if (page.page != crumb_page) {
        crumb_page = page.page;
        page_t = 0;
        auto at = std::find_if(crumbs.begin(), crumbs.end(), [&](auto& c) { return c.first == page.page; });
        if (at != crumbs.end()) crumbs.erase(at + 1, crumbs.end());
        else if (!page.title.empty()) crumbs.push_back({page.page, page.title});
        if (crumbs.size() > 6) crumbs.erase(crumbs.begin());
    }
    if (!crumbs.empty() && crumbs.back().first == page.page && !page.title.empty()) crumbs.back().second = page.title;
    page_t = std::min(1.0f, page_t + io.DeltaTime / 0.22f);

    // the panel down the left, embers rising in it, corner marks (nightfire_theme.h)
    const float pw = Backdrop(dl, W, H, now);
    const float x0 = 112 * s, rw = pw - x0 - 96 * s;
    // the way here: NIGHTFIRE / Main Menu / Multiplayer: the earlier ones go back to their page when clicked
    static int back_left = 0;
    static uint32_t back_page = 0;
    static float back_until = 0;
    int crumb_click = -1;
    {
        float cx = x0, cy = 64 * s;
        cx += Tracked(dl, bold, fs * 0.92f, {cx, cy}, kEmber, "NIGHTFIRE", 4 * s);
        for (size_t i = 0; i + 1 < crumbs.size(); i++) {
            Text(dl, small, fs, {cx + 14 * s, cy - 1 * s}, kDim, "/");
            cx += 38 * s;
            const std::string t = crumbs[i].second;
            const float w = Width(small, fs, t.c_str());
            const bool hot = !over_ui && In(m, {cx - 6 * s, cy - 6 * s}, {cx + w + 6 * s, cy + fs + 6 * s});
            Text(dl, small, fs, {cx, cy - 1 * s}, hot ? kCream : kMuted, t.c_str());
            if (hot) dl->AddLine({cx, cy + fs + 2 * s}, {cx + w, cy + fs + 2 * s}, kGold, 1.5f * s);
            if (hot) crumb_click = int(i);
            cx += w;
        }
    }
    // the title: tracked capitals, an ember underline growing under it as the page opens, a short hatch after it
    const std::string t = Upper(page.title.empty() ? std::string("Menu") : page.title);
    float tw = Tracked(dl, title, ft, {x0 - 3 * s, 98 * s}, kPaper, t, 3 * s, false);
    float tsize = ft;
    if (tw > rw) tsize = ft * rw / tw, tw = rw;  // a long title smaller, on one line
    Tracked(dl, title, tsize, {x0 - 3 * s, 98 * s + (ft - tsize) * 0.6f}, kPaper, t, 3 * s * tsize / ft);
    const float grow = 1 - (1 - page_t) * (1 - page_t) * (1 - page_t);
    const float ul = std::max(120 * s, tw * 0.55f) * grow, uy = 188 * s;
    dl->AddRectFilledMultiColor({x0, uy}, {x0 + ul, uy + 4 * s}, kEmber, Alpha(kFlame, 40), Alpha(kFlame, 40), kEmber);
    for (int k = 0; k < 7; k++) {
        const float hx = x0 + ul + 18 * s + k * 11 * s;
        dl->AddLine({hx, uy + 6 * s}, {hx + 6 * s, uy - 3 * s}, Alpha(kGold, int(140 * grow) - k * 16), 2 * s);
    }

    // tabs (the pause screen's): each a click straight to it, the current one an ember plate
    float content_top = 232 * s;
    int tab_to = -1;
    if (!page.tabs.empty()) {
        float tx = x0, ty = 222 * s;
        const float th = 48 * s;
        for (size_t k = 0; k < page.tabs.size(); k++) {
            const std::string label = Upper(page.tabs[k]);
            const float w = Tracked(dl, bold, fs * 0.85f, {0, 0}, 0, label, 2 * s, false) + 44 * s;
            const bool cur = int(k) == page.tab, hot = !over_ui && In(m, {tx, ty}, {tx + w, ty + th});
            if (cur) CutGradient(dl, {tx, ty}, {tx + w, ty + th}, 10 * s, Alpha(kEmber, 235), Alpha(kFlame, 200));
            else Cut(dl, {tx, ty}, {tx + w, ty + th}, 10 * s, hot ? Tc(60, 30, 10, 220) : Tc(26, 16, 10, 200));
            Cut(dl, {tx, ty}, {tx + w, ty + th}, 10 * s, cur ? Alpha(kGold, 230) : Alpha(kGold, hot ? 160 : 60), 1.5f * s);
            Tracked(dl, bold, fs * 0.85f, {tx + 22 * s, ty + (th - fs * 0.85f) * 0.5f - 1 * s}, cur ? kInk : hot ? kCream : kMuted,
                    label, 2 * s);
            if (hot && !cur) tab_to = int(k);
            tx += w + 10 * s;
        }
        content_top = 300 * s;
    }

    const std::string info_text = !g_hover_help.empty() ? g_hover_help : page.help;
    const bool any_help = !page.help.empty() || std::any_of(page.rows.begin(), page.rows.end(), [](const ModernRow& r) { return !r.help.empty(); });
    const float info_h = any_help ? 128 * s : 0;
    const float foot = H - 92 * s, bottom = foot - 26 * s - (info_h ? info_h + 18 * s : 0);
    const int content_from = dl->VtxBuffer.Size;

    // a page of text (objectives, a score, a message box): its lines, a table's columns aligned
    float ty3 = content_top;
    for (const std::string& t0 : page.texts) {
        const std::string line = Keys(t0);
        if (line.find('\t') != std::string::npos) {
            std::vector<std::string> col;
            for (size_t a = 0, b; a <= line.size(); a = b + 1) {
                b = line.find('\t', a);
                if (b == std::string::npos) b = line.size();
                col.push_back(line.substr(a, b - a));
            }
            const bool head = &t0 == &page.texts.front() && t0.find('~') == std::string::npos &&
                              std::none_of(t0.begin(), t0.end(), [](char c) { return c >= '0' && c <= '9'; });
            // (the columns narrower when there are many: the first keeps 220 px)
            const float lh = fb * 0.74f, cw = col.size() > 1 ? std::min(200 * s, (rw - 220 * s) / float(col.size() - 1)) : 200 * s;
            if (head) dl->AddLine({x0, ty3 + lh + 8 * s}, {x0 + rw, ty3 + lh + 8 * s}, Alpha(kGold, 140), 1.5f * s);
            else dl->AddRectFilled({x0, ty3 - 6 * s}, {x0 + rw, ty3 + lh + 6 * s}, Tc(30, 18, 10, 120));
            // the values right aligned in columns from the right edge; the first column clipped short of them
            float first_end = x0 + rw;
            for (size_t k = 1; k < col.size(); k++) {
                ImFont* f = head ? bold : body;
                const float vw = Width(f, lh, col[k].c_str());
                const float x = x0 + rw - 18 * s - float(col.size() - 1 - k) * cw - vw;
                Text(dl, f, lh, {x, ty3}, head ? kGold : kPaper, col[k].c_str());
                first_end = std::min(first_end, x - 24 * s);
            }
            dl->PushClipRect({x0, ty3 - 8 * s}, {first_end, ty3 + lh + 8 * s}, true);
            Text(dl, head ? bold : body, lh, {x0 + 18 * s, ty3}, head ? kGold : kCream, col[0].c_str());
            dl->PopClipRect();
            ty3 += lh + 18 * s;
        } else {
            const ImVec2 ts = body->CalcTextSizeA(fb * 0.8f, 1e9f, rw, line.c_str());
            Text(dl, body, fb * 0.8f, {x0 + 4 * s, ty3}, kCream, line.c_str(), rw);
            ty3 += ts.y + 14 * s;
        }
        if (ty3 > bottom) break;
    }

    // a name typed (Enter New Codename): the name in a field, a caret after it, Save under it
    bool on_save = false;
    if (page.entry) {
        const float fy = content_top + 44 * s, fh = 128 * s, big = 68 * s;
        Tracked(dl, bold, fs * 0.85f, {x0, fy - 40 * s}, kGold, "CODENAME", 4 * s);
        const ImVec2 a{x0, fy}, b{x0 + rw, fy + fh};
        CutGradient(dl, a, b, 14 * s, Tc(46, 24, 10, 235), Tc(18, 11, 7, 215));
        Cut(dl, a, b, 14 * s, Alpha(kFlame, 220), 2 * s);
        const std::string name = page.entry_text;
        const float nx = x0 + 34 * s, ny = fy + (fh - big) * 0.5f - 2 * s;
        dl->PushClipRect(a, b, true);
        const float nw = name.empty() ? 0 : Tracked(dl, title, big, {nx, ny}, kPaper, name, 4 * s);
        if (std::fmod(now, 1.0f) < 0.6f)
            dl->AddRectFilled({nx + nw + 6 * s, fy + 26 * s}, {nx + nw + 12 * s, fy + fh - 26 * s}, kFlame);
        if (name.empty()) Text(dl, body, fb * 0.8f, {nx + 30 * s, fy + (fh - fb * 0.8f) * 0.5f}, kMuted, "Type a name");
        dl->PopClipRect();
        // Save: the name kept (the page's own Done key)
        const ImVec2 sa{x0, b.y + 26 * s}, sb{x0 + 240 * s, b.y + 26 * s + 64 * s};
        on_save = !over_ui && In(m, sa, sb);
        CutGradient(dl, sa, sb, 10 * s, Alpha(kEmber, on_save ? 250 : 200), Alpha(kFlame, on_save ? 230 : 150));
        Cut(dl, sa, sb, 10 * s, Alpha(kGold, on_save ? 240 : 150), 1.5f * s);
        Tracked(dl, bold, fs, {sa.x + 34 * s, (sa.y + sb.y) * 0.5f - fs * 0.5f}, on_save ? kInk : kPaper, "SAVE", 4 * s);
        Text(dl, small, fs, {sb.x + 28 * s, (sa.y + sb.y) * 0.5f - fs * 0.5f}, kMuted,
             "Up to 8 letters, numbers and spaces. Backspace deletes, Enter saves.");
    }

    // the rows
    const float top = page.texts.empty() ? content_top : std::min(ty3 + 24 * s, bottom - 70 * s);
    const float rh = 62 * s, gap = 10 * s, nb = 58 * s;  // a row's height, the gap, the number's box
    const int n = int(page.rows.size());
    // the view: the wheel scrolls it (the page, not the rows' focus: nothing is chosen or changed by it), and the
    // focus moved by the keys is brought into it; the mouse resting over a row only lights it
    static float scroll = 0, glow_y = -1, view = 0;
    static uint32_t scroll_page = 0;
    static int view_focus = -2;
    if (page.page != scroll_page) scroll = view = 0, glow_y = -1, scroll_page = page.page, view_focus = -2;
    const float most = std::max(0.0f, n * (rh + gap) - gap - (bottom - top));
    if (page.focus != view_focus) {  // the keys moved the focus (or the page opened): it is shown
        view_focus = page.focus;
        if (page.focus >= 0) {
            const float fy = page.focus * (rh + gap);
            if (fy - view < 0) view = fy;
            if (fy + rh - view > bottom - top) view = fy + rh - (bottom - top);
        }
    }
    const bool grabbed = g_grab_id && g_grab_page == page.page && page.focus >= 0 && page.rows[page.focus].id == g_grab_id &&
                         page.rows[page.focus].kind == kModernSlider;
    int slider_steps = 0;  // a chosen slider: the wheel changes it instead (queued with the clicks below)
    if (!over_ui && io.MouseWheel != 0) {
        if (grabbed) slider_steps = io.MouseWheel > 0 ? 1 : -1;
        else view -= io.MouseWheel * (rh + gap) * 1.5f;
    }
    view = std::clamp(view, 0.0f, most);
    float want = view;
    const float ease = 1 - std::exp(-io.DeltaTime * 16);
    scroll += (want - scroll) * ease;
    if (std::fabs(want - scroll) < 0.5f) scroll = want;

    // the value column: the same place on every row, so the eye finds it
    const float vw = std::min(380 * s, rw * 0.44f), aw = 46 * s;
    struct Hit {
        int row = -1, control = -1;
        bool drag = false, grab = false;  // grab: a slider chosen for the wheel
    } hit;
    static int hovered = -1;
    int hover = -1;
    static uint32_t drag_id = 0;
    static int drag_dir = 0;
    static float drag_track[2] = {0, 0};
    uint32_t wheel_id = 0;
    dl->PushClipRect({0, top - 6 * s}, {W, bottom + 6 * s}, true);
    // the focus: an ember bar easing to its row, under the rows' text
    int focus_row = -1;
    for (int i = 0; i < n; i++)
        if (page.rows[i].focused) focus_row = i;
    if (focus_row >= 0) {
        const float fy = top + focus_row * (rh + gap) - scroll;
        if (glow_y < 0) glow_y = fy;
        glow_y += (fy - glow_y) * ease;
        const ImVec2 a{x0, glow_y}, b{x0 + rw, glow_y + rh};
        CutGradient(dl, a, b, 12 * s, Alpha(kEmber, 215), Alpha(kEmber, 26));
        Cut(dl, a, b, 12 * s, Alpha(kFlame, 200), 1.5f * s);
        // a light passing over it now and then
        const float sweep = std::fmod(now * 0.42f, 1.0f) * 2.2f - 0.4f;
        if (sweep > -0.2f && sweep < 1.2f) {
            const float sx = a.x + sweep * rw, sw = 160 * s;
            dl->PushClipRect(a, b, true);
            dl->AddRectFilledMultiColor({sx - sw, a.y}, {sx, b.y}, Alpha(kPaper, 0), Alpha(kPaper, 34), Alpha(kPaper, 34), Alpha(kPaper, 0));
            dl->AddRectFilledMultiColor({sx, a.y}, {sx + sw, b.y}, Alpha(kPaper, 34), Alpha(kPaper, 0), Alpha(kPaper, 0), Alpha(kPaper, 34));
            dl->PopClipRect();
        }
    } else {
        glow_y = -1;
    }
    for (int i = 0; i < n; i++) {
        const ModernRow& r = page.rows[i];
        const float y = top + i * (rh + gap) - scroll;
        if (y + rh < top - rh || y > bottom + rh) continue;
        const ImVec2 a{x0, y}, b{x0 + rw, y + rh};
        const bool in = !over_ui && In(m, a, b) && m.y >= top && m.y < bottom;
        if (in) hover = i;
        if (!r.focused) {
            Cut(dl, a, b, 12 * s, in ? Tc(54, 28, 12, 200) : Tc(18, 12, 8, 150));
            Cut(dl, a, b, 12 * s, in ? Alpha(kGold, 150) : Alpha(kCream, 22), 1.2f * s);
        }
        // the number: 1 to 9 a key (pressed, that row); none where the page has one row alone
        const bool numbered = n > 1;
        if (numbered) {
            char num[8];
            std::snprintf(num, sizeof num, "%d", i + 1);
            const ImVec2 na{a.x + 8 * s, a.y + 8 * s}, nbx{a.x + 8 * s + nb - 8 * s, b.y - 8 * s};
            if (r.focused) Cut(dl, na, nbx, 7 * s, Alpha(kInk, 200));
            const float nw = Width(bold, fs * 0.9f, num);
            Text(dl, bold, fs * 0.9f, {(na.x + nbx.x - nw) * 0.5f, a.y + (rh - fs * 0.9f) * 0.5f - 1 * s},
                 r.focused ? kGold : i < 9 ? kMuted : kDim, num);
        }
        const bool waiting = r.disabled && r.id == 0x10000165 && page.page == 0x40000049;
        const ImU32 tc = waiting ? kCream : r.disabled ? Alpha(kMuted, 140) : r.focused ? kPaper : kCream;
        const std::string label = Keys(r.label);
        const float lx = a.x + (numbered ? nb + 16 * s : 26 * s), ly = y + (rh - fb) * 0.5f - 1 * s;
        const bool value = r.kind == kModernChoice || r.kind == kModernSlider || (r.kind == kModernList && !r.value.empty() && !r.list);
        dl->PushClipRect({lx, a.y}, {value ? b.x - vw - 16 * s : b.x - 40 * s, b.y}, true);
        Text(dl, body, fb, {lx, ly}, tc, label.c_str());
        dl->PopClipRect();
        if (value) {
            if (in && r.focused) wheel_id = r.id;  // only the setting chosen: the wheel elsewhere scrolls
            const float vr = b.x - 10 * s, vl = vr - vw, cy = y + rh * 0.5f;
            const ImVec2 la{vl, a.y + 6 * s}, lb{vl + aw, b.y - 6 * s}, ra{vr - aw, a.y + 6 * s}, rb{vr, b.y - 6 * s};
            const bool hot_l = in && In(m, la, lb), hot_r = in && In(m, ra, rb);
            const ImU32 arrow = r.focused || in ? kGold : Alpha(kGold, 110);
            if (hot_l) Cut(dl, la, lb, 6 * s, Alpha(kGold, 60));
            if (hot_r) Cut(dl, ra, rb, 6 * s, Alpha(kGold, 60));
            Arrow(dl, {(la.x + lb.x) * 0.5f, cy}, 10 * s, false, hot_l ? kPaper : arrow);
            Arrow(dl, {(ra.x + rb.x) * 0.5f, cy}, 10 * s, true, hot_r ? kPaper : arrow);
            const float il = lb.x + 8 * s, ir = ra.x - 8 * s;  // between the arrows
            if (r.kind == kModernSlider && r.id == g_grab_id && g_grab_page == page.page) {  // chosen: the wheel adjusts
                Cut(dl, {vl - 6 * s, a.y + 3 * s}, {vr + 4 * s, b.y - 3 * s}, 8 * s, Alpha(kFlame, 230), 2 * s);
                Tracked(dl, bold, 15 * s, {vl - 4 * s, a.y - 14 * s}, kFlame, "SCROLL TO ADJUST", 2 * s);
            }
            if (r.kind == kModernSlider && r.slider_max > 0) {
                const std::string v = r.value;
                const float pw2 = std::max(76 * s, Width(body, fb * 0.8f, v.c_str()) + 8 * s);
                const float tx0 = il + 4 * s, tx1 = ir - pw2 - 10 * s, f = std::clamp(float(r.slider_value) / float(r.slider_max), 0.0f, 1.0f);
                dl->AddRectFilled({tx0, cy - 3 * s}, {tx1, cy + 3 * s}, Alpha(kCream, 40), 2 * s);
                for (int k = 1; k < 10; k++) {
                    const float kx = std::round(tx0 + (tx1 - tx0) * k / 10.0f);
                    dl->AddLine({kx, cy + 6 * s}, {kx, cy + 10 * s}, Alpha(kCream, 50), 1 * s);
                }
                const float kx = tx0 + (tx1 - tx0) * f;
                dl->AddRectFilledMultiColor({tx0, cy - 3 * s}, {kx, cy + 3 * s}, kEmber, kFlame, kFlame, kEmber);
                const float d = (r.focused || in ? 11 : 9) * s;  // the knob: a diamond
                dl->AddQuadFilled({kx, cy - d}, {kx + d, cy}, {kx, cy + d}, {kx - d, cy}, r.focused ? kPaper : kCream);
                dl->AddQuad({kx, cy - d}, {kx + d, cy}, {kx, cy + d}, {kx - d, cy}, kEmber, 2 * s);
                const float w = Width(body, fb * 0.8f, v.c_str());
                Text(dl, body, fb * 0.8f, {ir - w, cy - fb * 0.4f - 1 * s}, r.focused ? kPaper : kGold, v.c_str());
                if (in && In(m, {tx0 - 12 * s, a.y}, {tx1 + 12 * s, b.y})) {
                    hit = {i, -1, true};
                    if (!drag_id) drag_track[0] = tx0, drag_track[1] = tx1;
                }
            } else {
                const std::string v = r.value;
                float size = fb * 0.86f, w = Width(body, size, v.c_str());
                if (w > ir - il) size *= (ir - il) / w, w = ir - il;
                Text(dl, body, size, {(il + ir - w) * 0.5f, cy - size * 0.5f - 1 * s}, r.focused ? kPaper : kGold, v.c_str());
            }
            // a click changes it: an arrow steps that way, anywhere else on a choice its next value; a slider's
            // track sets it where clicked (dragged), elsewhere the slider is chosen for the wheel
            if (in && hit.row < 0)
                hit = {i, hot_l ? int(input::kLeft) : hot_r ? int(input::kRight)
                              : r.kind == kModernChoice ? int(input::kRight) : -1, false, r.kind == kModernSlider};
            if (in && hit.row == i && hit.drag) hit.grab = true;
        } else {
            if (!waiting && (r.focused || in)) Arrow(dl, {b.x - 30 * s, y + rh * 0.5f}, 10 * s, true, r.focused ? kPaper : kGold);
            if (in) hit = {i, int(input::kA)};
        }
    }
    dl->PopClipRect();
    // more above or below: a fade, and a thin bar on the right
    if (scroll > 1)
        dl->AddRectFilledMultiColor({x0 - 2 * s, top - 6 * s}, {x0 + rw + 2 * s, top + 30 * s}, Alpha(kInk, 200), Alpha(kInk, 200), Alpha(kInk, 0), Alpha(kInk, 0));
    if (scroll < most - 1)
        dl->AddRectFilledMultiColor({x0 - 2 * s, bottom - 30 * s}, {x0 + rw + 2 * s, bottom + 6 * s}, Alpha(kInk, 0), Alpha(kInk, 0), Alpha(kInk, 200), Alpha(kInk, 200));
    if (most > 1) {
        const float bx = x0 + rw + 22 * s, span = bottom - top, th = std::max(40 * s, span * span / (span + most));
        const float by = top + (span - th) * (scroll / most);
        dl->AddRectFilled({bx, top}, {bx + 3 * s, bottom}, Alpha(kCream, 24), 2 * s);
        dl->AddRectFilled({bx, by}, {bx + 3 * s, by + th}, kEmber, 2 * s);
    }

    static int kick_peer = -1;
    static std::string kick_address;
    static float kick_until = 0;
    const LanSlot* kick_hover = nullptr;
    bool armed = false;
    // the split screen's agents, Netplay's slots, or what it waits for: on the right
    if (!page.waiting.empty()) {
        Text(dl, body, 32 * s, {pw + 30 * s, top}, kCream, page.waiting.c_str());
    } else if (!page.slots.empty()) {
        const float left = pw + 30 * s, right = W - 60 * s;
        const float u = std::max(.5f * s, std::min(s, (right - left) / 680.f));
        float y = content_top;
        Tracked(dl, bold, 24 * u, {left, y}, kGold, SlotSummary(page.slots, page.next_round) + "  /  F1 DETAILS", 2 * s);
        y += 48 * s;
        for (const auto& slot : page.slots) {
            const bool mine = slot.mine(page.me);
            const ImVec2 a{left, y}, b{right, y + 66 * s};
            if (mine) CutGradient(dl, a, b, 12 * s, Alpha(kEmber, 220), Alpha(kEmber, 60));
            else Cut(dl, a, b, 12 * s, Tc(20, 12, 8, 215));
            Cut(dl, a, b, 12 * s, mine ? Alpha(kFlame, 220) : Alpha(kGold, 70), 1.5f * s);
            Text(dl, bold, 30 * u, {left + 20 * u, y + 33 * s - 15 * u}, mine ? kPaper : kGold, std::to_string(slot.number).c_str());
            const float cy = y + 33 * s;
            SlotText(slot, page.me, dl, body, small, left, right, cy, u);
            if (!slot.kick_address.empty()) {
                const bool confirm = slot.peer == kick_peer && slot.kick_address == kick_address && now < kick_until;
                armed |= confirm;
                const ImVec2 ka{right - 118*u, cy - 23*u}, kb{right - 10*u, cy + 23*u};
                const bool hot = !over_ui && In(m, ka, kb);
                if (hot) kick_hover = &slot;
                const char* caption = confirm ? "Confirm" : "Kick";
                const float size = (confirm ? 22 : 26) * u;
                Cut(dl, ka, kb, 8*u, confirm ? Tc(172, 46, 25) : hot ? kEmber : Tc(65, 27, 11));
                Cut(dl, ka, kb, 8*u, kFlame, 1.5f*u);
                Text(dl, bold, size, {(ka.x + kb.x - Width(bold, size, caption)) / 2, cy - size / 2},
                     hot && !confirm ? kInk : kPaper, caption);
            }
            y += 76 * s;
        }
        MatchDetails(page, dl, small, left, right, y + 14 * s, u);
    } else if (page.agents.size() >= 2) {
        const float cw = 330 * s, ch = 150 * s, gx = pw + 40 * s, gy = top;
        for (int k = 0; k < int(page.agents.size()) && k < 4; k++) {
            const ImVec2 a{gx + (k % 2) * (cw + 24 * s), gy + (k / 2) * (ch + 24 * s)}, b{a.x + cw, a.y + ch};
            if (k == 0) CutGradient(dl, a, b, 16 * s, Alpha(kEmber, 210), Alpha(kEmber, 50));
            else Cut(dl, a, b, 16 * s, Tc(20, 12, 8, 210));
            Cut(dl, a, b, 16 * s, k == 0 ? Alpha(kFlame, 220) : Alpha(kGold, 70), 1.5f * s);
            Text(dl, body, fb * 0.9f, {a.x + 22 * s, a.y + 18 * s}, kPaper, page.agents[k].c_str());
            const char* st = k == 0 ? (page.rows.empty() ? "Press Enter to join" : "Joined") : "Connect a controller";
            Text(dl, small, fs, {a.x + 22 * s, a.y + ch - 48 * s}, k == 0 ? kCream : kMuted, st);
        }
    }

    if (page.page == 0x40000013) {
        const int row = hover >= 0 ? hover : focus_row;
        const float left = pw + 30*s, space = W - left - 60*s;
        const float side = std::min({space - 32*s, bottom - content_top - 90*s, 512*s});
        if (row >= 0 && row < n && page.rows[row].map_preview >= 0 && side > 100*s) {
            const auto& map = page.rows[row];
            const ImVec2 a{left + (space - side) / 2, content_top + 14*s}, b{a.x + side, a.y + side};
            Cut(dl, {a.x-12*s, a.y-12*s}, {b.x+12*s, b.y+76*s}, 12*s, Alpha(kInk, 218));
            Cut(dl, {a.x-12*s, a.y-12*s}, {b.x+12*s, b.y+76*s}, 12*s, Alpha(kGold, 175), 1.5f*s);
            DrawMap(dl, map.map_preview, a, b);
            const float size = 34*s * std::min(1.f, side / std::max(1.f, Width(bold, 34*s, map.label.c_str())));
            Text(dl, bold, size, {a.x + (side - Width(bold, size, map.label.c_str())) / 2, b.y + 36*s - size/2},
                 kGold, map.label.c_str());
        }
    }
    const int portrait = page.page == 0x4000003F
        ? CharacterPicker(page, dl, bold, pw + 30*s, content_top, W - pw - 90*s, bottom, s, over_ui)
        : CharacterPicker(page, dl, bold, x0, top + n * (rh + gap) + 26*s, rw, bottom, s, over_ui);

    // the page's content slides in from the left as it opens
    if (page_t < 1) {
        const float e = 1 - (1 - page_t) * (1 - page_t), dx = (1 - e) * -28 * s;
        for (int k = content_from; k < dl->VtxBuffer.Size; k++) {
            ImDrawVert& v = dl->VtxBuffer[k];
            v.pos.x += dx;
            const uint32_t al = (v.col >> IM_COL32_A_SHIFT) & 0xFF;
            v.col = (v.col & ~IM_COL32_A_MASK) | (uint32_t(float(al) * e) << IM_COL32_A_SHIFT);
        }
    }

    // Info: the page's help, under the rows
    if (info_h > 0) {
        const float iy = foot - 26 * s - info_h;
        dl->AddRectFilledMultiColor({x0, iy}, {x0 + rw, iy + info_h}, Tc(36, 20, 10, 170), Tc(36, 20, 10, 60), Tc(36, 20, 10, 60), Tc(36, 20, 10, 170));
        dl->AddRectFilled({x0, iy}, {x0 + 3 * s, iy + info_h}, kGold);
        Tracked(dl, bold, 18 * s, {x0 + 22 * s, iy + 14 * s}, kGold, "INFO", 4 * s);
        const std::string help = Keys(info_text);
        dl->PushClipRect({x0, iy}, {x0 + rw, iy + info_h - 6 * s}, true);
        Text(dl, small, 27 * s, {x0 + 22 * s, iy + 42 * s}, kCream, help.c_str(), rw - 44 * s);
        dl->PopClipRect();
    }

    // the footer: Back as a button, then the keys as keycaps
    dl->AddRectFilled({0, foot}, {W, H}, Alpha(kInk, 215));
    dl->AddRectFilledMultiColor({0, foot}, {W * 0.6f, foot + 2 * s}, kEmber, Alpha(kEmber, 0), Alpha(kEmber, 0), kEmber);
    // (none on the main menu: nothing is behind it)
    const bool has_back = page.page != 0x40000002;
    const bool session = page.page == 0x40000049 && (!page.slots.empty() || !page.waiting.empty());
    const ImVec2 ba{x0, foot + 20 * s}, bb{has_back ? x0 + 168 * s : x0 - 16 * s, H - 20 * s};
    const bool on_back = has_back && !over_ui && In(m, ba, bb);
    if (has_back) {
        if (on_back) CutGradient(dl, ba, bb, 10 * s, Alpha(kEmber, 230), Alpha(kFlame, 200));
        else Cut(dl, ba, bb, 10 * s, Tc(30, 18, 10, 220));
        Cut(dl, ba, bb, 10 * s, Alpha(kGold, on_back ? 230 : 120), 1.5f * s);
        Arrow(dl, {ba.x + 28 * s, (ba.y + bb.y) * 0.5f}, 9 * s, false, on_back ? kInk : kGold);
        Tracked(dl, bold, fs * 0.85f, {ba.x + 50 * s, (ba.y + bb.y) * 0.5f - fs * 0.45f}, on_back ? kInk : kCream,
                session ? "LEAVE" : "BACK", 3 * s);
    }
    // ONLINE: the Online page (host, join by IP, the players), as F1 opens it; not in the driving missions' menus
    const ImVec2 oa{bb.x + 16 * s, ba.y}, ob{bb.x + 16 * s + 262 * s, bb.y};
    const bool on_online = !kDriving && !over_ui && In(m, oa, ob);
    if (!kDriving) {
        if (on_online) CutGradient(dl, oa, ob, 10 * s, Alpha(kEmber, 230), Alpha(kFlame, 200));
        else Cut(dl, oa, ob, 10 * s, Tc(30, 18, 10, 220));
        Cut(dl, oa, ob, 10 * s, Alpha(kGold, on_online ? 230 : 120), 1.5f * s);
        const float gx = oa.x + 30 * s, gy = (oa.y + ob.y) * 0.5f;  // a small globe: a ring and its meridian
        dl->AddCircle({gx, gy}, 9 * s, on_online ? kInk : kGold, 20, 1.6f * s);
        dl->AddEllipse({gx, gy}, {4 * s, 9 * s}, on_online ? kInk : kGold, 0, 16, 1.4f * s);
        dl->AddLine({gx - 9 * s, gy}, {gx + 9 * s, gy}, on_online ? kInk : kGold, 1.4f * s);
        Tracked(dl, bold, fs * 0.85f, {oa.x + 52 * s, gy - fs * 0.45f}, on_online ? kInk : kCream,
                session ? "SESSION" : "MULTIPLAYER", 3 * s);
    }
    {
        // the page's own button line (~A Enter ...), else ours; each [key] a keycap and its word after it
        std::string hint = Keys(page.prompt);
        if (hint.empty() || hint.find('[') == std::string::npos)
            hint = "[Enter] Select [Esc] Back [Left/Right] Change [1-9] Pick [Wheel] Scroll";
        if (hint.find("[1-9]") == std::string::npos && n > 1) hint += " [1-9] Pick";
        if (!kDriving) hint += session ? " [F1] Session" : " [F1] Multiplayer";
        Keycaps(dl, bold, small, W, H, (foot + H) * 0.5f, (kDriving ? bb.x : ob.x) + 40 * s, hint);
    }
    // ---- the mouse
    std::lock_guard lock(g_lock);
    g_wheel_id = over_ui ? 0 : wheel_id, g_wheel_page = page.page;
    if (g_grab_id && (g_grab_page != page.page ||
                      (now - g_grab_time > 0.4f && g_actions.empty() && (focus_row < 0 || page.rows[focus_row].id != g_grab_id))))
        g_grab_id = 0;
    // a crumb clicked earlier: back again as each page comes up, until there (a page with no title, a question, stops)
    if (back_left > 0) {
        if (now > back_until || page.title.empty()) back_left = 0;
        else if (page.page != back_page) {
            g_actions.push_back({0, input::kB, page.page, false, 0});
            back_page = page.page, back_left--, back_until = now + 2.5f;
        }
    }
    // the mouse over a row lights it (drawn above) and takes nothing: a click focuses and acts (below)
    hovered = hover;
    g_hover_help = hover >= 0 && hover < int(page.rows.size()) ? page.rows[hover].help : std::string();
    if (slider_steps && g_actions.size() < 16)
        g_actions.push_back({g_grab_id, slider_steps > 0 ? int(input::kRight) : int(input::kLeft), page.page, false, 0});
    static uint32_t was_held = 0;
    const uint32_t held = input::MouseButtons(), pressed = held & ~was_held;
    was_held = held;
    // a slider's track held: steps toward the pointer, one at a time as the last lands, until it passes
    if (drag_id) {
        const ModernRow* r = nullptr;
        for (const auto& row : page.rows)
            if (row.id == drag_id) r = &row;
        if (!(held & 1) || !r || r->slider_max == 0) {
            drag_id = 0;
        } else if (g_actions.empty() && g_presses.empty() && g_held.control < 0) {
            const float target = std::clamp((m.x - drag_track[0]) / std::max(1.0f, drag_track[1] - drag_track[0]), 0.0f, 1.0f);
            const float cur = float(r->slider_value) / float(r->slider_max), half = 0.5f / float(r->slider_max);
            const int dir = target > cur + half ? 1 : target < cur - half ? -1 : 0;
            if (dir && (drag_dir == 0 || dir == drag_dir)) {
                g_actions.push_back({drag_id, dir > 0 ? int(input::kRight) : int(input::kLeft), page.page, false, 0});
                drag_dir = dir;
            } else if (dir != drag_dir) {
                drag_dir = 0;  // passed it: still until the pointer moves on
            }
        }
    }
    if (over_ui) return;
    const bool left = pressed & 1, right = pressed & 2;
    if (!armed || right) kick_peer = -1;
    if (left && kick_hover) {
        if (kick_peer == kick_hover->peer && kick_address == kick_hover->kick_address) {
            g_actions.push_back({0, -1, page.page, false, 0, -1, kick_peer, kick_address});
            kick_peer = -1;
        } else {
            kick_peer = kick_hover->peer;
            kick_address = kick_hover->kick_address;
            kick_until = now + 4;
        }
        return;
    }
    if (left) kick_peer = -1;
    if (left && hit.row >= 0 && page.rows[hit.row].disabled) return;
    if (left && portrait >= 0) {
        g_actions.push_back({kCharacterRow, -1, page.page, false, 0, portrait});
        return;
    }
    if (left && crumb_click >= 0) {
        const int depth = int(crumbs.size()) - 1 - crumb_click;
        if (depth > 0) {
            g_actions.push_back({0, input::kB, page.page, false, 0});
            back_left = depth - 1, back_page = page.page, back_until = now + 2.5f;
        }
        return;
    }
    if (left && tab_to >= 0 && page.tab >= 0) {
        const int d = tab_to - page.tab;
        for (int k = 0; k < std::abs(d) && k < 8; k++) g_actions.push_back({0, d > 0 ? int(input::kRight) : int(input::kLeft), page.page, false, 0});
        g_walk_page = page.page, g_walk_since = NowMs();  // the tabs between not drawn; the one clicked lit at once
        g_page.tab = tab_to;
        return;
    }
    (void)right;  // the right button is Back in MenuMouse, as Esc
    if (on_back && left) {
        g_actions.push_back({0, input::kB, page.page, false, 0});
        return;
    }
    if (on_online && left) {
        OnlineOpen(true);
        return;
    }
    if (on_save && left) {
        if (g_typed.size() < 32) g_typed.push_back('\n');
        return;
    }
    if (left && hit.row >= 0) {
        const ModernRow& r = page.rows[hit.row];
        if (hit.grab) g_grab_id = r.id, g_grab_page = page.page, g_grab_time = now;
        if (hit.drag) {
            drag_id = r.id, drag_dir = 0;
            if (!r.focused) g_actions.push_back({r.id, -1, page.page, false, 0});
        } else if (hit.control >= 0) {
            g_actions.push_back({r.id, hit.control, page.page, r.list, r.list_step});
        } else if (!r.focused) {
            g_actions.push_back({r.id, -1, page.page, false, 0});
        }
    }
}
#endif

// GameInfo::ui: the page drawn, the mouse's clicks queued for the game's thread
void ModernMenuUi(double) {
#ifndef XBE_HEADLESS
    ModernPage page;
    {
        std::lock_guard lock(g_lock);
        g_wheel_id = 0;
        if (OnlinePanelOpen()) return;  // the Online page (src/game/online_page.cpp) covers them
        if ((!modern_menus || !g_page.up) && g_page.slots.empty() && g_page.waiting.empty()) return;
        page = g_page;
    }
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (W < 64 || H < 64) return;
    const float s = H / 1080.0f;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    g_ui_keys = io.WantCaptureKeyboard || io.WantTextInput;
    ImFont* body = g_body ? g_body : ImGui::GetFont();
    ImFont* title = g_title ? g_title : body;
    ImFont* small = g_small ? g_small : body;
    if (!modern_menus) return ClassicRoster(page, W, H, dl, body);
    if (!page.up) return;
    if (menu_theme != 1) return NightfireUi(page, W, H, dl, body, title, small, g_bold ? g_bold : body);
    const float fb = 40 * s, ft = 84 * s, fs = 28 * s;

    // the panel: navy down the left, fading out over the movie; a thin electric line at its edge
    const float pw = std::max(W * 0.5f, 980 * s);
    dl->AddRectFilledMultiColor({0, 0}, {pw * 0.62f, H}, IM_COL32(5, 14, 36, 238), IM_COL32(5, 14, 36, 210),
                                IM_COL32(5, 14, 36, 210), IM_COL32(5, 14, 36, 238));
    dl->AddRectFilledMultiColor({pw * 0.62f, 0}, {pw, H}, IM_COL32(5, 14, 36, 210), IM_COL32(5, 14, 36, 0),
                                IM_COL32(5, 14, 36, 0), IM_COL32(5, 14, 36, 210));
    dl->AddRectFilledMultiColor({0, 0}, {W, 140 * s}, IM_COL32(9, 30, 78, 150), IM_COL32(9, 30, 78, 150),
                                IM_COL32(9, 30, 78, 0), IM_COL32(9, 30, 78, 0));
    dl->AddRectFilled({0, H - 96 * s}, {W, H}, IM_COL32(3, 9, 24, 200));
    dl->AddLine({0, H - 96 * s}, {W, H - 96 * s}, IM_COL32(40, 120, 255, 160), 2 * s);

    const float x0 = 96 * s, rw = pw - x0 - 90 * s;
    // the kicker and the title
    dl->AddText(small, fs, {x0, 64 * s}, kCyan, "007  NIGHTFIRE");
    dl->AddRectFilled({x0, 102 * s}, {x0 + 72 * s, 106 * s}, kElectric);
    std::string t = page.title.empty() ? std::string("MENU") : page.title;
    for (char& c : t) c = char(std::toupper(static_cast<unsigned char>(c)));
    dl->AddText(title, ft, {x0, 116 * s}, kWhite, t.c_str());

    // tabs (the pause screen's): pills in a row, arrows either side for left / right
    int tab_click = 0;
    if (!page.tabs.empty()) {
        float tx = x0 + 44 * s, ty2 = 212 * s, th = 44 * s;
        ImVec2 mp = io.MousePos;
        auto arrow = [&](float x, bool right) {
            ImVec2 a{x, ty2}, b{x + 34 * s, ty2 + th};
            bool in = mp.x >= a.x && mp.x < b.x && mp.y >= a.y && mp.y < b.y;
            float cy = ty2 + th * 0.5f, cx = x + 17 * s, d = right ? 1.0f : -1.0f;
            dl->AddTriangleFilled({cx + 8 * s * d, cy}, {cx - 5 * s * d, cy - 10 * s}, {cx - 5 * s * d, cy + 10 * s},
                                  in ? kWhite : kCyan);
            return in;
        };
        bool left_in = arrow(x0, false);
        // the current tab: an electric pill sliding (eased) from the last one's place and width to its own
        static float pill_x = -1, pill_w = 0;
        std::vector<std::pair<float, float>> at;
        for (const std::string& t : page.tabs) {
            ImVec2 ts = small->CalcTextSizeA(fs, 1e9f, 0, t.c_str());
            at.push_back({tx, ts.x + 36 * s});
            dl->AddRectFilled({tx, ty2}, {tx + ts.x + 36 * s, ty2 + th}, IM_COL32(20, 50, 120, 140), th * 0.5f);
            tx += ts.x + 48 * s;
        }
        if (page.tab >= 0 && page.tab < int(at.size())) {
            const float e = 1 - std::exp(-io.DeltaTime * 22);
            if (pill_x < 0) pill_x = at[page.tab].first, pill_w = at[page.tab].second;
            pill_x = Lerp(pill_x, at[page.tab].first, e), pill_w = Lerp(pill_w, at[page.tab].second, e);
            dl->AddRectFilled({pill_x, ty2}, {pill_x + pill_w, ty2 + th}, IM_COL32(40, 120, 255, 235), th * 0.5f);
            dl->AddRect({pill_x, ty2}, {pill_x + pill_w, ty2 + th}, IM_COL32(120, 210, 255, 220), th * 0.5f, 0, 2 * s);
        } else {
            pill_x = -1;
        }
        for (size_t k = 0; k < page.tabs.size(); k++) {
            const bool cur = int(k) == page.tab;
            dl->AddText(small, fs, {at[k].first + 18 * s, ty2 + (th - fs) * 0.5f},
                        cur ? kWhite : page.tab >= 0 ? IM_COL32(150, 180, 225, 200) : kIce, page.tabs[k].c_str());
        }
        bool right_in = arrow(tx, true);
        tab_click = left_in ? -1 : right_in ? 1 : 0;
    }
    // a tab changed: the page's content slides up 20 px and fades in over 0.15 s (its vertices moved and faded below)
    static int last_tab = -1;
    static uint32_t last_tab_page = 0;
    static float content_t = 1;
    if (page.tab != last_tab || page.page != last_tab_page) {
        if (page.page == last_tab_page && last_tab >= 0 && page.tab >= 0) content_t = 0;
        last_tab = page.tab, last_tab_page = page.page;
    }
    content_t = std::min(1.0f, content_t + io.DeltaTime / 0.15f);
    const int content_from = dl->VtxBuffer.Size;
    // a page of text (objectives, a score, a message box's words): its lines under the title, a table's (a tab
    // between a line's label and its value) values on the right; the rows, if any, under them
    const float top0 = (page.tabs.empty() ? 250 : 290) * s, bottom = H - 190 * s;
    float ty3 = top0;
    for (const std::string& t0 : page.texts) {
        const std::string t = Keys(t0);
        if (t.find('\t') != std::string::npos) {  // a table's line: the first column left, the others right aligned
            std::vector<std::string> col;
            for (size_t a = 0, b; a <= t.size(); a = b + 1) {
                b = t.find('\t', a);
                if (b == std::string::npos) b = t.size();
                col.push_back(t.substr(a, b - a));
            }
            // the first line a header when it is words alone (the score's "Category  Current  Target")
            const bool head = &t0 == &page.texts.front() && t0.find('~') == std::string::npos &&
                              std::none_of(t0.begin(), t0.end(), [](char c) { return c >= '0' && c <= '9'; });
            const float lh = fb * 0.72f, cw = 200 * s;
            dl->AddRectFilled({x0, ty3 - 5 * s}, {x0 + rw, ty3 + lh + 5 * s},
                              head ? IM_COL32(20, 50, 120, 170) : IM_COL32(9, 24, 60, 120), 8 * s);
            dl->AddText(body, lh, {x0 + 20 * s, ty3}, head ? kCyan : kIce, col[0].c_str());
            for (size_t k = 1; k < col.size(); k++) {
                ImVec2 vs = body->CalcTextSizeA(lh, 1e9f, 0, col[k].c_str());
                const float right = x0 + rw - 20 * s - float(col.size() - 1 - k) * cw;
                const float x = col.size() == 2 ? x0 + rw * 0.5f + 10 * s : right - vs.x;
                dl->AddText(body, lh, {x, ty3}, head ? kCyan : col.size() == 2 ? kIce : kWhite, col[k].c_str());
            }
            ty3 += lh + 16 * s;
        } else {
            ImVec2 ts = body->CalcTextSizeA(fb * 0.8f, 1e9f, rw, t.c_str());
            dl->AddText(body, fb * 0.8f, {x0 + 8 * s, ty3}, kIce, t.c_str(), nullptr, rw);
            ty3 += ts.y + 14 * s;
        }
        if (ty3 > bottom) break;
    }
    // the rows: one under another, the focused one kept in view
    const float top = page.texts.empty() ? top0 : std::min(ty3 + 26 * s, bottom - 70 * s), rh = 70 * s, gap = 12 * s;
    const int n = int(page.rows.size());
    static float scroll = 0, glow_y = -1;
    static uint32_t last_page = 0;
    if (page.page != last_page) scroll = 0, glow_y = -1, last_page = page.page;
    float want = scroll;
    if (page.focus >= 0) {
        float fy = page.focus * (rh + gap);
        if (fy - want < 0) want = fy;
        if (fy + rh - want > bottom - top) want = fy + rh - (bottom - top);
    }
    float most = std::max(0.0f, n * (rh + gap) - gap - (bottom - top));
    want = std::clamp(want, 0.0f, most);
    const float ease = 1 - std::exp(-io.DeltaTime * 14);
    scroll = Lerp(scroll, want, ease);

    ImVec2 m = io.MousePos;
    static int hovered = -1;
    int hover = -1;
    uint32_t blue_wheel = 0;
    bool over_ui = ImGui::GetIO().WantCaptureMouse;  // the settings window (F1) open over it
    dl->PushClipRect({0, top - 4 * s}, {W, bottom + 4 * s}, true);
    for (int i = 0; i < n; i++) {
        const ModernRow& r = page.rows[i];
        float y = top + i * (rh + gap) - scroll;
        if (y + rh < top - rh || y > bottom + rh) continue;
        ImVec2 a{x0, y}, b{x0 + rw, y + rh};
        bool in = !over_ui && m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y && m.y >= top && m.y < bottom;
        if (in) hover = i;
        dl->AddRectFilled(a, b, in ? IM_COL32(30, 70, 150, 170) : IM_COL32(9, 24, 60, 150), 10 * s);
        if (r.focused) {
            if (glow_y < 0) glow_y = y;
            glow_y = Lerp(glow_y, y, ease);
        }
        ImU32 tc = r.disabled ? IM_COL32(140, 160, 190, 160) : kIce;
        float ty = y + (rh - fb) * 0.5f;
        const std::string label = Keys(r.label);
        dl->AddText(body, fb, {a.x + 28 * s, ty}, r.focused ? kWhite : tc, label.c_str());
        // a choice's, list's or slider's value: between arrows on the right
        if (r.kind == kModernChoice || r.kind == kModernSlider || r.kind == kModernList) {
            if (in && r.focused && r.kind != kModernList) blue_wheel = r.id;  // only the chosen one
            std::string v = r.value;
            ImVec2 vs = body->CalcTextSizeA(fb, 1e9f, 0, v.c_str());
            float vr = b.x - 64 * s, vl = vr - vs.x;
            if (r.kind == kModernSlider && r.slider_max > 0) {
                const bool percent = !v.empty() && v.back() == '%';
                if (percent) {
                    dl->AddText(body, fb, {vl, ty}, r.focused ? kWhite : kCyan, v.c_str());
                    vr -= 112 * s;
                }
                float bw = (percent ? 132 : 220) * s, bx = vr - bw, by = y + rh * 0.5f;
                dl->AddRectFilled({bx, by - 3 * s}, {vr, by + 3 * s}, IM_COL32(255, 255, 255, 50), 3 * s);
                float f = std::clamp(float(r.slider_value) / float(r.slider_max), 0.0f, 1.0f);
                dl->AddRectFilled({bx, by - 3 * s}, {bx + bw * f, by + 3 * s}, kCyan, 3 * s);
                dl->AddCircleFilled({bx + bw * f, by}, 9 * s, kWhite);
                vl = bx;
            } else {
                dl->AddText(body, fb, {vl, ty}, r.focused ? kWhite : kCyan, v.c_str());
            }
            ImU32 ac = r.focused || in ? kCyan : IM_COL32(120, 160, 220, 120);
            float cy = y + rh * 0.5f, l = vl - 34 * s, rr = b.x - 34 * s;
            dl->AddTriangleFilled({l - 8 * s, cy}, {l + 4 * s, cy - 10 * s}, {l + 4 * s, cy + 10 * s}, ac);
            dl->AddTriangleFilled({rr + 8 * s, cy}, {rr - 4 * s, cy - 10 * s}, {rr - 4 * s, cy + 10 * s}, ac);
        } else if (r.focused) {
            float cy = y + rh * 0.5f, rr = b.x - 34 * s;
            dl->AddTriangleFilled({rr + 8 * s, cy}, {rr - 4 * s, cy - 10 * s}, {rr - 4 * s, cy + 10 * s}, kWhite);
        }
    }
    // the focus: a bright bar sliding to its row, an electric edge on the left
    if (glow_y >= 0 && page.focus >= 0) {
        ImVec2 a{x0, glow_y}, b{x0 + rw, glow_y + rh};
        // a soft glow round the bar, breathing slowly (three halos, the outer fainter)
        const float breath = 0.75f + 0.25f * std::sin(float(ImGui::GetTime()) * 2.4f);
        for (int h = 1; h <= 3; h++) {
            const float grow = h * 5.0f * s;
            dl->AddRect({a.x - grow, a.y - grow}, {b.x + grow, b.y + grow}, IM_COL32(60, 150, 255, int((70 - 20 * h) * breath)),
                        (10 + h * 4) * s, 0, 3.0f * s);
        }
        dl->AddRectFilledMultiColor(a, b, IM_COL32(40, 120, 255, 120), IM_COL32(40, 120, 255, 20),
                                    IM_COL32(40, 120, 255, 20), IM_COL32(40, 120, 255, 120));
        dl->AddRect(a, b, IM_COL32(120, 210, 255, 220), 10 * s, 0, 2 * s);
        dl->AddRectFilled({a.x, a.y + 10 * s}, {a.x + 6 * s, b.y - 10 * s}, kCyan, 3 * s);
    }
    dl->PopClipRect();
    if (content_t < 1) {
        const float ct = 1 - (1 - content_t) * (1 - content_t), dy = (1 - ct) * 20 * s;  // eased out
        for (int k = content_from; k < dl->VtxBuffer.Size; k++) {
            ImDrawVert& v = dl->VtxBuffer[k];
            v.pos.y += dy;
            const uint32_t a = (v.col >> IM_COL32_A_SHIFT) & 0xFF;
            v.col = (v.col & ~IM_COL32_A_MASK) | (uint32_t(float(a) * ct) << IM_COL32_A_SHIFT);
        }
    }
    // parallax: the menu layer (panel, rows, text) leans a few pixels toward the mouse, eased, over the movie behind
    static float par_x = 0, par_y = 0;
    if (io.MousePos.x >= 0 && io.MousePos.y >= 0 && io.MousePos.x <= io.DisplaySize.x && io.MousePos.y <= io.DisplaySize.y) {
        const float tx = std::clamp((io.MousePos.x / io.DisplaySize.x - 0.5f) * 2.0f, -1.0f, 1.0f);
        const float ty = std::clamp((io.MousePos.y / io.DisplaySize.y - 0.5f) * 2.0f, -1.0f, 1.0f);
        par_x += (tx - par_x) * std::min(1.0f, io.DeltaTime * 6.0f);
        par_y += (ty - par_y) * std::min(1.0f, io.DeltaTime * 6.0f);
    } else {
        par_x += (0 - par_x) * std::min(1.0f, io.DeltaTime * 6.0f);
        par_y += (0 - par_y) * std::min(1.0f, io.DeltaTime * 6.0f);
    }
    const float shift_x = -par_x * 6.0f * s, shift_y = -par_y * 4.0f * s;  // the menu moves against the pointer
    if (std::fabs(shift_x) > 0.05f || std::fabs(shift_y) > 0.05f)
        for (int k = content_from; k < dl->VtxBuffer.Size; k++) {
            dl->VtxBuffer[k].pos.x += shift_x;
            dl->VtxBuffer[k].pos.y += shift_y;
        }
    // more above or below: a fade
    if (scroll > 1) dl->AddRectFilledMultiColor({0, top - 4 * s}, {pw, top + 40 * s}, IM_COL32(5, 14, 36, 230),
                                                IM_COL32(5, 14, 36, 230), IM_COL32(5, 14, 36, 0), IM_COL32(5, 14, 36, 0));
    if (scroll < most - 1)
        dl->AddRectFilledMultiColor({0, bottom - 40 * s}, {pw, bottom + 4 * s}, IM_COL32(5, 14, 36, 0),
                                    IM_COL32(5, 14, 36, 0), IM_COL32(5, 14, 36, 230), IM_COL32(5, 14, 36, 230));

    // the split screen's agents: four cards on the right, the first the keyboard's and controller 1's
    if (!page.waiting.empty()) {
        dl->AddText(body, 32*s, {pw + 30*s, top}, kIce, page.waiting.c_str());
    } else if (!page.slots.empty()) {
        const float left = pw + 30 * s, right = W - 55 * s;
        const float u = std::max(.5f*s, std::min(s, (right - left) / 680.f));
        float y = top0;
        const int free = int(std::count_if(page.slots.begin(), page.slots.end(), [](auto& slot) { return slot.open(); }));
        const auto summary = "MULTIPLAYER     /     " + std::to_string(free) + " OPEN     /     F1 DETAILS";
        dl->AddText(small, 28*u, {left, y}, kCyan, summary.c_str());
        y += 48*s;
        for (const auto& slot : page.slots) {
            bool mine = slot.mine(page.me);
            ImVec2 a{left, y}, b{right, y + 68*s};
            dl->AddRectFilled(a, b, mine ? IM_COL32(21, 74, 164, 235) : IM_COL32(7, 20, 52, 220), 10*s);
            dl->AddRect(a, b, mine ? kCyan : IM_COL32(80, 118, 180, 150), 10*s);
            dl->AddText(small, 30*u, {left+20*u, y+34*s-15*u}, kCyan, std::to_string(slot.number).c_str());
            dl->PushClipRect(a, {right - 195*u, b.y}, true);
            dl->AddText(body, 32*u, {left+75*u, y+34*s-16*u}, slot.open() ? kIce : kWhite,
                        slot.open() ? "Open" : slot.name.c_str());
            dl->PopClipRect();
            if (!slot.open())
                dl->AddText(small, 28*u, {right-183*u, y+34*s-14*u}, kCyan, slot.role(page.me).c_str());
            y += 79*s;
        }
    } else if (page.agents.size() >= 2) {
        const float cw = 330 * s, ch = 150 * s, gx = pw + 40 * s, gy = top;
        for (int k = 0; k < int(page.agents.size()) && k < 4; k++) {
            ImVec2 a{gx + (k % 2) * (cw + 24 * s), gy + (k / 2) * (ch + 24 * s)}, b{a.x + cw, a.y + ch};
            dl->AddRectFilled(a, b, k == 0 ? IM_COL32(20, 60, 150, 220) : IM_COL32(8, 22, 56, 200), 14 * s);
            dl->AddRect(a, b, k == 0 ? IM_COL32(120, 210, 255, 220) : IM_COL32(60, 110, 200, 120), 14 * s, 0, 2 * s);
            dl->AddText(body, fb * 0.9f, {a.x + 22 * s, a.y + 18 * s}, kWhite, page.agents[k].c_str());
            const char* st = k == 0 ? (page.rows.empty() ? "Press Enter to join" : "Joined") : "Connect a controller";
            dl->AddText(small, fs, {a.x + 22 * s, a.y + ch - 50 * s}, k == 0 ? kCyan : IM_COL32(140, 165, 205, 200), st);
        }
    }
    // the help line
    if (!page.help.empty())
        dl->AddText(small, fs, {x0, bottom + 30 * s}, IM_COL32(170, 200, 240, 230), Keys(page.help).c_str(), nullptr, rw);

    // the footer: Back, and the keys
    ImVec2 ba{x0, H - 74 * s}, bb{x0 + 170 * s, H - 22 * s};
    bool on_back = !over_ui && m.x >= ba.x && m.x < bb.x && m.y >= ba.y && m.y < bb.y;
    dl->AddRectFilled(ba, bb, on_back ? IM_COL32(40, 120, 255, 200) : IM_COL32(20, 50, 120, 170), 26 * s);
    dl->AddText(body, fb * 0.8f, {ba.x + 30 * s, ba.y + 10 * s}, kWhite, "<  Back");
    // the page's own button line, its marks as keys (~A Enter, ~B Esc, ~V up / down, ~H left / right), else ours
    std::string prompt = Keys(page.prompt);
    const char* hint = !prompt.empty() ? prompt.c_str() : "[Enter] Select     [Esc] Back     [Left/Right] Change     [Wheel] Scroll";
    ImVec2 hs = small->CalcTextSizeA(fs, 1e9f, 0, hint);
    dl->AddText(small, fs, {W - hs.x - 64 * s, H - 62 * s}, IM_COL32(150, 180, 230, 200), hint);

    // the mouse: hover moves the game's focus, a click plays the row
    std::lock_guard lock(g_lock);
    g_wheel_id = over_ui ? 0 : blue_wheel, g_wheel_page = page.page;
    // only a mouse moved takes the focus (one resting over a row as a page opens leaves the keys theirs)
    static ImVec2 last_m{-1, -1};
    if (last_m.x < 0) last_m = m;  // the first frame: where it rests is no move
    const bool moved = std::abs(m.x - last_m.x) + std::abs(m.y - last_m.y) > 3 * s;
    last_m = m;
    if (!moved) hovered = hover;
    if (moved && hover != hovered && hover >= 0 && !page.rows[hover].focused &&
        (!page.rows[hover].list || page.focus < 0 || page.rows[page.focus].id != page.rows[hover].id))
        g_actions.push_back({page.rows[hover].id, -1, page.page, false, 0});
    hovered = hover;
    // the buttons as the game's input reads them (a real click, or one a test plays): pressed since the last frame
    static uint32_t was_held = 0;
    const uint32_t held = input::MouseButtons(), pressed = held & ~was_held;
    was_held = held;
    const bool left = pressed & 1, right = pressed & 2;
    if (over_ui) return;
    if (left && tab_click) {
        g_actions.push_back({0, tab_click < 0 ? input::kLeft : input::kRight, page.page, false, 0});
        return;
    }
    (void)right;  // the right button is Back in MenuMouse, as Esc
    if (on_back && left) {
        g_actions.push_back({0, input::kB, page.page, false, 0});
        return;
    }
    if (hover >= 0 && left) {
        const ModernRow& r = page.rows[hover];
        int c = input::kA;
        if (r.kind == kModernChoice || r.kind == kModernSlider) {
            // the name (the left half) as Enter; in the value's half left of its middle back, right on
            const float mid = x0 + rw * 0.5f, value_mid = x0 + rw * 0.75f;
            c = m.x < mid ? int(input::kA) : m.x < value_mid ? input::kLeft : input::kRight;
        }
        g_actions.push_back({r.id, c, page.page, r.list, r.list_step});
    }
#endif
}

}  // namespace nf
