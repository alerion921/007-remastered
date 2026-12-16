// The NightFire theme's colours and drawing (the modern menus' NightfireUi in src/common/modern_menu.cpp, the Online
// page in src/game/online_page.cpp): ember orange, gold and cream on near black, boxes with two corners cut.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>
#include <imgui.h>

namespace nf {
// the modern menus' fonts, made at the screen's size (ModernMenuFonts): the rows', the title's, help's, numbers'
struct MenuFonts {
    ImFont *body, *title, *small, *bold;
};
MenuFonts ModernFonts();
bool DrawPortrait(ImDrawList* dl, int character, bool small, ImVec2 a, ImVec2 b);
bool DrawMap(ImDrawList* dl, int map, ImVec2 a, ImVec2 b);

namespace theme {

constexpr ImU32 Tc(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
const ImU32 kInk = Tc(9, 6, 4), kEmber = Tc(255, 116, 20), kFlame = Tc(255, 166, 52), kGold = Tc(242, 194, 108),
            kCream = Tc(247, 238, 222), kMuted = Tc(176, 158, 136), kDim = Tc(112, 98, 84), kPaper = Tc(255, 255, 255);
inline ImU32 Alpha(ImU32 c, int a) {
    return (c & ~IM_COL32_A_MASK) | (ImU32(std::clamp(a, 0, 255)) << IM_COL32_A_SHIFT);
}
inline ImVec2 Snap(ImVec2 p) { return {std::round(p.x), std::round(p.y)}; }
inline void Text(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const char* t, float wrap = 0) {
    dl->AddText(f, size, Snap(p), c, t, nullptr, wrap);
}
inline float Width(ImFont* f, float size, const char* t) { return f->CalcTextSizeA(size, 1e9f, 0, t).x; }
// capitals spaced out (track px between letters): the width drawn
inline float Tracked(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 c, const std::string& t, float track, bool draw = true) {
    float x = std::round(p.x);
    for (size_t i = 0; i < t.size(); i++) {
        const char ch[2] = {t[i], 0};
        if (draw) dl->AddText(f, size, {x, std::round(p.y)}, c, ch);
        x += Width(f, size, ch) + (i + 1 < t.size() ? track : 0);
    }
    return x - std::round(p.x);
}
inline std::string Upper(std::string t) {
    for (char& c : t) c = char(std::toupper(static_cast<unsigned char>(c)));
    return t;
}
// a box with its top right and bottom left corners cut (c px)
inline void Cut(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, ImU32 col, float thick = 0) {
    const ImVec2 p[6] = {{a.x, a.y}, {b.x - c, a.y}, {b.x, a.y + c}, {b.x, b.y}, {a.x + c, b.y}, {a.x, b.y - c}};
    if (thick > 0) dl->AddPolyline(p, 6, col, ImDrawFlags_Closed, thick);
    else dl->AddConvexPolyFilled(p, 6, col);
}
// the same box filled left to right from c0 to c1 (colour and alpha), its edges' soft fringe kept
inline void CutGradient(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, ImU32 c0, ImU32 c1) {
    const int from = dl->VtxBuffer.Size;
    Cut(dl, a, b, c, kPaper);
    for (int k = from; k < dl->VtxBuffer.Size; k++) {
        ImDrawVert& v = dl->VtxBuffer[k];
        const float t = std::clamp((v.pos.x - a.x) / std::max(1.0f, b.x - a.x), 0.0f, 1.0f);
        const float fringe = float((v.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
        int ch[4];
        for (int i = 0; i < 4; i++) {
            const float x0 = float((c0 >> (8 * i)) & 0xFF), x1 = float((c1 >> (8 * i)) & 0xFF);
            ch[i] = int(x0 + (x1 - x0) * t + 0.5f);
        }
        v.col = IM_COL32(ch[0], ch[1], ch[2], int(float(ch[3]) * fringe + 0.5f));
    }
}
inline void Arrow(ImDrawList* dl, ImVec2 c, float r, bool right, ImU32 col) {
    const float d = right ? 1.0f : -1.0f;
    dl->AddTriangleFilled({c.x + r * 0.7f * d, c.y}, {c.x - r * 0.5f * d, c.y - r * 0.8f}, {c.x - r * 0.5f * d, c.y + r * 0.8f}, col);
}
inline bool In(ImVec2 m, ImVec2 a, ImVec2 b) { return m.x >= a.x && m.x < b.x && m.y >= a.y && m.y < b.y; }

// the panel down the left (pw wide: its width returned), embers rising in it, corner marks round the screen
inline float Backdrop(ImDrawList* dl, float W, float H, float now) {
    const float s = H / 1080.0f;
    const float pw = std::clamp(W * 0.47f, 900 * s, 1180 * s);
    dl->AddRectFilledMultiColor({0, 0}, {pw * 0.66f, H}, Alpha(kInk, 236), Alpha(kInk, 214), Alpha(kInk, 214), Alpha(kInk, 236));
    dl->AddRectFilledMultiColor({pw * 0.66f, 0}, {pw, H}, Alpha(kInk, 214), Alpha(kInk, 0), Alpha(kInk, 0), Alpha(kInk, 214));
    dl->AddRectFilledMultiColor({0, 0}, {W, 200 * s}, Tc(40, 16, 4, 120), Tc(40, 16, 4, 120), Tc(40, 16, 4, 0), Tc(40, 16, 4, 0));
    dl->AddRectFilledMultiColor({0, H * 0.55f}, {pw * 0.8f, H}, Tc(70, 22, 4, 0), Tc(70, 22, 4, 0), Tc(90, 30, 6, 70), Tc(90, 30, 6, 70));
    // embers rising slowly out of the bottom of the panel
    for (int i = 0; i < 22; i++) {
        const uint32_t h = uint32_t(i) * 2654435761u;
        const float rx = float(h & 1023) / 1023.0f, sp = 0.025f + float((h >> 10) & 255) / 255.0f * 0.05f;
        const float ph = float((h >> 18) & 1023) / 1023.0f;
        const float life = std::fmod(now * sp + ph, 1.0f);
        const float x = rx * pw * 0.78f + std::sin(now * 0.7f + float(i)) * 14 * s, y = H - 90 * s - life * H * 0.62f;
        const float a = std::sin(life * 3.14159f) * (0.35f + 0.65f * float((h >> 5) & 7) / 7.0f);
        const float r = (1.2f + float((h >> 13) & 3)) * s;
        dl->AddCircleFilled({x, y}, r * 3.2f, Alpha(kEmber, int(26 * a)));
        dl->AddCircleFilled({x, y}, r, Alpha(kFlame, int(200 * a)));
    }
    // corner marks, as through a sight
    const float cm = 34 * s, cl = 42 * s, ct = 2 * s;
    for (int k = 0; k < 4; k++) {
        const float x = k & 1 ? W - cm : cm, y = k & 2 ? H - cm : cm, dx = k & 1 ? -cl : cl, dy = k & 2 ? -cl : cl;
        dl->AddLine({x, y}, {x + dx, y}, Alpha(kGold, 110), ct);
        dl->AddLine({x, y}, {x, y + dy}, Alpha(kGold, 110), ct);
    }

    return pw;
}
// keycaps for "[Enter] Select [Esc] Back ...": right aligned on the line at cy, no further left than left
inline void Keycaps(ImDrawList* dl, ImFont* bold, ImFont* small, float W, float H, float cy, float left, const std::string& hint) {
    const float s = H / 1080.0f, fs = 26 * s;
        struct Cap { std::string key, word; };
        std::vector<Cap> caps;
        for (size_t at = hint.find('['); at != std::string::npos;) {
            const size_t close = hint.find(']', at);
            if (close == std::string::npos) break;
            const size_t next = hint.find('[', close);
            std::string word = hint.substr(close + 1, next == std::string::npos ? std::string::npos : next - close - 1);
            while (!word.empty() && word.front() == ' ') word.erase(word.begin());
            while (!word.empty() && word.back() == ' ') word.pop_back();
            caps.push_back({hint.substr(at + 1, close - at - 1), word});
            at = next;
        }
        const float ks = fs * 0.78f, ws = fs * 0.9f;
        float total = 0;
        for (auto& c : caps) total += Width(bold, ks, c.key.c_str()) + 24 * s + 10 * s + Width(small, ws, c.word.c_str()) + 34 * s;
        float cx = std::max(left, W - 70 * s - total);
        for (auto& c : caps) {
            const float kw = Width(bold, ks, c.key.c_str()) + 24 * s;
            const ImVec2 ka{cx, cy - 18 * s}, kb{cx + kw, cy + 18 * s};
            dl->AddRectFilled(ka, kb, Tc(34, 22, 14, 230), 5 * s);
            dl->AddRect(ka, kb, Alpha(kGold, 150), 5 * s, 0, 1.2f * s);
            dl->AddLine({ka.x + 4 * s, kb.y - 1 * s}, {kb.x - 4 * s, kb.y - 1 * s}, Alpha(kGold, 220), 2 * s);
            Text(dl, bold, ks, {cx + 12 * s, cy - ks * 0.52f}, kCream, c.key.c_str());
            cx += kw + 10 * s;
            Text(dl, small, ws, {cx, cy - ws * 0.55f}, kMuted, c.word.c_str());
            cx += Width(small, ws, c.word.c_str()) + 34 * s;
        }
}
}  // namespace theme
}  // namespace nf
