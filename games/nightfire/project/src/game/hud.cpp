// hide_hud on foot: the HUD is each player view's 2D sprite list (the cameras at 0x1F661C): the ammo and weapon, the
// health bar, the timer, scores, name tags and hints. The frame's 2D pass (0xDAC20) draws each view's list through
// 0xD9410 (cdecl: the view, the list, first and end index), sprites itself and text through 0x6A340. The menus and
// the pause screen are widgets drawn apart; while one is up (MenuUp) the lists are drawn as the game has them.
#include <cmath>
#include <cstdint>
#include <vector>
#include <mutex>
#include <map>
#include <cstdlib>

#include "app/app.h"
#include "common/nightfire.h"
#include "core/log.h"
#include "core/input.h"
#include "core/netplay.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace nf {
void HitTest(X86Context& ctx);  // hit_feedback.cpp
}

// The HUD and mouse agree on what counts as scoped. A low base FOV or ordinary
// aiming down sights can also narrow the view, without using a scope.
bool nf::PlayerScoped(int player) {
    if (player < 0 || player >= 4) return false;
    // (read from the mouse's and the HUD's code at any time: as a match ends the object, its actor and its weapon
    // state are freed while 0x1F6654 still names them, the memory filled with 0x98 bytes; a read there closed the game)
    auto mapped = [](uint32_t va, uint32_t n) { return va >= 0x10000 && mem::IsCommitted(va) && mem::IsCommitted(va + n - 1); };
    const uint32_t obj = kernel::R32(0x1F6654 + 4 * uint32_t(player));
    if (obj < 0x10000 || (obj & 0x7FFFFFFF) >= 0x08000000 || !mapped(obj, 0xC0)) return false;
    const uint32_t actor = kernel::R32(obj + 0xBC), state = kernel::R32(obj + 0xB8);
    if (!mapped(actor, 0x864) || !mapped(state, 0x54)) return false;
    const int idx = kernel::G<int8_t>(state + 0x52);
    if (idx < 0 || idx >= 0x73) return false;
    const uint32_t weapon = 0x18CFA0 + uint32_t(idx) * 0x10C;
    return (kernel::R32(weapon + 0x68) & 0x40) && kernel::G<float>(actor + 0x860) > 1.05f;
}

namespace {
// A scope's picture is a HUD sprite. Keep it visible even with hide_hud.
bool AnyScoped() {
    for (int p = 0; p < 4; p++)
        if (nf::PlayerScoped(p)) return true;
    return false;
}
}  // namespace

X86_EXTERN_FUNC(__imp__sub_000DAC20);
X86_FUNC(sub_000DAC20) {  // the frame's 2D pass
    nf::HitTest(ctx);
    nf::CheatsFrame();
    // the low-health warning (app/blood.cpp): player 1's health, the actor's float at +0x824 (100 full), full in the menus
    {
        // (as a match ends the object and its actor are freed while 0x1F6654 still names them: only mapped memory)
        auto mapped = [](uint32_t va, uint32_t n) { return va >= 0x10000 && mem::IsCommitted(va) && mem::IsCommitted(va + n - 1); };
        const uint32_t obj = kernel::R32(0x1F6654), actor = mapped(obj, 0xC0) ? kernel::R32(obj + 0xBC) : 0;
        const float health = mapped(actor, 0x828) ? kernel::G<float>(actor + 0x824) : 100.0f;
        app::SetHealth(std::isfinite(health) ? health / 100.0f : 1.0f);
        static uint32_t seen = 0;
        if (health < 50 && ++seen % 600 == 1) LOGR("nightfire: low health: actor %08X, health %.1f, shown %.2f", actor, health, health / 100.0f), logx::Flush();
    }
    nf::RagdollTest(ctx);
    nf::PickupTest(ctx);
    nf::AudioFrame(ctx);
    nf::PhotoBeforePass(ctx);  // photo mode's free camera for the pass (src/game/photo_mode.cpp)
    __imp__sub_000DAC20(ctx, base);
    nf::PhotoAfterPass();
}

X86_EXTERN_FUNC(__imp__sub_000D9410);
X86_FUNC(sub_000D9410) {
    // modern menus: the game's own widgets not drawn (theirs over the background movie)
    // photo mode: none of it (the HUD, the pause screen's widgets)
    // hide_hud: not while a scope is up (its picture is a HUD sprite: without it a sniper cannot aim)
    if ((nf::hide_hud && !nf::MenuUp() && !AnyScoped()) || nf::ModernHidesClassic() || nf::PhotoActive()) {
        ctx.esp += 4;  // cdecl: the return address only
        return;
    }
    __imp__sub_000D9410(ctx, base);
}

