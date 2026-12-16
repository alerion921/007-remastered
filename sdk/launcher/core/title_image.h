// The title's own picture from the player's disc: an xbe's $$XTIMAGE section (the image the Xbox dashboard shows for
// the game, an XPR0 resource: usually a 128x128 DXT1 texture), as a PNG. Read from the player's copy at run time, so
// the launcher carries no picture of the game itself.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace launcher {

// the xbe's title image as PNG bytes; false (and why) when it has none or its format is not one known here
// (DXT1, DXT3, DXT5, and swizzled or linear A8R8G8B8 / X8R8G8B8)
bool TitleImagePng(const std::vector<uint8_t>& xbe, std::vector<uint8_t>& png, std::string& error);

}  // namespace launcher
