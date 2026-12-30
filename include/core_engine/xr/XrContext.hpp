#pragma once
#include "../../vulkan/VulkanProvider.hpp"

// Urutan wajib: define -> vulkan.h -> openxr.h -> openxr_platform.h
#ifndef XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_VULKAN
#endif
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <array>
#include <glm/glm.hpp>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace ilmeee::XR {

struct XrEye {
  glm::mat4 pose{1.0f};           // mata -> ruang LOCAL
  XrFovf fov{};
  VkImage image = VK_NULL_HANDLE; // valid antara AcquireEye dan ReleaseEye
  uint32_t width = 0, height = 0;
};

// Controllers this frame. Sticks: x = right, y = up/forward, -1..1.
struct XrInput {
  bool active = false; // false: no controller, or another app has the input
  glm::vec2 move{0.0f}, turn{0.0f};
  bool jump = false, interact = false;
  bool menu = false; // true only on the frame it is pressed
};

class XrContext final : public vkhandler::IVulkanProvider {
public:
  static constexpr uint32_t kEyes = 2;
  XrContext() = default;
  ~XrContext() override { Destroy(); }
  XrContext(const XrContext &) = delete;
  XrContext &operator=(const XrContext &) = delete;

  // 1. Sebelum Vulkan. False = tidak ada runtime, main mode biasa.
  bool Init(const std::string &appName);

  // 2. Dipanggil VulkanBase.
  VkResult CreateInstance(const VkInstanceCreateInfo &, VkInstance &) override;
  VkPhysicalDevice PickPhysicalDevice(VkInstance) override;
  VkResult CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo &,
                        VkDevice &) override;

  // 3. Setelah VkDevice ada.
  bool CreateSession(VkInstance, VkPhysicalDevice, VkDevice,
                     uint32_t queueFamily, uint32_t queueIndex = 0);

  // 4. Tiap frame.
  void PollEvents();
  bool ExitRequested() const { return exit_; }
  bool HasSession() const { return session_ != XR_NULL_HANDLE; }
  // Setelah PollEvents.
  XrInput ReadInput();
  bool BeginFrame(); // True = WAJIB dipasangkan EndFrame
  bool ShouldRender() const { return frame_.shouldRender && viewsValid_; }
  bool AcquireEye(uint32_t eye);
  // drawn = false: gambar mata ini gagal, frame dikirim tanpa layer.
  void ReleaseEye(uint32_t eye, bool drawn = true);
  const XrEye &Eye(uint32_t eye) const { return eyes_[eye]; }
  void EndFrame();

  // 5. DestroySession sebelum vkDestroyDevice, Destroy paling akhir.
  void DestroySession();
  void Destroy();

  static glm::mat4 PoseToMatrix(const XrPosef &);
  static glm::mat4 Projection(const XrFovf &, float nearP, float farP);
  const std::string &Error() const { return error_; }

private:
  struct Swapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    std::vector<XrSwapchainImageVulkan2KHR> images;
  };
  bool Check(XrResult, const char *what);
  bool CreateSwapchains();
  bool CreateActions();
  void SuggestBindings(const char *profile,
                       std::initializer_list<std::pair<XrAction, const char *>>);
  bool LocateViews();
  template <typename Fn> bool Load(const char *name, Fn &fn) {
    return Check(xrGetInstanceProcAddr(instance_, name,
                     reinterpret_cast<PFN_xrVoidFunction *>(&fn)), name);
  }

  XrInstance instance_ = XR_NULL_HANDLE;
  XrSystemId system_ = XR_NULL_SYSTEM_ID;
  XrSession session_ = XR_NULL_HANDLE;
  XrSpace space_ = XR_NULL_HANDLE;
  XrSessionState state_ = XR_SESSION_STATE_UNKNOWN;
  XrFrameState frame_{XR_TYPE_FRAME_STATE};
  std::array<Swapchain, kEyes> swapchains_{};
  std::array<XrEye, kEyes> eyes_{};
  std::array<XrView, kEyes> views_{};
  bool running_ = false, exit_ = false, viewsValid_ = false;
  uint32_t releasedEyes_ = 0; // kirim layer hanya kalau nilainya 3
  std::string error_;

  XrActionSet actionSet_ = XR_NULL_HANDLE;
  XrAction moveAction_ = XR_NULL_HANDLE, turnAction_ = XR_NULL_HANDLE,
           jumpAction_ = XR_NULL_HANDLE, interactAction_ = XR_NULL_HANDLE,
           menuAction_ = XR_NULL_HANDLE;

  PFN_xrGetVulkanGraphicsRequirements2KHR getRequirements_ = nullptr;
  PFN_xrCreateVulkanInstanceKHR createVkInstance_ = nullptr;
  PFN_xrGetVulkanGraphicsDevice2KHR getVkDevice_ = nullptr;
  PFN_xrCreateVulkanDeviceKHR createVkDevice_ = nullptr;
};

} // namespace ilmeee::XR
