#pragma once
#include <string>

namespace vr {

#ifdef __ANDROID__
// Minimal OpenXR virtual-screen renderer used on Quest before the game's Vulkan backend starts:
// shows first-launch compilation progress or missing-ISO/error instructions right inside the headset.
class QuestScreen {
public:
    QuestScreen() = default;
    ~QuestScreen();
    QuestScreen(const QuestScreen&) = delete;
    QuestScreen& operator=(const QuestScreen&) = delete;

    bool Open();
    void Close();
    void Present(const std::string& title, const std::string& stage, const std::string& detail,
                 float fraction, const std::string& footer, const std::string& secondary_footer = {});
    bool QuitRequested() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

// Shows a blocking message screen in VR until the user presses a button/trigger or quits.
void ShowQuestMessage(const std::string& title, const std::string& body);

// Shows a blocking prompt in VR with (A) confirm and (B) cancel; returns true if confirmed.
bool ShowQuestActionPrompt(const std::string& title, const std::string& stage, const std::string& body,
                           const std::string& confirm_label, const std::string& cancel_label = "EXIT",
                           const std::string& checkbox_label = {}, bool* checkbox_value = nullptr);

// 2D SetupActivity bridge: active when first-launch setup runs in the 2D :setup process (all CPU cores).
bool QuestSetupActive();
void QuestSetupUpdate(const std::string& title, const std::string& stage, const std::string& detail,
                      float fraction, const std::string& footer);
bool QuestSetupCancelled();
int QuestActivityCallInt(const char* method);
std::string QuestActivityCallString(const char* method);
void QuestActivityCallVoid(const char* method);
#endif

}  // namespace vr
