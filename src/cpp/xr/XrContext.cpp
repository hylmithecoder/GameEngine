#include "../../../include/core_engine/xr/XrContext.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <utility>

namespace ilmeee::XR{
    bool XrContext::Check(XrResult r, const char *what) {
      if (XR_SUCCEEDED(r)) return true;
      char name[XR_MAX_RESULT_STRING_SIZE] = "?";
      if (instance_ != XR_NULL_HANDLE) xrResultToString(instance_, r, name);
      error_ = std::string(what) + ": " + name + " (" + std::to_string(r) + ")";
      // Runtime mati (mis. simulator ditutup): sesi ini tidak bisa lanjut.
      if (r == XR_ERROR_INSTANCE_LOST || r == XR_ERROR_SESSION_LOST ||
          (session_ != XR_NULL_HANDLE && r == XR_ERROR_RUNTIME_FAILURE)) {
        exit_ = true;
        running_ = false;
      }
      return false;
    }

    bool XrContext::Init(const std::string &appName) {
      uint32_t n = 0;
      if (!Check(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr),
                 "xrEnumerateInstanceExtensionProperties"))
        return false;
      std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
      xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
      bool hasVulkan = false;
      for (const auto &p : props)
        hasVulkan |= !std::strcmp(p.extensionName, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
      if (!hasVulkan) {
        error_ = "runtime has no XR_KHR_vulkan_enable2";
        return false;
      }
      const char *exts[] = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
      XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
      std::strncpy(ci.applicationInfo.applicationName, appName.c_str(),
                   XR_MAX_APPLICATION_NAME_SIZE - 1);
      std::strncpy(ci.applicationInfo.engineName, "IlmeeeEngine",
                   XR_MAX_ENGINE_NAME_SIZE - 1);
      ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
      ci.enabledExtensionCount = 1;
      ci.enabledExtensionNames = exts;
      if (!Check(xrCreateInstance(&ci, &instance_), "xrCreateInstance")) return false;
      XrSystemGetInfo si{XR_TYPE_SYSTEM_GET_INFO};
      si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
      if (!Check(xrGetSystem(instance_, &si, &system_), "xrGetSystem") ||
          !Load("xrGetVulkanGraphicsRequirements2KHR", getRequirements_) ||
          !Load("xrCreateVulkanInstanceKHR", createVkInstance_) ||
          !Load("xrGetVulkanGraphicsDevice2KHR", getVkDevice_) ||
          !Load("xrCreateVulkanDeviceKHR", createVkDevice_)) {
        Destroy();
        return false;
      }
      return true;
    }

