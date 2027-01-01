#pragma once
// Fullscreen post-processing pass for SceneRenderer's offscreen targets:
// desaturation, color grading, vignette, animated film grain, chromatic
// aberration, and VHS/CRT scanlines.
//
// After the scene render pass (and optional BloomPass), Record():
//   1. copies target (RGBA8, SHADER_READ_ONLY) -> per-target scratch image;
//   2. draws one fullscreen triangle sampling scratch -> target with
//      post_process.frag, leaving target back in SHADER_READ_ONLY.
// When `!settings.Active()`, Record() is a complete no-op (no copy, no pass,
// no scratch allocation).
//
// One scratch image + framebuffer per target view, created on first active use
// and freed with Release(view) before that view is destroyed (resize/shutdown).

#include "PostProcessSettings.hpp"
#include <functional>
#include <string>
#include <unordered_map>
#include <vulkan/vulkan.h>

namespace ilmeee {

class PostProcessPass {
public:
  using ShaderLoader = std::function<VkShaderModule(const std::string &)>;
  using MemoryTypeFinder =
      std::function<uint32_t(uint32_t typeBits, VkMemoryPropertyFlags)>;

  bool Init(VkDevice device, VkFormat targetFormat, const ShaderLoader &load,
            const MemoryTypeFinder &memoryType, std::string *error = nullptr);
  void Destroy();
  bool Ready() const { return ready_; }

  // Records the copy + fullscreen shader for `targetImage`/`targetView`
  // (w x h, format given to Init) into `cmd`, outside any render pass.
  // No-op when not ready or `!settings.Active()`.
  void Record(VkCommandBuffer cmd, VkImage targetImage, VkImageView targetView,
              int w, int h, const PostProcessSettings &settings,
              float timeSeconds);
  // Frees resources associated with `targetView`. Call (device idle) before
  // destroying that view.
  void Release(VkImageView targetView);

private:
  struct Target {
    int w = 0, h = 0;
    VkImage scratchImage = VK_NULL_HANDLE;
    VkDeviceMemory scratchMemory = VK_NULL_HANDLE;
    VkImageView scratchView = VK_NULL_HANDLE;
    VkDescriptorSet scratchSet = VK_NULL_HANDLE;
    VkFramebuffer targetFb = VK_NULL_HANDLE;
  };
  bool CreateTarget(Target &dst, VkImageView targetView, int w, int h);
  void DestroyTarget(Target &dst);

  VkDevice device_ = VK_NULL_HANDLE;
  VkFormat targetFormat_ = VK_FORMAT_R8G8B8A8_UNORM;
  MemoryTypeFinder memoryType_;
  bool ready_ = false;
  VkSampler sampler_ = VK_NULL_HANDLE;
  VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
  VkDescriptorPool pool_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  VkRenderPass renderPass_ = VK_NULL_HANDLE;
  VkShaderModule vert_ = VK_NULL_HANDLE;
  VkShaderModule frag_ = VK_NULL_HANDLE;
  VkPipeline pipeline_ = VK_NULL_HANDLE;
  std::unordered_map<VkImageView, Target> targets_;
};

} // namespace ilmeee
