#pragma once
#ifndef __ANDROID__
#include <string>

struct SDL_Window;

namespace app {

// Applies the embedded BVR app icon to an SDL desktop window (Wayland xdg_toplevel_icon_v1, X11, Windows).
void ApplyWindowIcon(SDL_Window* window);

// Black-styled 16:9 2D setup window shared by Windows and Linux for first-launch
// ISO selection, recompilation progress, and completion confirmation.
class SetupWindow {
public:
    struct PromptOptions {
        std::string title = "Black VR";
        std::string stage;
        std::string body;
        std::string primary_label = "OK";
        std::string secondary_label;
        std::string checkbox_label;
        bool* checkbox_value = nullptr;
    };

    SetupWindow() = default;
    ~SetupWindow();
    SetupWindow(const SetupWindow&) = delete;
    SetupWindow& operator=(const SetupWindow&) = delete;

    bool Open(const std::string& window_title = "Black VR");
    void Close();
    bool IsOpen() const;
    SDL_Window* NativeWindow() const;

    // Progress mode (fraction in [0, 1]). Pumps SDL events and returns false if the user requested closing the window.
    bool UpdateProgress(const std::string& title, const std::string& stage, const std::string& detail, float fraction,
                        const std::string& footer);

    // Interactive prompt mode (mouse, Enter/Escape/Space, and gamepad A/B/X).
    // Returns true if the primary button was activated, false if the secondary button or window close was triggered.
    bool ShowPrompt(const PromptOptions& opts);

    // Pumps window events while a modal OS dialog (e.g., SDL_ShowOpenFileDialog) is open.
    void PumpEvents();

    // Flashes/raises the window to signal completion.
    void FlashAttention();

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

}  // namespace app
#endif
