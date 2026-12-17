// Each PC's own full-screen view in network co-op (from hk21x's nightfire-recomp online work): every copy runs both
// players in lockstep (sdk core/netplay.h) and the game draws the split screen (src/game/coop_test.cpp: one above the
// other, or side by side with coop_side). This PC shows only its own player's part over the whole screen
// (app::SetShownPart): the 3D of its camera drawn squashed into the part at the screen's shape (OwnViewSquash, the D3D
// projection in view.cpp), and the 2D placed in the part kept at its own size (app::SetShownHud, proportional: co-op
// scales a full screen's HUD places into each player's rectangle, src/game/coop.cpp). The picture only: the game's
// memory stays as on the other copy. In a menu, a cutscene or with one view the whole picture shows.
//
// Also here, for any game (a match, the story, either view): the radar can be left out of the picture and the name
// tags over the other players hidden or sized (app::SetShownHidden, app::SetShownTags; the tags and the radar's
// pictures are found in src/game/hud.cpp).
#include <cstdint>
#include <cstdlib>
#include <vector>

#include "app/app.h"
#include "common/nightfire.h"
#include "core/log.h"
#include "core/netplay.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"


namespace {
constexpr uint32_t kCameras = 0x1F661C, kCutscene = 0x1F6678;

// this PC's player and the split, when its own view is shown: 0 none, 1 one above the other, 2 side by side
int OwnSplit(int& me) {
    me = 0;
    if (!nf::own_view || !netplay::Active()) return 0;
    const int split = nf::CoopSplit();
    // a menu shows the whole picture (the front end, a classic page), but not the themed pause menu: it is drawn over this
    // player's own view, the rest of the split picture is the other player's
    const bool menu = nf::MenuUp() && !nf::ModernHidesClassic();
    if (!split || menu || kernel::R32(kCutscene)) return 0;
    me = netplay::Me();
    if (me < 0 || me > 1 || !kernel::R32(kCameras + 4 * uint32_t(me))) return 0;
    return split;
}
}  // namespace

namespace nf {
float OwnViewSquash(uint32_t cam) {
    int me = 0;
    const int split = OwnSplit(me);
    if (!split || !cam || cam != kernel::R32(kCameras + 4 * uint32_t(me))) return 1.0f;
    return split == 1 ? 0.5f : 2.0f;
}

// once a frame, after the frame routine: the part shown and the 2D's rules for it
void OwnViewFrame() {
    static const bool env = [] {  // headless: NF_RADAR=0/1, NF_NAME_TAGS=0/1
        if (const char* e = std::getenv("NF_RADAR"); e && *e) show_radar = *e == '1';
        if (const char* e = std::getenv("NF_NAME_TAGS"); e && *e) name_tags = *e == '1';
        return true;
    }();
    (void)env;
    netplay::SetLocalFov(uint8_t(fov_percent < 50 ? 50 : fov_percent > 150 ? 150 : fov_percent));  // for every copy
    int me = 0;
    const int split = OwnSplit(me);
    static int was = -1;
    if (split == 1) app::SetShownPart(0, me ? 0.5f : 0.0f, 1, 0.5f);
    else if (split == 2) app::SetShownPart(me ? 0.5f : 0.0f, 0, 0.5f, 1);
    else app::SetShownPart(0, 0, 1, 1);
    app::SetShownHud(split != 0, 0);
    app::SetShownHudProportional(split != 0);
    app::SetShownTags(name_tags, float(name_tag_size < 20 ? 20 : name_tag_size > 200 ? 200 : name_tag_size) / 100);
    app::SetShownHidden(show_radar ? std::vector<uint32_t>{} : RadarPictures());
    if (split != was) {
        was = split;
        LOGR("nightfire: %s", split ? "network co-op: this PC's own player's view fills the screen" : "the whole picture");
    }
}
}  // namespace nf

X86_EXTERN_FUNC(__imp__sub_000DD1D0);
X86_FUNC(sub_000DD1D0) {  // the frame routine (called once a frame from the main loop)
    __imp__sub_000DD1D0(ctx, base);
    nf::OwnViewFrame();
}
