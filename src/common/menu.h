#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

// the F10 settings panel, drawn by DrawUi (GameInfo::ui)
namespace app {

bool MenuOpen();
bool Capturing();  // a key binding waits for a key
void ToggleMenu();
void ToggleTextureReplacement();  // the bind's: flips and saves the setting
void DrawUi(double fps);
// the game menus' cursor (HCURSOR): cursor.png beside the exe sized to the frame, else the system arrow
void* CursorImage();

// the panel's rows, for the game's own options menu
namespace rows {

enum PageId { kSettingsPage, kVrPage, kKeyboardPage, kControllerPage, kVrDebugPage, kVrControlsPage, kCheatsPage };
inline constexpr int kVrTabs[] = {kVrPage, kVrControlsPage, kCheatsPage, kSettingsPage};
inline constexpr int kFlatTabs[] = {kSettingsPage, kVrPage, kKeyboardPage, kControllerPage};

enum class Kind { Heading, Subheading, Value, Bind, Page, Info };
struct Row {
    Kind kind;
    int id;  // value id, bind input action, or child PageId
    const char* label;
    const char* value = nullptr;  // read-only right-column text for Kind::Info
};
const Row* Page(int page, size_t* count, bool desktop_panel = false);  // PageId; VR Debug is nested inside VR Settings
std::string Value(const Row& row, int step = 0);  // what the row shows, stepped first when step is not zero
void Defaults(int page);
// false for a row shown greyed that takes no change: HDR output without an HDR display
bool Enabled(const Row& row);

}  // namespace rows

}  // namespace app
