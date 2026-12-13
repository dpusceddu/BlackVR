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
    enum class PromptResult { Primary, Secondary, Tertiary };
    enum class SetupAction { Primary, Secondary, Row0, Row1 };

    struct PromptOptions {
        std::string title = "Black VR";
        std::string stage;
        std::string body;
        std::string primary_label = "OK";
        std::string secondary_label;
        std::string tertiary_label;
        std::string checkbox_label;
        bool* checkbox_value = nullptr;
    };

    struct SetupRow {
        std::string label;
        std::string value;
        std::string button_label;
        bool muted_value = false;
        std::string meta;
    };

    struct SetupOptions {
        std::string title = "Black VR";
        std::string stage = "GAME SETUP";
        std::string status;
        bool status_error = false;
        SetupRow rows[2];
        std::string checkbox_label;
        bool* checkbox_value = nullptr;
        std::string primary_label = "RECOMPILE";
        bool primary_enabled = true;
        std::string secondary_label = "EXIT";
        std::string footer;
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
    // Returns which button was activated (Secondary on close/Escape/B).
    PromptResult ShowPromptEx(const PromptOptions& opts);
    bool ShowPrompt(const PromptOptions& opts);
    SetupAction ShowSetup(const SetupOptions& opts);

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
