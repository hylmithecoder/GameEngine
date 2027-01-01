#pragma once

#include "../core_engine/Debugger.hpp"
#include "VkInitializer.hpp"
#include "VkTools.hpp"
#include "VulkanProvider.hpp"
#include <SDL3/SDL.h>
#include <atomic>
#include <SDL3/SDL_vulkan.h>
#include <imgui.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_vulkan.h>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <vulkan/vulkan.h>

namespace vkhandler {

/**
 * @brief Core Vulkan handles and context information.
 * Decoupled from the window for future-proofing and multi-window support.
 */
struct VulkanContext {
  VkInstance instance = VK_NULL_HANDLE;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue graphicsQueue = VK_NULL_HANDLE;
  VkQueue presentQueue = VK_NULL_HANDLE;
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  uint32_t graphicsQueueFamily = 0;
  uint32_t presentQueueFamily = 0;
  bool fillModeNonSolid = false; // enabled on the device (wireframe view)
};

/**
 * @brief Base class for a Vulkan-powered application or window.
 * Handles the boilerplate of initialization, swapchain management, and ImGui
 * setup. Android future-proofed by using SDL3 and abstraction of surface
 * creation.
 */
class VulkanBase {
public:
  VulkanBase();
  virtual ~VulkanBase();

  // Core Lifecycle
  bool Init(const std::string &title, int width, int height);
  // Returns when the program should end. Throws when rendering cannot go on
  // (after OnFatalError); the caller reports it and calls Cleanup().
  void Run();
  // Ends Run() after the current frame. Safe to call from a signal handler.
  static void RequestQuit() { quitRequested = true; }
  void Cleanup();

  // Call before Init(). VR: the OpenXR runtime creates the Vulkan instance and
  // device and says which GPU to use. Not owned; must outlive this object.
  void SetVulkanProvider(IVulkanProvider *provider) { vkProvider = provider; }

  // Getters
  SDL_Window *GetWindow() const { return window; }
  const VulkanContext &GetContext() const { return ctx; }

protected:
  // Hooks for implementation classes
  virtual void OnInit() {}
  virtual void OnUpdate(float deltaTime) {}
  virtual void OnRender(VkCommandBuffer cmd) {}
  virtual void OnCleanup() {}
  // Run() is about to give up because of `reason`: last chance to save work.
  // Must not use the GPU.
  virtual void OnFatalError(const std::string &reason) {}
  virtual void OnResize(int width, int height) {}
  // Every SDL event, after ImGui has seen it (e.g. multi-touch fingers).
  virtual void OnEvent(const SDL_Event &event) {}

  // Utility methods
  VkCommandBuffer BeginSingleTimeCommands();
  void EndSingleTimeCommands(VkCommandBuffer commandBuffer);
  uint32_t FindMemoryType(uint32_t typeFilter,
                          VkMemoryPropertyFlags properties);

  // Pipeline helper
  struct PipelineConfig {
    std::string vertShader;
    std::string fragShader;
    VkVertexInputBindingDescription bindingDescription;
    std::vector<VkVertexInputAttributeDescription> attributeDescriptions;
    VkPrimitiveTopology topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPolygonMode polygonMode = VK_POLYGON_MODE_FILL;
    VkCullModeFlags cullMode = VK_CULL_MODE_BACK_BIT;
    VkFrontFace frontFace = VK_FRONT_FACE_CLOCKWISE;
  };

  VkPipeline CreateGraphicsPipeline(const PipelineConfig &config,
                                    VkPipelineLayout layout);

  // Common Vulkan members
  SDL_Window *window = nullptr;
  VulkanContext ctx;
  IVulkanProvider *vkProvider = nullptr;

  // Swapchain resources
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  VkSwapchainKHR swapChain = VK_NULL_HANDLE;
  std::vector<VkImage> swapChainImages;
  std::vector<VkImageView> swapChainImageViews;
  VkFormat swapChainImageFormat;
  VkExtent2D swapChainExtent{};
  // There is no swapchain that fits the window (yet): nothing is drawn, and
  // DrawFrame tries again. Happens while the surface has no size, and when the
  // driver refuses to make one.
  bool swapChainStale = false;
  bool surfaceLost = false;
  Uint64 swapChainRetryAt = 0;     // SDL_GetTicks
  Uint64 swapChainFailingSince = 0; // 0: the last try was not a failure
  static constexpr Uint64 kSwapChainRetryMs = 250;
  static constexpr Uint64 kSwapChainGiveUpMs = 10000;

  // Rendering resources
  VkRenderPass renderPass = VK_NULL_HANDLE;
  std::vector<VkFramebuffer> framebuffers;

  // Synchronization
  std::vector<VkSemaphore> imageAvailableSemaphores;
  std::vector<VkSemaphore> renderFinishedSemaphores;
  std::vector<VkFence> inFlightFences;
  // Command buffer recorded for each frame in flight; freed when that
  // frame's fence is next waited on.
  std::vector<VkCommandBuffer> frameCommandBuffers;
  // Fence of the frame last rendering into each swapchain image.
  std::vector<VkFence> imagesInFlight;
  // "Rendering done, present now" semaphore per swapchain image: one per
  // frame in flight could be re-signalled while the presentation engine
  // still holds it.
  std::vector<VkSemaphore> presentSemaphores;
  void EnsurePresentSemaphores();
  uint32_t currentFrame = 0;
  const int MAX_FRAMES_IN_FLIGHT = 2;
  // true: wait for the GPU at the end of every frame (simple and safe when
  // resources are created/destroyed mid-frame — the editor). false: up to
  // MAX_FRAMES_IN_FLIGHT frames overlap CPU and GPU work (the game player).
  bool waitIdleEachFrame = true;

  bool isRunning = false;
  bool framebufferResized = false;
  // Android: the app is in the background and its surface is gone.
  bool suspended = false;
  int windowWidth = 0, windowHeight = 0;

private:
  // Initialization steps
  bool CreateInstance();
  bool SelectPhysicalDevice();
  bool CreateLogicalDevice();
  // `old` is retired by this call, whether or not it succeeds.
  VkResult CreateSwapChain(VkSwapchainKHR old = VK_NULL_HANDLE);
  bool CreateImageViews();
  bool CreateRenderPass();
  bool CreateFramebuffers();
  bool CreateCommandPool();
  bool CreateDescriptorPool();
  bool CreateSyncPrimitives();
  bool InitImGui();

  // Swapchain maintenance
  void RecreateSwapChain();
  // False while there is nothing to draw into.
  bool EnsureSwapChain();
  void SwapChainFailed(VkResult result);
  // New VkSurfaceKHR + swapchain (Android destroys the window surface when
  // the app goes to the background).
  void RecreateSurface();
  void CleanupSwapChain();
  void DestroySwapChainViews();

  // Frame execution
  void DrawFrame();
  inline static std::atomic<bool> quitRequested{false};
};

} // namespace vkhandler
