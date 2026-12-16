// The number keys 1 to 9 pick a weapon or gadget, as in Counter-Strike: the Nth one on the weapon bar, the weapons
// Bond carries in the game's own order (the one B / Q cycles through), then his gadgets (the other cycle's).
//
// The cycle (0xBA280: the object, gadgets or weapons, the step) walks the weapon table (0x18CFA0, 0x10C bytes an
// entry) from 1 to 0x47: an entry whose +4 is 1 is a weapon of its own (not a variant of another), carried when the
// actor's +0x15E + index * 12 is set; +0x160 there is the variant it is in (added to the index), and 0xB9EB0 (the
// actor, an index) whether that one can be drawn (its ammo). The one chosen goes to the weapon state's +0x53, which
// the gun's state machine then draws, as after a cycle. The gadgets' cycle walks 0x4A to 0x5E the same way (0x54,
// the first of a pair, never moved by its variant).
#include <cstdlib>
#include <string>
#include <vector>

#include "app/app.h"
#include "common/nightfire.h"
#include "core/input.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace {
using kernel::R32;

constexpr uint32_t kWeapons = 0x18CFA0, kWeaponSize = 0x10C, kLastWeapon = 0x47, kCanDraw = 0xB9EB0;
constexpr uint32_t kFirstGadget = 0x4A, kLastGadget = 0x5E;
constexpr uint32_t kActor = 0xBC, kWeaponState = 0xB8, kCarried = 0x15E, kVariant = 0x160, kRequest = 0x53;

bool KeyHeld(int vk) { return input::KeyHeld(vk); }  // the game window in front

// NF_SLOT_TEST=1 (diagnostic): the keys 1 to 9 pressed in turn, one every 150 frames
int TestSlot() {
    static const bool on = [] {
        const char* e = std::getenv("NF_SLOT_TEST");
        return e && *e == '1';
    }();
    if (!on) return 0;
    static uint32_t frames = 0;
    return ++frames % 150 == 0 ? int(frames / 150 - 1) % 9 + 1 : 0;
}
}  // namespace

namespace nf {

// once a frame for player 1's object (src/game/aim.cpp, after its gun was placed)
void WeaponKeys(X86Context& ctx, uint32_t obj) {
    static bool was[10];
    int slot = TestSlot();
    for (int k = 1; k <= 9; k++) {
        bool down = KeyHeld('0' + k);
        if (down && !was[k]) slot = k;
        was[k] = down;
    }
    uint32_t actor = R32(obj + kActor), state = R32(obj + kWeaponState);
    // (freed as a match ends: only memory the game has)
    auto mapped = [](uint32_t va, uint32_t n) { return va >= 0x10000 && mem::IsCommitted(va) && mem::IsCommitted(va + n - 1); };
    if (!mapped(actor, kVariant + (kLastGadget + 1) * 12) || !mapped(state, kRequest + 1)) return;
    std::vector<uint32_t> carried;
    uint32_t eax = ctx.eax;
    for (uint32_t i = 1; i <= kLastGadget; i++) {
        if (i > kLastWeapon && i < kFirstGadget) continue;
        if (kernel::G<uint8_t>(kWeapons + i * kWeaponSize + 4) != 1 || !kernel::G<uint8_t>(actor + kCarried + i * 12))
            continue;
        uint32_t pick = i == 0x54 ? i : i + uint32_t(kernel::G<int8_t>(actor + kVariant + i * 12));
        if (!(kernel::CallGuest(ctx, kCanDraw, {actor, pick}) & 0xFF)) {
            if (pick == i || !(kernel::CallGuest(ctx, kCanDraw, {actor, i}) & 0xFF)) continue;
            pick = i;
        }
        carried.push_back(pick);
    }
    // the weapon bar: each one carried by its short name (the table's +0x3C, a text handle; else its name, +0x38)
    {
        static std::vector<std::string> names(kLastGadget + 8);
        const int held = kernel::G<int8_t>(state + 0x52);
        std::vector<WeaponBarItem> bar;
        for (size_t k = 0; k < carried.size(); k++) {
            const uint32_t w = carried[k];
            if (w < names.size() && names[w].empty()) {
                for (uint32_t off : {0x3Cu, 0x38u}) {
                    const uint32_t handle = R32(kWeapons + w * kWeaponSize + off);
                    if (!handle || handle == ~0u) continue;
                    const uint32_t t = kernel::CallGuest(ctx, 0x6D460, {handle, 0});
                    std::string n;
                    for (uint32_t c = 0; t > 0x10000 && c < 32 && kernel::G<char>(t + c); c++) n += kernel::G<char>(t + c);
                    if (!n.empty() && n != "Invalid Text Label") {
                        names[w] = n;
                        break;
                    }
                }
            }
            if (w < names.size() && names[w].empty()) names[w] = "Unarmed";  // (the first, no name of its own: the fists)
            bar.push_back({int(k) + 1, w < names.size() ? names[w] : std::string(), int(w) == held});
        }
        if (static const bool log = std::getenv("NF_WEAPON_BAR") != nullptr; log) {  // tests: the bar as it changes
            static std::string said;
            std::string all;
            for (const WeaponBarItem& b : bar) all += " [" + std::to_string(b.slot) + " " + b.name + (b.held ? "*" : "") + "]";
            if (all != said) said = all, LOGR("nightfire: weapon bar:%s", all.c_str());
        }
        SetWeaponBar(std::move(bar));
    }
    ctx.eax = eax;
    if (!slot || !weapon_keys || MenuUp()) return;
    if (std::getenv("NF_SLOT_TEST")) {
        std::string list;
        for (uint32_t w : carried) list += " " + std::to_string(w);
        LOGR("nightfire: weapon key %d: carried%s; holding %d", slot, list.c_str(), kernel::G<int8_t>(state + 0x52));
    }
    if (size_t(slot) <= carried.size()) kernel::G<int8_t>(state + kRequest) = int8_t(carried[slot - 1]);
}
}  // namespace nf
