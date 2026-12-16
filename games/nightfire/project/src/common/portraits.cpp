// Character and map art from this player's front end. The game has already unpacked the
// textures when the menus open, whether it booted from an ISO or a directory.
#include "common/nightfire.h"

#ifndef XBE_HEADLESS
#include <array>
#include <atomic>
#include <cstring>

#include "common/nightfire_theme.h"
#include "core/log.h"
#include "gpu/texture.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace nf {
namespace {
constexpr int kWidth = 128;
struct Portrait {
    int rect = -1;
    std::vector<ImU32> pixels;
    bool uploaded = false;
};
constexpr int kMapBase = kCharacterCount * 2;
std::array<Portrait, kMapBase + kMapCount> portraits;
std::atomic<bool> pending{false};

bool Mapped(uint32_t p, uint32_t size) {
    if (p < 0x10000 || p > UINT32_MAX - size) return false;
    for (uint32_t i = 0; i < size; i += 4096)
        if (!mem::IsCommitted(p + i)) return false;
    return mem::IsCommitted(p + size - 1);
}
}  // namespace

void ReservePortraits() {
    for (int i = 0; i < int(portraits.size()); ++i)
        portraits[i].rect = ImGui::GetIO().Fonts->AddCustomRectRegular(kWidth, i >= kCharacterCount && i < kMapBase ? 64 : 128);
}

// Game thread. 0xDDF90 records the KXT pointer for each texture at 0x2ABE80.
// The two character tables index the full picture and the wide lobby thumbnail
// by separate resource IDs. Neither is in character order in the archive.
void ReadPortraits() {
    using kernel::R32;
    static bool read = false;
    if (read || R32(0x1F658C) != 0x07000048 || portraits[0].rect < 0) return;
    const uint32_t count = R32(0x19480C);
    if (!count || count > 2048) return;
    int found = 0, maps = 0;
    for (uint32_t t = 0; t < count; ++t) {
        const uint32_t p = R32(0x2ABE80 + 4 * t);
        if (!Mapped(p, 88 + 127) || R32(p) != 0x0654584B || R32(p + 12) != kWidth || R32(p + 36) != 1) continue;
        const uint32_t h = R32(p + 16), format = R32(p + 20), resource = R32(p + 4);
        if ((h != 128 && h != 64) || (format != 8 && format != 0)) continue;
        int index = -1;
        if (h == 128)
            for (int i = 0; i < kMapCount; ++i)
                if (R32(kMapTable + i * 24) == resource) index = kMapBase + i;
        if (index < 0 && format == 8) {
            const uint32_t table = h == 128 ? 0x17C8E0 : 0x17CB98;
            for (int j = 0; j < kCharacterCount; ++j) {
                const uint32_t entry = table + j * 24;
                if (R32(entry) != resource) continue;
                const uint32_t id = R32(entry + 12);
                if (id < kCharacterCount) index = int(id) + (h == 64 ? kCharacterCount : 0);
                break;
            }
        }
        if (index < 0 || !portraits[index].pixels.empty()) continue;
        // 0xE457C aligns resident KXT data to 128 bytes. Fort Knox uses
        // DXT1, the other maps and character pictures use swizzled BGRA.
        const uint32_t data = (p + 88 + 127) & ~127u;
        gpu::TextureDesc desc;
        desc.width = kWidth, desc.height = h, desc.format = format == 0 ? 0x0C : 0x06;
        const uint32_t size = gpu::LevelSize(desc, 0);
        if (!size || R32(p + 8) < size || !Mapped(data, size)) continue;
        const auto* bytes = static_cast<const uint8_t*>(kernel::HostPtr(data));
        std::vector<uint32_t> bgra;
        if (!gpu::DecodeBgra(desc, 0, bytes, bgra) || bgra.size() != kWidth * h) continue;
        auto& pixels = portraits[index].pixels;
        pixels.reserve(bgra.size());
        for (uint32_t c : bgra)
            pixels.push_back(IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, c >> 24));
        if (index >= kMapBase) ++maps;
        else ++found;
    }
    LOGR("nightfire: character art: %d/%d portraits, %d/%d map previews from %u front-end textures",
         found, kMapBase, maps, kMapCount, count);
    read = true;
    pending.store(found + maps > 0, std::memory_order_release);
}

// Render thread, before the first frame that can use the new images. Only
// publish the completed batch once. No guest pointers survive the game frame.
bool UpdatePortraitAtlas() {
    if (!pending.exchange(false, std::memory_order_acquire)) return false;
    auto* atlas = ImGui::GetIO().Fonts;
    unsigned char* data;
    int width, height;
    atlas->GetTexDataAsRGBA32(&data, &width, &height);
    if (!data) return false;
    for (auto& image : portraits) {
        if (image.pixels.empty()) continue;
        const auto* r = atlas->GetCustomRectByIndex(image.rect);
        if (!r->IsPacked() || r->X + r->Width > width || r->Y + r->Height > height) continue;
        for (int y = 0; y < r->Height; ++y)
            std::memcpy(data + 4 * ((r->Y + y) * width + r->X), image.pixels.data() + y * kWidth, kWidth * 4);
        std::vector<ImU32>().swap(image.pixels);
        image.uploaded = true;
    }
    atlas->TexPixelsUseColors = true;
    return true;
}

static bool DrawImage(ImDrawList* dl, const Portrait& image, ImVec2 a, ImVec2 b) {
    if (!image.uploaded) return false;
    auto* atlas = ImGui::GetIO().Fonts;
    ImVec2 uv0, uv1;
    atlas->CalcCustomRectUV(atlas->GetCustomRectByIndex(image.rect), &uv0, &uv1);
    dl->AddImage(atlas->TexID, a, b, uv0, uv1);
    return true;
}

bool DrawPortrait(ImDrawList* dl, int character, bool small, ImVec2 a, ImVec2 b) {
    if (character < 0 || character >= kCharacterCount) return false;
    return DrawImage(dl, portraits[character + (small ? kCharacterCount : 0)], a, b);
}
bool DrawMap(ImDrawList* dl, int map, ImVec2 a, ImVec2 b) {
    return map >= 0 && map < kMapCount && DrawImage(dl, portraits[kMapBase + map], a, b);
}
}  // namespace nf
#else
namespace nf {
void ReadPortraits() {}
bool UpdatePortraitAtlas() { return false; }
}  // namespace nf
#endif
