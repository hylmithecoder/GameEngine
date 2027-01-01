#include "../../../include/core_engine/PostProcessPass.hpp"
#include <algorithm>
#include <cmath>

namespace ilmeee {

namespace {
constexpr uint32_t kMaxSets = 32; // offscreen, preview, cinematic, spectator, 2x VR
struct PushData {
  float texelTime[4]; // xy = 1/size, z = timeSeconds, w = aspect
  float grade[4];     // saturation, contrast, brightness, temperature
  float tintCa[4];    // tint.rgb, chromaticAberration
  float vignette[4];  // vignetteColor.rgb, vignette
  float fx[4];        // vignetteSmoothness, grain, grainSize, vhs
  float extra[4];     // scanlines, 0, 0, 0
};
static_assert(sizeof(PushData) == 96, "Push constants must stay <= 128 bytes");
} // namespace

bool PostProcessPass::Init(VkDevice device, VkFormat targetFormat,
                           const ShaderLoader &load,
                           const MemoryTypeFinder &memoryType,
                           std::string *error) {
  Destroy();
  device_ = device;
  targetFormat_ = targetFormat;
  memoryType_ = memoryType;
  const auto fail = [&](const std::string &why) {
    if (error)
      *error = why;
    Destroy();
    device_ = device;
    return false;
  };
  if (device == VK_NULL_HANDLE)
    return fail("no Vulkan device");
  try {
    vert_ = load("assets/shaders/vulkan/bloom.vert.spv");
    frag_ = load("assets/shaders/vulkan/post_process.frag.spv");
  } catch (const std::exception &e) {
    return fail(e.what());
  }

  VkSamplerCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  si.magFilter = si.minFilter = VK_FILTER_LINEAR;
  si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  si.addressModeU = si.addressModeV = si.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.maxLod = 0.0f;
  if (vkCreateSampler(device_, &si, nullptr, &sampler_) != VK_SUCCESS)
    return fail("sampler");

  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 0;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  VkDescriptorSetLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  li.bindingCount = 1;
  li.pBindings = &binding;
  if (vkCreateDescriptorSetLayout(device_, &li, nullptr, &setLayout_) !=
      VK_SUCCESS)
    return fail("descriptor set layout");

  VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                            kMaxSets};
  VkDescriptorPoolCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  pi.maxSets = kMaxSets;
  pi.poolSizeCount = 1;
  pi.pPoolSizes = &size;
  if (vkCreateDescriptorPool(device_, &pi, nullptr, &pool_) != VK_SUCCESS)
    return fail("descriptor pool");

  VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(PushData)};
  VkPipelineLayoutCreateInfo pli{};
  pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pli.setLayoutCount = 1;
  pli.pSetLayouts = &setLayout_;
  pli.pushConstantRangeCount = 1;
  pli.pPushConstantRanges = &push;
  if (vkCreatePipelineLayout(device_, &pli, nullptr, &layout_) != VK_SUCCESS)
    return fail("pipeline layout");

  VkAttachmentDescription color{};
  color.format = targetFormat_;
  color.samples = VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  color.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription sub{};
  sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sub.colorAttachmentCount = 1;
  sub.pColorAttachments = &ref;
  VkSubpassDependency deps[2]{};
  // Wait for vkCmdCopyImage reading the target before overwriting it.
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].srcAccessMask = 0;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  // Make the finished frame visible to ImGui sampling, readback, and VR copy.
  deps[1].srcSubpass = 0;
  deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[1].dstStageMask =
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
  deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].dstAccessMask =
      VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;

  VkRenderPassCreateInfo ri{};
  ri.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  ri.attachmentCount = 1;
  ri.pAttachments = &color;
  ri.subpassCount = 1;
  ri.pSubpasses = &sub;
  ri.dependencyCount = 2;
  ri.pDependencies = deps;
  if (vkCreateRenderPass(device_, &ri, nullptr, &renderPass_) != VK_SUCCESS)
    return fail("render pass");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = stages[1].sType =
      VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert_;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag_;
  stages[1].pName = "main";

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  VkPipelineInputAssemblyStateCreateInfo ia{};
  ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo vp{};
  vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  vp.viewportCount = 1;
  vp.scissorCount = 1;
  VkPipelineRasterizationStateCreateInfo rs{};
  rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo ms{};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
  VkPipelineColorBlendAttachmentState blend{};
  blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                         VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &blend;
  const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  ds.dynamicStateCount = 2;
  ds.pDynamicStates = dyn;

  VkGraphicsPipelineCreateInfo gi{};
  gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  gi.stageCount = 2;
  gi.pStages = stages;
  gi.pVertexInputState = &vi;
  gi.pInputAssemblyState = &ia;
  gi.pViewportState = &vp;
  gi.pRasterizationState = &rs;
  gi.pMultisampleState = &ms;
  gi.pColorBlendState = &cb;
  gi.pDynamicState = &ds;
  gi.layout = layout_;
  gi.renderPass = renderPass_;
  if (vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gi, nullptr,
                                &pipeline_) != VK_SUCCESS)
    return fail("pipeline");

  ready_ = true;
  return true;
}