    VkResult XrContext::CreateInstance(const VkInstanceCreateInfo &info, VkInstance &out) {
      XrGraphicsRequirementsVulkan2KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
      if (!Check(getRequirements_(instance_, system_, &req), "graphics requirements"))
        return VK_ERROR_INITIALIZATION_FAILED;
      XrVulkanInstanceCreateInfoKHR ci{XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
      ci.systemId = system_;
      ci.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
      ci.vulkanCreateInfo = &info;
      VkResult vk = VK_SUCCESS;
      if (!Check(createVkInstance_(instance_, &ci, &out, &vk), "xrCreateVulkanInstanceKHR"))
        return vk != VK_SUCCESS ? vk : VK_ERROR_INITIALIZATION_FAILED;
      return vk;
    }

    VkPhysicalDevice XrContext::PickPhysicalDevice(VkInstance vki) {
      XrVulkanGraphicsDeviceGetInfoKHR gi{XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
      gi.systemId = system_;
      gi.vulkanInstance = vki;
      VkPhysicalDevice gpu = VK_NULL_HANDLE;
      Check(getVkDevice_(instance_, &gi, &gpu), "xrGetVulkanGraphicsDevice2KHR");
      return gpu;
    }

    VkResult XrContext::CreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo &info,
                                     VkDevice &out) {
      XrVulkanDeviceCreateInfoKHR ci{XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
      ci.systemId = system_;
      ci.pfnGetInstanceProcAddr = vkGetInstanceProcAddr;
      ci.vulkanPhysicalDevice = gpu;
      ci.vulkanCreateInfo = &info;
      VkResult vk = VK_SUCCESS;
      if (!Check(createVkDevice_(instance_, &ci, &out, &vk), "xrCreateVulkanDeviceKHR"))
        return vk != VK_SUCCESS ? vk : VK_ERROR_INITIALIZATION_FAILED;
      return vk;
    }

    bool XrContext::CreateSession(VkInstance vki, VkPhysicalDevice gpu, VkDevice dev,
                                  uint32_t family, uint32_t index) {
      XrGraphicsBindingVulkan2KHR b{XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
      b.instance = vki; b.physicalDevice = gpu; b.device = dev;
      b.queueFamilyIndex = family; b.queueIndex = index;
      XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO};
      ci.next = &b;
      ci.systemId = system_;
      if (!Check(xrCreateSession(instance_, &ci, &session_), "xrCreateSession")) return false;
      XrReferenceSpaceCreateInfo rs{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
      rs.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
      rs.poseInReferenceSpace.orientation.w = 1.0f;
      if (!Check(xrCreateReferenceSpace(session_, &rs, &space_), "xrCreateReferenceSpace") ||
          !CreateSwapchains() || !CreateActions()) {
        DestroySession();
        return false;
      }
      return true;
    }

    bool XrContext::CreateSwapchains() {
      uint32_t n = 0;
      if (!Check(xrEnumerateSwapchainFormats(session_, 0, &n, nullptr), "formats")) return false;
      std::vector<int64_t> formats(n);
      xrEnumerateSwapchainFormats(session_, n, &n, formats.data());
      bool ok = false;
      for (int64_t f : formats) ok |= f == VK_FORMAT_R8G8B8A8_SRGB;
      if (!ok) { error_ = "runtime has no R8G8B8A8_SRGB swapchain"; return false; }
      std::array<XrViewConfigurationView, kEyes> vc;
      vc.fill({XR_TYPE_VIEW_CONFIGURATION_VIEW});
      if (!Check(xrEnumerateViewConfigurationViews(instance_, system_,
              XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, kEyes, &n, vc.data()), "views"))
        return false;
      for (uint32_t i = 0; i < kEyes; ++i) {
        XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                        XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        ci.format = VK_FORMAT_R8G8B8A8_SRGB;
        ci.sampleCount = 1;
        ci.width = eyes_[i].width = vc[i].recommendedImageRectWidth;
        ci.height = eyes_[i].height = vc[i].recommendedImageRectHeight;
        ci.faceCount = ci.arraySize = ci.mipCount = 1;
        Swapchain &s = swapchains_[i];
        if (!Check(xrCreateSwapchain(session_, &ci, &s.handle), "xrCreateSwapchain")) return false;
        xrEnumerateSwapchainImages(s.handle, 0, &n, nullptr);
        s.images.assign(n, {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        if (!Check(xrEnumerateSwapchainImages(s.handle, n, &n,
                reinterpret_cast<XrSwapchainImageBaseHeader *>(s.images.data())), "images"))
          return false;
      }
      return true;
    }

    void XrContext::SuggestBindings(
        const char *profile,
        std::initializer_list<std::pair<XrAction, const char *>> list) {
      std::vector<XrActionSuggestedBinding> bindings;
      for (const auto &[action, path] : list) {
        XrPath p = XR_NULL_PATH;
        if (Check(xrStringToPath(instance_, path, &p), path))
          bindings.push_back({action, p});
      }
      XrInteractionProfileSuggestedBinding s{
          XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
      if (!Check(xrStringToPath(instance_, profile, &s.interactionProfile), profile)) return;
      s.countSuggestedBindings = (uint32_t)bindings.size();
      s.suggestedBindings = bindings.data();
      // Runtime boleh tidak kenal suatu controller; yang lain tetap jalan.
      Check(xrSuggestInteractionProfileBindings(instance_, &s), profile);
    }

    bool XrContext::CreateActions() {
      XrActionSetCreateInfo si{XR_TYPE_ACTION_SET_CREATE_INFO};
      std::strcpy(si.actionSetName, "gameplay");
      std::strcpy(si.localizedActionSetName, "Gameplay");
      if (!Check(xrCreateActionSet(instance_, &si, &actionSet_), "xrCreateActionSet")) return false;
      const auto make = [&](XrAction &out, XrActionType type, const char *name, const char *label) {
        XrActionCreateInfo ci{XR_TYPE_ACTION_CREATE_INFO};
        ci.actionType = type;
        std::strcpy(ci.actionName, name);
        std::strcpy(ci.localizedActionName, label);
        return Check(xrCreateAction(actionSet_, &ci, &out), name);
      };
      if (!make(moveAction_, XR_ACTION_TYPE_VECTOR2F_INPUT, "move", "Move") ||
          !make(turnAction_, XR_ACTION_TYPE_VECTOR2F_INPUT, "turn", "Turn") ||
          !make(jumpAction_, XR_ACTION_TYPE_BOOLEAN_INPUT, "jump", "Jump") ||
          !make(interactAction_, XR_ACTION_TYPE_BOOLEAN_INPUT, "interact", "Interact") ||
          !make(menuAction_, XR_ACTION_TYPE_BOOLEAN_INPUT, "menu", "Pause"))
        return false;

#define L "/user/hand/left/input/"
#define R "/user/hand/right/input/"
      SuggestBindings("/interaction_profiles/khr/simple_controller",
                      {{interactAction_, R "select/click"}, {jumpAction_, L "select/click"},
                       {menuAction_, L "menu/click"}, {menuAction_, R "menu/click"}});
      // Quest 2/3/Pro, Rift, Meta XR Simulator.
      SuggestBindings("/interaction_profiles/oculus/touch_controller",
                      {{moveAction_, L "thumbstick"}, {turnAction_, R "thumbstick"},
                       {jumpAction_, R "a/click"}, {interactAction_, R "trigger/value"},
                       {interactAction_, L "x/click"}, {menuAction_, L "menu/click"}});
      SuggestBindings("/interaction_profiles/valve/index_controller",
                      {{moveAction_, L "thumbstick"}, {turnAction_, R "thumbstick"},
                       {jumpAction_, R "a/click"}, {interactAction_, R "trigger/click"},
                       {interactAction_, L "a/click"}, {menuAction_, L "b/click"}});
      // Juga controller simulasi Monado (keyboard + mouse).
      SuggestBindings("/interaction_profiles/microsoft/motion_controller",
                      {{moveAction_, L "thumbstick"}, {turnAction_, R "thumbstick"},
                       {jumpAction_, R "squeeze/click"}, {interactAction_, R "trigger/value"},
                       {menuAction_, L "menu/click"}, {menuAction_, R "menu/click"}});
#undef L
#undef R
      XrSessionActionSetsAttachInfo ai{XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
      ai.countActionSets = 1;
      ai.actionSets = &actionSet_;
      return Check(xrAttachSessionActionSets(session_, &ai), "xrAttachSessionActionSets");
    }

    XrInput XrContext::ReadInput() {
      XrInput in;
      if (!running_) return in;
      const XrActiveActionSet active{actionSet_, XR_NULL_PATH};
      XrActionsSyncInfo si{XR_TYPE_ACTIONS_SYNC_INFO};
      si.countActiveActionSets = 1;
      si.activeActionSets = &active;
      const XrResult r = xrSyncActions(session_, &si);
      if (!Check(r, "xrSyncActions") || r == XR_SESSION_NOT_FOCUSED) return in;
      const auto stick = [&](XrAction a) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a;
        XrActionStateVector2f s{XR_TYPE_ACTION_STATE_VECTOR2F};
        glm::vec2 v(0.0f);
        if (Check(xrGetActionStateVector2f(session_, &gi, &s), "stick") && s.isActive) {
          in.active = true;
          v = {s.currentState.x, s.currentState.y};
        }
        // Deadzone radial, supaya stick yang aus tidak bikin jalan sendiri.
        const float length = glm::length(v);
        if (length < 0.15f) return glm::vec2(0.0f);
        return v / length * std::min((length - 0.15f) / 0.85f, 1.0f);
      };
      const auto button = [&](XrAction a, bool edge) {
        XrActionStateGetInfo gi{XR_TYPE_ACTION_STATE_GET_INFO};
        gi.action = a;
        XrActionStateBoolean s{XR_TYPE_ACTION_STATE_BOOLEAN};
        if (!Check(xrGetActionStateBoolean(session_, &gi, &s), "button") || !s.isActive)
          return false;
        in.active = true;
        return s.currentState && (!edge || s.changedSinceLastSync);
      };
      in.move = stick(moveAction_);
      in.turn = stick(turnAction_);
      in.jump = button(jumpAction_, false);
      in.interact = button(interactAction_, false);
      in.menu = button(menuAction_, true);
      return in;
    }

    void XrContext::PollEvents() {
      if (instance_ == XR_NULL_HANDLE) return;
      XrEventDataBuffer e{XR_TYPE_EVENT_DATA_BUFFER};
      while (xrPollEvent(instance_, &e) == XR_SUCCESS) {
        if (e.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) exit_ = true;
        if (e.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
          state_ = reinterpret_cast<XrEventDataSessionStateChanged &>(e).state;
          if (state_ == XR_SESSION_STATE_READY) {
            XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
            bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            running_ = Check(xrBeginSession(session_, &bi), "xrBeginSession");
          } else if (state_ == XR_SESSION_STATE_STOPPING) {
            running_ = false;
            xrEndSession(session_);
          } else if (state_ == XR_SESSION_STATE_EXITING ||
                     state_ == XR_SESSION_STATE_LOSS_PENDING) {
            exit_ = true;
          }
        }
        e = {XR_TYPE_EVENT_DATA_BUFFER};
      }
    }

    bool XrContext::LocateViews() {
      views_.fill({XR_TYPE_VIEW});
      XrViewLocateInfo li{XR_TYPE_VIEW_LOCATE_INFO};
      li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
      li.displayTime = frame_.predictedDisplayTime;
      li.space = space_;
      XrViewState vs{XR_TYPE_VIEW_STATE};
      uint32_t n = 0;
      if (!Check(xrLocateViews(session_, &li, &vs, kEyes, &n, views_.data()), "xrLocateViews"))
        return false;
      constexpr XrViewStateFlags need =
          XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
      if ((vs.viewStateFlags & need) != need) return false;
      for (uint32_t i = 0; i < kEyes; ++i) {
        eyes_[i].pose = PoseToMatrix(views_[i].pose);
        eyes_[i].fov = views_[i].fov;
      }
      return true;
    }

    bool XrContext::BeginFrame() {
      if (!running_) return false;
      releasedEyes_ = 0;
      frame_ = {XR_TYPE_FRAME_STATE};
      if (!Check(xrWaitFrame(session_, nullptr, &frame_), "xrWaitFrame") ||
          !Check(xrBeginFrame(session_, nullptr), "xrBeginFrame"))
        return false;
      viewsValid_ = LocateViews();
      return true;
    }

    bool XrContext::AcquireEye(uint32_t i) {
      uint32_t index = 0;
      if (!Check(xrAcquireSwapchainImage(swapchains_[i].handle, nullptr, &index), "acquire"))
        return false;
      XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
      wi.timeout = XR_INFINITE_DURATION;
      if (!Check(xrWaitSwapchainImage(swapchains_[i].handle, &wi), "wait image")) return false;
      eyes_[i].image = swapchains_[i].images[index].image;
      return true;
    }

    void XrContext::ReleaseEye(uint32_t i, bool drawn) {
      if (Check(xrReleaseSwapchainImage(swapchains_[i].handle, nullptr), "release") && drawn)
        releasedEyes_ |= 1u << i;
      eyes_[i].image = VK_NULL_HANDLE;
    }

    void XrContext::EndFrame() {
      std::array<XrCompositionLayerProjectionView, kEyes> pv;
      for (uint32_t i = 0; i < kEyes; ++i) {
        pv[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        pv[i].pose = views_[i].pose;
        pv[i].fov = views_[i].fov;
        std::swap(pv[i].fov.angleUp, pv[i].fov.angleDown);
        pv[i].subImage.swapchain = swapchains_[i].handle;
        pv[i].subImage.imageRect.extent = {(int32_t)eyes_[i].width, (int32_t)eyes_[i].height};
      }
      XrCompositionLayerProjection layer{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
      layer.space = space_;
      layer.viewCount = kEyes;
      layer.views = pv.data();
      const XrCompositionLayerBaseHeader *layers[] = {
          reinterpret_cast<const XrCompositionLayerBaseHeader *>(&layer)};
      XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
      ei.displayTime = frame_.predictedDisplayTime;
      ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
      ei.layerCount = releasedEyes_ == 3u ? 1 : 0;
      ei.layers = layers;
      Check(xrEndFrame(session_, &ei), "xrEndFrame");
    }

    void XrContext::DestroySession() {
      for (auto &s : swapchains_) {
        if (s.handle != XR_NULL_HANDLE) xrDestroySwapchain(s.handle);
        s = {};
      }
      if (space_ != XR_NULL_HANDLE) xrDestroySpace(space_);
      if (session_ != XR_NULL_HANDLE) xrDestroySession(session_);
      if (actionSet_ != XR_NULL_HANDLE) xrDestroyActionSet(actionSet_); // + actions
      actionSet_ = XR_NULL_HANDLE;
      space_ = XR_NULL_HANDLE;
      session_ = XR_NULL_HANDLE;
      running_ = false;
    }

    void XrContext::Destroy() {
      DestroySession();
      if (instance_ != XR_NULL_HANDLE) xrDestroyInstance(instance_);
      instance_ = XR_NULL_HANDLE;
    }

    glm::mat4 XrContext::PoseToMatrix(const XrPosef &p) {
      const glm::quat q(p.orientation.w, p.orientation.x, p.orientation.y, p.orientation.z);
      return glm::translate(glm::mat4(1.0f), {p.position.x, p.position.y, p.position.z}) *
             glm::mat4_cast(q);
    }

    glm::mat4 XrContext::Projection(const XrFovf &f, float n, float fa) {
      return glm::frustumRH_ZO(std::tan(f.angleLeft) * n, std::tan(f.angleRight) * n,
                               std::tan(f.angleDown) * n, std::tan(f.angleUp) * n, n, fa);
    }
}
