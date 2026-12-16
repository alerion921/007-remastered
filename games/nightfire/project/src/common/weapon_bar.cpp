// The weapon bar: the weapons Bond carries, a box each along the bottom of the screen in the game's own order (the
// one the number keys pick from: src/game/weapon_keys.cpp, which fills it each frame on foot), the one held lit.
// Not in the menus, photo mode, with the HUD hidden or turned off in the settings (weapon_bar).
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>
#include <vector>

#include "common/nightfire.h"

#ifndef XBE_HEADLESS
#include <imgui.h>
#include "common/nightfire_theme.h"
#endif

namespace nf {
bool weapon_bar = true;
bool weapon_keys = true;

namespace {
std::mutex g_lock;
std::vector<WeaponBarItem> g_items;
int64_t g_updated = -100000;  // when the game's thread last filled it (on foot, in play)
int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

void SetWeaponBar(std::vector<WeaponBarItem> items) {
    std::lock_guard lock(g_lock);
    g_items = std::move(items);
    g_updated = NowMs();
}

#ifndef XBE_HEADLESS
void WeaponBarUi() {
    std::vector<WeaponBarItem> items;
    {
        std::lock_guard lock(g_lock);
        if (NowMs() - g_updated > 300) return;  // not on foot in play (a cutscene, driving, the level loading)
        items = g_items;
    }
    if (!weapon_bar || hide_hud || items.empty() || MenuUp() || PhotoActive() || OnlinePanelOpen()) return;
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (W < 64 || H < 64) return;
    const float s = H / 1080.0f;
    const MenuFonts f = ModernFonts();
    const bool blue = menu_theme == 1;
    const ImU32 lit0 = blue ? IM_COL32(40, 120, 255, 225) : Alpha(kEmber, 225), lit1 = blue ? IM_COL32(40, 120, 255, 70) : Alpha(kEmber, 70);
    const ImU32 edge = blue ? IM_COL32(120, 210, 255, 220) : Alpha(kFlame, 220), dim_edge = blue ? IM_COL32(120, 210, 255, 60) : Alpha(kGold, 60);
    const ImU32 ink = blue ? IM_COL32(5, 14, 36, 170) : Alpha(kInk, 170), number = blue ? IM_COL32(120, 210, 255, 255) : kGold;
    const float bw = 128 * s, bh = 52 * s, gap = 8 * s;
    const int n = int(items.size());
    const float total = n * bw + (n - 1) * gap;
    float x = (W - total) * 0.5f;
    const float y = H - bh - 22 * s;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    for (const WeaponBarItem& it : items) {
        const ImVec2 a{x, y}, b{x + bw, y + bh};
        if (it.held) CutGradient(dl, a, b, 8 * s, lit0, lit1);
        else Cut(dl, a, b, 8 * s, ink);
        Cut(dl, a, b, 8 * s, it.held ? edge : dim_edge, (it.held ? 1.8f : 1.2f) * s);
        const std::string k = it.slot <= 9 ? std::to_string(it.slot) : "";
        Text(dl, f.bold, 18 * s, {a.x + 8 * s, a.y + 5 * s}, it.held ? kPaper : number, k.c_str());
        // the name, made smaller to fit the box
        float size = 22 * s;
        const float room = bw - 30 * s;
        const float w = Width(f.body, size, it.name.c_str());
        if (w > room) size *= room / w;
        const float tw = Width(f.body, size, it.name.c_str());
        Text(dl, f.body, size, {a.x + 22 * s + (room - tw) * 0.5f, a.y + (bh - size) * 0.5f + 3 * s}, it.held ? kPaper : kCream,
             it.name.c_str());
        x += bw + gap;
    }
}
#else
void WeaponBarUi() {}
#endif
}  // namespace nf