void PostProcessPass::Destroy() {
  if (device_ == VK_NULL_HANDLE)
    return;
  for (auto &[view, target] : targets_)
    DestroyTarget(target);
  targets_.clear();
  if (pipeline_)
    vkDestroyPipeline(device_, pipeline_, nullptr);
  if (renderPass_)
    vkDestroyRenderPass(device_, renderPass_, nullptr);
  if (vert_)
    vkDestroyShaderModule(device_, vert_, nullptr);
  if (frag_)
    vkDestroyShaderModule(device_, frag_, nullptr);
  if (layout_)
    vkDestroyPipelineLayout(device_, layout_, nullptr);
  if (pool_)
    vkDestroyDescriptorPool(device_, pool_, nullptr);
  if (setLayout_)
    vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
  if (sampler_)
    vkDestroySampler(device_, sampler_, nullptr);
  pipeline_ = VK_NULL_HANDLE;
  renderPass_ = VK_NULL_HANDLE;
  vert_ = frag_ = VK_NULL_HANDLE;
  layout_ = VK_NULL_HANDLE;
  pool_ = VK_NULL_HANDLE;
  setLayout_ = VK_NULL_HANDLE;
  sampler_ = VK_NULL_HANDLE;
  ready_ = false;
}

bool PostProcessPass::CreateTarget(Target &dst, VkImageView targetView, int w,
                                   int h) {
  dst.w = w;
  dst.h = h;

  VkImageCreateInfo ii{};
  ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = targetFormat_;
  ii.extent = {(uint32_t)w, (uint32_t)h, 1};
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (vkCreateImage(device_, &ii, nullptr, &dst.scratchImage) != VK_SUCCESS)
    return false;

  VkMemoryRequirements mr;
  vkGetImageMemoryRequirements(device_, dst.scratchImage, &mr);
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = mr.size;
  try {
    ai.memoryTypeIndex =
        memoryType_(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  } catch (...) {
    return false;
  }
  if (vkAllocateMemory(device_, &ai, nullptr, &dst.scratchMemory) != VK_SUCCESS)
    return false;
  vkBindImageMemory(device_, dst.scratchImage, dst.scratchMemory, 0);

  VkImageViewCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vi.image = dst.scratchImage;
  vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vi.format = targetFormat_;
  vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vkCreateImageView(device_, &vi, nullptr, &dst.scratchView) != VK_SUCCESS)
    return false;

  VkDescriptorSetAllocateInfo dsai{};
  dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  dsai.descriptorPool = pool_;
  dsai.descriptorSetCount = 1;
  dsai.pSetLayouts = &setLayout_;
  if (vkAllocateDescriptorSets(device_, &dsai, &dst.scratchSet) != VK_SUCCESS)
    return false;
  VkDescriptorImageInfo image{sampler_, dst.scratchView,
                              VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = dst.scratchSet;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);

  VkFramebufferCreateInfo fi{};
  fi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fi.renderPass = renderPass_;
  fi.attachmentCount = 1;
  fi.pAttachments = &targetView;
  fi.width = (uint32_t)w;
  fi.height = (uint32_t)h;
  fi.layers = 1;
  if (vkCreateFramebuffer(device_, &fi, nullptr, &dst.targetFb) != VK_SUCCESS)
    return false;

  return true;
}

