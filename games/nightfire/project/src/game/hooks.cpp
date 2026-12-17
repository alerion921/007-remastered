// Hooks for default.xbe (the on-foot levels). A strong definition replaces the recompiled function at that address, for example:
//
// #include "xdk/hle.h"
//
// X86_EXTERN_FUNC(__imp__sub_00012345);
// X86_FUNC(sub_00012345) {
//     __imp__sub_00012345(ctx, base);  // the original
// }

#include <algorithm>

#include "common/nightfire.h"
#include "core/netplay.h"
#include "kernel/kernel.h"

namespace nf {
// which exe this is (default.xbe): src/common's key layouts and settings tables follow it
extern const bool kDriving = false;

// Eurocom's menu context for player 1 (0x25F1D0, 0x1D8 bytes a player): +0x1B8 the page shown (0x40000009 at the
// title, 0x400000xx in the front end and the pause menu), +0x1BC its widget, none in play
// (photo mode: none, though the game's pause screen stays up under it)
// In an online co-op level this PC's player is its seat's (player 2's pause menu is in the second context), and the
// menus here follow that one: the other seat's is not on this screen. The front end (the title, the main menu, the
// lobby's walk to the mission) is always the first context's, whichever seat this PC has
constexpr uint32_t kMenuContext = 0x25F1D0, kContextSize = 0x1D8, kNextLevel = 0x1F6588, kFrontEnd = 0x7000048;
uint32_t MenuContext() {
    const bool in_level = OnlineCoop() && kernel::R32(kNextLevel) != kFrontEnd;
    const uint32_t seat = in_level ? std::min<uint32_t>(uint32_t(netplay::Me()), 3) : 0;
    return kMenuContext + seat * kContextSize;
}
// the other seat's pause menu is up (its player stopped at it; this copy's world runs on): the game still draws that
// menu on this screen, where it is not this player's to use
bool PartnerMenuUp() {
    if (!OnlineCoop() || kernel::R32(kNextLevel) == kFrontEnd) return false;
    const uint32_t mine = MenuContext();
    for (uint32_t seat = 0; seat < 2; seat++) {
        const uint32_t context = kMenuContext + seat * kContextSize;
        if (context != mine && kernel::R32(context + 0x1BC) != 0) return true;
    }
    return false;
}
bool MenuUp() { return kernel::R32(MenuContext() + 0x1BC) != 0 && !PhotoActive(); }
bool MenuKeys() { return MenuUp() && kernel::R32(MenuContext() + 0x1B8) != 0x4000004B; }  // the pause page (0xAD520)
int GunStyle() { return -1; }  // the mounted guns are Driving.xbe's
}
