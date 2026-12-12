#pragma once
#include <vulkan/vulkan.h>
#define XR_USE_GRAPHICS_API_VULKAN
#ifdef __ANDROID__
#include <jni.h>
#define XR_USE_PLATFORM_ANDROID
#endif
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <array>
#include <chrono>
#include <vector>
#include "vr/types.h"

namespace vr {
// Owned by the graphics backend; all XR session and Vulkan submission calls use its render thread.
class OpenXR {
public:
    ~OpenXR();
    bool Initialize();
    VkResult CreateInstance(const VkInstanceCreateInfo&, VkInstance*);
    VkPhysicalDevice GraphicsDevice(VkInstance);
    VkResult CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo&, VkDevice*);
    bool Bind(VkInstance, VkPhysicalDevice, VkDevice, VkQueue, uint32_t family);
    bool BeginFrame();
    // source holds the game's picture, gamma-encoded, in TRANSFER_SRC_OPTIMAL
    void CopyScreen(VkCommandBuffer, VkImage source, VkFormat format, uint32_t width, uint32_t height);
    // the eye's picture from one layer of source
    void CopyEye(int eye, VkCommandBuffer, VkImage source, VkFormat format, uint32_t layer, uint32_t width,
                 uint32_t height);
    struct SwapchainImage {
        VkImage image=VK_NULL_HANDLE;
        VkImageView view=VK_NULL_HANDLE;
        VkFormat format=VK_FORMAT_UNDEFINED;
        uint32_t width=0, height=0;
        bool srgb=false;
    };
    // The acquired eye swapchain image for direct rendering (left in COLOR_ATTACHMENT_OPTIMAL), or empty if none.
    SwapchainImage AcquireEyeTarget(int eye) const;
    void MarkEyeCopied(int eye);
    void EndFrame(); // after commands touching acquired images have been submitted on the bound queue
    bool Ready() const { return session_ != XR_NULL_HANDLE; }
    bool FrameOpen() const { return frame_open_; }
    bool Immersive() const { return immersive_; }
    bool QuitRequested() const { return quit_requested_; }
    const std::array<XrView,2>& Views() const { return views_; }
    // width over height of the left eye's swapchain image, 0 before the session has one
    float EyeAspect() const { return eyes_[0].height ? float(eyes_[0].width)/float(eyes_[0].height) : 0.f; }
    XrTime DisplayTime() const { return frame_.predictedDisplayTime; }
    void SetRequestedPerfLevels(XrPerfSettingsLevelEXT cpu, XrPerfSettingsLevelEXT gpu) {
        req_cpu_perf_ = cpu;
        req_gpu_perf_ = gpu;
    }
private:
    void RequestQuit(const char* reason);
    bool Check(XrResult, const char* operation);
    bool CreateInput();
    void PollInput();
    XrAction Action(const char* name, XrActionType type);
    Pose Locate(XrSpace space);
    void LocateBody(TrackedBody& body);
    void UpdateBodyTracker();
    void ClearTracking();
    void PlaceScreen(const Tracking& tracking);
    bool Acquire(XrSwapchain swapchain, uint32_t& index);
    // The game's picture is gamma-encoded in a UNORM image, and the swapchain is sRGB, so the compositor decodes
    // it. A raw copy into an sRGB staging image labels the bytes as encoded; the blit from there decodes, scales and
    // encodes them again.
    struct Staging {
        VkImage image=VK_NULL_HANDLE;
        VkDeviceMemory memory=VK_NULL_HANDLE;
        VkFormat format=VK_FORMAT_UNDEFINED;
        uint32_t width=0,height=0;
    };
    bool EnsureStaging(Staging&, VkFormat format, uint32_t width, uint32_t height);
    void DestroyStaging(Staging&);
    void Blit(VkCommandBuffer, Staging&, VkImage source, VkFormat format, uint32_t layer, uint32_t width,
              uint32_t height, VkImage destination, uint32_t destination_width, uint32_t destination_height);
    XrInstance instance_=XR_NULL_HANDLE;
    XrSystemId system_=XR_NULL_SYSTEM_ID;
    XrSession session_=XR_NULL_HANDLE;
    XrSpace local_=XR_NULL_HANDLE, view_=XR_NULL_HANDLE, stage_=XR_NULL_HANDLE;
    XrSwapchain screen_=XR_NULL_HANDLE;
    std::vector<XrSwapchainImageVulkanKHR> images_;
    uint32_t width_=0, height_=0, acquired_=0;
    bool running_=false, focused_=false, frame_open_=false, image_acquired_=false, copied_=false;
    bool immersive_=false;
    bool srgb_=false; // the swapchains have an sRGB format
    VkFormat swapchain_format_=VK_FORMAT_UNDEFINED;
    Staging screen_staging_;
    bool quit_requested_=false;
    // Since when the session has not been shown in the headset: unset while it is visible or focused.
    std::chrono::steady_clock::time_point hidden_since_=std::chrono::steady_clock::now();
    bool shown_=false;
    // A recentre of the local space by the runtime takes effect at `recenter_time_`; poses from then on are in the
    // new space.
    bool recenter_pending_=false;
    XrTime recenter_time_=0;
    uint32_t recenters_=0;
    // The virtual screen stands still in the room. It is placed in front of the head when a screen scene follows
    // immersive play, at the first head pose, at a recentre by the runtime and on left grip + Y in a screen scene.
    Pose screen_pose_;
    bool screen_placed_=false, was_immersive_=false, screen_held_=false;
    uint32_t screen_recenters_=0;
    struct EyeSwapchain {
        XrSwapchain handle=XR_NULL_HANDLE;
        std::vector<XrSwapchainImageVulkanKHR> images;
        std::vector<VkImageView> views;
        uint32_t width=0,height=0,index=0;
        bool acquired=false,copied=false;
        Staging staging;
    };
    std::array<EyeSwapchain,2> eyes_;
    XrFrameState frame_{XR_TYPE_FRAME_STATE};
    std::array<XrView,2> views_{{{XR_TYPE_VIEW},{XR_TYPE_VIEW}}};
    XrActionSet actions_=XR_NULL_HANDLE;
    XrAction grip_=XR_NULL_HANDLE, aim_=XR_NULL_HANDLE, trigger_=XR_NULL_HANDLE, squeeze_=XR_NULL_HANDLE;
    XrAction stick_=XR_NULL_HANDLE, primary_=XR_NULL_HANDLE, secondary_=XR_NULL_HANDLE;
    XrAction click_=XR_NULL_HANDLE, menu_=XR_NULL_HANDLE, haptic_=XR_NULL_HANDLE;
    std::array<XrPath,2> hands_{};
    std::array<XrSpace,2> grip_spaces_{}, aim_spaces_{};
    VkPhysicalDevice physical_=VK_NULL_HANDLE;
    VkDevice device_=VK_NULL_HANDLE;
    VkQueue queue_=VK_NULL_HANDLE;
    PFN_xrCreateVulkanInstanceKHR create_instance_=nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR graphics_device_=nullptr;
    PFN_xrCreateVulkanDeviceKHR create_device_=nullptr;
    // Body tracking, when the runtime offers XR_FB_body_tracking and the system supports it.
    bool body_offered_=false, body_tracked_=false, body_failed_=false;
    uint32_t body_changes_=0;
    XrBodyTrackerFB body_tracker_=XR_NULL_HANDLE;
    PFN_xrCreateBodyTrackerFB create_body_tracker_=nullptr;
    PFN_xrDestroyBodyTrackerFB destroy_body_tracker_=nullptr;
    PFN_xrLocateBodyJointsFB locate_body_joints_=nullptr;
    // Its quality, when the runtime also offers XR_META_body_tracking_fidelity: the fidelity last requested of the
    // tracker (-1 none yet), and the one it last reported.
    bool fidelity_offered_=false;
    int fidelity_requested_=-1, fidelity_reported_=-1;
    uint32_t fidelity_changes_=0;
    PFN_xrRequestBodyTrackingFidelityMETA request_body_fidelity_=nullptr;
    // Performance hints, when the runtime offers XR_EXT_performance_settings.
    bool perf_settings_offered_=false;
    bool bd_controller_offered_=false;
    PFN_xrPerfSettingsSetPerformanceLevelEXT set_perf_level_=nullptr;
    XrPerfSettingsLevelEXT req_cpu_perf_=XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
    XrPerfSettingsLevelEXT req_gpu_perf_=XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
};
} // namespace vr
