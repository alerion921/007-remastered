// A notice in the middle of the screen for a few seconds, over the game and the menus (ShowNotice: any thread), in
// the menus' theme: the host leaving a network game, for one.
#include <algorithm>
#include <chrono>
#include <mutex>
#include <string>

#include "common/nightfire.h"

#ifndef XBE_HEADLESS
#include <imgui.h>
#include "common/nightfire_theme.h"
#endif

namespace nf {
namespace {
std::mutex g_lock;
std::string g_title, g_text;
int64_t g_until = 0;
int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

void ShowNotice(const std::string& title, const std::string& text, int ms) {
    std::lock_guard lock(g_lock);
    g_title = title, g_text = text, g_until = NowMs() + ms;
}

#ifndef XBE_HEADLESS
void NoticeUi() {
    std::string title, text;
    {
        std::lock_guard lock(g_lock);
        if (NowMs() > g_until) return;
        title = g_title, text = g_text;
    }
    using namespace theme;
    ImGuiIO& io = ImGui::GetIO();
    const float W = io.DisplaySize.x, H = io.DisplaySize.y;
    if (W < 64 || H < 64) return;
    const float s = H / 1080.0f;
    const MenuFonts f = ModernFonts();
    const bool blue = menu_theme == 1;
    const ImU32 panel = blue ? IM_COL32(5, 14, 36, 235) : Alpha(kInk, 235);
    const ImU32 edge = blue ? IM_COL32(120, 210, 255, 230) : Alpha(kFlame, 230);
    const ImU32 head = blue ? IM_COL32(120, 210, 255, 255) : kGold;
    const float ts = 34 * s, bs = 24 * s;
    const float w = std::max(Width(f.bold, ts, title.c_str()), Width(f.body, bs, text.c_str())) + 96 * s;
    const float h = ts + bs + 76 * s;
    const ImVec2 a{(W - w) * 0.5f, (H - h) * 0.5f}, b{a.x + w, a.y + h};
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    Cut(dl, a, b, 12 * s, panel);
    Cut(dl, a, b, 12 * s, edge, 2.0f * s);
    Text(dl, f.bold, ts, {a.x + (w - Width(f.bold, ts, title.c_str())) * 0.5f, a.y + 26 * s}, head, title.c_str());
    Text(dl, f.body, bs, {a.x + (w - Width(f.body, bs, text.c_str())) * 0.5f, a.y + 38 * s + ts}, kCream, text.c_str());
}
#else
void NoticeUi() {}
#endif
}  // namespace nf