void PostProcessPass::DestroyTarget(Target &dst) {
  if (dst.targetFb)
    vkDestroyFramebuffer(device_, dst.targetFb, nullptr);
  if (dst.scratchSet)
    vkFreeDescriptorSets(device_, pool_, 1, &dst.scratchSet);
  if (dst.scratchView)
    vkDestroyImageView(device_, dst.scratchView, nullptr);
  if (dst.scratchImage)
    vkDestroyImage(device_, dst.scratchImage, nullptr);
  if (dst.scratchMemory)
    vkFreeMemory(device_, dst.scratchMemory, nullptr);
  dst = {};
}

void PostProcessPass::Release(VkImageView targetView) {
  const auto it = targets_.find(targetView);
  if (it == targets_.end())
    return;
  DestroyTarget(it->second);
  targets_.erase(it);
}

void PostProcessPass::Record(VkCommandBuffer cmd, VkImage targetImage,
                             VkImageView targetView, int w, int h,
                             const PostProcessSettings &input,
                             float timeSeconds) {
  if (!ready_ || targetImage == VK_NULL_HANDLE ||
      targetView == VK_NULL_HANDLE || w < 2 || h < 2)
    return;
  PostProcessSettings s = input;
  s.Clamp();
  if (!s.Active())
    return;

  auto it = targets_.find(targetView);
  if (it != targets_.end() && (it->second.w != w || it->second.h != h)) {
    DestroyTarget(it->second);
    targets_.erase(it);
    it = targets_.end();
  }
  if (it == targets_.end()) {
    Target target;
    if (!CreateTarget(target, targetView, w, h)) {
      DestroyTarget(target);
      ready_ = false;
      return;
    }
    it = targets_.emplace(targetView, target).first;
  }
  const Target &dst = it->second;

  // 1. Copy target -> scratch so the shader can sample displaced UVs without
  // a feedback loop.
  VkImageMemoryBarrier preCopy[2]{};
  for (auto &b : preCopy) {
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  }
  preCopy[0].image = targetImage;
  preCopy[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  preCopy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  preCopy[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  preCopy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;

  preCopy[1].image = dst.scratchImage;
  preCopy[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  preCopy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  preCopy[1].srcAccessMask = 0;
  preCopy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;

  vkCmdPipelineBarrier(cmd,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 2, preCopy);

  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = region.srcSubresource;
  region.extent = {(uint32_t)w, (uint32_t)h, 1};
  vkCmdCopyImage(cmd, targetImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 dst.scratchImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                 &region);

  // 2. Make scratch readable in the fragment shader.
  VkImageMemoryBarrier toSample{};
  toSample.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toSample.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSample.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSample.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  toSample.image = dst.scratchImage;
  toSample.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  toSample.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  toSample.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  toSample.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &toSample);

  // 3. Run fullscreen post-process pass back into target.
  const PushData push = {
      {1.0f / (float)w, 1.0f / (float)h,
       std::isfinite(timeSeconds) ? timeSeconds : 0.0f,
       (float)w / (float)h},
      {s.saturation, s.contrast, s.brightness, s.temperature},
      {s.tint.r, s.tint.g, s.tint.b, s.chromaticAberration},
      {s.vignetteColor.r, s.vignetteColor.g, s.vignetteColor.b, s.vignette},
      {s.vignetteSmoothness, s.grain, s.grainSize, s.vhs},
      {s.scanlines, 0.0f, 0.0f, 0.0f},
  };

  VkRenderPassBeginInfo rp{};
  rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rp.renderPass = renderPass_;
  rp.framebuffer = dst.targetFb;
  rp.renderArea.extent = {(uint32_t)w, (uint32_t)h};
  vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);
  VkViewport viewport{0, 0, (float)w, (float)h, 0, 1};
  VkRect2D scissor{{0, 0}, {(uint32_t)w, (uint32_t)h}};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 1,
                          &dst.scratchSet, 0, nullptr);
  vkCmdPushConstants(cmd, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                     sizeof(push), &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
}

} // namespace ilmeee
