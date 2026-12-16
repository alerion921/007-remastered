#pragma once
// Pages of the game's own menus made by us (src/game/pc_settings_page.cpp builds them from AV Options' records, so
// they draw, sound and move as the game's pages do): rows, the guest calls that fill and read them, and the pages.
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

#include "xdk/hle.h"

namespace nf {

// Shared by the classic widget, the modern readout and the settings file (5% through 400%).
constexpr uint32_t kScopeSlider = 0x1000FC19, kScopeMaxStep = 79;
constexpr uint32_t ScopePercent(uint32_t step) { return 5 * (1 + (step > kScopeMaxStep ? kScopeMaxStep : step)); }
// Field of View and Mouse Sensitivity (0 to 20 steps): the percent each step stands for, shown beside the slider in
// the modern menus and on the help line in the classic ones as it moves
constexpr uint32_t kFovSlider = 0x1000FC11, kMouseSlider = 0x1000FC12;
constexpr uint32_t FovPercent(uint32_t step) { return 50 + 5 * (step > 20 ? 20 : step); }  // 50 to 150, 100 the game's
uint32_t MousePercent(uint32_t step);                                                        // 25 * 2^(step / 5): 25 to 400

enum MenuRowKind { kMenuSlider, kMenuChoice, kMenuButton };
struct MenuRow {
    uint32_t id;
    MenuRowKind kind;
    const char* label;
    const char* help;
    int slot = -1;  // the line it is drawn on (first_y + slot * step); -1 the next line
};

// a page from AV Options' records: its title, prompt line, help box and pictures, and these rows one under another
std::vector<uint8_t> BuildPage(const std::vector<uint8_t>& av, uint32_t (*record_size)(uint32_t), uint32_t page_id,
                               const char* title, const std::vector<MenuRow>& rows, int16_t first_y, int16_t step);

// a string in guest memory, made once for each text
uint32_t MenuString(const char* s);
// the widget message dispatcher's call (sub_72820: player, id, message, a, b)
uint32_t MenuSet(X86Context& ctx, uint32_t player, uint32_t id, uint32_t msg, uint32_t a, uint32_t b = 0);
// a choice's items (text, value) and the one shown
void MenuChoice(X86Context& ctx, uint32_t player, uint32_t id,
                const std::vector<std::pair<const char*, uint32_t>>& items, uint32_t value);
uint32_t MenuChoiceValue(X86Context& ctx, uint32_t player, uint32_t id);
std::vector<std::pair<const char*, uint32_t>> MenuNumbered(std::initializer_list<const char*> items);
// the help box's line for a row
void MenuHelp(X86Context& ctx, uint32_t player, const char* text);
// to another page (the menu's stack: back returns), and back
void MenuGoTo(X86Context& ctx, uint32_t player, uint32_t page);
void MenuBack(X86Context& ctx, uint32_t player);
// the focus on a row of the page entered (its widget, message 0x4C's): a level's menu would keep the row the page
// before had
void MenuFocus(X86Context& ctx, uint32_t player, uint32_t page, uint32_t id);

void ApplyPcSettings(X86Context& ctx, uint32_t player);  // apply current Settings widget values

// the Graphics page and its style pages (src/game/graphics_page.cpp)
std::vector<std::vector<uint8_t>> GraphicsPages(const std::vector<uint8_t>& av, uint32_t (*record_size)(uint32_t));
bool GraphicsPageMessage(X86Context& ctx, uint32_t player, uint32_t widget, uint32_t msg, uint32_t arg);
void OpenGraphicsPage(X86Context& ctx, uint32_t player);
void OpenMorePage(X86Context& ctx, uint32_t player);
void OpenNetworkLobby(X86Context& ctx, uint32_t player);
void SetBots(X86Context& ctx, uint32_t want);
bool SharedLobby();
bool LobbySetupFocused();
void FocusLobbySetup(bool setup);
std::string LobbyStartBlock();
void OpenNetplayPage(X86Context& ctx, uint32_t player);  // the main menu's Netplay (LAN play)
void OpenCoopPage(X86Context& ctx, uint32_t player);     // Co-op (single player's, More Settings')
void NetplayPageFrame(X86Context& ctx);                  // each frame: the games found  // Settings' More Settings (the style page's last row set)
bool MenuRowHidden(uint32_t page, uint32_t id);  // a row the page has hidden (the style page's other styles')
const char* GraphicsMenuHelp(uint32_t page, uint32_t id);
const char* PcRowHelp(uint32_t id);  // a Settings page row's help line, nullptr not ours  // fallback when the guest page has no help widget

}  // namespace nf