// a name tag's text (0xD9410 draws a text widget through 0x6A340, the widget in ebp, its colour the call's [esp+0xC]):
// 0xB54D0 fills one for each fighter a view sees (the font 0x15EB20 at +0x1C, shown 0x1E at +0x38, a fighter's name
// from 0x25FE38 + 0x30 each). Its colour is marked with alpha 254 for the renderers (app::SetShownTags: shown or not,
// its size; src/game/own_view.cpp). Every copy marks alike: the game's memory is not touched
X86_EXTERN_FUNC(__imp__sub_0006A340);
X86_FUNC(sub_0006A340) {
    const uint32_t text = kernel::R32(ctx.esp + 0x18), widget = ctx.ebp;
    if (text && widget && kernel::R32(widget + 0x18) == text && kernel::R32(widget + 0x1C) == 0x15EB20 &&
        kernel::G<uint8_t>(widget + 0x38) == 0x1E) {
        for (uint32_t i = 0; i < 10; i++) {
            const uint32_t name = 0x25FE38 + i * 0x30;
            uint32_t k = 0;
            while (k < 48 && kernel::G<uint8_t>(name + k) && kernel::G<uint8_t>(name + k) == kernel::G<uint8_t>(text + k)) k++;
            if (k && kernel::G<uint8_t>(name + k) == 0 && kernel::G<uint8_t>(text + k) == 0) {
                const uint32_t colour = kernel::R32(ctx.esp + 0xC);
                kernel::W32(ctx.esp + 0xC, (colour & ~0xFFu) | 0xFE);
                break;
            }
        }
    }
    // the title's "Press START" says Enter on the keyboard (and in network play, alike on every copy): swapped in place
    // for the call alone, its bytes put back after (0x6A340 reads it while it runs), the game's memory as it was
    static const char kFrom[] = "Press START", kTo[] = "Press ENTER";
    bool swap = false;
    if (text && (netplay::Active() || input::KeyboardPlays())) {
        swap = true;
        for (uint32_t i = 0; swap && i < sizeof kFrom; i++)
            swap = kernel::G<uint8_t>(text + i) == uint8_t(kFrom[i]);
        if (swap)
            for (uint32_t i = 0; i < sizeof kTo; i++) kernel::G<uint8_t>(text + i) = uint8_t(kTo[i]);
    }
    __imp__sub_0006A340(ctx, base);
    if (swap)
        for (uint32_t i = 0; i < sizeof kFrom; i++) kernel::G<uint8_t>(text + i) = uint8_t(kFrom[i]);
}

// The radar (the minimap): a 64x64 disc and a 16x16 dot for its marks, sprites in each view's list. Known by their
// bytes when bound (GameInfo::texture_bound), so this PC can leave them out of its own view (app::SetShownHidden:
// the picture only). NF_TEXTURE_LOG=1 lists each 64x64 and 16x16 picture's hash once
namespace nf {
namespace {
constexpr uint64_t kRadarPictures[] = {0xE40C87BB8381882Aull, 0x6C3805941BAAF725ull};  // the disc (64x64), the dot (16x16)
std::mutex g_radar_lock;
std::map<uint32_t, uint64_t> g_hashed;  // header -> data address << 32 | known as the radar (1) or not (0)
}  // namespace

void RadarPicture(uint32_t header) {
    if (kDriving || !header) return;
    const uint32_t format = kernel::R32(header + 12);
    const uint32_t w = 1u << (format >> 20 & 15), h = 1u << (format >> 24 & 15);
    if (!((w == 64 && h == 64) || (w == 16 && h == 16))) return;
    const uint32_t data = mem::VirtualFromPhysical(kernel::R32(header + 4));
    std::lock_guard<std::mutex> l(g_radar_lock);
    auto it = g_hashed.find(header);
    if (it != g_hashed.end() && uint32_t(it->second >> 32) == data) return;
    const uint32_t bytes = w * h;  // the first byte of each texel at 8 bits, enough to tell pictures apart
    if (!mem::IsCommitted(data) || !mem::IsCommitted(data + bytes - 1)) return;
    uint64_t hash = 1469598103934665603ull;
    const auto* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
    for (uint32_t i = 0; i < bytes; i++) hash = (hash ^ p[i]) * 1099511628211ull;
    static const bool log = std::getenv("NF_TEXTURE_LOG") != nullptr;
    if (log) LOGI("nightfire: picture %08X data %08X %ux%u format %02X hash %016llX", header, kernel::R32(header + 4), w, h, format >> 8 & 0xFF, (unsigned long long)hash);
    bool radar = false;
    for (uint64_t k : kRadarPictures) radar |= k && k == hash;
    g_hashed[header] = uint64_t(data) << 32 | (radar ? 1 : 0);
    if (radar) LOGR("nightfire: the radar's picture %08X (%ux%u)", header, w, h);
}

// the radar's pictures as bound now (for app::SetShownHidden)
std::vector<uint32_t> RadarPictures() {
    std::lock_guard<std::mutex> l(g_radar_lock);
    std::vector<uint32_t> v;
    for (const auto& [header, known] : g_hashed)
        if (known & 1) v.push_back(header);
    return v;
}
}  // namespace nf
