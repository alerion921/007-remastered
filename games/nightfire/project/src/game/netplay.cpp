// LAN play (sdk core/netplay.h): every copy runs the whole game from the same controllers. Its check that they still
// compute the same game, once a second: each player camera's (0x1F661C, 0-3) followed object (+0x64), its first 0x80
// bytes (its place and heading), and the character's health (the data at +0x90, hit_feedback.cpp), with the menu up.
#include <cstdint>

#include "common/nightfire.h"
#include "core/log.h"
#include "core/netplay.h"
#include "kernel/kernel.h"

namespace nf {

uint64_t NetStateHash() {
    uint64_t h = 1469598103934665603ull;  // FNV-1a
    auto mix = [&](uint32_t v) {
        for (int i = 0; i < 4; i++) h = (h ^ ((v >> (i * 8)) & 0xFF)) * 1099511628211ull;
    };
    mix(nf::TightMovement() ? 1u : 0u);
    mix(kernel::R32(0x25F1D0 + 0x1BC));
    uint32_t objs[4] = {}, parts[4] = {};  // for the co-op log: which camera's object differs between the copies
    for (uint32_t i = 0; i < 4; i++) {
        uint32_t cam = kernel::R32(0x1F661C + i * 4), obj = cam ? kernel::R32(cam + 0x64) : 0;
        mix(obj);
        objs[i] = obj;
        if (obj)
            for (uint32_t o = 0; o < 0x80; o += 4) {
                const uint32_t v = kernel::R32(obj + o);
                mix(v);
                parts[i] = (parts[i] ^ v) * 16777619u;
            }
    }
    // Co-op: one line a second per copy. When the log says DESYNC at frame N, the same frame's lines of both PCs show
    // whether the cameras' objects, or which player's place and heading, are the ones that drifted apart.
    if (nf::OnlineCoop())
        LOGR("nightfire: co-op state: frame %llu menu %u page %08X players %08X/%08X cameras %08X %08X",
             (unsigned long long)netplay::FrameCount(), nf::TightMovement() ? 1u : 0u,
             kernel::R32(0x25F1D0 + 0x1BC), parts[0], parts[1], objs[0], objs[1]);
    return h;
}

}  // namespace nf
