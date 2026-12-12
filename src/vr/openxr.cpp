#include "vr/openxr.h"
#include "app/app.h"
#include "core/log.h"
#include "vr/grasp.h"
#ifdef __ANDROID__
#include "vr/quest_screen.h"
#endif
#include <algorithm>
#include <cstring>
#include <string>
#include <cstdlib>
#if defined(__linux__) && !defined(__ANDROID__)
#include <cctype>
#include <cstdio>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vr {
std::array<float,2> TakeHaptic(int hand);
namespace {
constexpr float kScreenDistance=2.5f; // metres; the screen is 3.2 by 1.8, about 65 degrees across

#if defined(__linux__) && !defined(__ANDROID__)
enum class WiVRnState { Unknown, Connected, Disconnected };

WiVRnState QueryWiVRnHeadset() {
    FILE* pipe = popen(
        "busctl --user --timeout=1 get-property io.github.wivrn.Server /io/github/wivrn/Server "
        "io.github.wivrn.Server HeadsetConnected 2>/dev/null",
        "r");
    if (!pipe) return WiVRnState::Unknown;
    char buf[64]{};
    const bool got = fgets(buf, sizeof(buf), pipe) != nullptr;
    const int rc = pclose(pipe);
    if (!got || rc != 0) return WiVRnState::Unknown;
    if (std::strstr(buf, "true")) return WiVRnState::Connected;
    if (std::strstr(buf, "false")) return WiVRnState::Disconnected;
    return WiVRnState::Unknown;
}

bool ActiveRuntimeIsWiVRn() {
    auto contains_wivrn = [](const std::string& s) {
        std::string low = s;
        for (char& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
        return low.find("wivrn") != std::string::npos;
    };
    if (const char* env = std::getenv("XR_RUNTIME_JSON"); env && *env) return contains_wivrn(env);
    auto check_file = [&](const std::string& path) {
        char link[512]{};
        ssize_t n = readlink(path.c_str(), link, sizeof(link) - 1);
        if (n > 0) {
            link[n] = '\0';
            if (contains_wivrn(link)) return true;
        }
        FILE* f = fopen(path.c_str(), "r");
        if (!f) return false;
        char buf[512]{};
        size_t rd = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[rd] = '\0';
        return contains_wivrn(buf);
    };
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    if (xdg && *xdg && check_file(std::string(xdg) + "/openxr/1/active_runtime.json")) return true;
    if (home && *home && check_file(std::string(home) + "/.config/openxr/1/active_runtime.json")) return true;
    if (check_file("/etc/xdg/openxr/1/active_runtime.json")) return true;
    return false;
}

bool HasActiveRuntimeJson() {
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    if (xdg && *xdg && access((std::string(xdg) + "/openxr/1/active_runtime.json").c_str(), R_OK) == 0) return true;
    if (home && *home && access((std::string(home) + "/.config/openxr/1/active_runtime.json").c_str(), R_OK) == 0) return true;
    return access("/etc/xdg/openxr/1/active_runtime.json", R_OK) == 0;
}
#endif
}

void OpenXR::RequestQuit(const char* reason) {
    if(quit_requested_) return;
    quit_requested_=true;
    running_=focused_=immersive_=false;
    ClearTracking();
    LOGR("VR: %s; closing Black and releasing its audio and launch lock",reason);
    app::Quit();
}

bool OpenXR::Check(XrResult result, const char* operation) {
    if(result==XR_SESSION_LOSS_PENDING || result==XR_ERROR_SESSION_LOST || result==XR_ERROR_INSTANCE_LOST) {
        RequestQuit("OpenXR session or runtime lost");
        return false;
    }
    if(XR_SUCCEEDED(result)) return true;
    char text[XR_MAX_RESULT_STRING_SIZE]{};
    if(instance_) xrResultToString(instance_, result, text);
    LOGR("VR: %s failed: %s (%d)",operation,text,int(result));
    return false;
}

bool OpenXR::Initialize() {
#ifdef __ANDROID__
    // the Android loader finds the runtime through the app's context, before any other call (once per process)
    static bool loader_initialized = false;
    if (!loader_initialized) {
        PFN_xrInitializeLoaderKHR init_loader=nullptr;
        xrGetInstanceProcAddr(XR_NULL_HANDLE,"xrInitializeLoaderKHR",reinterpret_cast<PFN_xrVoidFunction*>(&init_loader));
        XrLoaderInitInfoAndroidKHR loader{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
        loader.applicationVM=app::AndroidVm(); loader.applicationContext=app::AndroidActivity();
        if(!init_loader || !loader.applicationVM || !loader.applicationContext ||
           !Check(init_loader(reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader)),"initialize the loader")) return false;
        loader_initialized = true;
    }
#elif defined(__linux__)
    // WiVRn leaves comp_ipc listening even when idle; connecting with no headset blocks xrCreateInstance indefinitely.
    const bool vr_required = [] {
        const char* r = std::getenv("BLACK_VR_REQUIRED");
        return r && *r && std::strcmp(r, "0") != 0;
    }();
    const WiVRnState wivrn = QueryWiVRnHeadset();
    if (const char* cur = std::getenv("XR_RUNTIME_JSON"); (!cur || !*cur) && !HasActiveRuntimeJson()) {
        const char* runtime_dir = std::getenv("XDG_RUNTIME_DIR");
        std::string sock = runtime_dir && *runtime_dir
                               ? std::string(runtime_dir) + "/wivrn/comp_ipc"
                               : "/run/user/" + std::to_string(getuid()) + "/wivrn/comp_ipc";
        struct stat st {};
        if ((wivrn == WiVRnState::Connected || vr_required) && stat(sock.c_str(), &st) == 0 && S_ISSOCK(st.st_mode) &&
            access("/usr/share/openxr/1/openxr_wivrn.json", R_OK) == 0) {
            setenv("XR_RUNTIME_JSON", "/usr/share/openxr/1/openxr_wivrn.json", 0);
        }
    }
    if (!vr_required && wivrn == WiVRnState::Disconnected && ActiveRuntimeIsWiVRn()) {
        LOGR("VR: WiVRn server is running with no headset connected; skipping OpenXR");
        return false;
    }
#endif
    XrInstanceCreateInfo info{XR_TYPE_INSTANCE_CREATE_INFO};
    std::strcpy(info.applicationInfo.applicationName,"Black VR");
    std::strcpy(info.applicationInfo.engineName,"XboxXBE-Recomp");
    info.applicationInfo.apiVersion=XR_MAKE_VERSION(1,0,0);
    uint32_t offered=0; xrEnumerateInstanceExtensionProperties(nullptr,0,&offered,nullptr);
    std::vector<XrExtensionProperties> offers(offered,{XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr,offered,&offered,offers.data());
    std::vector<const char*> extensions{XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
#ifdef __ANDROID__
    extensions.push_back(XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME);
    XrInstanceCreateInfoAndroidKHR android{XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    android.applicationVM=app::AndroidVm(); android.applicationActivity=app::AndroidActivity();
    info.next=&android;
#endif
    body_offered_=std::any_of(offers.begin(),offers.end(),[](const XrExtensionProperties& e) {
        return std::strcmp(e.extensionName,XR_FB_BODY_TRACKING_EXTENSION_NAME)==0;
    });
    if(body_offered_) extensions.push_back(XR_FB_BODY_TRACKING_EXTENSION_NAME);
    fidelity_offered_=body_offered_ && std::any_of(offers.begin(),offers.end(),[](const XrExtensionProperties& e) {
        return std::strcmp(e.extensionName,XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME)==0;
    });
    if(fidelity_offered_) extensions.push_back(XR_META_BODY_TRACKING_FIDELITY_EXTENSION_NAME);
    perf_settings_offered_=std::any_of(offers.begin(),offers.end(),[](const XrExtensionProperties& e) {
        return std::strcmp(e.extensionName,XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME)==0;
    });
    if(perf_settings_offered_) extensions.push_back(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
    bd_controller_offered_=std::any_of(offers.begin(),offers.end(),[](const XrExtensionProperties& e) {
        return std::strcmp(e.extensionName,"XR_BD_controller_interaction")==0;
    });
    if(bd_controller_offered_) extensions.push_back("XR_BD_controller_interaction");
    info.enabledExtensionCount=uint32_t(extensions.size()); info.enabledExtensionNames=extensions.data();
    if(!Check(xrCreateInstance(&info,&instance_),"create instance")) return false;
    if(perf_settings_offered_) {
        xrGetInstanceProcAddr(instance_,"xrPerfSettingsSetPerformanceLevelEXT",
                              reinterpret_cast<PFN_xrVoidFunction*>(&set_perf_level_));
        perf_settings_offered_=set_perf_level_!=nullptr;
    }
    XrSystemGetInfo system{XR_TYPE_SYSTEM_GET_INFO}; system.formFactor=XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    if(!Check(xrGetSystem(instance_,&system,&system_),"find headset")) return false;
    if(body_offered_) {
        XrSystemPropertiesBodyTrackingFidelityMETA fidelity{XR_TYPE_SYSTEM_PROPERTIES_BODY_TRACKING_FIDELITY_META};
        XrSystemBodyTrackingPropertiesFB body{XR_TYPE_SYSTEM_BODY_TRACKING_PROPERTIES_FB};
        if(fidelity_offered_) body.next=&fidelity;
        XrSystemProperties system_properties{XR_TYPE_SYSTEM_PROPERTIES}; system_properties.next=&body;
        xrGetInstanceProcAddr(instance_,"xrCreateBodyTrackerFB",reinterpret_cast<PFN_xrVoidFunction*>(&create_body_tracker_));
        xrGetInstanceProcAddr(instance_,"xrDestroyBodyTrackerFB",reinterpret_cast<PFN_xrVoidFunction*>(&destroy_body_tracker_));
        xrGetInstanceProcAddr(instance_,"xrLocateBodyJointsFB",reinterpret_cast<PFN_xrVoidFunction*>(&locate_body_joints_));
        body_offered_=XR_SUCCEEDED(xrGetSystemProperties(instance_,system_,&system_properties)) && body.supportsBodyTracking &&
                      create_body_tracker_ && destroy_body_tracker_ && locate_body_joints_;
        if(fidelity_offered_)
            xrGetInstanceProcAddr(instance_,"xrRequestBodyTrackingFidelityMETA",reinterpret_cast<PFN_xrVoidFunction*>(&request_body_fidelity_));
        fidelity_offered_=body_offered_ && fidelity.supportsBodyTrackingFidelity && request_body_fidelity_;
    }
    xrGetInstanceProcAddr(instance_,"xrCreateVulkanInstanceKHR",reinterpret_cast<PFN_xrVoidFunction*>(&create_instance_));
    xrGetInstanceProcAddr(instance_,"xrGetVulkanGraphicsDevice2KHR",reinterpret_cast<PFN_xrVoidFunction*>(&graphics_device_));
    xrGetInstanceProcAddr(instance_,"xrCreateVulkanDeviceKHR",reinterpret_cast<PFN_xrVoidFunction*>(&create_device_));
    PFN_xrGetVulkanGraphicsRequirements2KHR requirements=nullptr;
    xrGetInstanceProcAddr(instance_,"xrGetVulkanGraphicsRequirements2KHR",reinterpret_cast<PFN_xrVoidFunction*>(&requirements));
    if(!create_instance_ || !graphics_device_ || !create_device_ || !requirements) return false;
    XrGraphicsRequirementsVulkan2KHR required{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    if(!Check(requirements(instance_,system_,&required),"Vulkan requirements")) return false;
    if(required.minApiVersionSupported>XR_MAKE_VERSION(1,3,0)) {
        LOGR("VR: runtime does not accept the renderer's Vulkan 1.3 API"); return false;
    }
    // the highest version the runtime was tested with, not a limit: Meta's Quest runtime reports one below 1.3
    if(required.maxApiVersionSupported<XR_MAKE_VERSION(1,3,0))
        LOGR("VR: runtime tested up to Vulkan %u.%u; using 1.3",unsigned(XR_VERSION_MAJOR(required.maxApiVersionSupported)),
             unsigned(XR_VERSION_MINOR(required.maxApiVersionSupported)));
    XrInstanceProperties properties{XR_TYPE_INSTANCE_PROPERTIES}; xrGetInstanceProperties(instance_,&properties);
    LOGR("VR: runtime %s; Vulkan binding initialized",properties.runtimeName);
    return true;
}

VkResult OpenXR::CreateInstance(const VkInstanceCreateInfo& info, VkInstance* instance) {
    XrVulkanInstanceCreateInfoKHR create{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    create.systemId=system_; create.pfnGetInstanceProcAddr=vkGetInstanceProcAddr; create.vulkanCreateInfo=&info;
    VkResult result=VK_ERROR_INITIALIZATION_FAILED;
    if(!Check(create_instance_(instance_,&create,instance,&result),"create Vulkan instance")) return VK_ERROR_INITIALIZATION_FAILED;
    return result;
}
VkPhysicalDevice OpenXR::GraphicsDevice(VkInstance instance) {
    XrVulkanGraphicsDeviceGetInfoKHR info{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    info.systemId=system_; info.vulkanInstance=instance;
    VkPhysicalDevice physical=VK_NULL_HANDLE;
    Check(graphics_device_(instance_,&info,&physical),"choose Vulkan GPU"); return physical;
}
VkResult OpenXR::CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo& info, VkDevice* device) {
    XrVulkanDeviceCreateInfoKHR create{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    create.systemId=system_; create.pfnGetInstanceProcAddr=vkGetInstanceProcAddr;
    create.vulkanPhysicalDevice=physical; create.vulkanCreateInfo=&info;
    VkResult result=VK_ERROR_INITIALIZATION_FAILED;
    if(!Check(create_device_(instance_,&create,device,&result),"create Vulkan device")) return VK_ERROR_INITIALIZATION_FAILED;
    return result;
}

XrAction OpenXR::Action(const char* name, XrActionType type) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    std::strcpy(info.actionName,name); std::strcpy(info.localizedActionName,name);
    info.actionType=type; info.countSubactionPaths=2; info.subactionPaths=hands_.data();
    XrAction action=XR_NULL_HANDLE;
    Check(xrCreateAction(actions_,&info,&action),name); return action;
}
bool OpenXR::CreateInput() {
    xrStringToPath(instance_,"/user/hand/left",&hands_[0]);
    xrStringToPath(instance_,"/user/hand/right",&hands_[1]);
    XrActionSetCreateInfo set{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(set.actionSetName,"game"); std::strcpy(set.localizedActionSetName,"Black controls");
    if(!Check(xrCreateActionSet(instance_,&set,&actions_),"create actions")) return false;
    grip_=Action("grip_pose",XR_ACTION_TYPE_POSE_INPUT); aim_=Action("aim_pose",XR_ACTION_TYPE_POSE_INPUT);
    trigger_=Action("trigger",XR_ACTION_TYPE_FLOAT_INPUT); squeeze_=Action("squeeze",XR_ACTION_TYPE_FLOAT_INPUT);
    stick_=Action("thumbstick",XR_ACTION_TYPE_VECTOR2F_INPUT);
    primary_=Action("primary",XR_ACTION_TYPE_BOOLEAN_INPUT); secondary_=Action("secondary",XR_ACTION_TYPE_BOOLEAN_INPUT);
    click_=Action("stick_click",XR_ACTION_TYPE_BOOLEAN_INPUT); menu_=Action("menu",XR_ACTION_TYPE_BOOLEAN_INPUT);
    haptic_=Action("haptic",XR_ACTION_TYPE_VIBRATION_OUTPUT);
    auto suggest=[&](const char* profile_path,const std::vector<XrActionSuggestedBinding>& bindings,bool required) {
        XrInteractionProfileSuggestedBinding profile{XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        if(XR_FAILED(xrStringToPath(instance_,profile_path,&profile.interactionProfile))) return !required;
        profile.countSuggestedBindings=uint32_t(bindings.size()); profile.suggestedBindings=bindings.data();
        XrResult res=xrSuggestInteractionProfileBindings(instance_,&profile);
        if(XR_SUCCEEDED(res)) return true;
        if(!required && res==XR_ERROR_PATH_UNSUPPORTED) return true;
        return Check(res,profile_path);
    };
    auto add_common=[&](std::vector<XrActionSuggestedBinding>& out,bool squeeze_click,bool x_y,const char* primary_btn,
                          const char* secondary_btn,const char* left_menu) {
        auto bind=[&](XrAction action,const std::string& path) {
            XrPath p; if(XR_SUCCEEDED(xrStringToPath(instance_,path.c_str(),&p))) out.push_back({action,p});
        };
        for(int hand=0;hand<2;hand++) {
            std::string p=hand ? "/user/hand/right" : "/user/hand/left";
            bind(grip_,p+"/input/grip/pose"); bind(aim_,p+"/input/aim/pose");
            bind(trigger_,p+"/input/trigger/value");
            bind(squeeze_,p+(squeeze_click ? "/input/squeeze/click":"/input/squeeze/value"));
            bind(stick_,p+"/input/thumbstick"); bind(click_,p+"/input/thumbstick/click");
            if(primary_btn) bind(primary_,p+(x_y && hand==0 ? "/input/x/click":primary_btn));
            if(secondary_btn) bind(secondary_,p+(x_y && hand==0 ? "/input/y/click":secondary_btn));
            bind(haptic_,p+"/output/haptic");
        }
        if(left_menu) bind(menu_,left_menu);
    };
    for(int hand=0;hand<2;hand++) {
        for(auto pair:{std::pair{grip_,&grip_spaces_[hand]},std::pair{aim_,&aim_spaces_[hand]}}) {
            XrActionSpaceCreateInfo space{XR_TYPE_ACTION_SPACE_CREATE_INFO};
            space.action=pair.first; space.subactionPath=hands_[hand]; space.poseInActionSpace.orientation.w=1;
            if(!Check(xrCreateActionSpace(session_,&space,pair.second),"create controller space")) return false;
        }
    }
    std::vector<XrActionSuggestedBinding> touch,index,wmr;
    add_common(touch,false,true,"/input/a/click","/input/b/click","/user/hand/left/input/menu/click");
    if(!suggest("/interaction_profiles/oculus/touch_controller",touch,true)) return false;
    add_common(index,false,false,"/input/a/click","/input/b/click","/user/hand/left/input/trackpad/force");
    suggest("/interaction_profiles/valve/index_controller",index,false);
    add_common(wmr,true,false,"/input/trackpad/click",nullptr,"/user/hand/left/input/menu/click");
    suggest("/interaction_profiles/microsoft/motion_controller",wmr,false);
    if(bd_controller_offered_) suggest("/interaction_profiles/bytedance/pico4_controller",touch,false);
    XrSessionActionSetsAttachInfo attach{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets=1; attach.actionSets=&actions_;
    return Check(xrAttachSessionActionSets(session_,&attach),"attach controls");
}

bool OpenXR::Bind(VkInstance instance,VkPhysicalDevice physical,VkDevice device,VkQueue queue,uint32_t family) {
    physical_=physical; device_=device; queue_=queue;
    XrGraphicsBindingVulkan2KHR binding{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance=instance; binding.physicalDevice=physical; binding.device=device;
    binding.queueFamilyIndex=family; binding.queueIndex=0;
    XrSessionCreateInfo create{XR_TYPE_SESSION_CREATE_INFO}; create.next=&binding; create.systemId=system_;
    if(!Check(xrCreateSession(instance_,&create,&session_),"create session")) return false;
    XrReferenceSpaceCreateInfo space{XR_TYPE_REFERENCE_SPACE_CREATE_INFO}; space.poseInReferenceSpace.orientation.w=1;
    space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_LOCAL;
    if(!Check(xrCreateReferenceSpace(session_,&space,&local_),"create local space")) return false;
    space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_VIEW;
    if(!Check(xrCreateReferenceSpace(session_,&space,&view_),"create head space")) return false;
    // The stage's origin is on the floor: it tells how high the head is, for matching the game's eye height.
    uint32_t spaces=0;xrEnumerateReferenceSpaces(session_,0,&spaces,nullptr);
    std::vector<XrReferenceSpaceType> types(spaces);xrEnumerateReferenceSpaces(session_,spaces,&spaces,types.data());
    if(std::find(types.begin(),types.end(),XR_REFERENCE_SPACE_TYPE_STAGE)!=types.end()) {
        space.referenceSpaceType=XR_REFERENCE_SPACE_TYPE_STAGE;
        if(XR_FAILED(xrCreateReferenceSpace(session_,&space,&stage_))) stage_=XR_NULL_HANDLE;
    }
    LOGR("VR: %s",stage_ ? "floor height from the stage space":"no stage space, the game's eye height is kept");
    if(!CreateInput()) return false;
    LOGR("VR: %s%s",body_offered_ ? "body tracking offered; its tracker runs while the body is shown":"the runtime offers no body tracking",
         fidelity_offered_ ? ", at the fidelity asked for":"");
    uint32_t count=0; if(!Check(xrEnumerateSwapchainFormats(session_,0,&count,nullptr),"query image formats")) return false;
    std::vector<int64_t> formats(count); xrEnumerateSwapchainFormats(session_,count,&count,formats.data());
    // The runtime takes a UNORM swapchain's values as linear light and encodes them for the display; the game's
    // picture is already encoded, so it would be encoded twice, its darks lifted grey. An sRGB swapchain says the
    // values are encoded.
    int64_t chosen=0;
    for(auto format:{VK_FORMAT_B8G8R8A8_SRGB,VK_FORMAT_R8G8B8A8_SRGB,VK_FORMAT_B8G8R8A8_UNORM,VK_FORMAT_R8G8B8A8_UNORM})
        if(std::find(formats.begin(),formats.end(),int64_t(format))!=formats.end()) { chosen=format; break; }
    if(!chosen) { LOGR("VR: runtime has no supported SDR swapchain format"); return false; }
    swapchain_format_=VkFormat(chosen);
    srgb_=chosen==VK_FORMAT_B8G8R8A8_SRGB || chosen==VK_FORMAT_R8G8B8A8_SRGB;
    LOGR("VR: %s swapchains (format %d)",srgb_ ? "sRGB":"UNORM (no sRGB format offered: colours will look washed out)",
         int(swapchain_format_));
    width_=1600; height_=900;
    XrSwapchainCreateInfo swap{XR_TYPE_SWAPCHAIN_CREATE_INFO};
    swap.usageFlags=XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT|XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    swap.format=chosen; swap.sampleCount=1; swap.width=width_; swap.height=height_;
    swap.faceCount=1; swap.arraySize=1; swap.mipCount=1;
    if(!Check(xrCreateSwapchain(session_,&swap,&screen_),"create screen swapchain")) return false;
    xrEnumerateSwapchainImages(screen_,0,&count,nullptr);
    images_.assign(count,{XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
    if(!Check(xrEnumerateSwapchainImages(screen_,count,&count,reinterpret_cast<XrSwapchainImageBaseHeader*>(images_.data())),"get screen images")) return false;
    std::array<XrViewConfigurationView,2> configuration{{{XR_TYPE_VIEW_CONFIGURATION_VIEW},{XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
    if(!Check(xrEnumerateViewConfigurationViews(instance_,system_,XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
             2,&count,configuration.data()),"query eye resolution") || count!=2) return false;
    for(int i=0;i<2;i++) {
        auto& eye=eyes_[i];
        eye.width=configuration[i].recommendedImageRectWidth;eye.height=configuration[i].recommendedImageRectHeight;
        swap.width=eye.width;swap.height=eye.height;
        if(!Check(xrCreateSwapchain(session_,&swap,&eye.handle),"create eye swapchain")) return false;
        xrEnumerateSwapchainImages(eye.handle,0,&count,nullptr);
        eye.images.assign(count,{XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR});
        if(!Check(xrEnumerateSwapchainImages(eye.handle,count,&count,
                  reinterpret_cast<XrSwapchainImageBaseHeader*>(eye.images.data())),"get eye images")) return false;
        eye.views.assign(count,VK_NULL_HANDLE);
        for(uint32_t j=0;j<count;j++) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image=eye.images[j].image;
            vi.viewType=VK_IMAGE_VIEW_TYPE_2D;
            vi.format=swapchain_format_;
            vi.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
            if(vkCreateImageView(device_,&vi,nullptr,&eye.views[j])!=VK_SUCCESS) eye.views[j]=VK_NULL_HANDLE;
        }
    }
    LOGR("VR: eye images %ux%u recommended, %ux%u at most",eyes_[0].width,eyes_[0].height,
         configuration[0].maxImageRectWidth,configuration[0].maxImageRectHeight);
    app::SetEyeImage({eyes_[0].width,eyes_[0].height});
    LOGR("VR: session and Touch controls ready; virtual-screen presentation available");
    return true;
}

Pose OpenXR::Locate(XrSpace space) {
    XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
    if(!space || XR_FAILED(xrLocateSpace(space,local_,frame_.predictedDisplayTime,&location))) return {};
    const auto valid=XR_SPACE_LOCATION_POSITION_VALID_BIT|XR_SPACE_LOCATION_ORIENTATION_VALID_BIT;
    const auto& p=location.pose;
    return {{p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w},
            {p.position.x,p.position.y,p.position.z},(location.locationFlags&valid)==valid};
}
void OpenXR::ClearTracking() { PublishTracking({}); }
// The body tracker runs only while the game wants it (it shows the body, and BODY TRACKING isn't OFF), as tracking costs the headset's processor time; on a
// standalone headset that is the game's own. It starts once the game first says it wants it.
void OpenXR::UpdateBodyTracker() {
    if(!body_offered_ || !session_) return;
    int wanted=BodyTrackingWanted();
    if(wanted==1 && !body_tracker_ && !body_failed_) {
#ifdef __ANDROID__
        int perm=QuestActivityCallInt("bodyTrackingPermissionState");
        if(perm==0) { QuestActivityCallVoid("requestBodyTrackingPermission"); return; }
        if(perm==2) return;
        if(perm<0) { body_failed_=true; LOGR("VR: body tracking permission denied"); return; }
#endif
        XrBodyTrackerCreateInfoFB body{XR_TYPE_BODY_TRACKER_CREATE_INFO_FB}; body.bodyJointSet=XR_BODY_JOINT_SET_DEFAULT_FB;
        if(!Check(create_body_tracker_(session_,&body,&body_tracker_),"create body tracker")) {body_tracker_=XR_NULL_HANDLE;body_failed_=true;}
        LOGR("VR: %s",body_tracker_ ? "body tracker started":"no body tracker");
    } else if(wanted==0) {
        body_failed_=false;
        if(body_tracker_) {
            destroy_body_tracker_(body_tracker_);body_tracker_=XR_NULL_HANDLE;body_tracked_=false;fidelity_requested_=-1;
            LOGR("VR: body tracker stopped, as the game no longer wants it");
        }
    }
    // High fidelity lets a headset that can follow the arms and torso with its cameras (Meta's Quest 3) do so, at a
    // cost in the headset's processor time; low fidelity infers them from the head and hands. The runtime may give
    // less than was asked, which the located joints report.
    int high=HighFidelityBodyWanted();
    if(fidelity_offered_ && body_tracker_ && high>=0 && high!=fidelity_requested_) {
        fidelity_requested_=high;
        Check(request_body_fidelity_(body_tracker_,high ? XR_BODY_TRACKING_FIDELITY_HIGH_META:XR_BODY_TRACKING_FIDELITY_LOW_META),
              "request body tracking fidelity");
        LOGR("VR: %s fidelity body tracking requested",high ? "high":"low");
    }
}
void OpenXR::LocateBody(TrackedBody& body) {
    body.offered=body_offered_ && !body_failed_;
    body.fidelity_offered=body.offered && fidelity_offered_;
    UpdateBodyTracker();
    if(!body_tracker_) return;
    std::array<XrBodyJointLocationFB,XR_BODY_JOINT_COUNT_FB> joints{};
    XrBodyJointsLocateInfoFB info{XR_TYPE_BODY_JOINTS_LOCATE_INFO_FB}; info.baseSpace=local_; info.time=frame_.predictedDisplayTime;
    XrBodyJointLocationsFB located{XR_TYPE_BODY_JOINT_LOCATIONS_FB};
    located.jointCount=uint32_t(joints.size()); located.jointLocations=joints.data();
    XrBodyTrackingFidelityStatusMETA fidelity{XR_TYPE_BODY_TRACKING_FIDELITY_STATUS_META};
    if(fidelity_offered_) located.next=&fidelity;
    bool active=XR_SUCCEEDED(locate_body_joints_(body_tracker_,&info,&located)) && located.isActive;
    int reported=!active || !fidelity_offered_ ? -1:fidelity.fidelity==XR_BODY_TRACKING_FIDELITY_HIGH_META ? 1:0;
    if(reported>=0 && reported!=fidelity_reported_ && fidelity_changes_<8) {
        fidelity_changes_++;
        LOGR("VR: body tracked at %s fidelity",reported ? "high":"low");
    }
    if(reported>=0) fidelity_reported_=reported;
    auto at=[&](XrBodyJointFB joint,Vec3& out) {
        const auto& j=joints[joint];out={j.pose.position.x,j.pose.position.y,j.pose.position.z};
        return (j.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)!=0;
    };
    body.valid=active && at(XR_BODY_JOINT_HIPS_FB,body.hips) && at(XR_BODY_JOINT_NECK_FB,body.neck) &&
               at(XR_BODY_JOINT_LEFT_ARM_UPPER_FB,body.shoulders[0]) && at(XR_BODY_JOINT_RIGHT_ARM_UPPER_FB,body.shoulders[1]);
    body.elbows_valid=body.valid && at(XR_BODY_JOINT_LEFT_ARM_LOWER_FB,body.elbows[0]) && at(XR_BODY_JOINT_RIGHT_ARM_LOWER_FB,body.elbows[1]);
    if(body.valid!=body_tracked_ && body_changes_<8) {
        body_changes_++;
        LOGR("VR: body %s (confidence %.2f)%s",body.valid ? "tracked":"no longer tracked",located.confidence,
             body_changes_==8 ? "; further changes are not logged":"");
    }
    body_tracked_=body.valid;
}
void OpenXR::PollInput() {
    Tracking tracking;
    static uint64_t serial=0;
    tracking.serial=++serial; tracking.active=running_; tracking.focused=focused_; tracking.recenters=recenters_;
    tracking.external_pacing=running_;
    tracking.display_seconds=double(frame_.predictedDisplayTime)*1e-9; tracking.head=Locate(view_);
    if(stage_) {
        XrSpaceLocation location{XR_TYPE_SPACE_LOCATION};
        if(XR_SUCCEEDED(xrLocateSpace(view_,stage_,frame_.predictedDisplayTime,&location)) &&
           (location.locationFlags&XR_SPACE_LOCATION_POSITION_VALID_BIT)) tracking.eye_height=location.pose.position.y;
    }
    LocateBody(tracking.body);
    XrActiveActionSet active{actions_,XR_NULL_PATH}; XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets=1; sync.activeActionSets=&active;
    if(XR_FAILED(xrSyncActions(session_,&sync))) { PublishTracking(tracking); return; }
    for(int hand=0;hand<2;hand++) {
        auto& h=tracking.hands[hand];
        XrActionStateGetInfo info{XR_TYPE_ACTION_STATE_GET_INFO}; info.subactionPath=hands_[hand];
        auto pose=[&](XrAction action,XrSpace space) {
            info.action=action;XrActionStatePose state{XR_TYPE_ACTION_STATE_POSE};
            return XR_SUCCEEDED(xrGetActionStatePose(session_,&info,&state)) && state.isActive ? Locate(space):Pose{};
        };
        h.grip=pose(grip_,grip_spaces_[hand]);h.aim=pose(aim_,aim_spaces_[hand]);
        // The left hand is drawn and acts along the controller's pointing ray, not its handle (HandFromController).
        // The right hand's grip is left as it is: the gun takes its direction from the aim pose already.
        if(hand==0) {
            float turn=0,off_palm=0;h.grip=HandFromController(h.grip,h.aim,&turn,&off_palm);
            static float logged=1e9f;
            if(h.grip.valid && h.aim.valid && std::fabs(turn-logged)>.035f) {
                logged=turn;
                LOGR("VR left hand: turned %.1f degrees about the palm's normal, from the controller's handle onto its "
                     "pointing ray (%.1f degrees out of the palm's plane, left)",turn*57.29578f,off_palm*57.29578f);
            }
        }
        auto scalar=[&](XrAction action) { info.action=action; XrActionStateFloat s{XR_TYPE_ACTION_STATE_FLOAT}; xrGetActionStateFloat(session_,&info,&s); return s.isActive ? s.currentState : 0.f; };
        auto button=[&](XrAction action) { info.action=action; XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN}; xrGetActionStateBoolean(session_,&info,&s); return s.isActive && s.currentState; };
        h.trigger=scalar(trigger_); h.squeeze=scalar(squeeze_);
        h.primary=button(primary_); h.secondary=button(secondary_); h.stick_click=button(click_); h.menu=button(menu_);
        info.action=stick_; XrActionStateVector2f stick{XR_TYPE_ACTION_STATE_VECTOR2F};
        xrGetActionStateVector2f(session_,&info,&stick); if(stick.isActive) {h.stick_x=stick.currentState.x;h.stick_y=stick.currentState.y;}
        auto pulse=TakeHaptic(hand);
        if(focused_ && pulse[0]>0 && pulse[1]>0) {
            XrHapticActionInfo action{XR_TYPE_HAPTIC_ACTION_INFO}; action.action=haptic_; action.subactionPath=hands_[hand];
            XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION}; vibration.amplitude=pulse[0];
            vibration.duration=XrDuration(pulse[1]*1e9f); vibration.frequency=XR_FREQUENCY_UNSPECIFIED;
            xrApplyHapticFeedback(session_,&action,reinterpret_cast<XrHapticBaseHeader*>(&vibration));
        }
    }
    PublishTracking(tracking);
}

bool OpenXR::BeginFrame() {
    if(!session_ || quit_requested_) return false;
    XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
    XrResult polled;
    while((polled=xrPollEvent(instance_,&event))==XR_SUCCESS) {
        if(event.type==XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
            auto state=reinterpret_cast<XrEventDataSessionStateChanged*>(&event)->state;
            LOGR("VR: session state %d",int(state));
            focused_=state==XR_SESSION_STATE_FOCUSED;
            bool shown=state==XR_SESSION_STATE_VISIBLE || focused_;
            if(shown_ && !shown) hidden_since_=std::chrono::steady_clock::now();
            shown_=shown;
            if(state==XR_SESSION_STATE_READY && !running_) {
                XrSessionBeginInfo begin{XR_TYPE_SESSION_BEGIN_INFO}; begin.primaryViewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                running_=Check(xrBeginSession(session_,&begin),"begin session");
                if(!running_) {RequestQuit("could not begin VR session");return false;}
                if(perf_settings_offered_) {
                    auto level_name=[](XrPerfSettingsLevelEXT l) {
                        switch(l) {
                            case XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT: return "power savings";
                            case XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT: return "sustained low";
                            case XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT: return "sustained high";
                            case XR_PERF_SETTINGS_LEVEL_BOOST_EXT: return "boost";
                            default: return "custom";
                        }
                    };
                    bool cpu_ok=XR_SUCCEEDED(set_perf_level_(session_,XR_PERF_SETTINGS_DOMAIN_CPU_EXT,req_cpu_perf_));
                    bool gpu_ok=XR_SUCCEEDED(set_perf_level_(session_,XR_PERF_SETTINGS_DOMAIN_GPU_EXT,req_gpu_perf_));
                    LOGR("VR: performance levels requested (CPU %s, GPU %s)",
                         cpu_ok ? level_name(req_cpu_perf_):"failed",
                         gpu_ok ? level_name(req_gpu_perf_):"failed");
                }
            }
            if(state==XR_SESSION_STATE_STOPPING && running_) {
                Check(xrEndSession(session_),"end session");running_=false;ClearTracking();
            }
            if(state==XR_SESSION_STATE_EXITING) RequestQuit("quit requested from VR");
            if(state==XR_SESSION_STATE_LOSS_PENDING) RequestQuit("VR session lost");
        } else if(event.type==XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT) {
            auto& perf=*reinterpret_cast<XrEventDataPerfSettingsEXT*>(&event);
            LOGR("VR: performance notice domain %d sub %d: %d -> %d",
                 int(perf.domain),int(perf.subDomain),int(perf.fromLevel),int(perf.toLevel));
        } else if(event.type==XR_TYPE_EVENT_DATA_REFERENCE_SPACE_CHANGE_PENDING) {
            // Holding the Meta button recentres the local space: WiVRn passes the headset's recentre to Monado,
            // which moves the local space onto the head and tells the game.
            auto& change=*reinterpret_cast<XrEventDataReferenceSpaceChangePending*>(&event);
            LOGR("VR: reference space %d recentred by the runtime",int(change.referenceSpaceType));
            if(change.referenceSpaceType==XR_REFERENCE_SPACE_TYPE_LOCAL) {
                recenter_pending_=true;recenter_time_=change.changeTime;
            }
        } else if(event.type==XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) RequestQuit("VR runtime lost");
        if(quit_requested_) return false;
        event={XR_TYPE_EVENT_DATA_BUFFER};
    }
    if(polled!=XR_EVENT_UNAVAILABLE && !Check(polled,"poll events")) {
        RequestQuit("could not poll VR events");return false;
    }
    // WiVRn keeps the game running when the headset closes its app, and the game is told only that it is no longer
    // shown, as when the headset is taken off. Ten minutes without being shown ends it.
    if(!shown_ && std::chrono::steady_clock::now()-hidden_since_>std::chrono::minutes(10)) {
        RequestQuit("not shown in the headset for 10 minutes");return false;
    }
    if(!running_) return false;
    XrFrameWaitInfo wait{XR_TYPE_FRAME_WAIT_INFO};
    if(!Check(xrWaitFrame(session_,&wait,&frame_),"wait frame")) {RequestQuit("could not wait for VR frame");return false;}
    XrFrameBeginInfo begin{XR_TYPE_FRAME_BEGIN_INFO};
    if(!Check(xrBeginFrame(session_,&begin),"begin frame")) {RequestQuit("could not begin VR frame");return false;}
    frame_open_=true; copied_=false;
    if(recenter_pending_ && frame_.predictedDisplayTime>=recenter_time_) {recenter_pending_=false;recenters_++;}
    XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO}; locate.viewConfigurationType=XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locate.displayTime=frame_.predictedDisplayTime; locate.space=local_;
    XrViewState state{XR_TYPE_VIEW_STATE}; uint32_t count=0;
    bool located=Check(xrLocateViews(session_,&locate,&state,2,&count,views_.data()),"locate eyes");
    const auto valid=XR_VIEW_STATE_POSITION_VALID_BIT|XR_VIEW_STATE_ORIENTATION_VALID_BIT;
    static bool screen_only=[] {auto* v=std::getenv("BLACK_VR_IMMERSIVE");return v && std::string(v)=="0";}();
    auto scene=ReadScene();
    immersive_=!screen_only && scene.gameplay && scene.game_head.valid && located && count==2 && (state.viewStateFlags&valid)==valid;
    PollInput();
    PlaceScreen(ReadTracking());
    if(!frame_.shouldRender) return true;
    if(immersive_) {
        for(auto& eye:eyes_) {eye.copied=false;eye.acquired=Acquire(eye.handle,eye.index);}
    } else image_acquired_=Acquire(screen_,acquired_);
    return true;
}
void OpenXR::PlaceScreen(const Tracking& tracking) {
    bool held=tracking.hands[0].secondary && tracking.hands[0].squeeze>0.8f;
    if((was_immersive_ && !immersive_) || recenters_!=screen_recenters_ || (!immersive_ && held && !screen_held_))
        screen_placed_=false;
    screen_recenters_=recenters_;screen_held_=held;was_immersive_=immersive_;
    if(screen_placed_ || !tracking.head.valid) return;
    screen_pose_=ScreenPose(tracking.head,kScreenDistance);screen_placed_=true;
    LOGR("VR: screen placed at yaw %.0f degrees",Yaw(screen_pose_.rotation)*57.29578f);
}
bool OpenXR::Acquire(XrSwapchain swapchain,uint32_t& index) {
    XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if(!Check(xrAcquireSwapchainImage(swapchain,&acquire,&index),"acquire image")) return false;
    XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};wait.timeout=XR_INFINITE_DURATION;
    if(!Check(xrWaitSwapchainImage(swapchain,&wait),"wait image")) {
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        xrReleaseSwapchainImage(swapchain,&release);
        return false;
    }
    return true;
}
namespace {
VkFormat SrgbOf(VkFormat format) {
    switch(format) {
        case VK_FORMAT_B8G8R8A8_UNORM: return VK_FORMAT_B8G8R8A8_SRGB;
        case VK_FORMAT_R8G8B8A8_UNORM: return VK_FORMAT_R8G8B8A8_SRGB;
        default: return VK_FORMAT_UNDEFINED;
    }
}
} // namespace
void OpenXR::DestroyStaging(Staging& staging) {
    if(staging.image) vkDestroyImage(device_,staging.image,nullptr);
    if(staging.memory) vkFreeMemory(device_,staging.memory,nullptr);
    staging={};
}
bool OpenXR::EnsureStaging(Staging& staging,VkFormat format,uint32_t width,uint32_t height) {
    if(staging.image && staging.format==format && staging.width>=width && staging.height>=height) return true;
    if(staging.image) { vkDeviceWaitIdle(device_); width=std::max(width,staging.width); height=std::max(height,staging.height); }
    DestroyStaging(staging);
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType=VK_IMAGE_TYPE_2D; info.format=format; info.extent={width,height,1};
    info.mipLevels=1; info.arrayLayers=1; info.samples=VK_SAMPLE_COUNT_1_BIT; info.tiling=VK_IMAGE_TILING_OPTIMAL;
    info.usage=VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.sharingMode=VK_SHARING_MODE_EXCLUSIVE; info.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    if(vkCreateImage(device_,&info,nullptr,&staging.image)!=VK_SUCCESS) { staging={}; return false; }
    VkMemoryRequirements need; vkGetImageMemoryRequirements(device_,staging.image,&need);
    VkPhysicalDeviceMemoryProperties memory; vkGetPhysicalDeviceMemoryProperties(physical_,&memory);
    uint32_t type=memory.memoryTypeCount;
    for(uint32_t i=0;i<memory.memoryTypeCount && type==memory.memoryTypeCount;i++)
        if(need.memoryTypeBits>>i&1 && memory.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) type=i;
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; allocate.allocationSize=need.size;
    allocate.memoryTypeIndex=type;
    if(type==memory.memoryTypeCount || vkAllocateMemory(device_,&allocate,nullptr,&staging.memory)!=VK_SUCCESS ||
       vkBindImageMemory(device_,staging.image,staging.memory,0)!=VK_SUCCESS) { DestroyStaging(staging); return false; }
    staging.format=format; staging.width=width; staging.height=height;
    return true;
}
void OpenXR::Blit(VkCommandBuffer command,Staging& staging,VkImage source,VkFormat format,uint32_t layer,
                  uint32_t width,uint32_t height,VkImage image,uint32_t destination_width,uint32_t destination_height) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=image; barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    const VkFormat srgb=SrgbOf(format);
    // When dimensions and channel layout match, copy raw gamma-encoded bytes straight into the swapchain (no staging
    // copy or blit). Otherwise fall back to staging + blit for scaling or BGRA/RGBA swizzling.
    bool direct=width==destination_width && height==destination_height &&
                (srgb_ ? srgb==swapchain_format_ : format==swapchain_format_);
    if(direct) {
        VkImageCopy copy{}; copy.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,layer,1};
        copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.extent={width,height,1};
        vkCmdCopyImage(command,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    } else {
        VkImage from=source; uint32_t from_layer=layer;
        if(srgb_ && srgb && EnsureStaging(staging,srgb,width,height)) {
            // after the last frame's blit has read it
            VkImageMemoryBarrier stage=barrier; stage.image=staging.image;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&stage);
            VkImageCopy copy{}; copy.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,layer,1};
            copy.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1}; copy.extent={width,height,1};
            vkCmdCopyImage(command,source,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,staging.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
            stage.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL; stage.newLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            stage.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; stage.dstAccessMask=VK_ACCESS_TRANSFER_READ_BIT;
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&stage);
            from=staging.image; from_layer=0;
        } else if(srgb_) {
            static bool logged=false;
            if(!logged) LOGR("VR: no sRGB staging for source format %d; colours will look washed out",int(format));
            logged=true;
        }
        VkImageBlit blit{}; blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,from_layer,1}; blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        blit.srcOffsets[1]={int32_t(width),int32_t(height),1};
        blit.dstOffsets[1]={int32_t(destination_width),int32_t(destination_height),1};
        vkCmdBlitImage(command,from,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
    }
    barrier.oldLayout=barrier.newLayout; barrier.newLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT; barrier.dstAccessMask=VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,0,0,nullptr,0,nullptr,1,&barrier);
}
void OpenXR::CopyScreen(VkCommandBuffer command,VkImage source,VkFormat format,uint32_t width,uint32_t height) {
    if(!frame_open_ || !image_acquired_ || !width || !height) return;
    Blit(command,screen_staging_,source,format,0,width,height,images_[acquired_].image,width_,height_);copied_=true;
}
void OpenXR::CopyEye(int eye,VkCommandBuffer command,VkImage source,VkFormat format,uint32_t layer,uint32_t width,
                     uint32_t height) {
    auto& target=eyes_[eye];
    if(!frame_open_ || !target.acquired || !width || !height) return;
    Blit(command,target.staging,source,format,layer,width,height,target.images[target.index].image,target.width,
         target.height);
    target.copied=true;
}
OpenXR::SwapchainImage OpenXR::AcquireEyeTarget(int eye) const {
    const auto& target=eyes_[eye];
    if(!frame_open_ || !target.acquired || target.index>=target.views.size()) return {};
    return {target.images[target.index].image,target.views[target.index],swapchain_format_,target.width,target.height,srgb_};
}
void OpenXR::MarkEyeCopied(int eye) {
    if(frame_open_ && eyes_[eye].acquired) eyes_[eye].copied=true;
}
void OpenXR::EndFrame() {
    if(!frame_open_ || quit_requested_) return;
    if(image_acquired_) {
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        Check(xrReleaseSwapchainImage(screen_,&release),"release image"); image_acquired_=false;
    }
    for(auto& eye:eyes_) if(eye.acquired) {
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        Check(xrReleaseSwapchainImage(eye.handle,&release),"release eye");eye.acquired=false;
    }
    std::array<XrCompositionLayerProjectionView,2> projected{{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                           {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
    for(int i=0;i<2;i++) {
        projected[i].pose=views_[i].pose;projected[i].fov=views_[i].fov;
        projected[i].subImage.swapchain=eyes_[i].handle;
        projected[i].subImage.imageRect.extent={int32_t(eyes_[i].width),int32_t(eyes_[i].height)};
    }
    XrCompositionLayerProjection projection{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    projection.space=local_;projection.viewCount=2;projection.views=projected.data();
    XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
    quad.eyeVisibility=XR_EYE_VISIBILITY_BOTH; quad.pose.orientation.w=1;
    // Until the head has been seen once the screen goes in front of the eyes, wherever they look.
    if(screen_placed_) {
        const auto& r=screen_pose_.rotation;const auto& p=screen_pose_.position;
        quad.space=local_;quad.pose={{r.x,r.y,r.z,r.w},{p.x,p.y,p.z}};
    } else {quad.space=view_;quad.pose.position.z=-kScreenDistance;}
    quad.size={3.2f,1.8f}; quad.subImage.swapchain=screen_;
    quad.subImage.imageRect.extent={int32_t(width_),int32_t(height_)};
    const auto* layer=immersive_ ? reinterpret_cast<const XrCompositionLayerBaseHeader*>(&projection)
                                : reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
    XrFrameEndInfo end{XR_TYPE_FRAME_END_INFO}; end.displayTime=frame_.predictedDisplayTime;
    end.environmentBlendMode=XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    bool complete=frame_.shouldRender && (immersive_ ? eyes_[0].copied && eyes_[1].copied : copied_);
    end.layerCount=complete ? 1 : 0; end.layers=complete ? &layer : nullptr;
    Check(xrEndFrame(session_,&end),"end frame"); frame_open_=false;
}
OpenXR::~OpenXR() {
    ClearTracking();
    if(device_) vkDeviceWaitIdle(device_);
    if(frame_open_) EndFrame();
    if(device_) {
        DestroyStaging(screen_staging_);
        for(auto& eye:eyes_) {
            DestroyStaging(eye.staging);
            for(VkImageView v:eye.views) if(v) vkDestroyImageView(device_,v,nullptr);
            eye.views.clear();
        }
    }
    if(screen_) xrDestroySwapchain(screen_);
    for(auto& eye:eyes_) if(eye.handle) xrDestroySwapchain(eye.handle);
    for(auto space:grip_spaces_) if(space) xrDestroySpace(space);
    for(auto space:aim_spaces_) if(space) xrDestroySpace(space);
    if(body_tracker_) destroy_body_tracker_(body_tracker_);
    if(local_) xrDestroySpace(local_); if(view_) xrDestroySpace(view_); if(stage_) xrDestroySpace(stage_);
    if(running_ && session_) { xrEndSession(session_); running_=false; }
    if(session_) xrDestroySession(session_);
    if(actions_) xrDestroyActionSet(actions_);
    if(instance_) xrDestroyInstance(instance_);
}
} // namespace vr
