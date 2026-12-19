#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <string>

#include "common/gyro.h"

// the game's own settings, in the settings file through app::kGame.options
namespace game {

// the languages, saved by these codes: English, French, German, Italian, Spanish
inline constexpr const char* kLanguages[] = {"int", "fra", "deu", "ita", "esp"};

inline constexpr float kGameDeadZone = 0.2f;  // each stick axis: pad+0xCC, set at 0xC2857
inline constexpr bool kCustomTexturesDefault = false;  // texture replacement, on in the SDK's settings

struct Options {
    std::string monitor;  // its device name, \\.\DISPLAY2; empty the primary
    bool skip_intros = false;  // logos at boot and the film after pressing start
    bool fps_counter = false;
    uint32_t fmv_scale = 0;  // 4:3 films on a wider screen: 0 fill it, top and bottom cut; 1 kept 4:3
    uint32_t colour_blind = 0;  // 0 off, 1 protanopia, 2 deuteranopia, 3 tritanopia
    bool hdr_output = true;  // HDR10 on a display with Windows HDR on
    bool reload_blur = true;
    uint32_t ambient_occlusion = 0;  // screen space, from the scene's depth: 0 off, 1 SSAO, 2 GTAO
    uint32_t msaa = 4;  // samples a pixel of the scene, 0 off
#ifdef __ANDROID__
    uint32_t draw_distance = 1;  // times the game's LOD and draw distances
#else
    uint32_t draw_distance = 2;  // times the game's LOD and draw distances
#endif
    float mouse_sensitivity = 1.0f;  // horizontal
    float mouse_vertical_sensitivity = 1.0f;
    float aim_horizontal_sensitivity = 1.0f;  // while the view is zoomed in: aiming and scopes, in place of the mouse's
    float aim_vertical_sensitivity = 1.0f;
    bool invert_mouse = false;  // the Y axis
    bool invert_mouse_x = false;
    bool hold_aim = true;  // scopes too, keyboard and mouse
    uint32_t fov = 70;  // horizontal degrees on a 4:3 frame, 70 is the game's
    uint32_t viewmodel_fov = 70;  // the gun and arms, the same measure
    uint32_t walk_speed = 50;  // percent of running, while the walk key is held
    uint32_t audio_output = 0;  // audio::kOutputAuto, kOutputStereo, kOutputSurround or kOutputMono
    std::string language = "auto";  // "auto" (the Windows display language) or one of kLanguages
    bool smaa = false;  // over the finished frame, HUD included; combines with msaa
    bool pause_on_focus_loss = true;  // the game and its sound stop while the window is in the background
    bool aim_assist = true;  // the game's pull to targets on a controller, never on the keyboard and mouse
    bool controller_hold_aim = false;  // scopes too; off is the game's own, held to aim and scopes toggled
    float controller_sensitivity = 1.0f;  // horizontal, times the game's right stick look speeds
    float controller_vertical_sensitivity = 1.0f;
    float controller_aim_horizontal_sensitivity = 1.0f;  // while the view is zoomed in, in place of the stick's
    float controller_aim_vertical_sensitivity = 1.0f;
    bool invert_controller_x = false;  // the Y axis is the game's own invert look
    float controller_dead_zone = 0.0f;  // 0 the game's own kGameDeadZone
    uint32_t rumble_intensity = 100;  // percent of the game's vibration
    gyro::Settings gyro;  // the controller's gyro turns the view, beside the right stick
    bool menu_animations = true;  // off: menu pages and the pause menu change without sliding in and out
    uint32_t vr_movement = 0;  // what the move stick moves along in VR: 0 the head, 1 the head as the stick left its centre, 2 the move controller
    uint32_t vr_turn = 30;  // turn-stick turning in VR: 0 smooth (90 deg/s), else snap turn angle in degrees
    bool vr_left_handed = false;  // left hand shoots, right hand supports/reloads; weapons and body gear mirrored
    bool vr_swap_sticks = false;  // put movement on the right stick and turning on the left stick (southpaw)
    uint32_t vr_aim_dot = 0;  // VR reticle type raycast along the bore: 0 off, 1 dot, 2 crosshair
    uint32_t vr_aim_dot_size = 1;  // VR reticle size: 0 small, 1 medium, 2 large
    bool vr_reload_hints = true;  // the next reload step written below the view in VR, once it has lasted 5 s
    bool vr_player_body = true;  // the body seen below the first-person arms in VR
    bool vr_self_damage = true;  // own bullets can hit the VR head and torso
    uint32_t vr_recoil = 3;  // how hard the gun kicks in VR: 0 none, 1 low, 2 medium, 3 high (the tuned kick), 4 extra high, 5 absurd
    uint32_t vr_haptics = 2;  // VR controller vibration strength: 0 off, 1 low, 2 medium, 3 high
    bool vr_camera_shake = false;  // explosions and hit flinch shake the headset camera in VR
#ifdef __ANDROID__
    uint32_t vr_body_tracking = 0;  // off by default on Quest (opt-in requests BODY_TRACKING permission)
#else
    uint32_t vr_body_tracking = 2;  // the headset's body tracking in VR: 0 off, 1 low fidelity, 2 high fidelity
#endif
    std::map<std::string, std::string> keys;  // action id to key names, absent is the default
};
Options& Opt();
// one of kLanguages for a language setting: "auto" is the Windows display language, English when the game lacks it
std::string ResolveLanguage(const std::string& setting);
// the language setting as this run started, resolved: the language the game boots in
const std::string& BootLanguage();
bool HasLanguages();  // language.cpp
inline std::atomic<float> g_fps{0};  // from the host, for the game's own counter
inline std::atomic<bool> g_hdr_display{false};  // the window's display has Windows HDR on, from the renderer
inline std::atomic<bool> g_body_tracking_unsupported{false};  // a headset runs without the runtime's body tracking
inline std::atomic<bool> g_body_fidelity_fixed{false};  // a headset runs body tracking whose fidelity can't be chosen
inline std::atomic<bool> g_hide_hud{false};  // the toggle HUD key: the gameplay HUD is not drawn
inline std::atomic<bool> g_focus_paused{false};  // the game thread waits for the window's focus
inline std::atomic<uint32_t> g_focus_pauses{0};  // focus pauses ended so far
void WaitWhileUnfocused();  // focus_pause.cpp: game thread, before the present
#ifndef _WIN32
// window thread: the window gained or lost the focus. A Wayland window has none until its first frame is shown, so
// only a loss pauses
void SetWindowFocus(bool focused);
#endif

}  // namespace game
