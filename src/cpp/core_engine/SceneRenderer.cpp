#include "../../../include/core_engine/SceneRenderer.hpp"
#include "../../../include/core_engine/Debugger.hpp"
#include "../../../include/core_engine/PMXLoader.hpp"
#include "../../../include/core_engine/GltfModel.hpp"
#include "../../../include/core_engine/ModelFormats.hpp"
#include <VkTools.hpp>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include "../../../include/core_engine/TransformMath.hpp"
#include "../../../include/core_engine/Frustum.hpp"
#include <imgui_impl_vulkan.h>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <ufbx.h>
#include <utility>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace Debug;
using namespace std;

SceneRenderer::SceneRenderer(int width, int height)
    : width(width), height(height), cameraZoom(1.0f), gridVisible(true),
      gridSize(50.0f), snapToGrid(false), cameraPosition(0.0f, 0.0f) {
  cout << "Creating SceneRenderer (Vulkan): " << width << "x" << height << endl;
}

SceneRenderer::~SceneRenderer() {
  if (device != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(device);
    WaitOffscreenWork();
    if (offscreenCmd != VK_NULL_HANDLE) {
      vkFreeCommandBuffers(device, commandPool, 1, &offscreenCmd);
      offscreenCmd = VK_NULL_HANDLE;
    }
    if (offscreenFence != VK_NULL_HANDLE)
      vkDestroyFence(device, offscreenFence, nullptr);
    for (auto &[id, t] : dynamicTextures)
      FreeDynamicTexture(t);
    dynamicTextures.clear();
    if (dynamicSampler != VK_NULL_HANDLE)
      vkDestroySampler(device, dynamicSampler, nullptr);
    bloomPass.Destroy();
    postProcessPass.Destroy();
    DestroyOffscreenTarget(spectator);
    DestroyOffscreenTarget(cinematicPreview);
    for (Offscreen &eye : xrEyes)
      DestroyOffscreenTarget(eye);
    DestroyOffscreenResources();

    // Destroy pipelines
    if (spritePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, spritePipeline, nullptr);
    if (spritePipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, spritePipelineLayout, nullptr);
    if (spriteDescriptorSetLayout != VK_NULL_HANDLE)
      vkDestroyDescriptorSetLayout(device, spriteDescriptorSetLayout, nullptr);
    if (gridPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, gridPipeline, nullptr);
    if (gridPipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, gridPipelineLayout, nullptr);
    if (gizmoPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, gizmoPipeline, nullptr);
    if (gizmoPipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, gizmoPipelineLayout, nullptr);
    if (particleAlphaPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, particleAlphaPipeline, nullptr);
    if (particleAdditivePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, particleAdditivePipeline, nullptr);
    if (particlePipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, particlePipelineLayout, nullptr);
    if (particleVertexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, particleVertexBuffer, nullptr);
    if (particleVertexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, particleVertexMemory, nullptr);
    if (testTrianglePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, testTrianglePipeline, nullptr);
    if (testTrianglePipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, testTrianglePipelineLayout, nullptr);
    if (meshPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, meshPipeline, nullptr);
    if (worldTextPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, worldTextPipeline, nullptr);
    if (wirePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, wirePipeline, nullptr);
    if (outlinePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, outlinePipeline, nullptr);
    if (cutoutPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, cutoutPipeline, nullptr);
    if (surfacePipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, surfacePipeline, nullptr);
    if (surfaceCutoutPipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, surfaceCutoutPipeline, nullptr);
    if (meshPipelineLayout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, meshPipelineLayout, nullptr);
    if (meshTextureSetLayout != VK_NULL_HANDLE)
      vkDestroyDescriptorSetLayout(device, meshTextureSetLayout, nullptr);
    if (meshSceneSetLayout != VK_NULL_HANDLE)
      vkDestroyDescriptorSetLayout(device, meshSceneSetLayout, nullptr);
    if (meshSceneUbo != VK_NULL_HANDLE)
      vkDestroyBuffer(device, meshSceneUbo, nullptr);
    if (meshSceneUboMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, meshSceneUboMemory, nullptr);
    if (flatNormalView != VK_NULL_HANDLE)
      vkDestroyImageView(device, flatNormalView, nullptr);
    if (flatNormalImage != VK_NULL_HANDLE)
      vkDestroyImage(device, flatNormalImage, nullptr);
    if (flatNormalMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, flatNormalMemory, nullptr);
    if (whiteView != VK_NULL_HANDLE)
      vkDestroyImageView(device, whiteView, nullptr);
    if (whiteImage != VK_NULL_HANDLE)
      vkDestroyImage(device, whiteImage, nullptr);
    if (whiteMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, whiteMemory, nullptr);
    if (grid3d.pipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, grid3d.pipeline, nullptr);
    if (grid3d.layout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, grid3d.layout, nullptr);
    if (grid3d.vertexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, grid3d.vertexBuffer, nullptr);
    if (grid3d.vertexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, grid3d.vertexMemory, nullptr);
    if (sun.pipeline != VK_NULL_HANDLE)
      vkDestroyPipeline(device, sun.pipeline, nullptr);
    if (sun.layout != VK_NULL_HANDLE)
      vkDestroyPipelineLayout(device, sun.layout, nullptr);
    if (sun.vertexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, sun.vertexBuffer, nullptr);
    if (sun.vertexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, sun.vertexMemory, nullptr);
    if (sun.indexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, sun.indexBuffer, nullptr);
    if (sun.indexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, sun.indexMemory, nullptr);
    if (gizmoVertexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, gizmoVertexBuffer, nullptr);
    if (gizmoVertexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, gizmoVertexMemory, nullptr);
    DestroyPreviewResources();

    // Destroy 3D mesh resources
    for (auto &m : meshes3d) {
      DestroyMesh(m);
    }
    meshes3d.clear();

    // Destroy buffers
    if (quadBuffer.buffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, quadBuffer.buffer, nullptr);
    if (quadBuffer.memory != VK_NULL_HANDLE)
      vkFreeMemory(device, quadBuffer.memory, nullptr);
    if (gridBuffer.buffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, gridBuffer.buffer, nullptr);
    if (gridBuffer.memory != VK_NULL_HANDLE)
      vkFreeMemory(device, gridBuffer.memory, nullptr);
  }
}

void SceneRenderer::SetVulkanContext(VkDevice device,
                                     VkPhysicalDevice physicalDevice,
                                     VkQueue graphicsQueue,
                                     VkCommandPool commandPool,
                                     VkDescriptorPool descriptorPool) {
  this->device = device;
  this->physicalDevice = physicalDevice;
  this->graphicsQueue = graphicsQueue;
  this->commandPool = commandPool;
  this->descriptorPool = descriptorPool;

  // D32_SFLOAT is not a depth attachment on every mobile GPU; D16_UNORM is
  // required by the spec, so it is always there to fall back to.
  VkFormatProperties props{};
  vkGetPhysicalDeviceFormatProperties(physicalDevice, VK_FORMAT_D32_SFLOAT,
                                      &props);
  if (!(props.optimalTilingFeatures &
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT)) {
    offscreen.depthFormat = VK_FORMAT_D16_UNORM;
    preview.depthFormat = VK_FORMAT_D16_UNORM;
    spectator.depthFormat = VK_FORMAT_D16_UNORM;
    for (Offscreen &eye : xrEyes)
      eye.depthFormat = VK_FORMAT_D16_UNORM;
    cout << "[SceneRenderer] D32_SFLOAT unsupported, using D16_UNORM" << endl;
  }

  InitVulkanResources();
}

void SceneRenderer::InitVulkanResources() {
  if (device == VK_NULL_HANDLE)
    return;

  CreateOffscreenResources();
  InitPipelines();
  // Player-camera preview target (own render pass; fixed size).
  CreatePreviewResources();

  // Create Quad Vertex Buffer (for sprites)
  struct Vertex {
    glm::vec2 pos;
    glm::vec2 uv;
  };

  // UVs: V is flipped so the texture renders upright in the final
  // ImGui-displayed image. Why: stbi loads row 0 = image top, Vulkan
  // NDC has +Y pointing down, the renderer uses an unflipped GL-style
  // ortho, and ImGui then samples the framebuffer with V going 1→0.
  // The net of all three flips inverts the texture unless we pre-flip
  // V on the quad. Top of quad (+Y) → V=0 = image top.
  std::vector<Vertex> vertices = {{{-0.5f, -0.5f}, {0.0f, 1.0f}},
                                  {{0.5f, -0.5f}, {1.0f, 1.0f}},
                                  {{0.5f, 0.5f}, {1.0f, 0.0f}},
                                  {{-0.5f, 0.5f}, {0.0f, 0.0f}}};

  VkDeviceSize bufferSize = sizeof(vertices[0]) * vertices.size();

  VkBufferCreateInfo bufferInfo{};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = bufferSize;
  bufferInfo.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
  bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  if (vkCreateBuffer(device, &bufferInfo, nullptr, &quadBuffer.buffer) !=
      VK_SUCCESS) {
    throw std::runtime_error("failed to create vertex buffer!");
  }

  VkMemoryRequirements memRequirements;
  vkGetBufferMemoryRequirements(device, quadBuffer.buffer, &memRequirements);

  VkMemoryAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocInfo.allocationSize = memRequirements.size;
  allocInfo.memoryTypeIndex = findMemoryType(
      memRequirements.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

  if (vkAllocateMemory(device, &allocInfo, nullptr, &quadBuffer.memory) !=
      VK_SUCCESS) {
    throw std::runtime_error("failed to allocate vertex buffer memory!");
  }

  VK_CHECK_RESULT(vkBindBufferMemory(device, quadBuffer.buffer, quadBuffer.memory, 0));

  void *data;
  VK_CHECK_RESULT(vkMapMemory(device, quadBuffer.memory, 0, bufferSize, 0, &data));
  memcpy(data, vertices.data(), (size_t)bufferSize);
  vkUnmapMemory(device, quadBuffer.memory);

  // Hand the TextureManager the same Vulkan handles so 2D sprite loads
  // can allocate buffers/images. Without this, GetTextureDescriptor()
  // calls vkCreateBuffer with a null device → SIGABRT inside the loader.
  // offscreen.sampler is already created by CreateOffscreenResources()
  // above; we reuse it as the default sprite sampler.
  textureManager.SetVulkanContext(device, physicalDevice, graphicsQueue,
                                  commandPool, descriptorPool,
                                  offscreen.sampler);

  // 1x1 white fallback for untextured submeshes. Safe here: the ImGui
  // Vulkan backend is already initialized (CreateOffscreenResources above
  // registers its own descriptor the same way).
  InitWhiteTexture();
}

void SceneRenderer::SetViewportSize(int newWidth, int newHeight) {
  if (width == newWidth && height == newHeight)
    return;

  width = newWidth;
  height = newHeight;

  if (device != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(device);
    WaitOffscreenWork();
    DestroyOffscreenResources();
    CreateOffscreenResources();
  }
}

bool SceneRenderer::CreateOffscreenTarget(Offscreen &target, int w, int h,
                                          bool transferSrc,
                                          bool registerImGui) {
  if (device == VK_NULL_HANDLE || w <= 0 || h <= 0)
    return false;
  const uint32_t W = (uint32_t)w, H = (uint32_t)h;

  VkImageCreateInfo imageInfo{};
  imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.format = target.format;
  imageInfo.extent = {W, H, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                    VK_IMAGE_USAGE_SAMPLED_BIT |
                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  (void)transferSrc;
  if (vkCreateImage(device, &imageInfo, nullptr, &target.image) != VK_SUCCESS)
    return false;

  VkMemoryRequirements memReqs;
  vkGetImageMemoryRequirements(device, target.image, &memReqs);
  VkMemoryAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocInfo.allocationSize = memReqs.size;
  allocInfo.memoryTypeIndex = findMemoryType(
      memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (vkAllocateMemory(device, &allocInfo, nullptr, &target.memory) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }
  VK_CHECK_RESULT(vkBindImageMemory(device, target.image, target.memory, 0));

  VkImageViewCreateInfo viewInfo{};
  viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  viewInfo.image = target.image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = target.format;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vkCreateImageView(device, &viewInfo, nullptr, &target.view) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }

  VkSamplerCreateInfo samplerInfo{};
  samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  samplerInfo.magFilter = VK_FILTER_LINEAR;
  samplerInfo.minFilter = VK_FILTER_LINEAR;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
  if (vkCreateSampler(device, &samplerInfo, nullptr, &target.sampler) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }

  VkImageCreateInfo depthImageInfo{};
  depthImageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  depthImageInfo.imageType = VK_IMAGE_TYPE_2D;
  depthImageInfo.format = target.depthFormat;
  depthImageInfo.extent = {W, H, 1};
  depthImageInfo.mipLevels = 1;
  depthImageInfo.arrayLayers = 1;
  depthImageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  depthImageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  depthImageInfo.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
  depthImageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  if (vkCreateImage(device, &depthImageInfo, nullptr, &target.depthImage) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }
  VkMemoryRequirements depthMemReqs;
  vkGetImageMemoryRequirements(device, target.depthImage, &depthMemReqs);
  VkMemoryAllocateInfo depthAllocInfo{};
  depthAllocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  depthAllocInfo.allocationSize = depthMemReqs.size;
  depthAllocInfo.memoryTypeIndex = findMemoryType(
      depthMemReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (vkAllocateMemory(device, &depthAllocInfo, nullptr, &target.depthMemory) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }
  VK_CHECK_RESULT(vkBindImageMemory(device, target.depthImage, target.depthMemory, 0));

  VkImageViewCreateInfo depthViewInfo{};
  depthViewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  depthViewInfo.image = target.depthImage;
  depthViewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  depthViewInfo.format = target.depthFormat;
  depthViewInfo.subresourceRange = {VK_IMAGE_ASPECT_DEPTH_BIT, 0, 1, 0, 1};
  if (vkCreateImageView(device, &depthViewInfo, nullptr, &target.depthView) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }

  VkAttachmentDescription attachments[2]{};
  attachments[0].format = target.format;
  attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
  attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachments[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

  attachments[1].format = target.depthFormat;
  attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
  attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  attachments[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

  VkAttachmentReference colorAttachmentRef{
      0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkAttachmentReference depthAttachmentRef{
      1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};

  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colorAttachmentRef;
  subpass.pDepthStencilAttachment = &depthAttachmentRef;

  const VkSubpassDependency deps[2] = {
      {VK_SUBPASS_EXTERNAL, 0,
       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
           VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
           VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
           VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
           VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
       0},
      {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
       VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
       VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT, 0},
  };

  VkRenderPassCreateInfo renderPassInfo{};
  renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  renderPassInfo.attachmentCount = 2;
  renderPassInfo.pAttachments = attachments;
  renderPassInfo.subpassCount = 1;
  renderPassInfo.pSubpasses = &subpass;
  renderPassInfo.dependencyCount = 2;
  renderPassInfo.pDependencies = deps;
  if (vkCreateRenderPass(device, &renderPassInfo, nullptr, &target.renderPass) !=
      VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }

  VkImageView fbAttachments[2] = {target.view, target.depthView};
  VkFramebufferCreateInfo framebufferInfo{};
  framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  framebufferInfo.renderPass = target.renderPass;
  framebufferInfo.attachmentCount = 2;
  framebufferInfo.pAttachments = fbAttachments;
  framebufferInfo.width = W;
  framebufferInfo.height = H;
  framebufferInfo.layers = 1;
  if (vkCreateFramebuffer(device, &framebufferInfo, nullptr,
                          &target.framebuffer) != VK_SUCCESS) {
    DestroyOffscreenTarget(target);
    return false;
  }

  if (registerImGui) {
    target.descriptorSet = ImGui_ImplVulkan_AddTexture(
        target.sampler, target.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  }
  return true;
}

void SceneRenderer::DestroyOffscreenTarget(Offscreen &target) {
  if (device == VK_NULL_HANDLE)
    return;
  if (target.view != VK_NULL_HANDLE) {
    bloomPass.Release(target.view);
    postProcessPass.Release(target.view);
  }
  if (target.framebuffer != VK_NULL_HANDLE)
    vkDestroyFramebuffer(device, target.framebuffer, nullptr);
  if (target.renderPass != VK_NULL_HANDLE)
    vkDestroyRenderPass(device, target.renderPass, nullptr);
  if (target.sampler != VK_NULL_HANDLE)
    vkDestroySampler(device, target.sampler, nullptr);
  if (target.view != VK_NULL_HANDLE)
    vkDestroyImageView(device, target.view, nullptr);
  if (target.image != VK_NULL_HANDLE)
    vkDestroyImage(device, target.image, nullptr);
  if (target.memory != VK_NULL_HANDLE)
    vkFreeMemory(device, target.memory, nullptr);
  if (target.depthView != VK_NULL_HANDLE)
    vkDestroyImageView(device, target.depthView, nullptr);
  if (target.depthImage != VK_NULL_HANDLE)
    vkDestroyImage(device, target.depthImage, nullptr);
  if (target.depthMemory != VK_NULL_HANDLE)
    vkFreeMemory(device, target.depthMemory, nullptr);

  // Allocated from ImGui's pool, which holds 1000: without this every resize
  // used up two of them.
  if (target.descriptorSet != VK_NULL_HANDLE && ImGui::GetCurrentContext() &&
      ImGui::GetIO().BackendRendererUserData)
    ImGui_ImplVulkan_RemoveTexture(target.descriptorSet);

  target.framebuffer = VK_NULL_HANDLE;
  target.renderPass = VK_NULL_HANDLE;
  target.sampler = VK_NULL_HANDLE;
  target.view = VK_NULL_HANDLE;
  target.image = VK_NULL_HANDLE;
  target.memory = VK_NULL_HANDLE;
  target.depthView = VK_NULL_HANDLE;
  target.depthImage = VK_NULL_HANDLE;
  target.depthMemory = VK_NULL_HANDLE;
  target.descriptorSet = VK_NULL_HANDLE;
}

void SceneRenderer::CreateOffscreenResources() {
  if (!CreateOffscreenTarget(offscreen, width, height, /*transferSrc=*/true,
                             /*registerImGui=*/true)) {
    throw runtime_error("Failed to create offscreen target!");
  }
}

void SceneRenderer::DestroyOffscreenResources() {
  DestroyOffscreenTarget(offscreen);
}

uint32_t SceneRenderer::findMemoryType(uint32_t typeFilter,
                                       VkMemoryPropertyFlags properties) {
  VkPhysicalDeviceMemoryProperties memProperties;
  vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memProperties);

  for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
    if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags &
                                    properties) == properties) {
      return i;
    }
  }

  throw std::runtime_error("failed to find suitable memory type!");
}

void SceneRenderer::RenderSceneToTexture(const Scene &scene) {
  if (device == VK_NULL_HANDLE || offscreen.framebuffer == VK_NULL_HANDLE)
    return;
  VkCommandBuffer cmd = AcquireOffscreenCmd();
  if (cmd == VK_NULL_HANDLE)
    return;
  UpdateWorldTexts();

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

  VK_CHECK_RESULT(vkBeginCommandBuffer(cmd, &beginInfo));
  RecordDynamicTextureUploads(cmd);

  VkRenderPassBeginInfo renderPassInfo{};
  renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  renderPassInfo.renderPass = offscreen.renderPass;
  renderPassInfo.framebuffer = offscreen.framebuffer;
  renderPassInfo.renderArea.offset = {0, 0};
  renderPassInfo.renderArea.extent = {(uint32_t)width, (uint32_t)height};

  VkClearValue clearValues[2];
  const glm::vec4 clear = GetClearColor();
  clearValues[0].color = {{clear.x, clear.y, clear.z, clear.w}};
  clearValues[1].depthStencil = {1.0f, 0};
  renderPassInfo.clearValueCount = 2;
  renderPassInfo.pClearValues = clearValues;

  vkCmdBeginRenderPass(cmd, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

  VkViewport viewport{};
  viewport.x = 0.0f;
  viewport.y = 0.0f;
  viewport.width = (float)width;
  viewport.height = (float)height;
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  vkCmdSetViewport(cmd, 0, 1, &viewport);

  VkRect2D scissor{};
  scissor.offset = {0, 0};
  scissor.extent = {(uint32_t)width, (uint32_t)height};
  vkCmdSetScissor(cmd, 0, 1, &scissor);

  glm::mat4 projection = glm::ortho(
      -width * 0.5f / cameraZoom, width * 0.5f / cameraZoom,
      -height * 0.5f / cameraZoom, height * 0.5f / cameraZoom, -1.0f, 1.0f);

  glm::mat4 view = glm::translate(
      glm::mat4(1.0f), glm::vec3(-cameraPosition.x, -cameraPosition.y, 0.0f));

  if (gridVisible) {
    DrawGrid(cmd, projection, view);
  }

  // Smoke test: a coloured triangle in clip space, ignored by camera
  // transform. Useful to confirm the offscreen render pass + ImGui
  // descriptor pipeline is intact when the scene has no objects yet.
  if (showTestTriangle) {
    DrawTestTriangle(cmd);
  }

  // Draw any loaded 3D meshes with the FPS camera. Always compute the
  // VP matrix when we have a 3D context so the grid follows the camera
  // even without meshes loaded.
  {
    glm::mat4 view3d = GetCamera3DView();
    glm::mat4 proj3d = GetCamera3DProj();
    // No Y-flip on projection: the Scene panel already flips the sampled
    // image via ImGui UVs (V from 1→0). Editor view draws gizmos.
    RecordWorld(cmd, view3d, proj3d, WorldView::Editor);
  }

  for (const auto &obj : scene.objects) {
    VkDescriptorSet textureDesc =
        textureManager.GetTextureDescriptor(obj.spritePath);

    glm::mat4 model = glm::mat4(1.0f);
    model = glm::translate(model, glm::vec3(obj.x, obj.y, 0.0f));
    model = glm::rotate(model, glm::radians(obj.rotation), glm::vec3(0, 0, 1));
    model = glm::scale(model, glm::vec3(obj.width * obj.scaleX,
                                        obj.height * obj.scaleY, 1.0f));

    glm::mat4 mvp = projection * view * model;
    DrawSprite(cmd, textureDesc, mvp);
  }

  vkCmdEndRenderPass(cmd);
  if (bloom.enabled && bloom.sceneView) {
    EnsureBloomPass();
    bloomPass.Record(cmd, offscreen.view, width, height, bloom);
  }
  if (postProcess.Active() && postProcess.sceneView) {
    EnsurePostProcessPass();
    postProcessPass.Record(cmd, offscreen.image, offscreen.view, width, height,
                           postProcess, CurrentPostProcessTime());
  }
  VK_CHECK_RESULT(vkEndCommandBuffer(cmd));

  SubmitOffscreenCommands(cmd);
}

VkCommandBuffer SceneRenderer::AcquireOffscreenCmd() {
  WaitOffscreenWork();
  if (offscreenCmd == VK_NULL_HANDLE) {
    VkCommandBufferAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocInfo.commandPool = commandPool;
    allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocInfo.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(device, &allocInfo, &offscreenCmd) != VK_SUCCESS)
      return VK_NULL_HANDLE;
  } else {
    vkResetCommandBuffer(offscreenCmd, 0);
  }
  return offscreenCmd;
}

void SceneRenderer::SubmitOffscreenCommands(VkCommandBuffer cmd) {
  VkSubmitInfo submitInfo{};
  submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submitInfo.commandBufferCount = 1;
  submitInfo.pCommandBuffers = &cmd;
  if (!asyncSubmit) {
    VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE));
    VK_CHECK_RESULT(vkQueueWaitIdle(graphicsQueue));
    if (cmd != offscreenCmd)
      vkFreeCommandBuffers(device, commandPool, 1, &cmd);
    return;
  }
  if (offscreenFence == VK_NULL_HANDLE) {
    VkFenceCreateInfo fi{};
    fi.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    VK_CHECK_RESULT(vkCreateFence(device, &fi, nullptr, &offscreenFence));
  } else {
    vkResetFences(device, 1, &offscreenFence);
  }
  VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submitInfo, offscreenFence));
  offscreenCmdPending = true;
}

void SceneRenderer::WaitOffscreenWork() {
  if (!offscreenCmdPending)
    return;
  vkWaitForFences(device, 1, &offscreenFence, VK_TRUE, UINT64_MAX);
  offscreenCmdPending = false;
}

VkDescriptorSet SceneRenderer::GetViewportDescriptorSet() const {
  return offscreen.descriptorSet;
}

void SceneRenderer::InitPipelines() {
  if (device == VK_NULL_HANDLE)
    return;

  // Load Shaders
  VkShaderModule vertShader =
      LoadShader("assets/shaders/vulkan/sprite.vert.spv");
  VkShaderModule fragShader =
      LoadShader("assets/shaders/vulkan/sprite.frag.spv");

  // Descriptor Set Layout for Sprites
  VkDescriptorSetLayoutBinding samplerLayoutBinding{};
  samplerLayoutBinding.binding = 0;
  samplerLayoutBinding.descriptorType =
      VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  samplerLayoutBinding.descriptorCount = 1;
  samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  samplerLayoutBinding.pImmutableSamplers = nullptr;

  VkDescriptorSetLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layoutInfo.bindingCount = 1;
  layoutInfo.pBindings = &samplerLayoutBinding;

  if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr,
                                  &spriteDescriptorSetLayout) != VK_SUCCESS) {
    throw std::runtime_error("failed to create descriptor set layout!");
  }

  VkPipelineShaderStageCreateInfo shaderStages[2];
  shaderStages[0] = {};
  shaderStages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  shaderStages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  shaderStages[0].module = vertShader;
  shaderStages[0].pName = "main";

  shaderStages[1] = {};
  shaderStages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  shaderStages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  shaderStages[1].module = fragShader;
  shaderStages[1].pName = "main";

  // Vertex Input
  VkVertexInputBindingDescription bindingDescription{};
  bindingDescription.binding = 0;
  bindingDescription.stride = sizeof(glm::vec2) * 2; // pos + uv
  bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

  VkVertexInputAttributeDescription attributeDescriptions[2];
  attributeDescriptions[0].binding = 0;
  attributeDescriptions[0].location = 0;
  attributeDescriptions[0].format = VK_FORMAT_R32G32_SFLOAT;
  attributeDescriptions[0].offset = 0;

  attributeDescriptions[1].binding = 0;
  attributeDescriptions[1].location = 1;
  attributeDescriptions[1].format = VK_FORMAT_R32G32_SFLOAT;
  attributeDescriptions[1].offset = sizeof(glm::vec2);

  VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
  vertexInputInfo.sType =
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vertexInputInfo.vertexBindingDescriptionCount = 1;
  vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
  vertexInputInfo.vertexAttributeDescriptionCount = 2;
  vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions;

  // Input Assembly
  VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
  inputAssembly.sType =
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN;
  inputAssembly.primitiveRestartEnable = VK_FALSE;

  // Viewport and Scissor (Dynamic)
  VkPipelineViewportStateCreateInfo viewportState{};
  viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewportState.viewportCount = 1;
  viewportState.scissorCount = 1;

  // Rasterizer
  VkPipelineRasterizationStateCreateInfo rasterizer{};
  rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rasterizer.depthClampEnable = VK_FALSE;
  rasterizer.rasterizerDiscardEnable = VK_FALSE;
  rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
  rasterizer.lineWidth = 1.0f;
  rasterizer.cullMode = VK_CULL_MODE_NONE;
  rasterizer.frontFace = VK_FRONT_FACE_CLOCKWISE;
  rasterizer.depthBiasEnable = VK_FALSE;

  // Multisampling
  VkPipelineMultisampleStateCreateInfo multisampling{};
  multisampling.sType =
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  multisampling.sampleShadingEnable = VK_FALSE;
  multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  // Color Blending
  VkPipelineColorBlendAttachmentState colorBlendAttachment{};
  colorBlendAttachment.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  colorBlendAttachment.blendEnable = VK_TRUE;
  colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  colorBlendAttachment.dstColorBlendFactor =
      VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
  colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

  VkPipelineColorBlendStateCreateInfo colorBlending{};
  colorBlending.sType =
      VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  colorBlending.logicOpEnable = VK_FALSE;
  colorBlending.attachmentCount = 1;
  colorBlending.pAttachments = &colorBlendAttachment;

  // Dynamic State
  std::vector<VkDynamicState> dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT,
                                               VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamicState{};
  dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
  dynamicState.pDynamicStates = dynamicStates.data();

  // Depth: disabled for sprite pipeline so the new depth attachment
  // doesn't reject blended quads. Render pass requires the state to be
  // present though.
  VkPipelineDepthStencilStateCreateInfo depthStencil{};
  depthStencil.sType =
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  depthStencil.depthTestEnable = VK_FALSE;
  depthStencil.depthWriteEnable = VK_FALSE;
  depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;

  // Pipeline Layout
  VkPushConstantRange pushConstantRange{};
  pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
  pushConstantRange.offset = 0;
  pushConstantRange.size = sizeof(glm::mat4);

  VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
  pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pipelineLayoutInfo.setLayoutCount = 1;
  pipelineLayoutInfo.pSetLayouts = &spriteDescriptorSetLayout;
  pipelineLayoutInfo.pushConstantRangeCount = 1;
  pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

  if (vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr,
                             &spritePipelineLayout) != VK_SUCCESS) {
    throw std::runtime_error("failed to create pipeline layout!");
  }

  // Create Pipeline
  VkGraphicsPipelineCreateInfo pipelineInfo{};
  pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipelineInfo.stageCount = 2;
  pipelineInfo.pStages = shaderStages;
  pipelineInfo.pVertexInputState = &vertexInputInfo;
  pipelineInfo.pInputAssemblyState = &inputAssembly;
  pipelineInfo.pViewportState = &viewportState;
  pipelineInfo.pRasterizationState = &rasterizer;
  pipelineInfo.pMultisampleState = &multisampling;
  pipelineInfo.pColorBlendState = &colorBlending;
  pipelineInfo.pDynamicState = &dynamicState;
  pipelineInfo.pDepthStencilState = &depthStencil;
  pipelineInfo.layout = spritePipelineLayout;
  pipelineInfo.renderPass = offscreen.renderPass;
  pipelineInfo.subpass = 0;
  pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;

  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo,
                                nullptr, &spritePipeline) != VK_SUCCESS) {
    throw std::runtime_error("failed to create graphics pipeline!");
  }

  vkDestroyShaderModule(device, vertShader, nullptr);
  vkDestroyShaderModule(device, fragShader, nullptr);

  InitTestTrianglePipeline();
  InitMeshPipeline();
  InitGridResources();
  InitSunResources();
  InitGizmoPipeline();
  InitParticlePipelines();
}

void SceneRenderer::InitTestTrianglePipeline() {
  if (device == VK_NULL_HANDLE)
    return;

  VkShaderModule vert =
      LoadShader("assets/shaders/vulkan/scene_triangle.vert.spv");
  VkShaderModule frag =
      LoadShader("assets/shaders/vulkan/scene_triangle.frag.spv");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";

  // Shader supplies its own vertex data via gl_VertexIndex, so no
  // bindings or attributes are declared.
  VkPipelineVertexInputStateCreateInfo vertexInput{};
  vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

  VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
  inputAssembly.sType =
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo viewportState{};
  viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  viewportState.viewportCount = 1;
  viewportState.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo raster{};
  raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo ms{};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineColorBlendAttachmentState blendAttach{};
  blendAttach.colorWriteMask =
      VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
      VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  blendAttach.blendEnable = VK_FALSE;

  VkPipelineColorBlendStateCreateInfo blend{};
  blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  blend.attachmentCount = 1;
  blend.pAttachments = &blendAttach;

  VkPipelineDepthStencilStateCreateInfo depthStencil{};
  depthStencil.sType =
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  depthStencil.depthTestEnable = VK_FALSE;
  depthStencil.depthWriteEnable = VK_FALSE;
  depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;

  std::vector<VkDynamicState> dyn = {VK_DYNAMIC_STATE_VIEWPORT,
                                     VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamicState{};
  dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynamicState.dynamicStateCount = static_cast<uint32_t>(dyn.size());
  dynamicState.pDynamicStates = dyn.data();

  // Empty pipeline layout: no descriptors, no push constants.
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  if (vkCreatePipelineLayout(device, &layoutInfo, nullptr,
                             &testTrianglePipelineLayout) != VK_SUCCESS) {
    throw std::runtime_error("failed to create test triangle pipeline layout");
  }

  VkGraphicsPipelineCreateInfo pipelineInfo{};
  pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipelineInfo.stageCount = 2;
  pipelineInfo.pStages = stages;
  pipelineInfo.pVertexInputState = &vertexInput;
  pipelineInfo.pInputAssemblyState = &inputAssembly;
  pipelineInfo.pViewportState = &viewportState;
  pipelineInfo.pRasterizationState = &raster;
  pipelineInfo.pMultisampleState = &ms;
  pipelineInfo.pColorBlendState = &blend;
  pipelineInfo.pDynamicState = &dynamicState;
  pipelineInfo.pDepthStencilState = &depthStencil;
  pipelineInfo.layout = testTrianglePipelineLayout;
  pipelineInfo.renderPass = offscreen.renderPass;
  pipelineInfo.subpass = 0;

  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pipelineInfo,
                                nullptr, &testTrianglePipeline) != VK_SUCCESS) {
    throw std::runtime_error("failed to create test triangle pipeline");
  }

  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
}

void SceneRenderer::DrawTestTriangle(VkCommandBuffer cmd) {
  if (testTrianglePipeline == VK_NULL_HANDLE)
    return;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, testTrianglePipeline);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

void SceneRenderer::DrawGrid(VkCommandBuffer cmd, const glm::mat4 &projection,
                             const glm::mat4 &view) {
  if (gridPipeline == VK_NULL_HANDLE)
    return;
}

void SceneRenderer::DrawSprite(VkCommandBuffer cmd,
                               VkDescriptorSet textureDescriptor,
                               const glm::mat4 &mvp) {
  if (spritePipeline == VK_NULL_HANDLE)
    return;

  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, spritePipeline);

  // Bind Push Constants
  vkCmdPushConstants(cmd, spritePipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                     sizeof(glm::mat4), glm::value_ptr(mvp));

  if (textureDescriptor != VK_NULL_HANDLE) {
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            spritePipelineLayout, 0, 1, &textureDescriptor, 0,
                            nullptr);
  }

  VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(cmd, 0, 1, &quadBuffer.buffer, offsets);

  vkCmdDraw(cmd, 4, 1, 0, 0);
}

void SceneRenderer::DrawSelectionGizmo(const GameObject &obj) {}

void SceneRenderer::SetEditMode(EditMode mode) { currentMode = mode; }
void SceneRenderer::SetGridVisible(bool visible) { gridVisible = visible; }
void SceneRenderer::SetGridSize(float size) { gridSize = size; }
void SceneRenderer::SetSnapToGrid(bool snap) { snapToGrid = snap; }

void SceneRenderer::ResetCamera() {
  cameraPosition = glm::vec2(0.0f, 0.0f);
  cameraZoom = 1.0f;
}

void SceneRenderer::SetCameraZoom(float zoom) {
  this->cameraZoom = std::max(0.1f, std::min(zoom, 10.0f));
}

void SceneRenderer::SetGridColor(float r, float g, float b, float a) {
  gridColor = ImVec4(r, g, b, a);
}

void SceneRenderer::SetBackgroundColor(float r, float g, float b, float a) {
  bgColor = ImVec4(r, g, b, a);
}

glm::vec2 SceneRenderer::ViewportToWorldPosition(float viewX,
                                                 float viewY) const {
  float worldX = (viewX - width * 0.5f) / cameraZoom + cameraPosition.x;
  float worldY = (viewY - height * 0.5f) / cameraZoom + cameraPosition.y;
  return glm::vec2(worldX, worldY);
}

glm::vec2 SceneRenderer::WorldToViewportPosition(float worldX,
                                                 float worldY) const {
  float viewX = (worldX - cameraPosition.x) * cameraZoom + width * 0.5f;
  float viewY = (worldY - cameraPosition.y) * cameraZoom + height * 0.5f;
  return glm::vec2(viewX, viewY);
}

void SceneRenderer::HandleClick(float worldX, float worldY) {
  selectedObject = nullptr;
  selectedObjectIndex = -1;
  for (int i = (int)currentScene.objects.size() - 1; i >= 0; i--) {
    GameObject &obj = currentScene.objects[i];
    if (worldX >= obj.x && worldX <= obj.x + obj.width * obj.scaleX &&
        worldY >= obj.y && worldY <= obj.y + obj.height * obj.scaleY) {
      selectedObject = &obj;
      selectedObjectIndex = i;
      break;
    }
  }
}

void SceneRenderer::HandleDrag(float deltaX, float deltaY) {
  float scaledDeltaX = deltaX / cameraZoom;
  float scaledDeltaY = deltaY / cameraZoom;
  if (selectedObject != nullptr && currentMode == EditMode::MOVE) {
    selectedObject->x += scaledDeltaX;
    selectedObject->y += scaledDeltaY;
    if (snapToGrid) {
      selectedObject->x = round(selectedObject->x / gridSize) * gridSize;
      selectedObject->y = round(selectedObject->y / gridSize) * gridSize;
    }
  } else if (selectedObject != nullptr && currentMode == EditMode::ROTATE) {
    selectedObject->rotation += scaledDeltaX * 0.5f;
  } else if (selectedObject != nullptr && currentMode == EditMode::SCALE) {
    selectedObject->scaleX =
        std::max(0.1f, selectedObject->scaleX + scaledDeltaX * 0.01f);
    selectedObject->scaleY =
        std::max(0.1f, selectedObject->scaleY + scaledDeltaY * 0.01f);
  } else {
    cameraPosition.x -= scaledDeltaX;
    cameraPosition.y -= scaledDeltaY;
  }
}

void SceneRenderer::HandleZoom(float delta) {
  float zoomFactor = 0.1f;
  cameraZoom =
      std::max(0.1f, std::min(cameraZoom * (1.0f + delta * zoomFactor), 5.0f));
}

void SceneRenderer::MoveSelected(float deltaX, float deltaY) {
  if (selectedObject) {
    selectedObject->x += deltaX;
    selectedObject->y += deltaY;
  }
}

void SceneRenderer::DeleteSelected() {
  if (selectedObjectIndex >= 0 &&
      selectedObjectIndex < (int)currentScene.objects.size()) {
    currentScene.objects.erase(currentScene.objects.begin() +
                               selectedObjectIndex);
    selectedObject = nullptr;
    selectedObjectIndex = -1;
  }
}

bool SceneRenderer::HasSelectedObject() const {
  return selectedObject != nullptr;
}

VkShaderModule SceneRenderer::LoadShader(const std::string &path) {
  std::ifstream file(path, std::ios::ate | std::ios::binary);
  if (!file.is_open())
    throw std::runtime_error("Failed to open shader file: " + path);

  size_t fileSize = (size_t)file.tellg();
  std::vector<char> buffer(fileSize);
  file.seekg(0);
  file.read(buffer.data(), fileSize);
  file.close();

  VkShaderModuleCreateInfo createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  createInfo.codeSize = buffer.size();
  createInfo.pCode = reinterpret_cast<const uint32_t *>(buffer.data());

  VkShaderModule shaderModule;
  if (vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule) !=
      VK_SUCCESS)
    throw std::runtime_error("Failed to create shader module!");

  return shaderModule;
}

// ---------------------------------------------------------------------------
// 3D mesh pipeline + OBJ loading + FPS camera
// ---------------------------------------------------------------------------

static bool IsCutout(const SceneRenderer::SubMesh &sm) {
  return sm.alphaCutoff > 0.0f && sm.hasTexture && sm.textureDescriptor != VK_NULL_HANDLE;
}

void SceneRenderer::InitMeshPipeline() {
  if (device == VK_NULL_HANDLE)
    return;

  VkShaderModule vert = LoadShader("assets/shaders/vulkan/scene_mesh.vert.spv");
  VkShaderModule frag = LoadShader("assets/shaders/vulkan/scene_mesh.frag.spv");
  VkShaderModule opaqueFrag = VK_NULL_HANDLE;
  try {
    opaqueFrag = LoadShader("assets/shaders/vulkan/scene_mesh_opaque.frag.spv");
  } catch (...) {
    opaqueFrag = VK_NULL_HANDLE;
  }

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = opaqueFrag != VK_NULL_HANDLE ? opaqueFrag : frag;
  stages[1].pName = "main";

  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = sizeof(MeshVertex);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

  VkVertexInputAttributeDescription attrs[3]{};
  attrs[0].binding = 0;
  attrs[0].location = 0;
  attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
  attrs[0].offset = offsetof(MeshVertex, pos);
  attrs[1].binding = 0;
  attrs[1].location = 1;
  attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
  attrs[1].offset = offsetof(MeshVertex, normal);
  attrs[2].binding = 0;
  attrs[2].location = 2;
  attrs[2].format = VK_FORMAT_R32G32_SFLOAT;
  attrs[2].offset = offsetof(MeshVertex, uv);

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vi.vertexBindingDescriptionCount = 1;
  vi.pVertexBindingDescriptions = &binding;
  vi.vertexAttributeDescriptionCount = 3;
  vi.pVertexAttributeDescriptions = attrs;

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
  // Two-sided: many OBJ exports have inconsistent winding and we are
  // rendering into a UV-flipped target which would otherwise invert
  // back/front. Disabling cull keeps the model visible from any angle.
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  rs.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo ms{};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  cba.blendEnable = VK_FALSE;
  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &cba;

  VkPipelineDepthStencilStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  ds.depthTestEnable = VK_TRUE;
  ds.depthWriteEnable = VK_TRUE;
  ds.depthCompareOp = VK_COMPARE_OP_LESS;

  std::vector<VkDynamicState> dyn = {VK_DYNAMIC_STATE_VIEWPORT,
                                     VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynState{};
  dynState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynState.dynamicStateCount = (uint32_t)dyn.size();
  dynState.pDynamicStates = dyn.data();

  // Descriptor set 0: one combined image sampler (the albedo texture).
  // Defined identically to ImGui's layout so TextureManager's descriptors
  // (allocated via ImGui_ImplVulkan_AddTexture) are layout-compatible here.
  if (meshTextureSetLayout == VK_NULL_HANDLE) {
    VkDescriptorSetLayoutBinding texBinding{};
    texBinding.binding = 0;
    texBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    texBinding.descriptorCount = 1;
    texBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dslInfo{};
    dslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslInfo.bindingCount = 1;
    dslInfo.pBindings = &texBinding;
    if (vkCreateDescriptorSetLayout(device, &dslInfo, nullptr,
                                    &meshTextureSetLayout) != VK_SUCCESS) {
      throw std::runtime_error("failed to create mesh texture set layout");
    }
  }

  // Descriptor set 1: the per-pass scene uniform buffer.
  if (meshSceneSetLayout == VK_NULL_HANDLE) {
    VkDescriptorSetLayoutBinding uboBinding{};
    uboBinding.binding = 0;
    uboBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboBinding.descriptorCount = 1;
    // The fragment stage reads the camera + NPR settings.
    uboBinding.stageFlags =
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo dslInfo{};
    dslInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslInfo.bindingCount = 1;
    dslInfo.pBindings = &uboBinding;
    if (vkCreateDescriptorSetLayout(device, &dslInfo, nullptr,
                                    &meshSceneSetLayout) != VK_SUCCESS)
      throw std::runtime_error("failed to create mesh scene set layout");

    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = sizeof(MeshSceneUniforms);
    bi.usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bi, nullptr, &meshSceneUbo) != VK_SUCCESS)
      throw std::runtime_error("failed to create mesh scene uniform buffer");
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(device, meshSceneUbo, &mr);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex =
        findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(device, &ai, nullptr, &meshSceneUboMemory) !=
        VK_SUCCESS)
      throw std::runtime_error("failed to allocate mesh scene uniforms");
    VK_CHECK_RESULT(vkBindBufferMemory(device, meshSceneUbo, meshSceneUboMemory, 0));
    VK_CHECK_RESULT(vkMapMemory(device, meshSceneUboMemory, 0, sizeof(MeshSceneUniforms), 0,
                &meshSceneUboMapped));

    VkDescriptorSetAllocateInfo dsa{};
    dsa.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsa.descriptorPool = descriptorPool;
    dsa.descriptorSetCount = 1;
    dsa.pSetLayouts = &meshSceneSetLayout;
    if (vkAllocateDescriptorSets(device, &dsa, &meshSceneSet) != VK_SUCCESS)
      throw std::runtime_error("failed to allocate mesh scene descriptor");
    VkDescriptorBufferInfo dbi{meshSceneUbo, 0, sizeof(MeshSceneUniforms)};
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = meshSceneSet;
    w.dstBinding = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    w.pBufferInfo = &dbi;
    vkUpdateDescriptorSets(device, 1, &w, 0, nullptr);
  }

  // Per draw: model matrix + material + surface = 96 bytes (limit is 128 on
  // some GPUs, e.g. Adreno 5xx).
  VkPushConstantRange pc{};
  pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pc.offset = 0;
  pc.size = sizeof(MeshPushConstants);

  // 0 albedo, 1 scene, 2 normal map, 3 occlusion/roughness/metallic map.
  // Four is the most every Vulkan device is sure to support.
  const VkDescriptorSetLayout setLayouts[4] = {
      meshTextureSetLayout, meshSceneSetLayout, meshTextureSetLayout,
      meshTextureSetLayout};
  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = 4;
  layoutInfo.pSetLayouts = setLayouts;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &pc;
  if (vkCreatePipelineLayout(device, &layoutInfo, nullptr,
                             &meshPipelineLayout) != VK_SUCCESS) {
    throw std::runtime_error("failed to create mesh pipeline layout");
  }

  VkGraphicsPipelineCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pi.stageCount = 2;
  pi.pStages = stages;
  pi.pVertexInputState = &vi;
  pi.pInputAssemblyState = &ia;
  pi.pViewportState = &vp;
  pi.pRasterizationState = &rs;
  pi.pMultisampleState = &ms;
  pi.pColorBlendState = &cb;
  pi.pDepthStencilState = &ds;
  pi.pDynamicState = &dynState;
  pi.layout = meshPipelineLayout;
  pi.renderPass = offscreen.renderPass;
  pi.subpass = 0;

  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &meshPipeline) != VK_SUCCESS) {
    throw std::runtime_error("failed to create mesh pipeline");
  }
  if (wireframeAllowed) {
    rs.polygonMode = VK_POLYGON_MODE_LINE;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                  &wirePipeline) != VK_SUCCESS)
      wirePipeline = VK_NULL_HANDLE; // optional view mode
    rs.polygonMode = VK_POLYGON_MODE_FILL;
  }

  try {
    VkShaderModule surface[2] = {
        LoadShader("assets/shaders/vulkan/scene_surface.vert.spv"),
        LoadShader("assets/shaders/vulkan/scene_surface.frag.spv")};
    const VkPipelineShaderStageCreateInfo plain[2] = {stages[0], stages[1]};
    stages[0].module = surface[0];
    stages[1].module = surface[1];
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                  &surfacePipeline) != VK_SUCCESS)
      surfacePipeline = VK_NULL_HANDLE;
    const VkBool32 cutout = VK_TRUE; // kCutout in scene_surface.frag
    const VkSpecializationMapEntry entry{0, 0, sizeof(cutout)};
    const VkSpecializationInfo special{1, &entry, sizeof(cutout), &cutout};
    stages[1].pSpecializationInfo = &special;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                  &surfaceCutoutPipeline) != VK_SUCCESS)
      surfaceCutoutPipeline = VK_NULL_HANDLE;
    stages[0] = plain[0];
    stages[1] = plain[1];
    for (VkShaderModule module : surface)
      vkDestroyShaderModule(device, module, nullptr);
  } catch (const std::exception &e) {
    cout << "[Mesh] No surface shader, normal maps are off: " << e.what() << endl;
  }

  // World text & sprites need alpha discard, so they use the full shader.
  stages[1].module = frag;
  // Cut-out surfaces (hair cards, layered clothes): opaque, with alpha test.
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &cutoutPipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create cut-out mesh pipeline");
  cba.blendEnable = VK_TRUE;
  cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.colorBlendOp = VK_BLEND_OP_ADD;
  cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.alphaBlendOp = VK_BLEND_OP_ADD;
  ds.depthWriteEnable = VK_FALSE;
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &worldTextPipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create world text pipeline");

  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
  if (opaqueFrag != VK_NULL_HANDLE)
    vkDestroyShaderModule(device, opaqueFrag, nullptr);

  // NPR outline: depth-tested hull drawn in a batched pass after all opaque
  // meshes. Disabling depth writes allows mobile GPUs (Mali Early-ZS) to
  // reject occluded outline fragments before running scene_outline.frag's
  // normal-based discard, while all outline pixels share one flat colour.
  cba.blendEnable = VK_FALSE;
  ds.depthWriteEnable = VK_FALSE;
  stages[0].module =
      LoadShader("assets/shaders/vulkan/scene_outline.vert.spv");
  stages[1].module =
      LoadShader("assets/shaders/vulkan/scene_outline.frag.spv");
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &outlinePipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create NPR outline pipeline");
  vkDestroyShaderModule(device, stages[0].module, nullptr);
  vkDestroyShaderModule(device, stages[1].module, nullptr);
}

void SceneRenderer::InitWhiteTexture() {
  InitPixelTexture(0xFFFFFFFFu, whiteImage, whiteMemory, whiteView,
                   whiteDescriptor);
  // RGBA8 (128, 128, 255, 255), little endian.
  InitPixelTexture(0xFFFF8080u, flatNormalImage, flatNormalMemory,
                   flatNormalView, flatNormalDescriptor);
}

void SceneRenderer::InitPixelTexture(uint32_t pixel, VkImage &image,
                                     VkDeviceMemory &memory, VkImageView &view,
                                     VkDescriptorSet &descriptor) {
  if (device == VK_NULL_HANDLE || descriptor != VK_NULL_HANDLE)
    return;

  const VkDeviceSize imageSize = 4;

  // Staging buffer
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory stagingMem = VK_NULL_HANDLE;
  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = imageSize;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VK_CHECK_RESULT(vkCreateBuffer(device, &bi, nullptr, &staging));
  VkMemoryRequirements mr;
  vkGetBufferMemoryRequirements(device, staging, &mr);
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = mr.size;
  ai.memoryTypeIndex = findMemoryType(mr.memoryTypeBits,
                                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  VK_CHECK_RESULT(vkAllocateMemory(device, &ai, nullptr, &stagingMem));
  VK_CHECK_RESULT(vkBindBufferMemory(device, staging, stagingMem, 0));
  void *map = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, stagingMem, 0, imageSize, 0, &map));
  std::memcpy(map, &pixel, (size_t)imageSize);
  vkUnmapMemory(device, stagingMem);

  // Image
  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.extent = {1, 1, 1};
  ici.mipLevels = 1;
  ici.arrayLayers = 1;
  ici.format = VK_FORMAT_R8G8B8A8_UNORM;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  VK_CHECK_RESULT(vkCreateImage(device, &ici, nullptr, &image));
  vkGetImageMemoryRequirements(device, image, &mr);
  ai.allocationSize = mr.size;
  ai.memoryTypeIndex =
      findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VK_CHECK_RESULT(vkAllocateMemory(device, &ai, nullptr, &memory));
  VK_CHECK_RESULT(vkBindImageMemory(device, image, memory, 0));

  // Upload (same UNDEFINED->TRANSFER_DST->SHADER_READ dance as TextureManager)
  VkCommandBufferAllocateInfo cba{};
  cba.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  cba.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cba.commandPool = commandPool;
  cba.commandBufferCount = 1;
  VkCommandBuffer cmd = VK_NULL_HANDLE;
  VK_CHECK_RESULT(vkAllocateCommandBuffers(device, &cba, &cmd));
  VkCommandBufferBeginInfo cbi{};
  cbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  cbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  VK_CHECK_RESULT(vkBeginCommandBuffer(cmd, &cbi));
  VkImageMemoryBarrier toDst{};
  toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toDst.image = image;
  toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  toDst.subresourceRange.levelCount = 1;
  toDst.subresourceRange.layerCount = 1;
  toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &toDst);
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {1, 1, 1};
  vkCmdCopyBufferToImage(cmd, staging, image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  VkImageMemoryBarrier toShader = toDst;
  toShader.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  toShader.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  toShader.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  toShader.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &toShader);
  VK_CHECK_RESULT(vkEndCommandBuffer(cmd));
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &cmd;
  VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submit, VK_NULL_HANDLE));
  VK_CHECK_RESULT(vkQueueWaitIdle(graphicsQueue));
  vkFreeCommandBuffers(device, commandPool, 1, &cmd);

  VkImageViewCreateInfo vci{};
  vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vci.image = image;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = VK_FORMAT_R8G8B8A8_UNORM;
  vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  vci.subresourceRange.levelCount = 1;
  vci.subresourceRange.layerCount = 1;
  VK_CHECK_RESULT(vkCreateImageView(device, &vci, nullptr, &view));

  descriptor = ImGui_ImplVulkan_AddTexture(
      EnsureDynamicSampler(), view,
      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

  vkDestroyBuffer(device, staging, nullptr);
  vkFreeMemory(device, stagingMem, nullptr);
}

VkDescriptorSet
SceneRenderer::ResolveTextureDescriptor(const std::string &path) {
  if (path.empty())
    return whiteDescriptor;
  VkDescriptorSet ds = textureManager.GetTextureDescriptor(path);
  return ds != VK_NULL_HANDLE ? ds : whiteDescriptor;
}

// Same convention as the key light below / ForwardFromEuler further down.
static glm::vec3 ForwardFromEulerDeg(const glm::vec3 &rotDeg) {
  const float pitch = glm::radians(rotDeg.x);
  const float yaw = glm::radians(rotDeg.y - 90.0f);
  return glm::normalize(glm::vec3(std::cos(yaw) * std::cos(pitch),
                                  std::sin(pitch),
                                  std::sin(yaw) * std::cos(pitch)));
}

void SceneRenderer::DrawMeshes(VkCommandBuffer cmd, const glm::mat4 &view,
                               const glm::mat4 &proj, bool drawMarkers,
                               bool drawWireframe) {
  if (meshPipeline == VK_NULL_HANDLE)
    return;
  const glm::mat4 viewProj = proj * view;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, meshPipeline);

  // 1. Scan for the first active Light GameObject in the scene
  const Mesh3D *lightMesh = nullptr;
  size_t lightIndex = 0;
  for (size_t i = 0; i < meshes3d.size(); ++i) {
    if (meshes3d[i].isLight) {
      lightMesh = &meshes3d[i];
      lightIndex = i;
      break;
    }
  }

  // 2. Prepare the light parameters (fallback to global sun if no light object)
  glm::vec3 posOrDir{0.0f};
  glm::vec3 lightColor{1.0f, 0.96f, 0.88f};
  glm::vec3 lightDir{0.0f, 0.0f, -1.0f}; // spotlight forward vector
  float intensity = 0.90f;
  int type = 0; // 0 = Directional, 1 = Point, 2 = Spotlight
  float range = 10.0f;
  float spotAngleRad = glm::radians(15.0f);
  float spotCosOuter = std::cos(glm::radians(15.0f));
  float gamma = 1.05f;

  if (lightMesh) {
    lightColor = lightMesh->lightColor;
    intensity = lightMesh->lightIntensity;
    type = lightMesh->lightType;
    range = lightMesh->lightRange;
    spotAngleRad = glm::radians(lightMesh->lightSpotAngle * 0.5f);
    spotCosOuter = std::cos(glm::radians(lightMesh->lightSpotAngle * 0.5f));
    gamma = lightMesh->lightGamma;

    // Compute light forward direction from Euler rotation (degrees)
    float pitch = glm::radians(lightMesh->userRotation.x);
    float yaw = glm::radians(lightMesh->userRotation.y - 90.0f);
    glm::vec3 forward;
    forward.x = std::cos(yaw) * std::cos(pitch);
    forward.y = std::sin(pitch);
    forward.z = std::sin(yaw) * std::cos(pitch);
    lightDir = Mesh3DLocalDirToWorld(lightIndex, forward);

    if (type == 0) { // Directional
      // Shader expects direction pointing TOWARD the light source
      posOrDir = -lightDir;
    } else { // Point or Spotlight
      posOrDir = GetMesh3DWorldPosition(lightIndex);
    }
  } else {
    // Fallback global directional light
    posOrDir = glm::normalize(sunLight.direction);
    intensity = sunLight.intensity;
    lightColor = sunLight.color;
  }

  // Per-pass uniforms (camera + light), bound once as set 1.
  MeshSceneUniforms su;
  su.viewProj = viewProj;
  su.lightPosOrDir = glm::vec4(posOrDir, intensity);
  su.lightColorType = glm::vec4(lightColor, (float)type);
  su.lightDir = glm::vec4(lightDir, 0.0f);
  su.lightParams = glm::vec4(range, spotAngleRad, gamma, spotCosOuter);
  // Eye position from the matrix: the camera centre projects to w = 0, so
  // it is inverse(viewProj) * (0, 0, 1, 0) after the homogeneous divide.
  // An orthographic view has no such point: its w row is (0, 0, 0, 1), and the
  // same product is the view direction instead.
  const glm::mat4 invViewProj = glm::inverse(viewProj);
  const glm::vec4 eye = invViewProj * glm::vec4(0, 0, 1, 0);
  const bool orthoView = viewProj[0][3] == 0.0f && viewProj[1][3] == 0.0f &&
                         viewProj[2][3] == 0.0f;
  glm::vec3 cameraPos(0.0f), orthoForward(0.0f);
  if (orthoView) {
    orthoForward = glm::normalize(glm::vec3(eye));
    cameraPos = glm::vec3(invViewProj[3]) - orthoForward * 1.0e4f;
    // Distance a 60 degree camera would have to show the same height; keeps
    // the outline as wide as in the perspective view.
    const float halfHeight =
        1.0f / glm::length(glm::vec3(viewProj[0][1], viewProj[1][1],
                                     viewProj[2][1]));
    su.lightDir.w = halfHeight * 1.732f;
  } else if (std::abs(eye.w) > 1e-8f) {
    cameraPos = glm::vec3(eye) / eye.w;
  }
  const bool nprOn = npr.enabled;
  const bool outlineOn =
      nprOn && npr.outline && npr.outlineWidth > 0.0f && !drawWireframe &&
      outlinePipeline != VK_NULL_HANDLE;
  su.cameraPos = glm::vec4(cameraPos, nprOn ? 1.0f : 0.0f);
  su.npr = glm::vec4((float)npr.bands, npr.softness,
                     npr.specular ? npr.specularSize : 0.0f,
                     npr.specularStrength);
  su.nprShadow = glm::vec4(npr.shadowColor, npr.rim ? npr.rimWidth : 0.0f);
  su.nprRim = glm::vec4(npr.rimColor, npr.rimStrength);
  su.nprOutline = glm::vec4(npr.outlineColor, outlineOn ? npr.outlineWidth : 0);
  su.fogColor = glm::vec4(fog.color, fog.enabled ? (float)fog.mode + 1.0f : 0.0f);
  // View depth of the far plane (z_ndc = 1), for any projection passed in.
  float farPlane = orthoView ? (proj[3][2] - 1.0f) / proj[2][2]
                             : proj[3][2] / (proj[2][2] + 1.0f);
  if (!std::isfinite(farPlane) || farPlane <= 0.0f)
    farPlane = 1.0e9f; // infinite projection: nothing is cut off
  su.fogParams = glm::vec4(fog.density, fog.start, 1.0f / (fog.end - fog.start),
                           farPlane);
  su.fogHeight = glm::vec4(fog.heightFog ? fog.heightDensity : 0.0f,
                           fog.heightBase, fog.heightFalloff,
                           orthoView ? 1.0f : 0.0f);
  // The camera looks down -Z: depth is minus the view matrix's z row.
  su.fogView = -glm::vec4(view[0][2], view[1][2], view[2][2], view[3][2]);
  const ilmeee::Frustum frustum = ilmeee::Frustum::FromViewProj(viewProj);

  // Extra lights (street lamps, torches, ...): every other in-frustum light
  // object with some intensity, nearest to the camera first so the cap drops
  // the far ones. The key light above keeps the old look of one-light scenes.
  {
    struct Candidate {
      size_t index;
      float distance;
      glm::vec3 worldPos;
    };
    std::vector<Candidate> extras;
    extras.reserve(16);
    for (size_t i = 0; i < meshes3d.size(); ++i) {
      const Mesh3D &m = meshes3d[i];
      if (!m.isLight || (lightMesh && i == lightIndex) || !m.visible ||
          m.lightIntensity <= 0.0f)
        continue;
      const glm::vec3 wp = GetMesh3DWorldPosition(i);
      const bool directional = m.lightType == 0;
      if (!directional &&
          !frustum.IntersectsSphere(wp, std::max(m.lightRange, 0.01f)))
        continue;
      extras.push_back({i, glm::length(wp - cameraPos), wp});
    }
    std::sort(extras.begin(), extras.end(),
              [](const Candidate &a, const Candidate &b) {
                return a.distance < b.distance;
              });
#ifdef __ANDROID__
    constexpr int kPlatformMaxExtraLights = 8;
#else
    constexpr int kPlatformMaxExtraLights = kMaxExtraLights;
#endif
    const int n = std::min<int>((int)extras.size(),
                                std::min(kMaxExtraLights, kPlatformMaxExtraLights));
    su.extraLightCount = glm::vec4((float)n, 0.0f, 0.0f, 0.0f);
    for (int k = 0; k < n; ++k) {
      const Candidate &c = extras[(size_t)k];
      const Mesh3D &m = meshes3d[c.index];
      const glm::vec3 fwd =
          Mesh3DLocalDirToWorld(c.index, ForwardFromEulerDeg(m.userRotation));
      const bool directional = m.lightType == 0;
      su.extraPosRange[k] =
          glm::vec4(directional ? -fwd : c.worldPos,
                    directional ? 0.0f : std::max(m.lightRange, 0.01f));
      su.extraColor[k] = glm::vec4(m.lightColor, m.lightIntensity);
      su.extraDirCone[k] = glm::vec4(
          fwd, m.lightType == 2
                   ? std::cos(glm::radians(m.lightSpotAngle * 0.5f))
                   : -2.0f);
    }
  }
  std::memcpy(meshSceneUboMapped, &su, sizeof(su));
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          meshPipelineLayout, 1, 1, &meshSceneSet, 0, nullptr);
  // Surface maps: most meshes have none and keep these for the whole pass.
  VkDescriptorSet boundMaps[2] = {flatNormalDescriptor, whiteDescriptor};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          meshPipelineLayout, 2, 2, boundMaps, 0, nullptr);

  // 3. Cull, sort, and render meshes in the scene.
  //    Opaque meshes go first, front-to-back (maximizing Early-Z rejection),
  //    followed by a single batched NPR outline pass, then blended objects
  //    (text, sprites) far-to-near.
  const auto blended = [&](size_t i) {
    return meshes3d[i].isWorldText || meshes3d[i].isSprite;
  };
  const size_t meshCount = meshes3d.size();
  drawOrderScratch_.clear();
  drawOrderScratch_.reserve(meshCount);
  outlineListScratch_.clear();
  viewDepthScratch_.assign(meshCount, 0.0f);
  if (worldModelScratch_.size() < meshCount)
    worldModelScratch_.resize(meshCount);

  size_t culledCount = 0;
  for (size_t i = 0; i < meshCount; ++i) {
    const Mesh3D &m = meshes3d[i];
    if (m.indexCount == 0)
      continue;
    if (!drawMarkers && (m.isLight || m.isCamera || m.isAudioEmitter))
      continue;
    // 2D view: the dashed frame shows an orthographic camera; its body would
    // sit on top of whatever is in the middle of the picture.
    if (orthoView && m.isCamera && m.camProjection == 1)
      continue;
    if (m.isWorldText && (!m.worldText.visible || m.worldText.color.a <= 0))
      continue;
    if (!m.visible)
      continue; // hidden from scripts / MCP / Inspector

    glm::mat4 worldModel = GetMesh3DWorldModel(i);
    if (m.isCamera) {
      // The marker looks where the camera looks (yaw is mirrored there, see
      // Mesh3DLocalDirToWorld).
      const glm::vec3 fwd =
          Mesh3DLocalDirToWorld(i, ForwardFromEulerDeg(m.userRotation));
      const glm::vec3 worldUp = std::fabs(fwd.y) > 0.999f
                                    ? glm::vec3(0.0f, 0.0f, 1.0f)
                                    : glm::vec3(0.0f, 1.0f, 0.0f);
      const glm::vec3 right = glm::normalize(glm::cross(fwd, worldUp));
      const glm::vec3 up = glm::cross(right, fwd);
      worldModel =
          glm::mat4(glm::vec4(right * glm::length(glm::vec3(worldModel[0])), 0),
                    glm::vec4(up * glm::length(glm::vec3(worldModel[1])), 0),
                    glm::vec4(-fwd * glm::length(glm::vec3(worldModel[2])), 0),
                    worldModel[3]);
    }
    worldModelScratch_[i] = worldModel;

    // Skinned/animated meshes can deform outside bind-pose bounds; keep them.
    const bool hasBounds = m.aabbMin != m.aabbMax;
    const bool dynamicDeform = !m.skeleton.empty() || m.poseActive;
    if (hasBounds && !dynamicDeform &&
        !frustum.IntersectsOBB(worldModel, m.aabbMin, m.aabbMax)) {
      ++culledCount;
      continue;
    }

    drawOrderScratch_.push_back(i);
    const bool isBlended = blended(i);
    const glm::vec3 p =
        isBlended ? GetMesh3DWorldPosition(i)
                  : glm::vec3(worldModel *
                              glm::vec4(0.5f * (m.aabbMin + m.aabbMax), 1.0f));
    const float d = orthoView ? glm::dot(p, orthoForward)
                              : (viewProj * glm::vec4(p, 1.0f)).w;
    viewDepthScratch_[i] = isBlended ? std::round(d * 1000.0f) : d;
  }

  std::stable_sort(drawOrderScratch_.begin(), drawOrderScratch_.end(),
                   [&](size_t a, size_t b) {
                     const bool ba = blended(a), bb = blended(b);
                     if (ba != bb)
                       return !ba; // opaque before blended
                     return ba ? (viewDepthScratch_[a] > viewDepthScratch_[b])
                               : (viewDepthScratch_[a] < viewDepthScratch_[b]);
                   });

  lastDrawnMeshCount_ = drawOrderScratch_.size();
  lastCulledMeshCount_ = culledCount;

  VkPipeline boundPipeline = VK_NULL_HANDLE;
  VkDescriptorSet boundTex = VK_NULL_HANDLE;
  auto bindPipeline = [&](VkPipeline pipe) {
    if (pipe != boundPipeline) {
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
      boundPipeline = pipe;
    }
  };
  auto flushOutlines = [&]() {
    if (!outlineOn || outlineListScratch_.empty())
      return;
    bindPipeline(outlinePipeline);
    VkDeviceSize offsets[] = {0};
    MeshPushConstants pc{};
    for (size_t oi : outlineListScratch_) {
      const Mesh3D &om = meshes3d[oi];
      pc.model = worldModelScratch_[oi];
      vkCmdBindVertexBuffers(cmd, 0, 1, &om.vertexBuffer, offsets);
      vkCmdBindIndexBuffer(cmd, om.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
      const auto drawHull = [&](uint32_t first, uint32_t indexCount, float cutoff,
                                VkDescriptorSet tex) {
        pc.material = glm::vec4(0.0f, 0.0f, 0.0f, cutoff);
        if (tex != boundTex) {
          vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  meshPipelineLayout, 0, 1, &tex, 0, nullptr);
          boundTex = tex;
        }
        vkCmdPushConstants(cmd, meshPipelineLayout,
                           VK_SHADER_STAGE_VERTEX_BIT |
                               VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(MeshPushConstants), &pc);
        vkCmdDrawIndexed(cmd, indexCount, 1, first, 0, 0);
      };
      if (std::none_of(om.submeshes.begin(), om.submeshes.end(), IsCutout)) {
        drawHull(0, om.indexCount, 0.0f, whiteDescriptor);
        continue;
      }
      for (const SubMesh &sm : om.submeshes)
        if (sm.indexCount)
          drawHull(sm.indexOffset, sm.indexCount, IsCutout(sm) ? sm.alphaCutoff : 0.0f,
                   IsCutout(sm) ? sm.textureDescriptor : whiteDescriptor);
    }
    outlineListScratch_.clear();
  };

  bool outlinesFlushed = false;
  for (size_t mi : drawOrderScratch_) {
    const Mesh3D &m = meshes3d[mi];
    const bool isBlended = blended(mi);
    if (isBlended && !outlinesFlushed) {
      flushOutlines();
      outlinesFlushed = true;
    }
    const bool wire = drawWireframe && wirePipeline != VK_NULL_HANDLE;
    bindPipeline(isBlended ? worldTextPipeline
                 : wire    ? wirePipeline
                     : meshPipeline);
    MeshPushConstants pc;
    pc.model = worldModelScratch_[mi];
    // Light sources draw as a solid sphere in their light colour, audio
    // markers in a fixed cyan (material mode 3 = solid unlit).
    const bool solid = m.isLight || m.isAudioEmitter;
    const glm::vec3 solidColor =
        m.isLight ? m.lightColor : glm::vec3(0.35f, 0.80f, 1.0f);

    VkDeviceSize offsets[] = {0};
    vkCmdBindVertexBuffers(cmd, 0, 1, &m.vertexBuffer, offsets);
    vkCmdBindIndexBuffer(cmd, m.indexBuffer, 0, VK_INDEX_TYPE_UINT32);

    // texMode: 0 untextured, 1 textured (lit), 2 textured unlit (video),
    // 6 sprite (unlit, blended by the image's alpha).
    auto drawRange = [&](uint32_t indexOffset, uint32_t indexCount,
                         const glm::vec3 &diffuse, float texMode,
                         VkDescriptorSet tex, const SubMesh *maps = nullptr) {
      pc.surface = maps ? maps->surface : glm::vec4(0.0f);
      if (maps) {
        const VkDescriptorSet sets[2] = {
            maps->normalDescriptor ? maps->normalDescriptor : flatNormalDescriptor,
            maps->ormDescriptor ? maps->ormDescriptor : whiteDescriptor};
        if (sets[0] != boundMaps[0] || sets[1] != boundMaps[1]) {
          vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  meshPipelineLayout, 2, 2, sets, 0, nullptr);
          boundMaps[0] = sets[0];
          boundMaps[1] = sets[1];
        }
      }
      pc.material = solid ? glm::vec4(solidColor, 3.0f)
                          : glm::vec4(diffuse * m.tint, texMode);
      VkDescriptorSet ds = (tex != VK_NULL_HANDLE) ? tex : whiteDescriptor;
      if (ds != boundTex) {
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                meshPipelineLayout, 0, 1, &ds, 0, nullptr);
        boundTex = ds;
      }
      vkCmdPushConstants(cmd, meshPipelineLayout,
                         VK_SHADER_STAGE_VERTEX_BIT |
                             VK_SHADER_STAGE_FRAGMENT_BIT,
                         0, sizeof(MeshPushConstants), &pc);
      vkCmdDrawIndexed(cmd, indexCount, 1, indexOffset, 0, 0);
    };

    // One draw per surface (submesh) so each binds its own texture. Older
    // meshes with no submeshes fall back to a single untextured draw.
    if (m.isWorldText) {
      drawRange(0, m.indexCount, glm::vec3(m.worldText.color),
                4.0f + m.worldText.color.a,
                GetDynamicTextureDescriptor(worldTextFontTexture));
    } else if (m.submeshes.empty()) {
      drawRange(0, m.indexCount, glm::vec3(0.84f, 0.80f, 0.74f), 0.0f,
                whiteDescriptor);
    } else {
      for (size_t si = 0; si < m.submeshes.size(); ++si) {
        const SubMesh &sm = m.submeshes[si];
        if (sm.indexCount == 0)
          continue;
        // A playing video replaces the surface's texture.
        if (m.videoTexture != VK_NULL_HANDLE &&
            (m.video.surface < 0 || m.video.surface == (int)si)) {
          if (!isBlended && !wire)
            bindPipeline(meshPipeline);
          drawRange(sm.indexOffset, sm.indexCount, glm::vec3(1.0f),
                    m.video.unlit ? 2.0f : 1.0f, m.videoTexture);
          continue;
        }
        const bool cutout = !isBlended && IsCutout(sm);
        const VkPipeline surface =
            cutout ? surfaceCutoutPipeline : surfacePipeline;
        const bool mapped = !isBlended && !wire && !solid &&
                            surface != VK_NULL_HANDLE &&
                            sm.surface.x > 0.0f && sm.hasTexture &&
                            sm.texturePath == sm.surfaceAlbedo;
        if (!isBlended && !wire)
          bindPipeline(mapped   ? surface
                       : cutout ? cutoutPipeline
                                : meshPipeline);
        drawRange(sm.indexOffset, sm.indexCount, sm.diffuse,
                  m.isSprite      ? 6.0f
                  : cutout        ? 1.0f + 0.4f * sm.alphaCutoff
                  : sm.hasTexture ? 1.0f
                                  : 0.0f,
                  sm.textureDescriptor, mapped ? &sm : nullptr);
      }
    }

    // Queue NPR ink outline for the batched post-opaque pass.
    if (outlineOn && !isBlended && !m.isLight && !m.isCamera &&
        !m.isAudioEmitter) {
      outlineListScratch_.push_back(mi);
    }
  }
  if (!outlinesFlushed)
    flushOutlines();
}

bool SceneRenderer::UploadMeshBuffers(Mesh3D &mesh,
                                      const std::vector<MeshVertex> &verts,
                                      const std::vector<uint32_t> &indices) {
  if (device == VK_NULL_HANDLE || verts.empty() || indices.empty())
    return false;

  auto makeBuf = [&](VkDeviceSize size, VkBufferUsageFlags usage,
                     VkBuffer &outBuf, VkDeviceMemory &outMem) -> bool {
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bi, nullptr, &outBuf) != VK_SUCCESS)
      return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(device, outBuf, &mr);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMemoryType(
        mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(device, &ai, nullptr, &outMem) != VK_SUCCESS)
      return false;
    VK_CHECK_RESULT(vkBindBufferMemory(device, outBuf, outMem, 0));
    return true;
  };

  VkDeviceSize vSize = sizeof(MeshVertex) * verts.size();
  if (!makeBuf(vSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, mesh.vertexBuffer,
               mesh.vertexMemory))
    return false;
  void *vmap = nullptr;
  if (vkMapMemory(device, mesh.vertexMemory, 0, vSize, 0, &vmap) != VK_SUCCESS)
    return false;
  std::memcpy(vmap, verts.data(), (size_t)vSize);
  vkUnmapMemory(device, mesh.vertexMemory);

  VkDeviceSize iSize = sizeof(uint32_t) * indices.size();
  if (!makeBuf(iSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, mesh.indexBuffer,
               mesh.indexMemory))
    return false;
  void *imap = nullptr;
  if (vkMapMemory(device, mesh.indexMemory, 0, iSize, 0, &imap) != VK_SUCCESS)
    return false;
  std::memcpy(imap, indices.data(), (size_t)iSize);
  vkUnmapMemory(device, mesh.indexMemory);

  mesh.indexCount = (uint32_t)indices.size();

  // Default surface + pickable CPU geometry for callers that didn't set them
  // (primitives). PMX/OBJ loaders populate these before calling, so the
  // guards below leave their richer data intact.
  if (mesh.submeshes.empty()) {
    SubMesh sm;
    sm.indexCount = (uint32_t)indices.size();
    sm.name = "Surface";
    mesh.submeshes.push_back(std::move(sm));
  }
  if (mesh.cpuPositions.empty()) {
    mesh.cpuPositions.resize(verts.size());
    for (size_t i = 0; i < verts.size(); ++i)
      mesh.cpuPositions[i] = verts[i].pos;
    mesh.cpuIndices = indices;
  }
  return true;
}

void SceneRenderer::DestroyMesh(Mesh3D &mesh) {
  if (mesh.vertexBuffer != VK_NULL_HANDLE)
    vkDestroyBuffer(device, mesh.vertexBuffer, nullptr);
  if (mesh.vertexMemory != VK_NULL_HANDLE)
    vkFreeMemory(device, mesh.vertexMemory, nullptr);
  if (mesh.indexBuffer != VK_NULL_HANDLE)
    vkDestroyBuffer(device, mesh.indexBuffer, nullptr);
  if (mesh.indexMemory != VK_NULL_HANDLE)
    vkFreeMemory(device, mesh.indexMemory, nullptr);
  mesh.vertexBuffer = VK_NULL_HANDLE;
  mesh.vertexMemory = VK_NULL_HANDLE;
  mesh.indexBuffer = VK_NULL_HANDLE;
  mesh.indexMemory = VK_NULL_HANDLE;
  mesh.indexCount = 0;
  // Texture descriptors are owned by TextureManager (or the white fallback),
  // so we only drop our references here, never destroy them.
  mesh.submeshes.clear();
  mesh.cpuPositions.clear();
  mesh.cpuIndices.clear();
}

namespace {
// Dedup key over (position, texcoord, normal) indices so distinct UVs at a
// shared position produce distinct vertices.
struct VNKey {
  int32_t v;
  int32_t t;
  int32_t n;
  bool operator==(const VNKey &o) const noexcept {
    return v == o.v && t == o.t && n == o.n;
  }
};
struct VNKeyHash {
  size_t operator()(const VNKey &k) const noexcept {
    uint64_t h = 1469598103934665603ull; // FNV-1a over the three indices
    for (int32_t x : {k.v, k.t, k.n}) {
      h ^= (uint64_t)(uint32_t)x;
      h *= 1099511628211ull;
    }
    return (size_t)h;
  }
};

// Parse "v/t/n" or "v//n" or "v/t" or "v". Returns false on empty.
bool parseFaceVert(const char *s, int &vi, int &ti, int &ni) {
  vi = ti = ni = 0;
  if (!*s)
    return false;
  char *end = nullptr;
  vi = (int)std::strtol(s, &end, 10);
  if (end == s)
    return false;
  if (*end == '/') {
    s = end + 1;
    if (*s != '/') {
      ti = (int)std::strtol(s, &end, 10);
    } else {
      end = const_cast<char *>(s);
    }
    if (*end == '/') {
      s = end + 1;
      ni = (int)std::strtol(s, &end, 10);
    }
  }
  return true;
}
} // namespace

bool SceneRenderer::LoadObjMesh(const std::string &path) {
  if (device == VK_NULL_HANDLE) {
    cout << "[OBJ] Vulkan context not ready, deferring load: " << path << endl;
    return false;
  }

  std::ifstream in(path);
  if (!in.is_open()) {
    cout << "[OBJ] Failed to open: " << path << endl;
    return false;
  }

  std::vector<glm::vec3> positions;
  std::vector<glm::vec3> normals;
  std::vector<glm::vec2> texcoords;
  positions.reserve(50000);
  normals.reserve(50000);
  texcoords.reserve(50000);

  std::vector<MeshVertex> outVerts;
  std::vector<uint32_t> outIndices;
  outVerts.reserve(60000);
  outIndices.reserve(150000);

  std::unordered_map<VNKey, uint32_t, VNKeyHash> dedup;
  dedup.reserve(60000);

  glm::vec3 mn(std::numeric_limits<float>::max());
  glm::vec3 mx(-std::numeric_limits<float>::max());

  std::string line;
  line.reserve(256);
  while (std::getline(in, line)) {
    if (line.empty())
      continue;
    if (line[0] == 'v' && line.size() > 1) {
      if (line[1] == ' ') {
        glm::vec3 p;
        if (std::sscanf(line.c_str() + 2, "%f %f %f", &p.x, &p.y, &p.z) == 3) {
          positions.push_back(p);
          mn = glm::min(mn, p);
          mx = glm::max(mx, p);
        }
      } else if (line[1] == 'n' && line.size() > 2 && line[2] == ' ') {
        glm::vec3 n;
        if (std::sscanf(line.c_str() + 3, "%f %f %f", &n.x, &n.y, &n.z) == 3) {
          normals.push_back(n);
        }
      } else if (line[1] == 't' && line.size() > 2 && line[2] == ' ') {
        glm::vec2 t;
        if (std::sscanf(line.c_str() + 3, "%f %f", &t.x, &t.y) >= 2) {
          texcoords.push_back(t);
        }
      }
    } else if (line[0] == 'f' && line.size() > 2 && line[1] == ' ') {
      // Tokenize face entries
      const char *p = line.c_str() + 2;
      int faceIdx[16];
      int faceCount = 0;
      while (*p && faceCount < 16) {
        while (*p == ' ' || *p == '\t')
          ++p;
        if (!*p || *p == '\r' || *p == '\n')
          break;
        int vi = 0, ti = 0, ni = 0;
        if (!parseFaceVert(p, vi, ti, ni))
          break;
        // advance past current token
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n')
          ++p;
        // resolve negative indices
        int vIndex = (vi > 0) ? (vi - 1) : ((int)positions.size() + vi);
        int nIndex =
            (ni > 0) ? (ni - 1) : ((ni < 0) ? (int)normals.size() + ni : -1);
        int tIndex =
            (ti > 0) ? (ti - 1) : ((ti < 0) ? (int)texcoords.size() + ti : -1);
        if (vIndex < 0 || vIndex >= (int)positions.size())
          break;
        VNKey k{vIndex, tIndex, nIndex};
        uint32_t outIdx;
        auto it = dedup.find(k);
        if (it == dedup.end()) {
          MeshVertex mv;
          mv.pos = positions[vIndex];
          if (nIndex >= 0 && nIndex < (int)normals.size())
            mv.normal = normals[nIndex];
          else
            mv.normal = glm::vec3(0.0f, 1.0f, 0.0f);
          if (tIndex >= 0 && tIndex < (int)texcoords.size()) {
            // OBJ uses a bottom-left UV origin; flip V for Vulkan's top-left.
            mv.uv = glm::vec2(texcoords[tIndex].x, 1.0f - texcoords[tIndex].y);
          }
          outIdx = (uint32_t)outVerts.size();
          outVerts.push_back(mv);
          dedup.emplace(k, outIdx);
        } else {
          outIdx = it->second;
        }
        faceIdx[faceCount++] = (int)outIdx;
      }
      // Fan-triangulate
      for (int i = 1; i + 1 < faceCount; ++i) {
        outIndices.push_back((uint32_t)faceIdx[0]);
        outIndices.push_back((uint32_t)faceIdx[i]);
        outIndices.push_back((uint32_t)faceIdx[i + 1]);
      }
    }
  }

  if (outVerts.empty() || outIndices.empty()) {
    cout << "[OBJ] No geometry parsed from " << path << endl;
    return false;
  }

  // If the file had no normals, derive flat normals so lighting works.
  if (normals.empty()) {
    std::vector<glm::vec3> accum(outVerts.size(), glm::vec3(0.0f));
    for (size_t i = 0; i + 2 < outIndices.size(); i += 3) {
      uint32_t a = outIndices[i + 0];
      uint32_t b = outIndices[i + 1];
      uint32_t c = outIndices[i + 2];
      glm::vec3 e1 = outVerts[b].pos - outVerts[a].pos;
      glm::vec3 e2 = outVerts[c].pos - outVerts[a].pos;
      glm::vec3 n = glm::cross(e1, e2);
      accum[a] += n;
      accum[b] += n;
      accum[c] += n;
    }
    for (size_t i = 0; i < outVerts.size(); ++i) {
      glm::vec3 n = accum[i];
      float len = glm::length(n);
      outVerts[i].normal = (len > 1e-8f) ? (n / len) : glm::vec3(0, 1, 0);
    }
  }

  Mesh3D mesh;
  mesh.path = path;
  mesh.aabbMin = mn;
  mesh.aabbMax = mx;

  // Auto-fit: center the mesh on origin and scale so its longest axis
  // is ~1.5 units. Keeps the default camera placement (0,1.6,3) from
  // staring into the inside of a giant model.
  glm::vec3 center = (mn + mx) * 0.5f;
  glm::vec3 extent = mx - mn;
  float longest = std::max(extent.x, std::max(extent.y, extent.z));
  float fitScale = (longest > 1e-6f) ? (1.5f / longest) : 1.0f;
  glm::mat4 M(1.0f);
  M = glm::scale(M, glm::vec3(fitScale));
  M = glm::translate(M, -center);
  mesh.autoFit = M;
  mesh.vertexCount = (uint32_t)outVerts.size();

  // OBJ has no material grouping here yet — one surface over the whole mesh.
  {
    SubMesh sm;
    sm.indexCount = (uint32_t)outIndices.size();
    sm.name = "Surface";
    mesh.submeshes.push_back(std::move(sm));
  }
  mesh.cpuPositions.resize(outVerts.size());
  for (size_t i = 0; i < outVerts.size(); ++i)
    mesh.cpuPositions[i] = outVerts[i].pos;
  mesh.cpuIndices = outIndices;

  if (!UploadMeshBuffers(mesh, outVerts, outIndices)) {
    cout << "[OBJ] Failed to upload mesh buffers" << endl;
    DestroyMesh(mesh);
    return false;
  }

  cout << "[OBJ] Loaded " << path << " — verts: " << outVerts.size()
       << ", tris: " << (outIndices.size() / 3) << endl;
  // Derive a display name from the file stem.
  std::string stem = path;
  size_t slash = stem.find_last_of("/\\");
  if (slash != std::string::npos)
    stem = stem.substr(slash + 1);
  size_t dot = stem.find_last_of('.');
  if (dot != std::string::npos)
    stem = stem.substr(0, dot);
  mesh.displayName = stem.empty() ? "Mesh" : stem;
  meshes3d.push_back(std::move(mesh));
  return true;
}

// ---------------------------------------------------------------------------
// PMX (MikuMikuDance) model loading
// ---------------------------------------------------------------------------

bool SceneRenderer::LoadPMXMesh(const std::string &path) {
  if (device == VK_NULL_HANDLE) {
    cout << "[PMX] Vulkan context not ready, deferring load: " << path << endl;
    return false;
  }

  pmx::PMXModel pmxModel;
  if (!pmx::LoadPMX(path, pmxModel)) {
    cout << "[PMX] Failed to parse: " << path << endl;
    return false;
  }

  if (pmxModel.vertices.empty() || pmxModel.indices.empty()) {
    cout << "[PMX] No geometry in: " << path << endl;
    return false;
  }

  // Convert PMX vertices to engine MeshVertex (pos + normal + uv).
  // PMX uses a left-handed coordinate system (Y-up, Z-forward);
  // our engine is right-handed (Y-up, Z-toward-viewer). We negate Z
  // to convert, and also reverse winding order. PMX UVs already use the
  // DirectX/Vulkan top-left origin, so they are kept as-is.
  std::vector<MeshVertex> outVerts(pmxModel.vertices.size());
  glm::vec3 mn(std::numeric_limits<float>::max());
  glm::vec3 mx(-std::numeric_limits<float>::max());

  for (size_t i = 0; i < pmxModel.vertices.size(); ++i) {
    const auto &pv = pmxModel.vertices[i];
    MeshVertex &mv = outVerts[i];
    // Convert left-handed → right-handed: negate Z
    mv.pos = glm::vec3(pv.position.x, pv.position.y, -pv.position.z);
    mv.normal = glm::vec3(pv.normal.x, pv.normal.y, -pv.normal.z);
    mv.uv = pv.uv;
    mn = glm::min(mn, mv.pos);
    mx = glm::max(mx, mv.pos);
  }

  // Reverse winding order (CW → CCW) after Z-negate
  std::vector<uint32_t> outIndices(pmxModel.indices.size());
  for (size_t i = 0; i + 2 < pmxModel.indices.size(); i += 3) {
    outIndices[i + 0] = pmxModel.indices[i + 0];
    outIndices[i + 1] = pmxModel.indices[i + 2]; // swap 1 and 2
    outIndices[i + 2] = pmxModel.indices[i + 1];
  }

  Mesh3D mesh;
  mesh.path = path;
  mesh.aabbMin = mn;
  mesh.aabbMax = mx;
  mesh.vertexCount = (uint32_t)outVerts.size();
  mesh.morphs = ilmeee::MorphsFromPmx(pmxModel);
  mesh.face.Reset(mesh.morphs, mesh.faceSettings);
  mesh.bones = std::move(pmxModel.bones);
  mesh.skinVertices = std::move(pmxModel.vertices);
  for (size_t i = 0; i < mesh.bones.size(); ++i) {
    const auto &bone = mesh.bones[i];
    // PMX bind positions use the same left-handed space as its vertices.
    std::string name = !bone.nameJP.empty() ? bone.nameJP : bone.nameEN;
    if (name.empty()) name = "Bone " + std::to_string(i);
    mesh.skeleton.push_back({name, bone.parentIndex,
        glm::vec3(bone.position.x, bone.position.y, -bone.position.z),
        bone.nameEN != name ? bone.nameEN : std::string()});
    mesh.posedBones.push_back(mesh.skeleton.back().bindPosition);
  }

  // Auto-fit: center + scale to ~1.5 units
  glm::vec3 center = (mn + mx) * 0.5f;
  glm::vec3 extent = mx - mn;
  float longest = std::max(extent.x, std::max(extent.y, extent.z));
  float fitScale = (longest > 1e-6f) ? (1.5f / longest) : 1.0f;
  glm::mat4 M(1.0f);
  M = glm::scale(M, glm::vec3(fitScale));
  M = glm::translate(M, -center);
  mesh.autoFit = M;

  // Build per-material surface ranges ("surfaces" the user can re-texture)
  // and auto-load each material's diffuse texture from the .pmx directory.
  std::string pmxDir;
  {
    size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos)
      pmxDir = path.substr(0, slash);
  }
  auto resolvePmxTexture = [&](int texIndex) -> std::string {
    if (texIndex < 0 || texIndex >= (int)pmxModel.texturePaths.size())
      return "";
    std::string rel = pmxModel.texturePaths[texIndex];
    // PMX stores Windows-style backslash paths; normalize for POSIX.
    for (char &c : rel)
      if (c == '\\')
        c = '/';
    if (rel.empty())
      return "";
    return pmxDir.empty() ? rel : (pmxDir + "/" + rel);
  };

  const uint32_t totalIndices = (uint32_t)outIndices.size();
  uint32_t runningOffset = 0;
  int loadedTextures = 0;
  for (const auto &mat : pmxModel.materials) {
    if (mat.indexCount <= 0)
      continue;
    SubMesh sm;
    sm.indexOffset = runningOffset;
    sm.indexCount = (uint32_t)mat.indexCount;
    runningOffset += (uint32_t)mat.indexCount;
    // Clamp draw range to the actual buffer (defensive against malformed
    // files).
    if (sm.indexOffset >= totalIndices) {
      continue;
    }
    if (sm.indexOffset + sm.indexCount > totalIndices)
      sm.indexCount = totalIndices - sm.indexOffset;
    sm.name = !mat.nameEN.empty() ? mat.nameEN : mat.nameJP;
    if (sm.name.empty())
      sm.name = "Material " + std::to_string(mesh.submeshes.size());
    sm.diffuse = glm::vec3(mat.diffuse);
    std::string texPath = resolvePmxTexture(mat.textureIndex);
    if (!texPath.empty()) {
      VkDescriptorSet ds = textureManager.GetTextureDescriptor(texPath);
      if (ds != VK_NULL_HANDLE) {
        sm.texturePath = texPath;
        sm.textureDescriptor = ds;
        sm.hasTexture = true;
        ++loadedTextures;
      } else {
        cout << "[PMX] Texture not loaded (using diffuse color): " << texPath
             << endl;
      }
    }
    mesh.submeshes.push_back(std::move(sm));
  }
  // Fallback: no usable materials → expose the whole buffer as one surface.
  if (mesh.submeshes.empty()) {
    SubMesh sm;
    sm.indexCount = totalIndices;
    sm.name = "Surface";
    mesh.submeshes.push_back(std::move(sm));
  }

  // CPU copy of geometry for click-picking (indices match the GPU buffer).
  mesh.cpuPositions.resize(outVerts.size());
  for (size_t i = 0; i < outVerts.size(); ++i)
    mesh.cpuPositions[i] = outVerts[i].pos;
  mesh.cpuIndices = outIndices;

  if (!UploadMeshBuffers(mesh, outVerts, outIndices)) {
    cout << "[PMX] Failed to upload mesh buffers" << endl;
    DestroyMesh(mesh);
    return false;
  }

  cout << "[PMX] Loaded " << path << " — verts: " << outVerts.size()
       << ", tris: " << (outIndices.size() / 3)
       << ", bones: " << mesh.bones.size()
       << ", blend shapes: " << mesh.morphs.size()
       << ", surfaces: " << mesh.submeshes.size() << " (" << loadedTextures
       << " textured)" << endl;

  // Derive display name from file stem
  std::string stem = path;
  size_t slash = stem.find_last_of("/\\");
  if (slash != std::string::npos)
    stem = stem.substr(slash + 1);
  size_t dot = stem.find_last_of('.');
  if (dot != std::string::npos)
    stem = stem.substr(0, dot);
  mesh.displayName = stem.empty() ? "PMXModel" : stem;
  meshes3d.push_back(std::move(mesh));
  return true;
}

// ---------------------------------------------------------------------------
// FBX model loading (via vendored ufbx)
// ---------------------------------------------------------------------------

bool SceneRenderer::LoadFbxMesh(const std::string &path) {
  if (device == VK_NULL_HANDLE) {
    cout << "[FBX] Vulkan context not ready, deferring load: " << path << endl;
    return false;
  }

  ufbx_load_opts opts{};
  // Normalize to the engine's space (right-handed, Y-up, meters) and fill in
  // normals if the file lacks them, so downstream code needs no per-axis
  // fixups.
  opts.target_axes = ufbx_axes_right_handed_y_up;
  opts.target_unit_meters = 1.0f;
  opts.generate_missing_normals = true;

  ufbx_error err;
  ufbx_scene *scene = ufbx_load_file(path.c_str(), &opts, &err);
  if (!scene) {
    cout << "[FBX] Failed to load " << path << ": "
         << std::string(err.description.data, err.description.length) << endl;
    return false;
  }

  std::string fbxDir;
  {
    size_t slash = path.find_last_of("/\\");
    if (slash != std::string::npos)
      fbxDir = path.substr(0, slash);
  }
  auto fileExists = [](const std::string &p) {
    std::ifstream f(p);
    return f.good();
  };
  auto ufbxStr = [](ufbx_string s) {
    return std::string(s.data ? s.data : "", s.length);
  };
  // Resolve an FBX texture reference to an on-disk path we can actually load.
  auto resolveFbxTexture = [&](ufbx_texture *tex) -> std::string {
    if (!tex)
      return "";
    std::string abs = ufbxStr(tex->absolute_filename);
    if (!abs.empty() && fileExists(abs))
      return abs;
    std::string rel = ufbxStr(tex->relative_filename);
    if (rel.empty())
      rel = ufbxStr(tex->filename);
    for (char &c : rel)
      if (c == '\\')
        c = '/';
    if (rel.empty())
      return "";
    if (!fbxDir.empty() && fileExists(fbxDir + "/" + rel))
      return fbxDir + "/" + rel;
    // Last resort: just the basename inside the .fbx directory.
    size_t s = rel.find_last_of('/');
    std::string base = (s == std::string::npos) ? rel : rel.substr(s + 1);
    if (!fbxDir.empty() && fileExists(fbxDir + "/" + base))
      return fbxDir + "/" + base;
    return fileExists(rel) ? rel : "";
  };
  auto toGlm3 = [](ufbx_vec3 v) {
    return glm::vec3((float)v.x, (float)v.y, (float)v.z);
  };

  std::vector<MeshVertex> outVerts;
  std::vector<uint32_t> outIndices;
  std::vector<SubMesh> submeshes;
  glm::vec3 mn(std::numeric_limits<float>::max());
  glm::vec3 mx(-std::numeric_limits<float>::max());
  int loadedTextures = 0;

  for (size_t mi = 0; mi < scene->meshes.count; ++mi) {
    ufbx_mesh *mesh = scene->meshes.data[mi];
    if (mesh->faces.count == 0)
      continue;

    // Bake the first instance's world transform so multi-part models keep
    // their relative placement; identity if the mesh has no node.
    ufbx_matrix geomToWorld;
    bool hasXform = false;
    if (mesh->instances.count > 0) {
      geomToWorld = mesh->instances.data[0]->geometry_to_world;
      hasXform = true;
    }

    std::vector<uint32_t> triIdx(
        (mesh->max_face_triangles ? mesh->max_face_triangles : 1) * 3);

    // Emit one submesh from a set of face indices sharing one material.
    auto emitPart = [&](ufbx_material *mat, const uint32_t *faces,
                        size_t faceCount) {
      if (faceCount == 0)
        return;
      SubMesh sm;
      sm.indexOffset = (uint32_t)outIndices.size();
      if (mat) {
        sm.name = ufbxStr(mat->name);
        ufbx_material_map dm = mat->fbx.diffuse_color;
        if (dm.value_components >= 3)
          sm.diffuse = glm::vec3((float)dm.value_vec3.x, (float)dm.value_vec3.y,
                                 (float)dm.value_vec3.z);
        ufbx_texture *tex =
            dm.texture ? dm.texture : mat->pbr.base_color.texture;
        std::string texPath = resolveFbxTexture(tex);
        if (!texPath.empty()) {
          VkDescriptorSet ds = textureManager.GetTextureDescriptor(texPath);
          if (ds != VK_NULL_HANDLE) {
            sm.texturePath = texPath;
            sm.textureDescriptor = ds;
            sm.hasTexture = true;
            ++loadedTextures;
          }
        }
      }
      if (sm.name.empty())
        sm.name = "Material " + std::to_string(submeshes.size());

      for (size_t fi = 0; fi < faceCount; ++fi) {
        ufbx_face face = mesh->faces.data[faces[fi]];
        uint32_t numTris =
            ufbx_triangulate_face(triIdx.data(), triIdx.size(), mesh, face);
        for (uint32_t c = 0; c < numTris * 3; ++c) {
          uint32_t ci = triIdx[c]; // corner index into mesh attribute streams
          ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, ci);
          if (hasXform)
            p = ufbx_transform_position(&geomToWorld, p);
          MeshVertex mv;
          mv.pos = toGlm3(p);
          mv.normal = glm::vec3(0.0f, 1.0f, 0.0f);
          if (mesh->vertex_normal.exists) {
            ufbx_vec3 n = ufbx_get_vertex_vec3(&mesh->vertex_normal, ci);
            if (hasXform)
              n = ufbx_transform_direction(&geomToWorld, n);
            glm::vec3 gn = toGlm3(n);
            float len = glm::length(gn);
            mv.normal = (len > 1e-8f) ? gn / len : glm::vec3(0, 1, 0);
          }
          if (mesh->vertex_uv.exists) {
            ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, ci);
            // FBX UV origin is bottom-left; flip V for Vulkan's top-left.
            mv.uv = glm::vec2((float)uv.x, 1.0f - (float)uv.y);
          }
          mn = glm::min(mn, mv.pos);
          mx = glm::max(mx, mv.pos);
          outIndices.push_back((uint32_t)outVerts.size());
          outVerts.push_back(mv);
        }
      }
      sm.indexCount = (uint32_t)outIndices.size() - sm.indexOffset;
      if (sm.indexCount > 0)
        submeshes.push_back(std::move(sm));
    };

    if (mesh->material_parts.count > 0) {
      for (size_t pi = 0; pi < mesh->material_parts.count; ++pi) {
        const ufbx_mesh_part &part = mesh->material_parts.data[pi];
        ufbx_material *mat =
            (pi < mesh->materials.count) ? mesh->materials.data[pi] : nullptr;
        emitPart(mat, part.face_indices.data, part.face_indices.count);
      }
    } else {
      std::vector<uint32_t> allFaces(mesh->faces.count);
      for (size_t i = 0; i < mesh->faces.count; ++i)
        allFaces[i] = (uint32_t)i;
      ufbx_material *mat =
          mesh->materials.count > 0 ? mesh->materials.data[0] : nullptr;
      emitPart(mat, allFaces.data(), allFaces.size());
    }
  }

  ufbx_free_scene(scene);

  if (outVerts.empty() || outIndices.empty()) {
    cout << "[FBX] No geometry in " << path << endl;
    return false;
  }

  Mesh3D mesh;
  mesh.path = path;
  mesh.aabbMin = mn;
  mesh.aabbMax = mx;
  mesh.vertexCount = (uint32_t)outVerts.size();
  mesh.submeshes = std::move(submeshes);

  // Auto-fit: center + scale longest axis to ~1.5 units (matches OBJ/PMX).
  glm::vec3 center = (mn + mx) * 0.5f;
  glm::vec3 extent = mx - mn;
  float longest = std::max(extent.x, std::max(extent.y, extent.z));
  float fitScale = (longest > 1e-6f) ? (1.5f / longest) : 1.0f;
  glm::mat4 M(1.0f);
  M = glm::scale(M, glm::vec3(fitScale));
  M = glm::translate(M, -center);
  mesh.autoFit = M;

  mesh.cpuPositions.resize(outVerts.size());
  for (size_t i = 0; i < outVerts.size(); ++i)
    mesh.cpuPositions[i] = outVerts[i].pos;
  mesh.cpuIndices = outIndices;

  if (!UploadMeshBuffers(mesh, outVerts, outIndices)) {
    cout << "[FBX] Failed to upload mesh buffers" << endl;
    DestroyMesh(mesh);
    return false;
  }

  std::string stem = path;
  size_t slash = stem.find_last_of("/\\");
  if (slash != std::string::npos)
    stem = stem.substr(slash + 1);
  size_t dot = stem.find_last_of('.');
  if (dot != std::string::npos)
    stem = stem.substr(0, dot);
  mesh.displayName = stem.empty() ? "FBXModel" : stem;

  cout << "[FBX] Loaded " << path << " — verts: " << outVerts.size()
       << ", tris: " << (outIndices.size() / 3)
       << ", surfaces: " << mesh.submeshes.size() << " (" << loadedTextures
       << " textured)" << endl;
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::LoadGltfMesh(const std::string &path) {
  if (device == VK_NULL_HANDLE) {
    cout << "[glTF] Vulkan context not ready, deferring load: " << path << endl;
    return false;
  }
  ilmeee::gltf::Model model;
  std::string error;
  if (!ilmeee::gltf::Load(path, model, error)) {
    cout << "[glTF] Failed to load " << path << ": " << error << endl;
    return false;
  }
  for (const auto &w : model.warnings)
    cout << "[glTF] " << path << ": " << w << endl;

  std::vector<MeshVertex> verts(model.vertices.size());
  for (size_t i = 0; i < verts.size(); ++i)
    verts[i] = {model.vertices[i].pos, model.vertices[i].normal, model.vertices[i].uv};

  std::vector<SubMesh> submeshes;
  int loadedTextures = 0;
  for (const auto &part : model.parts) {
    SubMesh sm;
    sm.indexOffset = part.indexOffset;
    sm.indexCount = part.indexCount;
    sm.name = part.name.empty() ? "Material " + std::to_string(submeshes.size()) : part.name;
    sm.diffuse = glm::vec3(part.baseColor);
    sm.alphaCutoff = part.alphaCutoff;
    if (!part.texturePath.empty()) {
      VkDescriptorSet ds = textureManager.GetTextureDescriptor(part.texturePath);
      if (ds != VK_NULL_HANDLE) {
        sm.texturePath = part.texturePath;
        sm.textureDescriptor = ds;
        sm.hasTexture = true;
        ++loadedTextures;
      } else {
        cout << "[glTF] Texture not loadable (format?): " << part.texturePath << endl;
      }
    }
    if (part.detailed && sm.hasTexture) {
      sm.surfaceAlbedo = sm.texturePath;
      sm.normalPath = part.normalPath;
      sm.ormPath = part.ormPath;
      sm.surface = glm::vec4(std::max(part.normalScale, 1e-3f), part.roughness,
                             part.metallic, part.occlusion);
      if (!sm.normalPath.empty())
        sm.normalDescriptor = textureManager.GetTextureDescriptor(sm.normalPath);
      if (!sm.ormPath.empty())
        sm.ormDescriptor = textureManager.GetTextureDescriptor(sm.ormPath);
    }
    submeshes.push_back(std::move(sm));
  }

  Mesh3D mesh;
  mesh.path = path;
  mesh.aabbMin = model.boundsMin;
  mesh.aabbMax = model.boundsMax;
  mesh.vertexCount = (uint32_t)verts.size();
  mesh.submeshes = std::move(submeshes);

  // Same auto-fit as OBJ/PMX/FBX: center + longest axis ~1.5 units.
  const glm::vec3 center = (model.boundsMin + model.boundsMax) * 0.5f;
  const glm::vec3 extent = model.boundsMax - model.boundsMin;
  const float longest = std::max(extent.x, std::max(extent.y, extent.z));
  const float fitScale = (longest > 1e-6f) ? (1.5f / longest) : 1.0f;
  mesh.autoFit = glm::translate(glm::scale(glm::mat4(1.0f), glm::vec3(fitScale)), -center);

  mesh.cpuPositions.resize(verts.size());
  for (size_t i = 0; i < verts.size(); ++i)
    mesh.cpuPositions[i] = verts[i].pos;
  mesh.cpuIndices = model.indices;

  // Skinned models are posed on the CPU by SetMesh3DAnimationPose, as PMX is
  // (UploadMeshBuffers always makes host-visible buffers). `bones` stays
  // empty: it is PMX data; use `skeleton` to ask whether a mesh is skinned.
  // A model with blend shapes but no bones takes the same path, unskinned.
  mesh.morphs = ilmeee::MorphsFromGltf(model.morphTargets);
  mesh.face.Reset(mesh.morphs, mesh.faceSettings);
  const bool skinned = model.hasSkin && !model.skeleton.empty();
  if (skinned || !mesh.morphs.empty()) {
    if (skinned) mesh.skeleton = std::move(model.skeleton);
    mesh.posedBones.reserve(mesh.skeleton.size());
    for (const auto &bone : mesh.skeleton)
      mesh.posedBones.push_back(bone.bindPosition);
    mesh.skinVertices.resize(model.vertices.size());
    for (size_t i = 0; i < model.vertices.size(); ++i) {
      const auto &src = model.vertices[i];
      auto &dst = mesh.skinVertices[i];
      // skinVertices are kept in PMX's left-handed space (Z negated); posing
      // converts them back.
      dst.position = glm::vec3(src.pos.x, src.pos.y, -src.pos.z);
      dst.normal = glm::vec3(src.normal.x, src.normal.y, -src.normal.z);
      dst.uv = src.uv;
      dst.deformType = pmx::DeformType::BDEF4;
      for (int k = 0; k < 4; ++k) {
        dst.boneIndices[k] = src.joints[k];
        dst.boneWeights[k] = src.weights[k];
      }
    }
    mesh.skinnedVertices = verts;
  }

  if (!UploadMeshBuffers(mesh, verts, model.indices)) {
    cout << "[glTF] Failed to upload mesh buffers" << endl;
    DestroyMesh(mesh);
    return false;
  }
  const std::string stem = std::filesystem::path(path).stem().string();
  mesh.displayName = stem.empty() ? "glTFModel" : stem;

  cout << "[glTF] Loaded " << path << " - verts: " << verts.size()
       << ", tris: " << (model.indices.size() / 3)
       << ", bones: " << mesh.skeleton.size() << ", surfaces: " << mesh.submeshes.size()
       << " (" << loadedTextures << " textured)" << endl;
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::LoadModelFile(const std::string &path) {
  const std::string ext = ilmeee::ModelExtension(path);
  if (ext == ".pmx")
    return LoadPMXMesh(path);
  if (ext == ".fbx")
    return LoadFbxMesh(path);
  if (ilmeee::gltf::IsGltfPath(path))
    return LoadGltfMesh(path);
  return LoadObjMesh(path);
}

bool SceneRenderer::ReloadMeshFileInPlace(size_t index,
                                          const std::string &from) {
  if (index >= meshes3d.size() || device == VK_NULL_HANDLE)
    return false;
  // A copy: the loader appends to meshes3d, which may move its elements.
  const std::string path = meshes3d[index].path;
  if (path.empty() || path.rfind("<primitive:", 0) == 0 ||
      meshes3d[index].isLight || meshes3d[index].isCamera ||
      meshes3d[index].isAudioEmitter || meshes3d[index].isWorldText)
    return false;

  // Loaders append on success only; take the new mesh straight back out.
  const size_t count = meshes3d.size();
  if (!LoadModelFile(from.empty() ? path : from) ||
      meshes3d.size() != count + 1)
    return false;
  Mesh3D fresh = std::move(meshes3d.back());
  meshes3d.pop_back();

  // The texture cache is keyed by path, so overwritten images are still the
  // old ones. Reloading keeps the descriptors `fresh` already holds.
  std::unordered_set<std::string> refreshed;
  for (const SubMesh &sm : fresh.submeshes)
    for (const std::string *file : {&sm.texturePath, &sm.normalPath, &sm.ormPath})
      if (!file->empty() && refreshed.insert(*file).second &&
          !textureManager.ReloadTexture(*file))
        cout << "[Tex] Could not refresh texture: " << *file << endl;

  // A scene saved while the preview shows must not point at it.
  if (!from.empty()) {
    const std::filesystem::path there = std::filesystem::path(path).parent_path(),
                                here = std::filesystem::path(from).parent_path();
    for (SubMesh &sm : fresh.submeshes)
      for (std::string *file : {&sm.texturePath, &sm.surfaceAlbedo, &sm.normalPath,
                                &sm.ormPath})
        if (!file->empty() && std::filesystem::path(*file).parent_path() == here)
          *file = (there / std::filesystem::path(*file).filename()).string();
  }

  vkDeviceWaitIdle(device);
  Mesh3D &mesh = meshes3d[index];
  std::swap(mesh.vertexBuffer, fresh.vertexBuffer);
  std::swap(mesh.vertexMemory, fresh.vertexMemory);
  std::swap(mesh.indexBuffer, fresh.indexBuffer);
  std::swap(mesh.indexMemory, fresh.indexMemory);
  mesh.indexCount = fresh.indexCount;
  mesh.vertexCount = fresh.vertexCount;
  mesh.aabbMin = fresh.aabbMin;
  mesh.aabbMax = fresh.aabbMax;
  mesh.autoFit = fresh.autoFit;
  mesh.submeshes.swap(fresh.submeshes);
  mesh.cpuPositions.swap(fresh.cpuPositions);
  mesh.cpuIndices.swap(fresh.cpuIndices);
  mesh.bones.swap(fresh.bones);
  mesh.skeleton.swap(fresh.skeleton);
  mesh.skinVertices.swap(fresh.skinVertices);
  mesh.skinnedVertices.swap(fresh.skinnedVertices);
  mesh.posedBones.swap(fresh.posedBones);
  mesh.morphs.swap(fresh.morphs);
  mesh.morphOffsets = {};
  mesh.facePosed = false;
  mesh.face = fresh.face; // all zero, like the fresh vertex buffer
  mesh.body.Reset();      // its poses belong to the old skeleton
  DestroyMesh(fresh); // the old buffers

  mesh.springRuntime.Reset();
  mesh.poseActive = false;
  mesh.meshColliderCache.reset();
  if (!mesh.animationError.empty()) {
    // The error may have been about the old skeleton: load the clip again.
    mesh.animationError.clear();
    mesh.loadedAnimationPath.clear();
    mesh.locomotion = {};
  }
  SetMesh3DFace(index, ilmeee::FaceComponent(mesh.faceSettings));
  return true;
}

void SceneRenderer::UpdateCamera3D(const ViewportInput &in) {
  if (!in.hovered)
    return;

  if (camera3d.ortho) {
    // 2D view: drag pans, wheel zooms at the cursor, WASD / arrows-style pan.
    if (in.rmbDown || in.mmbDown)
      camera3d.Pan(in.mouseDeltaX, in.mouseDeltaY, (float)height);
    glm::vec2 move((in.dDown ? 1.0f : 0.0f) - (in.aDown ? 1.0f : 0.0f),
                   (in.wDown ? 1.0f : 0.0f) - (in.sDown ? 1.0f : 0.0f));
    const float step = camera3d.orthoSize * (in.shiftDown ? 3.0f : 1.0f) *
                       in.deltaTime;
    camera3d.position +=
        camera3d.Right() * (move.x * step) + camera3d.Up() * (move.y * step);
    if (in.scroll != 0.0f)
      camera3d.ZoomAt(in.scroll, in.mouseX, in.mouseY, (float)width,
                      (float)height);
    return;
  }

  // Mouselook only while the right mouse button is held — matches Unity
  // / Blender / UE conventions and avoids fighting ImGui hover state.
  if (in.rmbDown) {
    camera3d.yaw += in.mouseDeltaX * camera3d.mouseSensitivity;
    camera3d.pitch -= in.mouseDeltaY * camera3d.mouseSensitivity;
    if (camera3d.pitch > 89.0f)
      camera3d.pitch = 89.0f;
    if (camera3d.pitch < -89.0f)
      camera3d.pitch = -89.0f;
  }

  float yawR = glm::radians(camera3d.yaw);
  float pitchR = glm::radians(camera3d.pitch);
  glm::vec3 forward;
  forward.x = std::cos(yawR) * std::cos(pitchR);
  forward.y = std::sin(pitchR);
  forward.z = std::sin(yawR) * std::cos(pitchR);
  forward = glm::normalize(forward);
  glm::vec3 right = glm::normalize(glm::cross(forward, glm::vec3(0, 1, 0)));
  glm::vec3 up = glm::vec3(0, 1, 0);

  float speed =
      camera3d.moveSpeed * (in.shiftDown ? 4.0f : 1.0f) * in.deltaTime;
  glm::vec3 delta(0.0f);
  if (in.wDown)
    delta += forward;
  if (in.sDown)
    delta -= forward;
  if (in.dDown)
    delta += right;
  if (in.aDown)
    delta -= right;
  if (in.eDown)
    delta += up;
  if (in.qDown)
    delta -= up;

  if (glm::dot(delta, delta) > 0.0f)
    camera3d.position += glm::normalize(delta) * speed;

  if (in.scroll != 0.0f) {
    camera3d.position += forward * in.scroll * 0.5f;
  }
}

// ---------------------------------------------------------------------------
// Per-mesh transform composition
// ---------------------------------------------------------------------------

glm::mat4 SceneRenderer::Mesh3D::ComputeLocal() const {
  return ilmeee::ComposeTRS(userPosition, userRotation, userScale);
}

glm::mat4 SceneRenderer::Mesh3D::ComputeModel() const {
  return ComputeLocal() * autoFit;
}

// ---------------------------------------------------------------------------
// Scene hierarchy. Parent links are indices into meshes3d; every walk up the
// chain is bounded by the mesh count so a corrupt link can never hang a frame.
// autoFit is per-mesh normalisation and deliberately not inherited.
// ---------------------------------------------------------------------------

int SceneRenderer::GetMesh3DParent(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].parent : -1;
}

bool SceneRenderer::IsMesh3DInSubtree(size_t i, size_t ancestor) const {
  size_t guard = meshes3d.size();
  int cur = (int)i;
  while (cur >= 0 && (size_t)cur < meshes3d.size() && guard-- > 0) {
    if ((size_t)cur == ancestor)
      return true;
    cur = meshes3d[cur].parent;
  }
  return false;
}

glm::mat4 SceneRenderer::GetMesh3DWorldTRS(size_t i) const {
  if (i >= meshes3d.size())
    return glm::mat4(1.0f);
  glm::mat4 M = meshes3d[i].ComputeLocal();
  size_t guard = meshes3d.size();
  int p = meshes3d[i].parent;
  while (p >= 0 && (size_t)p < meshes3d.size() && guard-- > 0) {
    M = meshes3d[p].ComputeLocal() * M;
    p = meshes3d[p].parent;
  }
  return M;
}

glm::mat4 SceneRenderer::GetMesh3DWorldModel(size_t i) const {
  if (i >= meshes3d.size())
    return glm::mat4(1.0f);
  return GetMesh3DWorldTRS(i) * meshes3d[i].autoFit;
}

glm::vec3 SceneRenderer::GetMesh3DWorldPosition(size_t i) const {
  return glm::vec3(GetMesh3DWorldTRS(i)[3]);
}

bool SceneRenderer::GetMesh3DLocalBounds(size_t i, glm::vec3 &min,
                                         glm::vec3 &max) const {
  if (i >= meshes3d.size() || meshes3d[i].cpuPositions.empty())
    return false;
  const glm::mat4 &fit = meshes3d[i].autoFit;
  min = glm::vec3(std::numeric_limits<float>::max());
  max = -min;
  for (const glm::vec3 &p : meshes3d[i].cpuPositions) {
    const glm::vec3 q(fit * glm::vec4(p, 1.0f));
    min = glm::min(min, q);
    max = glm::max(max, q);
  }
  return true;
}

bool SceneRenderer::GetMesh3DColliderBounds(size_t i, glm::vec3 &min,
                                            glm::vec3 &max) const {
  if (!GetMesh3DLocalBounds(i, min, max))
    return false;
  if (meshes3d[i].isSprite) {
    min.z = -0.5f;
    max.z = 0.5f;
  }
  return true;
}

bool SceneRenderer::IsCharacterMesh(size_t i) const {
  if (i >= meshes3d.size() || meshes3d[i].skeleton.empty())
    return false;
  glm::vec3 lo, hi;
  return GetMesh3DColliderBounds(i, lo, hi) &&
         ilmeee::LooksUpright(lo, hi);
}

void SceneRenderer::FitColliderToMesh(size_t i,
                                      ilmeee::ColliderComponent &collider) const {
  glm::vec3 lo(-0.5f), hi(0.5f); // no geometry (markers): a unit cube
  GetMesh3DColliderBounds(i, lo, hi);
  ilmeee::FitColliderToBounds(collider, lo, hi);
  if (collider.shape != ilmeee::ColliderShape::Capsule || !IsCharacterMesh(i))
    return;
  const Mesh3D &m = meshes3d[i];
  std::vector<glm::vec3> points;
  points.reserve(m.cpuPositions.size());
  for (const glm::vec3 &p : m.cpuPositions)
    points.push_back(glm::vec3(m.autoFit * glm::vec4(p, 1.0f)));
  ilmeee::FitCapsuleToCharacter(collider, points);
}

size_t SceneRenderer::SetCollisionEnabled(size_t root, bool enabled,
                                          bool includeChildren) {
  if (root >= meshes3d.size()) return 0;
  const auto isDescendant = [&](size_t i) {
    size_t guard = meshes3d.size();
    for (int p = meshes3d[i].parent; p >= 0 && (size_t)p < meshes3d.size() && guard-- > 0;
         p = meshes3d[(size_t)p].parent)
      if ((size_t)p == root) return true;
    return false;
  };
  size_t changed = 0;
  for (size_t i = 0; i < meshes3d.size(); ++i) {
    if (i != root && !(includeChildren && isDescendant(i))) continue;
    Mesh3D &m = meshes3d[i];
    if (m.isLight || m.isCamera || m.isAudioEmitter || m.isWorldText)
      continue;
    // Children without geometry (empty groups) are skipped; the root
    // itself still gets a box so it can be used as an invisible wall.
    const bool geometry = !m.cpuPositions.empty() && m.cpuIndices.size() >= 3;
    if (i != root && !geometry) continue;
    if (!enabled) {
      if (m.collider.enabled) {
        m.collider.enabled = false;
        ++changed;
      }
      continue;
    }
    if (m.collider.enabled) continue;
    // A root group with geometry-carrying children collides through them.
    if (i == root && !geometry && includeChildren) {
      bool childGeometry = false;
      for (size_t k = 0; k < meshes3d.size() && !childGeometry; ++k)
        childGeometry = k != root && isDescendant(k) && !meshes3d[k].cpuPositions.empty();
      if (childGeometry) continue;
    }
    ilmeee::ColliderComponent c = m.collider;
    c.enabled = true;
    c.isTrigger = false;
    if ((m.movable && !m.movementScript.empty()) || IsCharacterMesh(i))
      c.shape = ilmeee::ColliderShape::Capsule; // people and NPCs
    else if (m.hasPhysics || !geometry || m.cpuIndices.size() <= 36 || m.isSprite)
      c.shape = ilmeee::ColliderShape::Box; // a cube is its own box
    else
      c.shape = ilmeee::ColliderShape::Mesh;
    FitColliderToMesh(i, c);
    c.Clamp();
    m.collider = c;
    ++changed;
  }
  return changed;
}

bool SceneRenderer::HasCollision(size_t root, bool includeChildren) const {
  if (root >= meshes3d.size()) return false;
  if (meshes3d[root].collider.enabled) return true;
  if (!includeChildren) return false;
  for (size_t i = 0; i < meshes3d.size(); ++i) {
    if (!meshes3d[i].collider.enabled) continue;
    size_t guard = meshes3d.size();
    for (int p = meshes3d[i].parent; p >= 0 && (size_t)p < meshes3d.size() && guard-- > 0;
         p = meshes3d[(size_t)p].parent)
      if ((size_t)p == root) return true;
  }
  return false;
}

const ilmeee::TriangleMeshCollider *SceneRenderer::GetMeshCollider(size_t i) {
  if (i >= meshes3d.size()) return nullptr;
  Mesh3D &m = meshes3d[i];
  if (m.cpuPositions.empty() || m.cpuIndices.size() < 3) return nullptr;
  // cpuPositions are the file's own vertices: autoFit is what brings an
  // imported model to the size it is drawn at.
  const glm::mat4 world = GetMesh3DWorldModel(i);
  const auto &cache = m.meshColliderCache;
  if (!cache || cache->builtFor != world || cache->source != m.cpuPositions.data() ||
      cache->sourceVertices != m.cpuPositions.size() ||
      cache->sourceIndices != m.cpuIndices.size()) {
    auto built = std::make_shared<ilmeee::TriangleMeshCollider>();
    built->Build(m.cpuPositions, m.cpuIndices, world);
    m.meshColliderCache = std::move(built);
  }
  return m.meshColliderCache->Empty() ? nullptr : m.meshColliderCache.get();
}

glm::vec3 SceneRenderer::Mesh3DLocalDirToWorld(size_t i,
                                               const glm::vec3 &localDir) const {
  if (i >= meshes3d.size() || meshes3d[i].parent < 0)
    return glm::normalize(localDir);
  // Ancestors' rotation only (scale stripped, so non-uniform scale can't bend
  // directions). Cameras and lights aim with ForwardFromEuler, whose yaw
  // turns the opposite way to ComposeTRS's Y rotation; as a parent they
  // contribute that aiming frame (Rz * Ry(-yaw) * Rx(pitch), which maps -Z
  // onto ForwardFromEuler). Otherwise a flashlight parented to a first-person
  // camera points mirrored left/right as the view turns.
  glm::mat3 R(1.0f);
  size_t guard = meshes3d.size();
  int p = meshes3d[i].parent;
  while (p >= 0 && (size_t)p < meshes3d.size() && guard-- > 0) {
    const Mesh3D &pm = meshes3d[(size_t)p];
    glm::mat3 local;
    if (pm.isCamera || pm.isLight) {
      glm::mat4 A(1.0f);
      A = glm::rotate(A, glm::radians(pm.userRotation.z), glm::vec3(0, 0, 1));
      A = glm::rotate(A, glm::radians(-pm.userRotation.y), glm::vec3(0, 1, 0));
      A = glm::rotate(A, glm::radians(pm.userRotation.x), glm::vec3(1, 0, 0));
      local = glm::mat3(A);
    } else {
      const glm::mat4 L = pm.ComputeLocal();
      local = glm::mat3(glm::normalize(glm::vec3(L[0])),
                        glm::normalize(glm::vec3(L[1])),
                        glm::normalize(glm::vec3(L[2])));
    }
    R = local * R;
    p = pm.parent;
  }
  return glm::normalize(R * localDir);
}

bool SceneRenderer::SetMesh3DParent(size_t child, int parent, bool keepWorld) {
  if (child >= meshes3d.size() || parent >= (int)meshes3d.size())
    return false;
  if (parent >= 0 && IsMesh3DInSubtree((size_t)parent, child))
    return false; // self, or one of its own descendants: would be a cycle
  if (parent < 0)
    parent = -1;
  Mesh3D &m = meshes3d[child];
  if (m.parent == parent)
    return true;

  if (keepWorld) {
    glm::mat4 world = GetMesh3DWorldTRS(child);
    glm::mat4 local = parent >= 0
                          ? glm::inverse(GetMesh3DWorldTRS((size_t)parent)) *
                                world
                          : world;
    ilmeee::DecomposeTRS(local, m.userPosition, m.userRotation, m.userScale);
  }
  m.parent = parent;
  return true;
}

size_t SceneRenderer::RemoveMesh3D(size_t i, std::vector<int> *remapOut) {
  if (i >= meshes3d.size())
    return 0;

  // old index -> new index, -1 for everything in the removed subtree
  std::vector<int> remap(meshes3d.size(), -1);
  std::vector<bool> doomed(meshes3d.size(), false);
  int next = 0;
  for (size_t k = 0; k < meshes3d.size(); ++k) {
    doomed[k] = IsMesh3DInSubtree(k, i);
    if (!doomed[k])
      remap[k] = next++;
  }

  // The GPU may still be reading these buffers from the last frame.
  if (device != VK_NULL_HANDLE)
    vkDeviceWaitIdle(device);

  std::vector<Mesh3D> kept;
  kept.reserve((size_t)next);
  for (size_t k = 0; k < meshes3d.size(); ++k) {
    if (doomed[k]) {
      DestroyMesh(meshes3d[k]);
      continue;
    }
    Mesh3D m = std::move(meshes3d[k]);
    m.parent = m.parent >= 0 ? remap[(size_t)m.parent] : -1;
    // A removed camera falls back to the Game view camera (-1).
    m.movementRig.camera = m.movementRig.camera >= 0 &&
                                   (size_t)m.movementRig.camera < remap.size()
                               ? remap[(size_t)m.movementRig.camera]
                               : -1;
    kept.push_back(std::move(m));
  }
  size_t removed = meshes3d.size() - kept.size();
  meshes3d = std::move(kept);
  if (remapOut)
    *remapOut = std::move(remap);
  return removed;
}

bool SceneRenderer::ReorderMeshes3D(const std::vector<size_t> &order) {
  if (order.size() != meshes3d.size())
    return false;
  std::vector<int> remap(meshes3d.size(), -1);
  for (size_t to = 0; to < order.size(); ++to) {
    if (order[to] >= meshes3d.size() || remap[order[to]] >= 0)
      return false;
    remap[order[to]] = (int)to;
  }
  std::vector<Mesh3D> sorted;
  sorted.reserve(meshes3d.size());
  for (const size_t from : order) {
    Mesh3D m = std::move(meshes3d[from]);
    m.parent = m.parent >= 0 ? remap[(size_t)m.parent] : -1;
    m.movementRig.camera = m.movementRig.camera >= 0 &&
                                   (size_t)m.movementRig.camera < remap.size()
                               ? remap[(size_t)m.movementRig.camera]
                               : -1;
    sorted.push_back(std::move(m));
  }
  meshes3d = std::move(sorted);
  return true;
}

glm::vec3 SceneRenderer::GetMesh3DPosition(size_t i) const {
  if (i >= meshes3d.size())
    return glm::vec3(0.0f);
  return meshes3d[i].userPosition;
}
glm::vec3 SceneRenderer::GetMesh3DRotation(size_t i) const {
  if (i >= meshes3d.size())
    return glm::vec3(0.0f);
  return meshes3d[i].userRotation;
}
glm::vec3 SceneRenderer::GetMesh3DScale(size_t i) const {
  if (i >= meshes3d.size())
    return glm::vec3(1.0f);
  return meshes3d[i].userScale;
}
const std::string &SceneRenderer::GetMesh3DPath(size_t i) const {
  static const std::string empty;
  if (i >= meshes3d.size())
    return empty;
  return meshes3d[i].path;
}
uint32_t SceneRenderer::GetMesh3DVertexCount(size_t i) const {
  if (i >= meshes3d.size())
    return 0;
  return meshes3d[i].vertexCount;
}
uint32_t SceneRenderer::GetMesh3DTriangleCount(size_t i) const {
  if (i >= meshes3d.size())
    return 0;
  return meshes3d[i].indexCount / 3;
}
uint32_t SceneRenderer::GetMesh3DBoneCount(size_t i) const {
  if (i >= meshes3d.size())
    return 0;
  // `bones` is PMX data; skinned glTF only fills `skeleton`.
  return (uint32_t)std::max(meshes3d[i].bones.size(), meshes3d[i].skeleton.size());
}
void SceneRenderer::SetMesh3DTransform(size_t i, const glm::vec3 &position,
                                       const glm::vec3 &rotationEuler,
                                       const glm::vec3 &scale) {
  if (i >= meshes3d.size())
    return;
  meshes3d[i].userPosition = position;
  meshes3d[i].userRotation = rotationEuler;
  meshes3d[i].userScale = scale;
}

void SceneRenderer::SetMesh3DDebugSource(size_t i, const char *file, int line) {
  if (i >= meshes3d.size())
    return;
  meshes3d[i].debugSrcFile = file ? file : "";
  meshes3d[i].debugSrcLine = line;
}

const std::string &SceneRenderer::GetMesh3DDebugSrcFile(size_t i) const {
  static const std::string empty;
  if (i >= meshes3d.size())
    return empty;
  return meshes3d[i].debugSrcFile;
}

int SceneRenderer::GetMesh3DDebugSrcLine(size_t i) const {
  if (i >= meshes3d.size())
    return 0;
  return meshes3d[i].debugSrcLine;
}

// ---------------------------------------------------------------------------
// Surfaces (submeshes) + per-surface texturing + click-picking
// ---------------------------------------------------------------------------

uint32_t SceneRenderer::GetMesh3DSubmeshCount(size_t i) const {
  return i < meshes3d.size() ? (uint32_t)meshes3d[i].submeshes.size() : 0;
}

const std::string &SceneRenderer::GetMesh3DSubmeshName(size_t i,
                                                       uint32_t sub) const {
  static const std::string empty;
  if (i >= meshes3d.size() || sub >= meshes3d[i].submeshes.size())
    return empty;
  return meshes3d[i].submeshes[sub].name;
}

const std::string &SceneRenderer::GetMesh3DSubmeshTexture(size_t i,
                                                          uint32_t sub) const {
  static const std::string empty;
  if (i >= meshes3d.size() || sub >= meshes3d[i].submeshes.size())
    return empty;
  return meshes3d[i].submeshes[sub].texturePath;
}

glm::vec3 SceneRenderer::GetMesh3DSubmeshDiffuse(size_t i, uint32_t sub) const {
  if (i >= meshes3d.size() || sub >= meshes3d[i].submeshes.size())
    return glm::vec3(1.0f);
  return meshes3d[i].submeshes[sub].diffuse;
}

static bool IsSameFile(const std::string &a, const std::string &b) {
  if (a == b)
    return true;
  std::error_code ec;
  return std::filesystem::equivalent(a, b, ec) && !ec;
}

bool SceneRenderer::BindMesh3DSubmeshTexture(size_t i, uint32_t sub,
                                             const std::string &path) {
  if (i >= meshes3d.size() || sub >= meshes3d[i].submeshes.size())
    return false;
  SubMesh &sm = meshes3d[i].submeshes[sub];
  if (path.empty()) {
    ClearMesh3DSubmeshTexture(i, sub);
    return true;
  }
  VkDescriptorSet ds = textureManager.GetTextureDescriptor(path);
  if (ds == VK_NULL_HANDLE) {
    cout << "[Tex] Failed to bind texture: " << path << endl;
    return false;
  }
  sm.texturePath = path;
  sm.textureDescriptor = ds;
  sm.hasTexture = true;
  if (sm.surface.x > 0.0f && IsSameFile(path, sm.surfaceAlbedo)) {
    // The model's own image again (a scene stores it, maybe spelled
    // differently): its maps apply. Asked for anew, the texture cache drops
    // what several scenes in a row did not use.
    sm.surfaceAlbedo = path;
    sm.normalDescriptor = textureManager.GetTextureDescriptor(sm.normalPath);
    sm.ormDescriptor = textureManager.GetTextureDescriptor(sm.ormPath);
  }
  if (meshes3d[i].isSprite) {
    int w = 0, h = 0;
    if (textureManager.GetTextureSize(path, w, h))
      meshes3d[i].autoFit = glm::scale(
          glm::mat4(1.0f), glm::vec3((float)w / kSpritePixelsPerUnit,
                                     (float)h / kSpritePixelsPerUnit, 1.0f));
  }
  cout << "[Tex] Bound '" << path << "' to surface " << sub << " ("
       << (sm.name.empty() ? "?" : sm.name) << ") of "
       << meshes3d[i].displayName << endl;
  return true;
}

void SceneRenderer::ClearMesh3DSubmeshTexture(size_t i, uint32_t sub) {
  if (i >= meshes3d.size() || sub >= meshes3d[i].submeshes.size())
    return;
  SubMesh &sm = meshes3d[i].submeshes[sub];
  sm.texturePath.clear();
  sm.textureDescriptor = VK_NULL_HANDLE;
  sm.hasTexture = false;
  if (meshes3d[i].isSprite)
    meshes3d[i].autoFit = glm::mat4(1.0f);
}

glm::mat4 SceneRenderer::GetCamera3DView() const { return camera3d.View(); }

glm::mat4 SceneRenderer::GetCamera3DProj() const {
  return camera3d.Proj((height > 0) ? (float)width / (float)height : 1.0f);
}

bool SceneRenderer::ScreenToRay(float pxX, float pxY, glm::vec3 &outOrigin,
                                glm::vec3 &outDir) const {
  if (width <= 0 || height <= 0)
    return false;
  camera3d.Ray(pxX, pxY, (float)width, (float)height, outOrigin, outDir);
  return true;
}

bool SceneRenderer::GetMesh3DWorldBounds(size_t i, glm::vec3 &min,
                                         glm::vec3 &max) const {
  if (i >= meshes3d.size() || meshes3d[i].cpuPositions.empty())
    return false;
  glm::vec3 lo, hi;
  GetMesh3DLocalBounds(i, lo, hi);
  const glm::mat4 world = GetMesh3DWorldTRS(i);
  min = glm::vec3(std::numeric_limits<float>::max());
  max = -min;
  for (int c = 0; c < 8; ++c) {
    const glm::vec3 p(world * glm::vec4(c & 1 ? hi.x : lo.x, c & 2 ? hi.y : lo.y,
                                        c & 4 ? hi.z : lo.z, 1.0f));
    min = glm::min(min, p);
    max = glm::max(max, p);
  }
  return true;
}

void SceneRenderer::FrameMeshes(int index) {
  glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
  bool any = false;
  for (int pass = 0; pass < 2 && !any; ++pass)
    for (size_t i = 0; i < meshes3d.size(); ++i) {
      const Mesh3D &m = meshes3d[i];
      if (index >= 0 ? !IsMesh3DInSubtree(i, (size_t)index)
                     : pass == 0 && (m.isLight || m.isCamera || m.isAudioEmitter))
        continue;
      glm::vec3 a, b;
      if (!GetMesh3DWorldBounds(i, a, b))
        continue;
      lo = glm::min(lo, a);
      hi = glm::max(hi, b);
      any = true;
    }
  if (any)
    camera3d.Frame(lo, hi, height > 0 ? (float)width / (float)height : 1.0f);
}

namespace {
// Möller–Trumbore ray/triangle intersection (two-sided). Returns the
// positive ray parameter t of the hit in `t`.
bool RayTriangleMT(const glm::vec3 &o, const glm::vec3 &d, const glm::vec3 &a,
                   const glm::vec3 &b, const glm::vec3 &c, float &t) {
  const float EPS = 1e-7f;
  glm::vec3 e1 = b - a, e2 = c - a;
  glm::vec3 p = glm::cross(d, e2);
  float det = glm::dot(e1, p);
  if (std::fabs(det) < EPS)
    return false;
  float inv = 1.0f / det;
  glm::vec3 tv = o - a;
  float u = glm::dot(tv, p) * inv;
  if (u < 0.0f || u > 1.0f)
    return false;
  glm::vec3 q = glm::cross(tv, e1);
  float v = glm::dot(d, q) * inv;
  if (v < 0.0f || u + v > 1.0f)
    return false;
  float tt = glm::dot(e2, q) * inv;
  if (tt <= EPS)
    return false;
  t = tt;
  return true;
}
} // namespace

bool SceneRenderer::PickMesh3DSurface(float pxX, float pxY, int &outMeshIndex,
                                      int &outSubmesh,
                                      glm::vec3 *outPoint) const {
  outMeshIndex = -1;
  outSubmesh = -1;
  glm::vec3 ro, rd;
  if (!ScreenToRay(pxX, pxY, ro, rd))
    return false;

  float bestT = std::numeric_limits<float>::max();
  for (size_t mi = 0; mi < meshes3d.size(); ++mi) {
    const Mesh3D &m = meshes3d[mi];
    if (m.cpuPositions.empty() || m.cpuIndices.empty())
      continue;
    if (camera3d.ortho && m.isCamera && m.camProjection == 1)
      continue; // not drawn either, see DrawMeshes
    glm::mat4 model = GetMesh3DWorldModel(mi);
    for (size_t i = 0; i + 2 < m.cpuIndices.size(); i += 3) {
      uint32_t ia = m.cpuIndices[i + 0];
      uint32_t ib = m.cpuIndices[i + 1];
      uint32_t ic = m.cpuIndices[i + 2];
      if (ia >= m.cpuPositions.size() || ib >= m.cpuPositions.size() ||
          ic >= m.cpuPositions.size())
        continue;
      glm::vec3 a = glm::vec3(model * glm::vec4(m.cpuPositions[ia], 1.0f));
      glm::vec3 b = glm::vec3(model * glm::vec4(m.cpuPositions[ib], 1.0f));
      glm::vec3 c = glm::vec3(model * glm::vec4(m.cpuPositions[ic], 1.0f));
      float t;
      // Sprites on one layer are drawn in hierarchy order: the last wins.
      if (RayTriangleMT(ro, rd, a, b, c, t) &&
          t < bestT + (m.isSprite ? 1e-3f : 0.0f)) {
        bestT = t;
        outMeshIndex = (int)mi;
        // Map the hit triangle's first index to its owning surface range.
        uint32_t firstIndex = (uint32_t)i;
        outSubmesh = m.submeshes.empty() ? 0 : (int)(m.submeshes.size() - 1);
        for (size_t s = 0; s < m.submeshes.size(); ++s) {
          const SubMesh &sm = m.submeshes[s];
          if (firstIndex >= sm.indexOffset &&
              firstIndex < sm.indexOffset + sm.indexCount) {
            outSubmesh = (int)s;
            break;
          }
        }
      }
    }
  }
  if (outPoint && outMeshIndex >= 0)
    *outPoint = ro + rd * bestT;
  return outMeshIndex >= 0;
}

bool SceneRenderer::RaycastMeshes(const glm::vec3 &origin, const glm::vec3 &dir,
                                  float maxDist, int ignoreRoot, int &outIndex,
                                  glm::vec3 &outPoint, glm::vec3 &outNormal,
                                  float &outDistance) const {
  outIndex = -1;
  const float len = glm::length(dir);
  if (!(len > 1e-8f) || !std::isfinite(len) || !(maxDist > 0.0f))
    return false;
  const glm::vec3 rd = dir / len;
  float best = std::min(maxDist, 1e7f);
  glm::vec3 bestNormal(0.0f, 1.0f, 0.0f);
  for (size_t mi = 0; mi < meshes3d.size(); ++mi) {
    const Mesh3D &m = meshes3d[mi];
    if (m.cpuPositions.empty() || m.cpuIndices.empty() || !m.visible ||
        m.isLight || m.isCamera || m.isAudioEmitter || m.isWorldText ||
        (m.collider.enabled && m.collider.isTrigger))
      continue;
    if (ignoreRoot >= 0 && IsMesh3DInSubtree(mi, (size_t)ignoreRoot))
      continue;
    const glm::mat4 model = GetMesh3DWorldModel(mi);
    // World AABB reject first (cheap), then triangles in world space.
    glm::vec3 lo, hi;
    if (GetMesh3DWorldBounds(mi, lo, hi)) {
      float t0 = 0.0f, t1 = best;
      bool miss = false;
      for (int a = 0; a < 3 && !miss; ++a) {
        if (std::abs(rd[a]) < 1e-12f) {
          miss = origin[a] < lo[a] - 1e-4f || origin[a] > hi[a] + 1e-4f;
          continue;
        }
        float ta = (lo[a] - 1e-4f - origin[a]) / rd[a];
        float tb = (hi[a] + 1e-4f - origin[a]) / rd[a];
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        miss = t0 > t1;
      }
      if (miss)
        continue;
    }
    for (size_t i = 0; i + 2 < m.cpuIndices.size(); i += 3) {
      const uint32_t ia = m.cpuIndices[i], ib = m.cpuIndices[i + 1],
                     ic = m.cpuIndices[i + 2];
      if (ia >= m.cpuPositions.size() || ib >= m.cpuPositions.size() ||
          ic >= m.cpuPositions.size())
        continue;
      const glm::vec3 a(model * glm::vec4(m.cpuPositions[ia], 1.0f));
      const glm::vec3 b(model * glm::vec4(m.cpuPositions[ib], 1.0f));
      const glm::vec3 c(model * glm::vec4(m.cpuPositions[ic], 1.0f));
      float t;
      if (RayTriangleMT(origin, rd, a, b, c, t) && t >= 0.0f && t < best) {
        best = t;
        outIndex = (int)mi;
        glm::vec3 n = glm::cross(b - a, c - a);
        const float nl = glm::length(n);
        n = nl > 1e-12f ? n / nl : glm::vec3(0.0f, 1.0f, 0.0f);
        bestNormal = glm::dot(n, rd) > 0.0f ? -n : n;
      }
    }
  }
  if (outIndex < 0)
    return false;
  outDistance = best;
  outPoint = origin + rd * best;
  outNormal = bestNormal;
  return true;
}

// ---------------------------------------------------------------------------
// 3D grid
// ---------------------------------------------------------------------------

void SceneRenderer::InitGridResources() {
  if (device == VK_NULL_HANDLE)
    return;

  // Infinite ground grid: one fullscreen triangle whose fragment shader
  // raycasts the y=0 plane and draws grid lines only where the ground is
  // visible. No per-frame vertex data — constant tiny memory, ~zero CPU,
  // and it always covers exactly the visible area (fades to the horizon).
  VkShaderModule vert =
      LoadShader("assets/shaders/vulkan/scene_infgrid.vert.spv");
  VkShaderModule frag =
      LoadShader("assets/shaders/vulkan/scene_infgrid.frag.spv");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";

  // No vertex buffer: the shader emits the fullscreen triangle from
  // gl_VertexIndex.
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

  // Alpha blend so the grid lines fade smoothly over the background.
  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  cba.blendEnable = VK_TRUE;
  cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.colorBlendOp = VK_BLEND_OP_ADD;
  cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.alphaBlendOp = VK_BLEND_OP_ADD;
  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &cba;

  VkPipelineDepthStencilStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  // Test against mesh depth (so meshes occlude the grid) but never write
  // depth (so the grid never blocks meshes). The shader writes the true
  // per-fragment ground depth via gl_FragDepth.
  ds.depthTestEnable = VK_TRUE;
  ds.depthWriteEnable = VK_FALSE;
  ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

  std::vector<VkDynamicState> dyn = {VK_DYNAMIC_STATE_VIEWPORT,
                                     VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynState{};
  dynState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynState.dynamicStateCount = (uint32_t)dyn.size();
  dynState.pDynamicStates = dyn.data();

  // viewProj + params (80 bytes).
  VkPushConstantRange pc{};
  pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pc.offset = 0;
  pc.size = sizeof(glm::mat4) + sizeof(glm::vec4);

  VkPipelineLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  li.pushConstantRangeCount = 1;
  li.pPushConstantRanges = &pc;
  if (vkCreatePipelineLayout(device, &li, nullptr, &grid3d.layout) !=
      VK_SUCCESS)
    throw std::runtime_error("failed to create grid pipeline layout");

  VkGraphicsPipelineCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pi.stageCount = 2;
  pi.pStages = stages;
  pi.pVertexInputState = &vi;
  pi.pInputAssemblyState = &ia;
  pi.pViewportState = &vp;
  pi.pRasterizationState = &rs;
  pi.pMultisampleState = &ms;
  pi.pColorBlendState = &cb;
  pi.pDepthStencilState = &ds;
  pi.pDynamicState = &dynState;
  pi.layout = grid3d.layout;
  pi.renderPass = offscreen.renderPass;
  pi.subpass = 0;
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &grid3d.pipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create grid pipeline");

  grid3d.vertexCount = 3; // fullscreen triangle
  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
}

void SceneRenderer::DrawGrid3D(VkCommandBuffer cmd, const glm::mat4 &view,
                               const glm::mat4 &proj) {
  if (grid3d.pipeline == VK_NULL_HANDLE)
    return;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, grid3d.pipeline);
  struct PC {
    glm::mat4 viewProj;
    glm::vec4 params;
  } pc;
  pc.viewProj = proj * view;
  // An orthographic view gets the grid it faces; the perspective one the
  // plane the scene is built on.
  ilmeee::ViewPlane plane =
      content2D ? ilmeee::ViewPlane::Front : ilmeee::ViewPlane::Top;
  if (proj[3][3] == 1.0f) {
    const glm::vec3 f = glm::abs(glm::vec3(view[0][2], view[1][2], view[2][2]));
    plane = f.y >= f.x && f.y >= f.z ? ilmeee::ViewPlane::Top
            : f.z >= f.x            ? ilmeee::ViewPlane::Front
                                    : ilmeee::ViewPlane::Side;
  }
  // Light lines on a dark background, dark ones on a light sky.
  const glm::vec4 sky = GetClearColor();
  const float luma = 0.3f * sky.x + 0.6f * sky.y + 0.1f * sky.z;
  pc.params = glm::vec4((float)plane, luma < 0.4f ? 1.0f : 0.0f, 0.0f, 0.0f);
  vkCmdPushConstants(cmd, grid3d.layout,
                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(PC), &pc);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

// ---------------------------------------------------------------------------
// Sun (decorative sky sphere)
// ---------------------------------------------------------------------------

void SceneRenderer::InitSunResources() {
  if (device == VK_NULL_HANDLE)
    return;

  // Unit UV-sphere; DrawSun scales/positions it. Pos + normal so the
  // unlit shader can add a faint top-to-bottom gradient.
  const int segments = 24, rings = 16;
  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  for (int ring = 0; ring <= rings; ++ring) {
    float v = (float)ring / (float)rings;
    float phi = v * 3.14159265358979f;
    float y = std::cos(phi), r = std::sin(phi);
    for (int seg = 0; seg <= segments; ++seg) {
      float u = (float)seg / (float)segments;
      float theta = u * 2.0f * 3.14159265358979f;
      glm::vec3 p(r * std::cos(theta), y, r * std::sin(theta));
      verts.push_back({p, p});
    }
  }
  int stride = segments + 1;
  for (int ring = 0; ring < rings; ++ring)
    for (int seg = 0; seg < segments; ++seg) {
      uint32_t a = (uint32_t)(ring * stride + seg), b = a + 1;
      uint32_t c = (uint32_t)((ring + 1) * stride + seg), d = c + 1;
      idx.insert(idx.end(), {a, c, b, b, c, d});
    }

  auto makeBuf = [&](VkDeviceSize size, VkBufferUsageFlags usage,
                     VkBuffer &outBuf, VkDeviceMemory &outMem) {
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size;
    bi.usage = usage;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bi, nullptr, &outBuf) != VK_SUCCESS)
      throw std::runtime_error("failed to create sun buffer");
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(device, outBuf, &mr);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMemoryType(
        mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(device, &ai, nullptr, &outMem) != VK_SUCCESS)
      throw std::runtime_error("failed to allocate sun memory");
    VK_CHECK_RESULT(vkBindBufferMemory(device, outBuf, outMem, 0));
  };

  VkDeviceSize vSize = sizeof(MeshVertex) * verts.size();
  makeBuf(vSize, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, sun.vertexBuffer,
          sun.vertexMemory);
  void *vmap = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, sun.vertexMemory, 0, vSize, 0, &vmap));
  std::memcpy(vmap, verts.data(), (size_t)vSize);
  vkUnmapMemory(device, sun.vertexMemory);

  VkDeviceSize iSize = sizeof(uint32_t) * idx.size();
  makeBuf(iSize, VK_BUFFER_USAGE_INDEX_BUFFER_BIT, sun.indexBuffer,
          sun.indexMemory);
  void *imap = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, sun.indexMemory, 0, iSize, 0, &imap));
  std::memcpy(imap, idx.data(), (size_t)iSize);
  vkUnmapMemory(device, sun.indexMemory);
  sun.indexCount = (uint32_t)idx.size();

  VkShaderModule vert = LoadShader("assets/shaders/vulkan/scene_sun.vert.spv");
  VkShaderModule frag = LoadShader("assets/shaders/vulkan/scene_sun.frag.spv");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";

  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = sizeof(MeshVertex);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
  VkVertexInputAttributeDescription attrs[2]{};
  attrs[0].binding = 0;
  attrs[0].location = 0;
  attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
  attrs[0].offset = offsetof(MeshVertex, pos);
  attrs[1].binding = 0;
  attrs[1].location = 1;
  attrs[1].format = VK_FORMAT_R32G32B32_SFLOAT;
  attrs[1].offset = offsetof(MeshVertex, normal);

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vi.vertexBindingDescriptionCount = 1;
  vi.pVertexBindingDescriptions = &binding;
  vi.vertexAttributeDescriptionCount = 2;
  vi.pVertexAttributeDescriptions = attrs;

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

  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  cba.blendEnable = VK_FALSE;
  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &cba;

  // Unlit sky decoration: no depth test/write so it always sits behind
  // everything drawn after it.
  VkPipelineDepthStencilStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  ds.depthTestEnable = VK_FALSE;
  ds.depthWriteEnable = VK_FALSE;
  ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;

  std::vector<VkDynamicState> dyn = {VK_DYNAMIC_STATE_VIEWPORT,
                                     VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynState{};
  dynState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynState.dynamicStateCount = (uint32_t)dyn.size();
  dynState.pDynamicStates = dyn.data();

  VkPushConstantRange pcr{};
  pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pcr.offset = 0;
  pcr.size = sizeof(glm::mat4) + sizeof(glm::vec4); // mvp + color

  VkPipelineLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  li.pushConstantRangeCount = 1;
  li.pPushConstantRanges = &pcr;
  if (vkCreatePipelineLayout(device, &li, nullptr, &sun.layout) != VK_SUCCESS)
    throw std::runtime_error("failed to create sun pipeline layout");

  VkGraphicsPipelineCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pi.stageCount = 2;
  pi.pStages = stages;
  pi.pVertexInputState = &vi;
  pi.pInputAssemblyState = &ia;
  pi.pViewportState = &vp;
  pi.pRasterizationState = &rs;
  pi.pMultisampleState = &ms;
  pi.pColorBlendState = &cb;
  pi.pDepthStencilState = &ds;
  pi.pDynamicState = &dynState;
  pi.layout = sun.layout;
  pi.renderPass = offscreen.renderPass;
  pi.subpass = 0;
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &sun.pipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create sun pipeline");

  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
}

void SceneRenderer::DrawSun(VkCommandBuffer cmd, const glm::mat4 &viewProj) {
  if (sun.pipeline == VK_NULL_HANDLE || sun.indexCount == 0)
    return;
  // Anchor the sun to the camera along the light direction so it reads as
  // a fixed, distant sun regardless of where the camera flies.
  const float D = 220.0f;    // distance (well within the 500 far plane)
  const float R = D * 0.06f; // radius -> ~7 degrees of arc
  glm::vec3 dir = glm::normalize(sunLight.direction);
  glm::vec3 center = camera3d.position + dir * D;
  glm::mat4 model = glm::translate(glm::mat4(1.0f), center) *
                    glm::scale(glm::mat4(1.0f), glm::vec3(R));

  struct PC {
    glm::mat4 mvp;
    glm::vec4 color;
  } pc;
  pc.mvp = viewProj * model;
  pc.color = glm::vec4(1.0f, 0.86f, 0.46f, 1.0f);

  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sun.pipeline);
  vkCmdPushConstants(cmd, sun.layout,
                     VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(PC), &pc);
  VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(cmd, 0, 1, &sun.vertexBuffer, offsets);
  vkCmdBindIndexBuffer(cmd, sun.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
  vkCmdDrawIndexed(cmd, sun.indexCount, 1, 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Camera helpers / picking
// ---------------------------------------------------------------------------

glm::vec3 SceneRenderer::GetCameraForward() const { return camera3d.Forward(); }

bool SceneRenderer::ScreenToGround(float pxX, float pxY,
                                   glm::vec3 &outWorld) const {
  glm::vec3 origin, dir;
  if (!ScreenToRay(pxX, pxY, origin, dir))
    return false;
  const glm::vec3 n = ilmeee::ViewPlaneNormal(WorkPlane());
  const float denom = glm::dot(dir, n);
  if (std::fabs(denom) < 1e-6f)
    return false; // ray parallel to the plane
  const float t = -glm::dot(origin, n) / denom;
  if (t <= 0.0f)
    return false; // behind the camera
  // On the plane exactly, without float noise.
  outWorld = (origin + dir * t) * (glm::vec3(1.0f) - n);
  return true;
}

// ---------------------------------------------------------------------------
// Procedural primitives
// ---------------------------------------------------------------------------

bool SceneRenderer::LoadCube(const std::string &name, float size) {
  if (device == VK_NULL_HANDLE)
    return false;
  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  verts.reserve(36);
  idx.reserve(36);
  float s = size * 0.5f;

  // Each face maps the whole texture, upright when seen from outside
  // (v = 0 is the image top). Without UVs a textured cube sampled one texel.
  const auto faceUv = [s](const glm::vec3 &p, const glm::vec3 &n) {
    const auto f = [s](float a) { return (a + s) / (2.0f * s); };
    if (n.z > 0.5f) return glm::vec2(f(p.x), 1.0f - f(p.y));
    if (n.z < -0.5f) return glm::vec2(1.0f - f(p.x), 1.0f - f(p.y));
    if (n.x > 0.5f) return glm::vec2(1.0f - f(p.z), 1.0f - f(p.y));
    if (n.x < -0.5f) return glm::vec2(f(p.z), 1.0f - f(p.y));
    if (n.y > 0.5f) return glm::vec2(f(p.x), f(p.z));
    return glm::vec2(f(p.x), 1.0f - f(p.z));
  };
  auto tri = [&](const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c) {
    glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
    uint32_t base = (uint32_t)verts.size();
    verts.push_back({a, n, faceUv(a, n)});
    verts.push_back({b, n, faceUv(b, n)});
    verts.push_back({c, n, faceUv(c, n)});
    idx.push_back(base);
    idx.push_back(base + 1);
    idx.push_back(base + 2);
  };

  // 6 faces, each as 2 triangles. Build flat-shaded so normals are
  // exact per-face (no shared verts across faces).
  glm::vec3 v[8] = {{-s, -s, -s}, {s, -s, -s}, {s, s, -s}, {-s, s, -s},
                    {-s, -s, s},  {s, -s, s},  {s, s, s},  {-s, s, s}};
  // -Z
  tri(v[0], v[2], v[1]);
  tri(v[0], v[3], v[2]);
  // +Z
  tri(v[4], v[5], v[6]);
  tri(v[4], v[6], v[7]);
  // -X
  tri(v[0], v[7], v[3]);
  tri(v[0], v[4], v[7]);
  // +X
  tri(v[1], v[2], v[6]);
  tri(v[1], v[6], v[5]);
  // -Y
  tri(v[0], v[1], v[5]);
  tri(v[0], v[5], v[4]);
  // +Y
  tri(v[3], v[7], v[6]);
  tri(v[3], v[6], v[2]);

  Mesh3D mesh;
  mesh.path = "<primitive:cube>";
  mesh.displayName = name;
  // Symmetric in X and Z: picking uses the object's own rotation, whose yaw
  // turns the other way than the aim.
  mesh.aabbMin = glm::vec3(-0.20f, -0.075f, -0.20f);
  mesh.aabbMax = glm::vec3(0.20f, 0.215f, 0.20f);
  mesh.autoFit = glm::mat4(1.0f);
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  cout << "[Prim] Cube '" << name << "' (verts " << verts.size() << ", tris "
       << idx.size() / 3 << ")" << endl;
  return true;
}

bool SceneRenderer::LoadSphere(const std::string &name, float radius,
                               int segments, int rings) {
  if (device == VK_NULL_HANDLE)
    return false;
  if (segments < 3)
    segments = 3;
  if (rings < 2)
    rings = 2;

  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  verts.reserve((rings + 1) * (segments + 1));
  // UV-sphere: parametric (theta, phi). Normals point outward = vert / r.
  for (int ring = 0; ring <= rings; ++ring) {
    float v = (float)ring / (float)rings;
    float phi = v * 3.14159265358979f;
    float y = std::cos(phi);
    float r = std::sin(phi);
    for (int seg = 0; seg <= segments; ++seg) {
      float u = (float)seg / (float)segments;
      float theta = u * 2.0f * 3.14159265358979f;
      glm::vec3 p(r * std::cos(theta), y, r * std::sin(theta));
      glm::vec3 normal = p; // unit-length already
      verts.push_back({p * radius, normal, glm::vec2(u, v)});
    }
  }
  int stride = segments + 1;
  for (int ring = 0; ring < rings; ++ring) {
    for (int seg = 0; seg < segments; ++seg) {
      uint32_t a = (uint32_t)(ring * stride + seg);
      uint32_t b = (uint32_t)(ring * stride + seg + 1);
      uint32_t c = (uint32_t)((ring + 1) * stride + seg);
      uint32_t d = (uint32_t)((ring + 1) * stride + seg + 1);
      idx.push_back(a);
      idx.push_back(c);
      idx.push_back(b);
      idx.push_back(b);
      idx.push_back(c);
      idx.push_back(d);
    }
  }

  Mesh3D mesh;
  mesh.path = "<primitive:sphere>";
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-radius);
  mesh.aabbMax = glm::vec3(radius);
  mesh.autoFit = glm::mat4(1.0f);
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  cout << "[Prim] Sphere '" << name << "' (verts " << verts.size() << ", tris "
       << idx.size() / 3 << ")" << endl;
  return true;
}

bool SceneRenderer::LoadPlane(const std::string &name, float size) {
  if (device == VK_NULL_HANDLE)
    return false;
  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  float s = size * 0.5f;
  glm::vec3 n(0.0f, 1.0f, 0.0f);
  // Texture upright when seen from above with -Z at the top. No UVs used to
  // make a textured plane sample one corner texel (a black poster).
  verts.push_back({{-s, 0.0f, -s}, n, {0.0f, 0.0f}});
  verts.push_back({{s, 0.0f, -s}, n, {1.0f, 0.0f}});
  verts.push_back({{s, 0.0f, s}, n, {1.0f, 1.0f}});
  verts.push_back({{-s, 0.0f, s}, n, {0.0f, 1.0f}});
  idx = {0, 2, 1, 0, 3, 2};
  Mesh3D mesh;
  mesh.path = "<primitive:plane>";
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-s, 0.0f, -s);
  mesh.aabbMax = glm::vec3(s, 0.0f, s);
  mesh.autoFit = glm::mat4(1.0f);
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  return true;
}

void SceneRenderer::ClearMeshes3D() {
  if (device != VK_NULL_HANDLE)
    vkDeviceWaitIdle(device);
  for (auto &m : meshes3d)
    DestroyMesh(m);
  meshes3d.clear();
  // Nothing in the world uses a texture now: let go of the ones that the last
  // few scenes did not use either.
  textureManager.BeginScene();
}

SceneRenderer::EditorSnapshot SceneRenderer::CaptureEditorSnapshot() const {
  EditorSnapshot snapshot;
  snapshot.cameraPosition = cameraPosition;
  snapshot.cameraZoom = cameraZoom;
  snapshot.zoom = zoom;
  snapshot.gridSize = gridSize;
  snapshot.gridColor = glm::vec4(gridColor.x, gridColor.y, gridColor.z,
                                 gridColor.w);
  snapshot.backgroundColor =
      glm::vec4(bgColor.x, bgColor.y, bgColor.z, bgColor.w);
  snapshot.npr = npr;
  snapshot.bloom = bloom;
  snapshot.fog = fog;
  snapshot.postProcess = postProcess;
  snapshot.audioMix = audioMix;
  snapshot.editMode = static_cast<int>(currentMode);
  snapshot.gridVisible = gridVisible;
  snapshot.snapToGrid = snapToGrid;
  snapshot.grid3dVisible = grid3dVisible;
  snapshot.sunVisible = sunVisible;
  snapshot.camera3d = camera3d;
  snapshot.sunLight = sunLight;
  snapshot.entities.reserve(meshes3d.size());

  for (const Mesh3D &mesh : meshes3d) {
    EditorEntitySnapshot entity;
    entity.objectId = mesh.objectId;
    entity.scripts = mesh.scripts;
    entity.name = mesh.displayName;
    entity.path = mesh.path;
    entity.parent = mesh.parent;
    entity.position = mesh.userPosition;
    entity.rotation = mesh.userRotation;
    entity.scale = mesh.userScale;
    entity.movable = mesh.movable;
    entity.movementScript = mesh.movementScript;
    entity.movementSpeed = mesh.movementSpeed;
    entity.movementRig = mesh.movementRig;

    entity.isLight = mesh.isLight;
    entity.lightGamma = mesh.lightGamma;
    entity.lightColor = mesh.lightColor;
    entity.lightIntensity = mesh.lightIntensity;
    entity.lightType = mesh.lightType;
    entity.lightRange = mesh.lightRange;
    entity.lightSpotAngle = mesh.lightSpotAngle;

    entity.isCamera = mesh.isCamera;
    entity.camProjection = mesh.camProjection;
    entity.camFov = mesh.camFov;
    entity.camOrthoSize = mesh.camOrthoSize;
    entity.camNear = mesh.camNear;
    entity.camFar = mesh.camFar;

    entity.hasPhysics = mesh.hasPhysics;
    entity.useGravity = mesh.useGravity;
    entity.isKinematic = mesh.isKinematic;
    entity.mass = mesh.mass;
    entity.drag = mesh.drag;
    entity.gravityY = mesh.gravityY;
    entity.velocity = mesh.velocity;
    entity.collider = mesh.collider;
    entity.visible = mesh.visible;
    entity.tint = mesh.tint;

    entity.audio = mesh.audio;
    entity.video = mesh.video;
    entity.dialog = mesh.dialog;
    entity.particle = mesh.particle;
    entity.animation = mesh.animation;
    entity.face = mesh.faceSettings;
    entity.springBones = mesh.springBones;
    entity.isWorldText = mesh.isWorldText;
    entity.worldText = mesh.worldText;
    entity.isAudioEmitter = mesh.isAudioEmitter;

    entity.debugSrcFile = mesh.debugSrcFile;
    entity.debugSrcLine = mesh.debugSrcLine;
    entity.submeshTextures.reserve(mesh.submeshes.size());
    for (const SubMesh &submesh : mesh.submeshes)
      entity.submeshTextures.push_back(submesh.texturePath);

    snapshot.entities.push_back(std::move(entity));
  }
  return snapshot;
}

bool SceneRenderer::RestoreEditorSnapshot(const EditorSnapshot &snapshot) {
  cameraPosition = snapshot.cameraPosition;
  cameraZoom = snapshot.cameraZoom;
  zoom = snapshot.zoom;
  gridSize = snapshot.gridSize;
  gridColor = ImVec4(snapshot.gridColor.r, snapshot.gridColor.g,
                     snapshot.gridColor.b, snapshot.gridColor.a);
  bgColor = ImVec4(snapshot.backgroundColor.r, snapshot.backgroundColor.g,
                   snapshot.backgroundColor.b, snapshot.backgroundColor.a);
  SetNpr(snapshot.npr);
  SetBloom(snapshot.bloom);
  fog = snapshot.fog;
  postProcess = snapshot.postProcess;
  postProcess.Clamp();
  audioMix = snapshot.audioMix;
  if (snapshot.editMode >= static_cast<int>(EditMode::SELECT) &&
      snapshot.editMode <= static_cast<int>(EditMode::SCALE)) {
    currentMode = static_cast<EditMode>(snapshot.editMode);
  }
  gridVisible = snapshot.gridVisible;
  snapToGrid = snapshot.snapToGrid;
  grid3dVisible = snapshot.grid3dVisible;
  sunVisible = snapshot.sunVisible;
  camera3d = snapshot.camera3d;
  sunLight = snapshot.sunLight;

  // Undo/redo rebuilds the whole mesh list. Re-parsing every PMX/FBX/OBJ
  // from disk made each step freeze for seconds with big models, so keep
  // the uploaded geometry of model files and give it back to the entity
  // that uses the same file. Everything per-instance is restored below.
  if (device != VK_NULL_HANDLE)
    vkDeviceWaitIdle(device);
  std::unordered_map<std::string, std::vector<Mesh3D>> reusable;
  for (auto &m : meshes3d) {
    const bool modelFile = !m.path.empty() && m.path.rfind("<primitive:", 0) != 0 &&
                           !m.isLight && !m.isCamera && !m.isAudioEmitter &&
                           !m.isWorldText;
    if (modelFile && !m.poseActive && m.indexCount > 0) {
      Mesh3D geometry;
      geometry.vertexBuffer = std::exchange(m.vertexBuffer, VK_NULL_HANDLE);
      geometry.vertexMemory = std::exchange(m.vertexMemory, VK_NULL_HANDLE);
      geometry.indexBuffer = std::exchange(m.indexBuffer, VK_NULL_HANDLE);
      geometry.indexMemory = std::exchange(m.indexMemory, VK_NULL_HANDLE);
      geometry.indexCount = m.indexCount;
      geometry.vertexCount = m.vertexCount;
      geometry.aabbMin = m.aabbMin;
      geometry.aabbMax = m.aabbMax;
      geometry.autoFit = m.autoFit;
      geometry.path = m.path;
      geometry.bones = std::move(m.bones);
      geometry.skinVertices = std::move(m.skinVertices);
      geometry.skeleton = std::move(m.skeleton);
      geometry.submeshes = std::move(m.submeshes);
      geometry.cpuPositions = std::move(m.cpuPositions);
      geometry.cpuIndices = std::move(m.cpuIndices);
      geometry.morphs = std::move(m.morphs);
      // The buffer may show a face; SetMesh3DFace below corrects it.
      geometry.face = std::move(m.face);
      geometry.morphOffsets = std::move(m.morphOffsets);
      geometry.facePosed = m.facePosed;
      reusable[geometry.path].push_back(std::move(geometry));
    }
    DestroyMesh(m); // no-op for the buffers handed over above
  }
  meshes3d.clear();
  bool allLoaded = true;
  // snapshot index -> mesh index; an entity that fails to load shifts every
  // later one, so parent links are resolved through this afterwards.
  std::vector<int> loadedAs(snapshot.entities.size(), -1);

  for (size_t si = 0; si < snapshot.entities.size(); ++si) {
    const EditorEntitySnapshot &entity = snapshot.entities[si];
    bool loaded = false;
    if (entity.isWorldText) {
      loaded = LoadWorldText(entity.name, entity.worldText);
    } else if (entity.isLight) {
      loaded = LoadLight(entity.name, entity.lightType, entity.lightColor,
                         entity.lightIntensity, entity.lightRange,
                         entity.lightSpotAngle, entity.lightGamma);
    } else if (entity.isCamera) {
      loaded = LoadCamera(entity.name, entity.camProjection, entity.camFov,
                          entity.camOrthoSize, entity.camNear, entity.camFar);
    } else if (entity.isAudioEmitter) {
      loaded = LoadAudioSource(entity.name);
    } else if (entity.path.rfind("<primitive:", 0) == 0) {
      if (entity.path.find("sphere") != std::string::npos)
        loaded = LoadSphere(entity.name);
      else if (entity.path.find("sprite") != std::string::npos)
        loaded = LoadSprite(entity.name);
      else if (entity.path.find("screen") != std::string::npos)
        loaded = LoadScreen(entity.name);
      else if (entity.path.find("plane") != std::string::npos)
        loaded = LoadPlane(entity.name);
      else
        loaded = LoadCube(entity.name);
    } else if (auto it = reusable.find(entity.path);
               it != reusable.end() && !it->second.empty()) {
      meshes3d.push_back(std::move(it->second.back()));
      it->second.pop_back();
      loaded = true;
    } else if (!entity.path.empty()) {
      loaded = LoadModelFile(entity.path);
    } else {
      // A nameless non-light/camera mesh cannot be reconstructed without an
      // asset path. Keep the history operation deterministic and report it
      // to the caller instead of silently inventing a different object.
      allLoaded = false;
      continue;
    }

    if (!loaded || meshes3d.empty()) {
      allLoaded = false;
      continue;
    }

    const size_t index = meshes3d.size() - 1;
    loadedAs[si] = (int)index;
    // External loaders derive a display name from the filename. The editor
    // snapshot must win so undo/redo also preserves the hierarchy label.
    meshes3d[index].displayName = entity.name;
    SetMesh3DTransform(index, entity.position, entity.rotation,
                       entity.scale);
    SetMesh3DDebugSource(index, entity.debugSrcFile.c_str(),
                         entity.debugSrcLine);

    Mesh3D &mesh = meshes3d[index];
    mesh.hasPhysics = entity.hasPhysics;
    mesh.useGravity = entity.useGravity;
    mesh.isKinematic = entity.isKinematic;
    mesh.mass = entity.mass;
    mesh.drag = entity.drag;
    mesh.gravityY = entity.gravityY;
    mesh.velocity = entity.velocity;
    mesh.collider = entity.collider;
    mesh.visible = entity.visible;
    mesh.tint = entity.tint;
    mesh.audio = entity.audio;
    mesh.video = entity.video;
    mesh.dialog = entity.dialog;
    mesh.particle = entity.particle;
    mesh.particle.Clamp();
    mesh.particleRuntime.Reset(mesh.objectId);
    mesh.animation = entity.animation;
    if (mesh.facePosed || !mesh.face.Weights().empty() || !entity.face.Empty())
      SetMesh3DFace(index, entity.face);
    mesh.springBones = entity.springBones;
    mesh.springRuntime.Reset();
    mesh.locomotion = {};
    mesh.movable = entity.movable;
    mesh.objectId = entity.objectId ? entity.objectId : ilmeee::NewObjectId();
    mesh.scripts = entity.scripts;
    mesh.movementScript = entity.movementScript;
    mesh.movementSpeed = entity.movementSpeed;
    mesh.movementRig = entity.movementRig;

    // Loaders may auto-bind the model's original textures. Clear every
    // surface first so an undo to a deliberately cleared surface is exact.
    for (uint32_t sub = 0; sub < mesh.submeshes.size(); ++sub) {
      const std::string texture =
          sub < entity.submeshTextures.size()
              ? entity.submeshTextures[sub]
              : std::string();
      if (texture.empty())
        ClearMesh3DSubmeshTexture(index, sub);
      else if (!BindMesh3DSubmeshTexture(index, sub, texture))
        allLoaded = false;
    }
  }

  // Local transforms were restored as-is, so link without keepWorld. A child
  // whose parent failed to load becomes a root rather than vanishing.
  for (size_t si = 0; si < snapshot.entities.size(); ++si) {
    int p = snapshot.entities[si].parent;
    if (loadedAs[si] >= 0 && p >= 0 && (size_t)p < loadedAs.size() &&
        loadedAs[(size_t)p] >= 0)
      SetMesh3DParent((size_t)loadedAs[si], loadedAs[(size_t)p], false);
    if (loadedAs[si] >= 0) {
      const int cam = snapshot.entities[si].movementRig.camera;
      meshes3d[(size_t)loadedAs[si]].movementRig.camera =
          cam >= 0 && (size_t)cam < loadedAs.size() ? loadedAs[(size_t)cam] : -1;
    }
  }

  // Geometry of models that no longer exist after this step.
  for (auto &[path, meshes] : reusable)
    for (auto &m : meshes)
      DestroyMesh(m);
  return allLoaded;
}

const std::string &SceneRenderer::GetMesh3DName(size_t i) const {
  static const std::string empty;
  if (i >= meshes3d.size())
    return empty;
  return meshes3d[i].displayName;
}

bool SceneRenderer::LoadLight(const std::string &name, int type,
                              const glm::vec3 &color, float intensity,
                              float range, float spotAngle, float gamma) {
  if (device == VK_NULL_HANDLE)
    return false;

  float radius = 0.2f;
  int segments = 16;
  int rings = 12;

  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  verts.reserve((rings + 1) * (segments + 1));
  for (int ring = 0; ring <= rings; ++ring) {
    float v = (float)ring / (float)rings;
    float phi = v * 3.14159265358979f;
    float y = std::cos(phi);
    float r = std::sin(phi);
    for (int seg = 0; seg <= segments; ++seg) {
      float u = (float)seg / (float)segments;
      float theta = u * 2.0f * 3.14159265358979f;
      glm::vec3 p(r * std::cos(theta), y, r * std::sin(theta));
      glm::vec3 normal = p;
      verts.push_back({p * radius, normal});
    }
  }
  int stride = segments + 1;
  for (int ring = 0; ring < rings; ++ring) {
    for (int seg = 0; seg < segments; ++seg) {
      uint32_t a = (uint32_t)(ring * stride + seg);
      uint32_t b = (uint32_t)(ring * stride + seg + 1);
      uint32_t c = (uint32_t)((ring + 1) * stride + seg);
      uint32_t d = (uint32_t)((ring + 1) * stride + seg + 1);
      idx.push_back(a);
      idx.push_back(c);
      idx.push_back(b);
      idx.push_back(b);
      idx.push_back(c);
      idx.push_back(d);
    }
  }

  Mesh3D mesh;
  mesh.path = ""; // empty path represents a custom light node
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-radius);
  mesh.aabbMax = glm::vec3(radius);
  mesh.autoFit = glm::mat4(1.0f);

  mesh.isLight = true;
  mesh.lightType = type;
  mesh.lightColor = color;
  mesh.lightIntensity = intensity;
  mesh.lightRange = range;
  mesh.lightSpotAngle = spotAngle;
  mesh.lightGamma = gamma;

  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::IsMesh3DLight(size_t i) const {
  if (i >= meshes3d.size())
    return false;
  return meshes3d[i].isLight;
}
float SceneRenderer::GetMesh3DLightGamma(size_t i) const {
  if (i >= meshes3d.size())
    return 1.05f;
  return meshes3d[i].lightGamma;
}
glm::vec3 SceneRenderer::GetMesh3DLightColor(size_t i) const {
  if (i >= meshes3d.size())
    return glm::vec3(1.0f);
  return meshes3d[i].lightColor;
}
float SceneRenderer::GetMesh3DLightIntensity(size_t i) const {
  if (i >= meshes3d.size())
    return 1.0f;
  return meshes3d[i].lightIntensity;
}
int SceneRenderer::GetMesh3DLightType(size_t i) const {
  if (i >= meshes3d.size())
    return 0;
  return meshes3d[i].lightType;
}
float SceneRenderer::GetMesh3DLightRange(size_t i) const {
  if (i >= meshes3d.size())
    return 10.0f;
  return meshes3d[i].lightRange;
}
float SceneRenderer::GetMesh3DLightSpotAngle(size_t i) const {
  if (i >= meshes3d.size())
    return 30.0f;
  return meshes3d[i].lightSpotAngle;
}

void SceneRenderer::SetMesh3DLightGamma(size_t i, float gamma) {
  if (i < meshes3d.size())
    meshes3d[i].lightGamma = gamma;
}
void SceneRenderer::SetMesh3DLightColor(size_t i, const glm::vec3 &color) {
  if (i < meshes3d.size())
    meshes3d[i].lightColor = color;
}
void SceneRenderer::SetMesh3DLightIntensity(size_t i, float intensity) {
  if (i < meshes3d.size())
    meshes3d[i].lightIntensity = intensity;
}
void SceneRenderer::SetMesh3DLightType(size_t i, int type) {
  if (i < meshes3d.size())
    meshes3d[i].lightType = type;
}
void SceneRenderer::SetMesh3DLightRange(size_t i, float range) {
  if (i < meshes3d.size())
    meshes3d[i].lightRange = range;
}
void SceneRenderer::SetMesh3DLightSpotAngle(size_t i, float angle) {
  if (i < meshes3d.size())
    meshes3d[i].lightSpotAngle = angle;
}

ilmeee::SceneEnvironment SceneRenderer::GetEnvironment() const {
  ilmeee::SceneEnvironment env;
  env.backgroundColor = GetBackgroundColor();
  env.npr = npr;
  env.bloom = bloom;
  env.fog = fog;
  env.sun = sunLight;
  env.audioMix = audioMix;
  env.postProcess = postProcess;
  return env;
}
void SceneRenderer::SetEnvironment(const ilmeee::SceneEnvironment &env) {
  SetBackgroundColor(env.backgroundColor.r, env.backgroundColor.g,
                     env.backgroundColor.b, env.backgroundColor.a);
  SetNpr(env.npr);
  SetBloom(env.bloom);
  SetFog(env.fog);
  sunLight = env.sun;
  sunLight.Clamp();
  audioMix = env.audioMix;
  SetPostProcess(env.postProcess);
}

void SceneRenderer::MirrorLighting(const SceneRenderer &source,
                                   size_t sourceMesh) {
  if (meshes3d.empty() || sourceMesh >= source.meshes3d.size())
    return;
  npr = source.npr;
  bloom = source.bloom;
  bloom.sceneView = true; // this view has no separate Game tab
  sunLight = source.sunLight;

  // Scene space -> this view, so light reaches the model from the same side.
  const glm::mat4 toView = GetMesh3DWorldModel(0) *
                           glm::inverse(source.GetMesh3DWorldModel(sourceMesh));
  const auto turn = [&](const glm::vec3 &dir) {
    const glm::vec3 d = glm::mat3(toView) * dir;
    const float len = glm::length(d);
    return len > 1e-6f && std::isfinite(len) ? d / len : dir;
  };
  const float scale = std::cbrt(std::fabs(glm::determinant(glm::mat3(toView))));
  sunLight.direction = turn(glm::normalize(sunLight.direction));

  // Lights only: no buffers, so nothing is drawn or freed for them.
  meshes3d.erase(meshes3d.begin() + 1, meshes3d.end());
  for (size_t i = 0; i < source.meshes3d.size(); ++i) {
    const Mesh3D &from = source.meshes3d[i];
    if (!from.isLight)
      continue;
    const glm::vec3 fwd = turn(source.Mesh3DLocalDirToWorld(
        i, ForwardFromEulerDeg(from.userRotation)));
    Mesh3D light;
    light.isLight = true;
    light.visible = from.visible;
    light.lightType = from.lightType;
    light.lightColor = from.lightColor;
    light.lightIntensity = from.lightIntensity;
    light.lightRange = from.lightRange * (std::isfinite(scale) ? scale : 1.0f);
    light.lightSpotAngle = from.lightSpotAngle;
    light.lightGamma = from.lightGamma;
    light.userPosition = glm::vec3(
        toView * glm::vec4(source.GetMesh3DWorldPosition(i), 1.0f));
    // Inverse of ForwardFromEulerDeg.
    light.userRotation = {
        glm::degrees(std::asin(glm::clamp(fwd.y, -1.0f, 1.0f))),
        glm::degrees(std::atan2(fwd.z, fwd.x)) + 90.0f, 0.0f};
    meshes3d.push_back(std::move(light));
  }
}

// ---------------------------------------------------------------------------
// Player camera object + gizmos + preview
// ---------------------------------------------------------------------------

// Forward direction from Euler degrees, matching the light convention used in
// DrawMeshes (yaw offset by -90 so 0,0,0 faces -Z like the editor camera).
static glm::vec3 ForwardFromEuler(const glm::vec3 &rotDeg) {
  float pitch = glm::radians(rotDeg.x);
  float yaw = glm::radians(rotDeg.y - 90.0f);
  glm::vec3 f;
  f.x = std::cos(yaw) * std::cos(pitch);
  f.y = std::sin(pitch);
  f.z = std::sin(yaw) * std::cos(pitch);
  return glm::normalize(f);
}

bool SceneRenderer::LoadCamera(const std::string &name, int projection,
                               float fov, float orthoSize, float nearP,
                               float farP) {
  if (device == VK_NULL_HANDLE)
    return false;

  // Marker shaped like a film camera, looking down -Z like the view itself:
  // body, lens hood and two reels. DrawMeshes turns it to the aim direction.
  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  auto tri = [&](const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c) {
    glm::vec3 n = glm::normalize(glm::cross(b - a, c - a));
    uint32_t base = (uint32_t)verts.size();
    verts.push_back({a, n});
    verts.push_back({b, n});
    verts.push_back({c, n});
    idx.push_back(base);
    idx.push_back(base + 1);
    idx.push_back(base + 2);
  };
  auto quad = [&](const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c,
                  const glm::vec3 &d) {
    tri(a, b, c);
    tri(a, c, d);
  };
  // Box whose front (-Z) and back (+Z) faces may differ in size.
  auto frustumBox = [&](float zFront, float zBack, const glm::vec2 &front,
                        const glm::vec2 &back) {
    const glm::vec3 f[4] = {{-front.x, -front.y, zFront}, {front.x, -front.y, zFront},
                            {front.x, front.y, zFront}, {-front.x, front.y, zFront}};
    const glm::vec3 k[4] = {{-back.x, -back.y, zBack}, {back.x, -back.y, zBack},
                            {back.x, back.y, zBack}, {-back.x, back.y, zBack}};
    quad(f[0], f[3], f[2], f[1]);
    quad(k[0], k[1], k[2], k[3]);
    for (int e = 0; e < 4; ++e) {
      const int n = (e + 1) % 4;
      quad(f[e], f[n], k[n], k[e]);
    }
  };
  // Reel: a short cylinder around X, standing on the body.
  auto reel = [&](float y, float z, float radius) {
    constexpr int kSides = 20;
    const float w = 0.03f;
    for (int e = 0; e < kSides; ++e) {
      const float a0 = 6.2831853f * (float)e / kSides;
      const float a1 = 6.2831853f * (float)(e + 1) / kSides;
      const glm::vec2 p0(y + radius * std::cos(a0), z + radius * std::sin(a0));
      const glm::vec2 p1(y + radius * std::cos(a1), z + radius * std::sin(a1));
      tri({w, y, z}, {w, p0.x, p0.y}, {w, p1.x, p1.y});
      tri({-w, y, z}, {-w, p1.x, p1.y}, {-w, p0.x, p0.y});
      quad({-w, p0.x, p0.y}, {-w, p1.x, p1.y}, {w, p1.x, p1.y}, {w, p0.x, p0.y});
    }
  };
  frustumBox(-0.10f, 0.14f, {0.055f, 0.075f}, {0.055f, 0.075f});
  frustumBox(-0.20f, -0.10f, {0.075f, 0.060f}, {0.030f, 0.030f});
  reel(0.135f, -0.035f, 0.060f);
  reel(0.145f, 0.085f, 0.070f);

  Mesh3D mesh;
  mesh.path = "";
  mesh.displayName = name;
  // Symmetric in X and Z: picking uses the object's own rotation, whose yaw
  // turns the other way than the aim.
  mesh.aabbMin = glm::vec3(-0.20f, -0.075f, -0.20f);
  mesh.aabbMax = glm::vec3(0.20f, 0.215f, 0.20f);
  mesh.autoFit = glm::mat4(1.0f);
  mesh.isCamera = true;
  mesh.camProjection = projection;
  mesh.camFov = fov;
  mesh.camOrthoSize = orthoSize;
  mesh.camNear = nearP;
  mesh.camFar = farP;
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  cout << "[Camera] '" << name << "' added (proj "
       << (projection == 1 ? "ortho" : "persp") << ")" << endl;
  return true;
}

bool SceneRenderer::IsMesh3DCamera(size_t i) const {
  return i < meshes3d.size() && meshes3d[i].isCamera;
}
int SceneRenderer::GetMesh3DCameraProjection(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].camProjection : 0;
}
float SceneRenderer::GetMesh3DCameraFov(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].camFov : 60.0f;
}
float SceneRenderer::GetMesh3DCameraOrthoSize(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].camOrthoSize : 5.0f;
}
float SceneRenderer::GetMesh3DCameraNear(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].camNear : 0.1f;
}
float SceneRenderer::GetMesh3DCameraFar(size_t i) const {
  return i < meshes3d.size() ? meshes3d[i].camFar : 100.0f;
}
void SceneRenderer::SetMesh3DCameraProjection(size_t i, int projection) {
  if (i < meshes3d.size())
    meshes3d[i].camProjection = projection;
}
void SceneRenderer::SetMesh3DCameraFov(size_t i, float fov) {
  if (i < meshes3d.size())
    meshes3d[i].camFov = fov;
}
void SceneRenderer::SetMesh3DCameraOrthoSize(size_t i, float size) {
  if (i < meshes3d.size())
    meshes3d[i].camOrthoSize = size;
}
void SceneRenderer::SetMesh3DCameraNear(size_t i, float nearP) {
  if (i < meshes3d.size())
    meshes3d[i].camNear = nearP;
}
void SceneRenderer::SetMesh3DCameraFar(size_t i, float farP) {
  if (i < meshes3d.size())
    meshes3d[i].camFar = farP;
}

bool SceneRenderer::HasPlayerCamera() const {
  if (cameraOverride.active)
    return true;
  for (const auto &m : meshes3d)
    if (m.isCamera)
      return true;
  return false;
}

bool SceneRenderer::ComputePlayerCameraMatrices(float aspect, glm::mat4 &view,
                                                glm::mat4 &proj) const {
  const Mesh3D *cam = nullptr;
  size_t camIndex = 0;
  for (size_t i = 0; i < meshes3d.size(); ++i)
    if (meshes3d[i].isCamera) {
      cam = &meshes3d[i];
      camIndex = i;
      break;
    }
  const CameraOverride &o = cameraOverride;
  if (!cam && !o.active)
    return false;

  glm::vec3 pos(0.0f), fwd(0.0f, 0.0f, -1.0f);
  float fov = 60.0f, nearP = 0.1f, farP = 1000.0f, zoom2D = 1.0f, roll = 0.0f;
  if (cam) {
    pos = GetMesh3DWorldPosition(camIndex);
    fwd = Mesh3DLocalDirToWorld(camIndex, ForwardFromEuler(cam->userRotation));
    fov = cam->camFov;
    nearP = cam->camNear;
    farP = cam->camFar;
  }
  if (o.active) {
    const float w = cam ? glm::clamp(o.weight, 0.0f, 1.0f) : 1.0f;
    const glm::vec3 to = o.target - o.position;
    const float distance = glm::length(to);
    const glm::vec3 dir = distance > 1e-5f ? to / distance : fwd;
    const glm::vec3 mixed = glm::mix(fwd, dir, w);
    // Opposite directions cancel out halfway: turn at once instead.
    fwd = glm::length(mixed) > 1e-3f ? glm::normalize(mixed) : dir;
    pos = glm::mix(pos, o.position, w);
    zoom2D = glm::mix(1.0f,
                      std::tan(glm::radians(o.fov) * 0.5f) /
                          std::tan(glm::radians(50.0f) * 0.5f),
                      w);
    fov = glm::mix(fov, o.fov, w);
    roll = o.roll * w;
  }
  glm::vec3 up(0.0f, 1.0f, 0.0f);
  if (std::fabs(glm::dot(fwd, up)) > 0.999f)
    up = glm::vec3(0.0f, 0.0f, 1.0f);
  if (roll != 0.0f)
    up = glm::vec3(glm::rotate(glm::mat4(1.0f), glm::radians(roll), fwd) *
                   glm::vec4(up, 0.0f));
  view = glm::lookAt(pos, pos + fwd, up);

  if (cam && cam->camProjection == 1) {
    float h = cam->camOrthoSize * zoom2D;
    float w = h * aspect;
    // 0..1 depth: with a GL-style range Vulkan clips everything closer than
    // the middle of near..far.
    proj = glm::orthoRH_ZO(-w, w, -h, h, nearP, farP);
  } else {
    proj = glm::perspective(glm::radians(fov), aspect, nearP, farP);
  }
  return true;
}

// ---------------------------------------------------------------------------
// Gizmo line pipeline
// ---------------------------------------------------------------------------

void SceneRenderer::InitGizmoPipeline() {
  if (device == VK_NULL_HANDLE)
    return;

  VkShaderModule vert =
      LoadShader("assets/shaders/vulkan/scene_gizmo.vert.spv");
  VkShaderModule frag =
      LoadShader("assets/shaders/vulkan/scene_gizmo.frag.spv");

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";

  struct GV {
    glm::vec3 pos;
    glm::vec4 color;
  };
  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = sizeof(GV);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
  VkVertexInputAttributeDescription attrs[2]{};
  attrs[0].binding = 0;
  attrs[0].location = 0;
  attrs[0].format = VK_FORMAT_R32G32B32_SFLOAT;
  attrs[0].offset = offsetof(GV, pos);
  attrs[1].binding = 0;
  attrs[1].location = 1;
  attrs[1].format = VK_FORMAT_R32G32B32A32_SFLOAT;
  attrs[1].offset = offsetof(GV, color);

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vi.vertexBindingDescriptionCount = 1;
  vi.pVertexBindingDescriptions = &binding;
  vi.vertexAttributeDescriptionCount = 2;
  vi.pVertexAttributeDescriptions = attrs;

  VkPipelineInputAssemblyStateCreateInfo ia{};
  ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ia.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;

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

  VkPipelineColorBlendAttachmentState cba{};
  cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                       VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  cba.blendEnable = VK_TRUE; // collider lines can be faint
  cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
  cba.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
  cba.colorBlendOp = VK_BLEND_OP_ADD;
  cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  cba.alphaBlendOp = VK_BLEND_OP_ADD;
  VkPipelineColorBlendStateCreateInfo cb{};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &cba;

  // Editor aid: always visible (no depth test) so the frustum/direction is
  // readable even when behind geometry.
  VkPipelineDepthStencilStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  ds.depthTestEnable = VK_FALSE;
  ds.depthWriteEnable = VK_FALSE;
  ds.depthCompareOp = VK_COMPARE_OP_ALWAYS;

  std::vector<VkDynamicState> dyn = {VK_DYNAMIC_STATE_VIEWPORT,
                                     VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynState{};
  dynState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynState.dynamicStateCount = (uint32_t)dyn.size();
  dynState.pDynamicStates = dyn.data();

  VkPushConstantRange pc{};
  pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
  pc.offset = 0;
  pc.size = sizeof(glm::mat4);

  VkPipelineLayoutCreateInfo li{};
  li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  li.pushConstantRangeCount = 1;
  li.pPushConstantRanges = &pc;
  if (vkCreatePipelineLayout(device, &li, nullptr, &gizmoPipelineLayout) !=
      VK_SUCCESS)
    throw std::runtime_error("failed to create gizmo pipeline layout");

  VkGraphicsPipelineCreateInfo pi{};
  pi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pi.stageCount = 2;
  pi.pStages = stages;
  pi.pVertexInputState = &vi;
  pi.pInputAssemblyState = &ia;
  pi.pViewportState = &vp;
  pi.pRasterizationState = &rs;
  pi.pMultisampleState = &ms;
  pi.pColorBlendState = &cb;
  pi.pDepthStencilState = &ds;
  pi.pDynamicState = &dynState;
  pi.layout = gizmoPipelineLayout;
  pi.renderPass = offscreen.renderPass;
  pi.subpass = 0;
  if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &pi, nullptr,
                                &gizmoPipeline) != VK_SUCCESS)
    throw std::runtime_error("failed to create gizmo pipeline");

  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
}

void SceneRenderer::DrawGizmos(VkCommandBuffer cmd, const glm::mat4 &viewProj,
                               bool colliders) {
  if (gizmoPipeline == VK_NULL_HANDLE)
    return;

  struct GV {
    glm::vec3 pos;
    glm::vec4 color;
  };
  std::vector<GV> verts;

  auto addDashed = [&](const glm::vec3 &a, const glm::vec3 &b,
                       const glm::vec3 &col) {
    float len = glm::length(b - a);
    if (len < 1e-5f)
      return;
    glm::vec3 dir = (b - a) / len;
    const float dash = 0.18f, gap = 0.12f;
    for (float t = 0.0f; t < len;) {
      float e = std::min(t + dash, len);
      verts.push_back({a + dir * t, glm::vec4(col, 1.0f)});
      verts.push_back({a + dir * e, glm::vec4(col, 1.0f)});
      t = e + gap;
    }
  };
  auto addLine = [&](const glm::vec3 &a, const glm::vec3 &b,
                     const glm::vec3 &col) {
    verts.push_back({a, glm::vec4(col, 1.0f)});
    verts.push_back({b, glm::vec4(col, 1.0f)});
  };
  auto basis = [&](const glm::vec3 &fwd, glm::vec3 &right, glm::vec3 &up) {
    glm::vec3 wup(0.0f, 1.0f, 0.0f);
    if (std::fabs(glm::dot(fwd, wup)) > 0.999f)
      wup = glm::vec3(0.0f, 0.0f, 1.0f);
    right = glm::normalize(glm::cross(fwd, wup));
    up = glm::normalize(glm::cross(right, fwd));
  };

  const float gizAspect = (float)previewWidth / (float)previewHeight;

  for (size_t mi = 0; mi < meshes3d.size(); ++mi) {
    const Mesh3D &m = meshes3d[mi];
    if (m.isCamera) {
      glm::vec3 pos = GetMesh3DWorldPosition(mi);
      glm::vec3 fwd = Mesh3DLocalDirToWorld(mi, ForwardFromEuler(m.userRotation));
      glm::vec3 right, up;
      basis(fwd, right, up);
      const glm::vec3 col(0.78f, 0.82f, 0.88f);
      const bool ortho = m.camProjection == 1;
      // The marker shows where a perspective camera is and looks; its view
      // volume would cross the whole scene, so only the selected one shows it.
      // A 2D camera always keeps its frame: that is the picture's border.
      const bool selected = m.objectId != 0 && m.objectId == gizmoSelection;
      if (!ortho && !selected)
        continue;
      const float dist = 2.5f;
      const float nearD = ortho ? 0.0f : 0.25f; // clear of the marker
      const auto corners = [&](float d, glm::vec3 (&c)[4]) {
        const float hH =
            ortho ? m.camOrthoSize : std::tan(glm::radians(m.camFov) * 0.5f) * d;
        const glm::vec3 x = right * (hH * gizAspect), y = up * hH;
        const glm::vec3 at = pos + fwd * d;
        c[0] = at - x + y;
        c[1] = at + x + y;
        c[2] = at + x - y;
        c[3] = at - x - y;
      };
      glm::vec3 n[4], f[4];
      corners(nearD, n);
      corners(dist, f);
      for (int e = 0; e < 4; ++e) {
        addLine(n[e], n[(e + 1) % 4], col);
        if (!selected)
          continue;
        addLine(f[e], f[(e + 1) % 4], col);
        addLine(n[e], f[e], col);
      }
    } else if (m.isLight && m.lightType == 0) {
      // Directional light: dashed ray + small arrowhead along its direction.
      glm::vec3 pos = GetMesh3DWorldPosition(mi);
      glm::vec3 fwd = Mesh3DLocalDirToWorld(mi, ForwardFromEuler(m.userRotation));
      glm::vec3 right, up;
      basis(fwd, right, up);
      glm::vec3 col = m.lightColor;
      glm::vec3 tip = pos + fwd * 2.0f;
      addDashed(pos, tip, col);
      glm::vec3 back = tip - fwd * 0.3f;
      addDashed(tip, back + right * 0.15f, col);
      addDashed(tip, back - right * 0.15f, col);
      addDashed(tip, back + up * 0.15f, col);
      addDashed(tip, back - up * 0.15f, col);
    }
  }

  // Collider wireframes, when the user shows them (off by default).
  const ilmeee::ColliderGizmoSettings &show = colliderGizmos;
  colliders = colliders && show.show && show.opacity > 0.0f;
  std::vector<glm::vec3> colliderLines;
  for (size_t mi = 0; colliders && mi < meshes3d.size(); ++mi) {
    const Mesh3D &m = meshes3d[mi];
    if (!m.collider.enabled || m.isLight || m.isCamera)
      continue;
    if (show.selectedOnly && (m.objectId == 0 || m.objectId != gizmoSelection))
      continue;
    colliderLines.clear();
    const ilmeee::TriangleMeshCollider *tris =
        m.collider.shape == ilmeee::ColliderShape::Mesh ? GetMeshCollider(mi)
                                                        : nullptr;
    ilmeee::AppendShapeWireframe(
        tris ? ilmeee::MakeMeshShape(*tris)
             : ilmeee::MakeWorldShape(m.collider, GetMesh3DWorldTRS(mi)),
        colliderLines);
    const glm::vec4 col(m.collider.isTrigger ? show.triggerColor : show.color,
                        show.opacity);
    for (const glm::vec3 &p : colliderLines)
      verts.push_back({p, col});
  }

  if (verts.empty()) {
    gizmoVertexCount = 0;
    return;
  }

  VkDeviceSize bytes = sizeof(GV) * verts.size();
  if (bytes > gizmoCapacity) {
    if (gizmoVertexBuffer != VK_NULL_HANDLE) {
      vkDestroyBuffer(device, gizmoVertexBuffer, nullptr);
      vkFreeMemory(device, gizmoVertexMemory, nullptr);
      gizmoVertexBuffer = VK_NULL_HANDLE;
      gizmoVertexMemory = VK_NULL_HANDLE;
    }
    VkDeviceSize cap = bytes + 8192;
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = cap;
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bi, nullptr, &gizmoVertexBuffer) != VK_SUCCESS)
      return;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(device, gizmoVertexBuffer, &mr);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMemoryType(
        mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(device, &ai, nullptr, &gizmoVertexMemory) !=
        VK_SUCCESS)
      return;
    VK_CHECK_RESULT(vkBindBufferMemory(device, gizmoVertexBuffer, gizmoVertexMemory, 0));
    gizmoCapacity = cap;
  }

  void *dst = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, gizmoVertexMemory, 0, bytes, 0, &dst));
  std::memcpy(dst, verts.data(), (size_t)bytes);
  vkUnmapMemory(device, gizmoVertexMemory);
  gizmoVertexCount = (uint32_t)verts.size();

  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, gizmoPipeline);
  vkCmdPushConstants(cmd, gizmoPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                     sizeof(glm::mat4), glm::value_ptr(viewProj));
  VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(cmd, 0, 1, &gizmoVertexBuffer, offsets);
  vkCmdDraw(cmd, gizmoVertexCount, 1, 0, 0);
}

// ---------------------------------------------------------------------------
// 3D Particle billboard pipelines
// ---------------------------------------------------------------------------

void SceneRenderer::InitParticlePipelines() {
  if (device == VK_NULL_HANDLE || meshSceneSetLayout == VK_NULL_HANDLE ||
      offscreen.renderPass == VK_NULL_HANDLE)
    return;
  VkShaderModule vert = VK_NULL_HANDLE, frag = VK_NULL_HANDLE;
  try {
    vert = LoadShader("assets/shaders/vulkan/scene_particle.vert.spv");
    frag = LoadShader("assets/shaders/vulkan/scene_particle.frag.spv");
  } catch (const std::exception &e) {
    if (vert != VK_NULL_HANDLE)
      vkDestroyShaderModule(device, vert, nullptr);
    Debug::Log(std::string("Particles disabled: ") + e.what(),
               Debug::LogLevel::WARNING);
    return;
  }

  VkPushConstantRange push{};
  push.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  push.offset = 0;
  push.size = sizeof(float);

  VkPipelineLayoutCreateInfo layoutInfo{};
  layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  layoutInfo.setLayoutCount = 1;
  layoutInfo.pSetLayouts = &meshSceneSetLayout;
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &push;
  if (vkCreatePipelineLayout(device, &layoutInfo, nullptr,
                             &particlePipelineLayout) != VK_SUCCESS) {
    vkDestroyShaderModule(device, vert, nullptr);
    vkDestroyShaderModule(device, frag, nullptr);
    return;
  }

  VkPipelineShaderStageCreateInfo stages[2]{};
  stages[0].sType = stages[1].sType =
      VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vert;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = frag;
  stages[1].pName = "main";

  VkVertexInputBindingDescription binding{};
  binding.binding = 0;
  binding.stride = sizeof(ilmeee::ParticleVertex);
  binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

  VkVertexInputAttributeDescription attrs[4]{};
  attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,
              (uint32_t)offsetof(ilmeee::ParticleVertex, pos)};
  attrs[1] = {1, 0, VK_FORMAT_R32G32_SFLOAT,
              (uint32_t)offsetof(ilmeee::ParticleVertex, uv)};
  attrs[2] = {2, 0, VK_FORMAT_R32G32B32A32_SFLOAT,
              (uint32_t)offsetof(ilmeee::ParticleVertex, color)};
  attrs[3] = {3, 0, VK_FORMAT_R32G32_SFLOAT,
              (uint32_t)offsetof(ilmeee::ParticleVertex, params)};

  VkPipelineVertexInputStateCreateInfo vi{};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vi.vertexBindingDescriptionCount = 1;
  vi.pVertexBindingDescriptions = &binding;
  vi.vertexAttributeDescriptionCount = 4;
  vi.pVertexAttributeDescriptions = attrs;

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

  VkPipelineDepthStencilStateCreateInfo ds{};
  ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
  ds.depthTestEnable = VK_TRUE;
  ds.depthWriteEnable = VK_FALSE;
  ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

  const VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT,
                                VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynState{};
  dynState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dynState.dynamicStateCount = 2;
  dynState.pDynamicStates = dyn;

  const auto make = [&](bool additive) -> VkPipeline {
    VkPipelineColorBlendAttachmentState blend{};
    blend.blendEnable = VK_TRUE;
    blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                           VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blend.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    blend.dstColorBlendFactor =
        additive ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    blend.colorBlendOp = VK_BLEND_OP_ADD;
    blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blend.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &blend;

    VkGraphicsPipelineCreateInfo gi{};
    gi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gi.stageCount = 2;
    gi.pStages = stages;
    gi.pVertexInputState = &vi;
    gi.pInputAssemblyState = &ia;
    gi.pViewportState = &vp;
    gi.pRasterizationState = &rs;
    gi.pMultisampleState = &ms;
    gi.pDepthStencilState = &ds;
    gi.pColorBlendState = &cb;
    gi.pDynamicState = &dynState;
    gi.layout = particlePipelineLayout;
    gi.renderPass = offscreen.renderPass;
    VkPipeline pipe = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gi, nullptr,
                                  &pipe) != VK_SUCCESS)
      return VK_NULL_HANDLE;
    return pipe;
  };

  particleAlphaPipeline = make(false);
  particleAdditivePipeline = make(true);
  vkDestroyShaderModule(device, vert, nullptr);
  vkDestroyShaderModule(device, frag, nullptr);
}

void SceneRenderer::DrawParticles(VkCommandBuffer cmd, const glm::mat4 &view,
                                  const glm::mat4 &proj) {
  (void)proj;
  if (particleAlphaPipeline == VK_NULL_HANDLE ||
      particleAdditivePipeline == VK_NULL_HANDLE ||
      meshSceneSet == VK_NULL_HANDLE)
    return;

  particleAlphaScratch_.clear();
  particleAddScratch_.clear();

  const glm::vec3 camRight(view[0][0], view[1][0], view[2][0]);
  const glm::vec3 camUp(view[0][1], view[1][1], view[2][1]);
  const glm::vec3 camForward(-view[0][2], -view[1][2], -view[2][2]);
  const glm::vec3 camPos(glm::inverse(view)[3]);

  for (size_t i = 0; i < meshes3d.size(); ++i) {
    Mesh3D &m = meshes3d[i];
    if (!m.particle.enabled)
      continue;
    if (!m.particleRuntime.prewarmed)
      ilmeee::StepParticleEmitter(m.particle, m.particleRuntime,
                                  GetMesh3DWorldPosition(i), 0.0f, m.objectId);
    ilmeee::BuildParticleBillboards(m.particle, m.particleRuntime, camPos,
                                    camRight, camUp, camForward,
                                    particleAlphaScratch_, particleAddScratch_);
  }

  const size_t alphaCount = particleAlphaScratch_.size();
  const size_t addCount = particleAddScratch_.size();
  const size_t total = alphaCount + addCount;
  if (total == 0)
    return;

  const VkDeviceSize bytes =
      (VkDeviceSize)total * sizeof(ilmeee::ParticleVertex);
  if (bytes > particleVertexCapacity) {
    if (particleVertexBuffer != VK_NULL_HANDLE)
      vkDestroyBuffer(device, particleVertexBuffer, nullptr);
    if (particleVertexMemory != VK_NULL_HANDLE)
      vkFreeMemory(device, particleVertexMemory, nullptr);
    const VkDeviceSize allocBytes = std::max(bytes, (VkDeviceSize)(64 * 1024));
    VkBufferCreateInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = allocBytes;
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VK_CHECK_RESULT(vkCreateBuffer(device, &bi, nullptr, &particleVertexBuffer));
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(device, particleVertexBuffer, &mr);
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex = findMemoryType(
        mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                               VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VK_CHECK_RESULT(
        vkAllocateMemory(device, &ai, nullptr, &particleVertexMemory));
    VK_CHECK_RESULT(
        vkBindBufferMemory(device, particleVertexBuffer, particleVertexMemory, 0));
    particleVertexCapacity = allocBytes;
  }

  void *dst = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, particleVertexMemory, 0, bytes, 0, &dst));
  auto *out = static_cast<ilmeee::ParticleVertex *>(dst);
  if (alphaCount > 0)
    std::memcpy(out, particleAlphaScratch_.data(),
                alphaCount * sizeof(ilmeee::ParticleVertex));
  if (addCount > 0)
    std::memcpy(out + alphaCount, particleAddScratch_.data(),
                addCount * sizeof(ilmeee::ParticleVertex));
  vkUnmapMemory(device, particleVertexMemory);

  const VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(cmd, 0, 1, &particleVertexBuffer, offsets);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          particlePipelineLayout, 0, 1, &meshSceneSet, 0,
                          nullptr);

  if (alphaCount > 0) {
    const float additiveFlag = 0.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      particleAlphaPipeline);
    vkCmdPushConstants(cmd, particlePipelineLayout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float),
                       &additiveFlag);
    vkCmdDraw(cmd, (uint32_t)alphaCount, 1, 0, 0);
  }
  if (addCount > 0) {
    const float additiveFlag = 1.0f;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      particleAdditivePipeline);
    vkCmdPushConstants(cmd, particlePipelineLayout,
                       VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(float),
                       &additiveFlag);
    vkCmdDraw(cmd, (uint32_t)addCount, 1, (uint32_t)alphaCount, 0);
  }
}

void SceneRenderer::UpdateParticles(float deltaSeconds) {
  for (size_t i = 0; i < meshes3d.size(); ++i) {
    Mesh3D &m = meshes3d[i];
    if (!m.particle.enabled && m.particleRuntime.particles.empty())
      continue;
    ilmeee::StepParticleEmitter(m.particle, m.particleRuntime,
                                GetMesh3DWorldPosition(i), deltaSeconds,
                                m.objectId);
  }
}

void SceneRenderer::ResetParticles() {
  for (auto &m : meshes3d)
    m.particleRuntime.Reset(m.objectId);
}

void SceneRenderer::BurstParticles(size_t i, int count) {
  if (i >= meshes3d.size())
    return;
  Mesh3D &m = meshes3d[i];
  ilmeee::BurstParticleEmitter(m.particle, m.particleRuntime,
                               GetMesh3DWorldPosition(i), count, m.objectId);
}

void SceneRenderer::ClearParticles(size_t i) {
  if (i >= meshes3d.size())
    return;
  meshes3d[i].particleRuntime.particles.clear();
  meshes3d[i].particleRuntime.spawnAccum = 0.0f;
}

bool SceneRenderer::LoadParticleEmitter(const std::string &name,
                                        std::string_view preset) {
  if (!LoadCube(name, 0.25f))
    return false;
  Mesh3D &m = meshes3d.back();
  m.visible = false;
  if (!ilmeee::ApplyParticlePreset(m.particle, preset)) {
    m.particle = {};
    m.particle.enabled = true;
  }
  m.particleRuntime.Reset(m.objectId);
  return true;
}

// Shared 3D world recording for both the editor view and the player-camera
// preview. Sprites and the 2D overlay are editor-only and handled elsewhere.
void SceneRenderer::RecordWorld(VkCommandBuffer cmd, const glm::mat4 &view3d,
                                const glm::mat4 &proj3d, WorldView viewKind) {
  const bool editor = viewKind != WorldView::Game;
  glm::mat4 vp3d = proj3d * view3d;
  // The sun disc is a sky decoration: no sky in an orthographic view, and fog
  // hides everything that far away.
  if (editor && sunVisible && !fog.enabled && proj3d[3][3] != 1.0f && sun.pipeline != VK_NULL_HANDLE)
    DrawSun(cmd, vp3d);
  if (editor && grid3dVisible && grid3d.pipeline != VK_NULL_HANDLE)
    DrawGrid3D(cmd, view3d, proj3d);
  if (!meshes3d.empty() && meshPipeline != VK_NULL_HANDLE)
    DrawMeshes(cmd, view3d, proj3d, /*drawMarkers=*/editor, editor && wireframe);
  if (!meshes3d.empty() && particleAlphaPipeline != VK_NULL_HANDLE)
    DrawParticles(cmd, view3d, proj3d);
  if (editor && gizmoVisible && gizmoPipeline != VK_NULL_HANDLE)
    DrawGizmos(cmd, vp3d, /*colliders=*/viewKind == WorldView::Editor);
}

void SceneRenderer::EnsureBloomPass() {
  if (bloomInitTried || device == VK_NULL_HANDLE)
    return;
  bloomInitTried = true;
  std::string error;
  if (!bloomPass.Init(
          device, offscreen.format,
          [this](const std::string &path) { return LoadShader(path); },
          [this](uint32_t bits, VkMemoryPropertyFlags flags) {
            return findMemoryType(bits, flags);
          },
          &error))
    Debug::Log("Bloom disabled: " + error, Debug::LogLevel::WARNING);
}

void SceneRenderer::EnsurePostProcessPass() {
  if (postProcessInitTried || device == VK_NULL_HANDLE)
    return;
  postProcessInitTried = true;
  std::string error;
  if (!postProcessPass.Init(
          device, offscreen.format,
          [this](const std::string &path) { return LoadShader(path); },
          [this](uint32_t bits, VkMemoryPropertyFlags flags) {
            return findMemoryType(bits, flags);
          },
          &error))
    Debug::Log("Post-process disabled: " + error, Debug::LogLevel::WARNING);
}

float SceneRenderer::CurrentPostProcessTime() const {
  using Clock = std::chrono::steady_clock;
  static const Clock::time_point start = Clock::now();
  const double sec = std::chrono::duration<double>(Clock::now() - start).count();
  return static_cast<float>(std::fmod(sec, 3600.0));
}

void SceneRenderer::SubmitOffscreenPass(
    const Offscreen &target, int w, int h,
    const std::function<void(VkCommandBuffer)> &record, bool applyBloom,
    const std::function<void(VkCommandBuffer)> &after, bool applyPostProcess) {
  VkCommandBuffer cmd = AcquireOffscreenCmd();
  if (cmd == VK_NULL_HANDLE)
    return;
  UpdateWorldTexts();

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  VK_CHECK_RESULT(vkBeginCommandBuffer(cmd, &beginInfo));
  RecordDynamicTextureUploads(cmd);

  VkRenderPassBeginInfo rp{};
  rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rp.renderPass = target.renderPass;
  rp.framebuffer = target.framebuffer;
  rp.renderArea.offset = {0, 0};
  rp.renderArea.extent = {(uint32_t)w, (uint32_t)h};
  VkClearValue clears[2];
  const glm::vec4 clear = GetClearColor();
  clears[0].color = {{clear.x, clear.y, clear.z, clear.w}};
  clears[1].depthStencil = {1.0f, 0};
  rp.clearValueCount = 2;
  rp.pClearValues = clears;
  vkCmdBeginRenderPass(cmd, &rp, VK_SUBPASS_CONTENTS_INLINE);

  VkViewport vpRect{};
  vpRect.width = (float)w;
  vpRect.height = (float)h;
  vpRect.maxDepth = 1.0f;
  vkCmdSetViewport(cmd, 0, 1, &vpRect);
  VkRect2D sc{};
  sc.extent = {(uint32_t)w, (uint32_t)h};
  vkCmdSetScissor(cmd, 0, 1, &sc);

  record(cmd);

  vkCmdEndRenderPass(cmd);
  if (applyBloom && bloom.enabled) {
    EnsureBloomPass();
#ifdef __ANDROID__
    ilmeee::BloomSettings mobileBloom = bloom;
    mobileBloom.iterations = std::min(mobileBloom.iterations, 4);
    bloomPass.Record(cmd, target.view, w, h, mobileBloom);
#else
    bloomPass.Record(cmd, target.view, w, h, bloom);
#endif
  }
  if (applyPostProcess && postProcess.Active()) {
    EnsurePostProcessPass();
    postProcessPass.Record(cmd, target.image, target.view, w, h, postProcess,
                           CurrentPostProcessTime());
  }
  if (after)
    after(cmd);
  VK_CHECK_RESULT(vkEndCommandBuffer(cmd));
  SubmitOffscreenCommands(cmd);
}

bool SceneRenderer::RenderGameView() {
  if (device == VK_NULL_HANDLE || offscreen.framebuffer == VK_NULL_HANDLE ||
      width <= 0 || height <= 0)
    return false;
  glm::mat4 view, proj;
  if (!ComputePlayerCameraMatrices((float)width / (float)height, view, proj))
    return false;
  SubmitOffscreenPass(
      offscreen, width, height,
      [&](VkCommandBuffer cmd) { RecordWorld(cmd, view, proj, WorldView::Game); },
      /*bloom=*/true, {}, /*applyPostProcess=*/true);
  return true;
}

bool SceneRenderer::RenderXrEye(uint32_t eye, const glm::mat4 &view,
                                const glm::mat4 &proj, int w, int h,
                                VkImage target) {
  if (device == VK_NULL_HANDLE || target == VK_NULL_HANDLE || eye > 1 ||
      w <= 0 || h <= 0)
    return false;
  if (xrEyeWidth != w || xrEyeHeight != h) {
    vkDeviceWaitIdle(device); // the window may still be showing the old one
    WaitOffscreenWork();
    xrEyeWidth = xrEyeHeight = 0;
    for (Offscreen &e : xrEyes) {
      DestroyOffscreenTarget(e);
      if (!CreateOffscreenTarget(e, w, h, /*transferSrc=*/true,
                                 /*registerImGui=*/true))
        return false;
    }
    xrEyeWidth = w;
    xrEyeHeight = h;
  }
  const Offscreen &source = xrEyes[eye];
  SubmitOffscreenPass(
      source, w, h,
      [&](VkCommandBuffer cmd) { RecordWorld(cmd, view, proj, WorldView::Game); },
      /*bloom=*/true,
      [&](VkCommandBuffer cmd) {
        VkImageMemoryBarrier in[2]{};
        for (VkImageMemoryBarrier &b : in) {
          b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
          b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
          b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
          b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        }
        in[0].image = source.image;
        in[0].oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        in[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        in[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        in[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        in[1].image = target;
        in[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; // all of it is replaced
        in[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        in[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                             nullptr, 2, in);

        // A copy, not a blit: our bytes are already sRGB encoded, and a blit
        // into an sRGB image would encode them a second time (washed out).
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = {(uint32_t)w, (uint32_t)h, 1};
        vkCmdCopyImage(cmd, source.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       target, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

        VkImageMemoryBarrier out[2] = {in[0], in[1]};
        out[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        out[0].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        out[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        out[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        out[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        out[1].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        out[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        out[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                 VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                             0, 0, nullptr, 0, nullptr, 2, out);
      },
      /*applyPostProcess=*/true);
  return true;
}

VkDescriptorSet SceneRenderer::GetXrEyeDescriptorSet(uint32_t eye) const {
  return eye < 2 ? xrEyes[eye].descriptorSet : VK_NULL_HANDLE;
}

bool SceneRenderer::ReadbackXrEye(uint32_t eye, std::vector<uint8_t> &rgba,
                                  int &outWidth, int &outHeight) {
  if (eye > 1 || !ReadbackOffscreenImage(xrEyes[eye].image, xrEyeWidth,
                                         xrEyeHeight, rgba, /*flipY=*/false))
    return false;
  outWidth = xrEyeWidth;
  outHeight = xrEyeHeight;
  return true;
}

bool SceneRenderer::ReadbackOffscreenImage(VkImage image, int w, int h,
                                           std::vector<uint8_t> &rgba,
                                           bool flipY) {
  if (device == VK_NULL_HANDLE || image == VK_NULL_HANDLE || w <= 0 || h <= 0)
    return false;
  WaitOffscreenWork();
  const VkDeviceSize size = (VkDeviceSize)w * (VkDeviceSize)h * 4;

  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = size;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateBuffer(device, &bi, nullptr, &buffer) != VK_SUCCESS)
    return false;
  VkMemoryRequirements mr;
  vkGetBufferMemoryRequirements(device, buffer, &mr);
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = mr.size;
  ai.memoryTypeIndex =
      findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                            VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  if (vkAllocateMemory(device, &ai, nullptr, &memory) != VK_SUCCESS) {
    vkDestroyBuffer(device, buffer, nullptr);
    return false;
  }
  VK_CHECK_RESULT(vkBindBufferMemory(device, buffer, memory, 0));

  VkCommandBufferAllocateInfo alloc{};
  alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  alloc.commandPool = commandPool;
  alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  alloc.commandBufferCount = 1;
  VkCommandBuffer cmd;
  VK_CHECK_RESULT(vkAllocateCommandBuffers(device, &alloc, &cmd));
  VkCommandBufferBeginInfo begin{};
  begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  VK_CHECK_RESULT(vkBeginCommandBuffer(cmd, &begin));

  // The render pass leaves the image SHADER_READ_ONLY; borrow it as a copy
  // source and hand it back in the same layout.
  VkImageMemoryBarrier toSrc{};
  toSrc.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toSrc.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  toSrc.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  toSrc.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  toSrc.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  toSrc.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSrc.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toSrc.image = image;
  toSrc.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &toSrc);

  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {(uint32_t)w, (uint32_t)h, 1};
  vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         buffer, 1, &region);

  VkImageMemoryBarrier back = toSrc;
  back.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  back.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  back.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  back.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
                       nullptr, 1, &back);

  VK_CHECK_RESULT(vkEndCommandBuffer(cmd));
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &cmd;
  VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submit, VK_NULL_HANDLE));
  VK_CHECK_RESULT(vkQueueWaitIdle(graphicsQueue));
  vkFreeCommandBuffers(device, commandPool, 1, &cmd);

  void *mapped = nullptr;
  VK_CHECK_RESULT(vkMapMemory(device, memory, 0, size, 0, &mapped));
  const uint8_t *src = static_cast<const uint8_t *>(mapped);
  if (!flipY) {
    rgba.assign(src, src + size);
  } else {
    rgba.resize((size_t)size);
    const size_t row = (size_t)w * 4;
    for (int y = 0; y < h; ++y)
      std::copy_n(src + (size_t)(h - 1 - y) * row, row,
                  rgba.data() + (size_t)y * row);
  }
  vkUnmapMemory(device, memory);
  vkDestroyBuffer(device, buffer, nullptr);
  vkFreeMemory(device, memory, nullptr);
  return true;
}

bool SceneRenderer::ReadbackViewport(std::vector<uint8_t> &rgba,
                                     int &outWidth, int &outHeight) {
  if (!ReadbackOffscreenImage(offscreen.image, width, height, rgba,
                              /*flipY=*/false))
    return false;
  outWidth = width;
  outHeight = height;
  return true;
}

bool SceneRenderer::RenderSpectatorView(const glm::mat4 &view,
                                        const glm::mat4 &proj, int w, int h,
                                        bool editorOverlays, bool applyBloom,
                                        std::vector<uint8_t> &outRgba,
                                        bool applyPostProcess,
                                        bool gameCamera) {
  if (device == VK_NULL_HANDLE || w <= 0 || h <= 0)
    return false;
  WaitOffscreenWork();
  if (spectator.framebuffer == VK_NULL_HANDLE || spectatorWidth != w ||
      spectatorHeight != h) {
    DestroyOffscreenTarget(spectator);
    if (!CreateOffscreenTarget(spectator, w, h, /*transferSrc=*/true,
                               /*registerImGui=*/false)) {
      spectatorWidth = spectatorHeight = 0;
      return false;
    }
    spectatorWidth = w;
    spectatorHeight = h;
  }
  const WorldView mode = !editorOverlays ? WorldView::Game
                         : gameCamera    ? WorldView::GameMarkers
                                         : WorldView::Editor;
  SubmitOffscreenPass(
      spectator, w, h,
      [&](VkCommandBuffer cmd) { RecordWorld(cmd, view, proj, mode); },
      applyBloom, {}, applyPostProcess);
  return ReadbackOffscreenImage(spectator.image, w, h, outRgba,
                                /*flipY=*/true);
}

// ---------------------------------------------------------------------------
// Player-camera preview (second offscreen target, own render pass)
// ---------------------------------------------------------------------------

void SceneRenderer::CreatePreviewResources() {
  if (device == VK_NULL_HANDLE)
    return;
  if (!CreateOffscreenTarget(preview, previewWidth, previewHeight,
                             /*transferSrc=*/false, /*registerImGui=*/true)) {
    throw std::runtime_error("Failed to create preview target!");
  }
  previewReady = true;
}

void SceneRenderer::DestroyPreviewResources() {
  DestroyOffscreenTarget(preview);
  previewReady = false;
}

void SceneRenderer::RenderPlayerCameraPreview() {
  if (!previewReady || preview.framebuffer == VK_NULL_HANDLE)
    return;
  float aspect = (float)previewWidth / (float)previewHeight;
  glm::mat4 view, proj;
  if (!ComputePlayerCameraMatrices(aspect, view, proj))
    return;
  // Game view: the preview shows exactly what a built game will.
  SubmitOffscreenPass(
      preview, previewWidth, previewHeight,
      [&](VkCommandBuffer cmd) { RecordWorld(cmd, view, proj, WorldView::Game); },
      /*bloom=*/true, {}, /*applyPostProcess=*/true);
}

VkDescriptorSet SceneRenderer::GetPlayerCameraPreviewDescriptor() const {
  return preview.descriptorSet;
}

VkDescriptorSet SceneRenderer::RenderCinematicPreview() {
  constexpr int kWidth = 960, kHeight = 540;
  glm::mat4 view, proj;
  if (device == VK_NULL_HANDLE ||
      !ComputePlayerCameraMatrices((float)kWidth / (float)kHeight, view, proj))
    return VK_NULL_HANDLE;
  if (cinematicPreview.framebuffer == VK_NULL_HANDLE &&
      !CreateOffscreenTarget(cinematicPreview, kWidth, kHeight,
                             /*transferSrc=*/false, /*registerImGui=*/true))
    return VK_NULL_HANDLE;
  SubmitOffscreenPass(
      cinematicPreview, kWidth, kHeight,
      [&](VkCommandBuffer cmd) { RecordWorld(cmd, view, proj, WorldView::Game); },
      /*bloom=*/true, {}, /*applyPostProcess=*/true);
  return cinematicPreview.descriptorSet;
}

// ---------------------------------------------------------------------------
// Media objects: video screen + audio source marker
// ---------------------------------------------------------------------------

bool SceneRenderer::LoadScreen(const std::string &name, float width,
                               float height) {
  if (device == VK_NULL_HANDLE)
    return false;
  const float w = width * 0.5f, h = height * 0.5f;
  const glm::vec3 n(0.0f, 0.0f, 1.0f);
  // Image row 0 is the top of the frame, so the top edge gets v = 0.
  std::vector<MeshVertex> verts = {
      {{-w, -h, 0.0f}, n, {0.0f, 1.0f}},
      {{w, -h, 0.0f}, n, {1.0f, 1.0f}},
      {{w, h, 0.0f}, n, {1.0f, 0.0f}},
      {{-w, h, 0.0f}, n, {0.0f, 0.0f}},
  };
  std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
  Mesh3D mesh;
  mesh.path = "<primitive:screen>";
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-w, -h, 0.0f);
  mesh.aabbMax = glm::vec3(w, h, 0.0f);
  mesh.autoFit = glm::mat4(1.0f);
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  // Dark "screen off" colour until a video frame arrives.
  for (SubMesh &sm : mesh.submeshes)
      sm.diffuse = glm::vec3(0.06f, 0.06f, 0.08f);
  mesh.video.enabled = true;
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::LoadSprite(const std::string &name) {
  if (device == VK_NULL_HANDLE)
    return false;
  const glm::vec3 n(0.0f, 0.0f, 1.0f);
  std::vector<MeshVertex> verts = {
      {{-0.5f, -0.5f, 0.0f}, n, {0.0f, 1.0f}},
      {{0.5f, -0.5f, 0.0f}, n, {1.0f, 1.0f}},
      {{0.5f, 0.5f, 0.0f}, n, {1.0f, 0.0f}},
      {{-0.5f, 0.5f, 0.0f}, n, {0.0f, 0.0f}},
  };
  std::vector<uint32_t> idx = {0, 1, 2, 0, 2, 3};
  Mesh3D mesh;
  mesh.path = "<primitive:sprite>";
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-0.5f, -0.5f, 0.0f);
  mesh.aabbMax = glm::vec3(0.5f, 0.5f, 0.0f);
  mesh.isSprite = true;
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  for (SubMesh &sm : mesh.submeshes)
    sm.diffuse = glm::vec3(1.0f);
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::LoadAudioSource(const std::string &name) {
  if (device == VK_NULL_HANDLE)
    return false;
  // Octahedron marker with flat faces, distinct from the light sphere and
  // the camera box.
  const float r = 0.18f;
  const glm::vec3 p[6] = {{r, 0, 0},  {-r, 0, 0}, {0, r, 0},
                          {0, -r, 0}, {0, 0, r},  {0, 0, -r}};
  const int faces[8][3] = {{0, 2, 4}, {4, 2, 1}, {1, 2, 5}, {5, 2, 0},
                           {4, 3, 0}, {1, 3, 4}, {5, 3, 1}, {0, 3, 5}};
  std::vector<MeshVertex> verts;
  std::vector<uint32_t> idx;
  for (const auto &f : faces) {
    const glm::vec3 n =
        glm::normalize(glm::cross(p[f[1]] - p[f[0]], p[f[2]] - p[f[0]]));
    for (int k = 0; k < 3; ++k) {
      idx.push_back((uint32_t)verts.size());
      verts.push_back({p[f[k]], n});
    }
  }
  Mesh3D mesh;
  mesh.path = "<primitive:audio>";
  mesh.displayName = name;
  mesh.aabbMin = glm::vec3(-r);
  mesh.aabbMax = glm::vec3(r);
  mesh.autoFit = glm::mat4(1.0f);
  mesh.isAudioEmitter = true;
  mesh.audio.enabled = true;
  if (!UploadMeshBuffers(mesh, verts, idx)) {
    DestroyMesh(mesh);
    return false;
  }
  meshes3d.push_back(std::move(mesh));
  return true;
}

bool SceneRenderer::GetPlayerCameraPose(glm::vec3 &position, glm::vec3 &right,
                                        glm::vec3 &forward) const {
  glm::mat4 view, proj;
  if (!ComputePlayerCameraMatrices(1.0f, view, proj))
    return false;
  const glm::mat4 world = glm::inverse(view);
  position = glm::vec3(world[3]);
  right = glm::normalize(glm::vec3(world[0]));
  forward = -glm::normalize(glm::vec3(world[2]));
  return true;
}

// ---------------------------------------------------------------------------
// Dynamic (streaming) textures
// ---------------------------------------------------------------------------

VkSampler SceneRenderer::EnsureDynamicSampler() {
  if (dynamicSampler != VK_NULL_HANDLE || device == VK_NULL_HANDLE)
    return dynamicSampler;
  VkSamplerCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  si.magFilter = VK_FILTER_LINEAR;
  si.minFilter = VK_FILTER_LINEAR;
  si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  si.maxLod = 0.0f;
  if (vkCreateSampler(device, &si, nullptr, &dynamicSampler) != VK_SUCCESS)
    dynamicSampler = VK_NULL_HANDLE;
  return dynamicSampler;
}

int SceneRenderer::CreateDynamicTexture(int w, int h) {
  if (device == VK_NULL_HANDLE || w <= 0 || h <= 0)
    return 0;
  if (EnsureDynamicSampler() == VK_NULL_HANDLE)
    return 0;

  DynamicTexture t;
  t.width = w;
  t.height = h;
  const VkDeviceSize bytes = (VkDeviceSize)w * h * 4;

  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = bytes;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkMemoryRequirements mr;
  VkMemoryAllocateInfo ai{};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;

  VkImageCreateInfo ii{};
  ii.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.extent = {(uint32_t)w, (uint32_t)h, 1};
  ii.mipLevels = 1;
  ii.arrayLayers = 1;
  ii.format = VK_FORMAT_R8G8B8A8_UNORM;
  ii.tiling = VK_IMAGE_TILING_OPTIMAL;
  ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  ii.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;

  bool ok = vkCreateBuffer(device, &bi, nullptr, &t.staging) == VK_SUCCESS;
  if (ok) {
    vkGetBufferMemoryRequirements(device, t.staging, &mr);
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex =
        findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    ok = vkAllocateMemory(device, &ai, nullptr, &t.stagingMemory) ==
             VK_SUCCESS &&
         vkBindBufferMemory(device, t.staging, t.stagingMemory, 0) ==
             VK_SUCCESS &&
         vkMapMemory(device, t.stagingMemory, 0, bytes, 0, &t.mapped) ==
             VK_SUCCESS;
  }
  if (ok)
    ok = vkCreateImage(device, &ii, nullptr, &t.image) == VK_SUCCESS;
  if (ok) {
    vkGetImageMemoryRequirements(device, t.image, &mr);
    ai.allocationSize = mr.size;
    ai.memoryTypeIndex =
        findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    ok = vkAllocateMemory(device, &ai, nullptr, &t.memory) == VK_SUCCESS &&
         vkBindImageMemory(device, t.image, t.memory, 0) == VK_SUCCESS;
  }
  if (ok) {
    VkImageViewCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vi.image = t.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    vi.subresourceRange.levelCount = 1;
    vi.subresourceRange.layerCount = 1;
    ok = vkCreateImageView(device, &vi, nullptr, &t.view) == VK_SUCCESS;
  }
  if (ok)
    t.descriptor = ImGui_ImplVulkan_AddTexture(
        dynamicSampler, t.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  if (!ok || t.descriptor == VK_NULL_HANDLE) {
    FreeDynamicTexture(t);
    return 0;
  }
  const int id = nextDynamicTexture++;
  dynamicTextures.emplace(id, t);
  return id;
}

void SceneRenderer::UpdateDynamicTexture(int id, const uint8_t *rgba) {
  auto it = dynamicTextures.find(id);
  if (it == dynamicTextures.end() || !rgba)
    return;
  // The in-flight scene pass may still be copying out of this staging
  // buffer (async mode); every other pass has finished already.
  WaitOffscreenWork();
  std::memcpy(it->second.mapped, rgba,
              (size_t)it->second.width * it->second.height * 4);
  it->second.pending = true;
}

VkDescriptorSet SceneRenderer::GetDynamicTextureDescriptor(int id) const {
  auto it = dynamicTextures.find(id);
  if (it == dynamicTextures.end())
    return VK_NULL_HANDLE;
  // A pending frame is copied at the start of the same command buffer that
  // draws with it, so it is valid as soon as it is pending.
  return (it->second.uploaded || it->second.pending) ? it->second.descriptor
                                                     : VK_NULL_HANDLE;
}

void SceneRenderer::FreeDynamicTexture(DynamicTexture &t) {
  if (t.descriptor != VK_NULL_HANDLE)
    ImGui_ImplVulkan_RemoveTexture(t.descriptor);
  if (t.view != VK_NULL_HANDLE)
    vkDestroyImageView(device, t.view, nullptr);
  if (t.image != VK_NULL_HANDLE)
    vkDestroyImage(device, t.image, nullptr);
  if (t.memory != VK_NULL_HANDLE)
    vkFreeMemory(device, t.memory, nullptr);
  if (t.staging != VK_NULL_HANDLE)
    vkDestroyBuffer(device, t.staging, nullptr);
  if (t.stagingMemory != VK_NULL_HANDLE)
    vkFreeMemory(device, t.stagingMemory, nullptr); // also unmaps
  t = DynamicTexture{};
}

void SceneRenderer::DestroyDynamicTexture(int id) {
  auto it = dynamicTextures.find(id);
  if (it == dynamicTextures.end())
    return;
  vkDeviceWaitIdle(device);
  // Meshes may still point at it until MediaSystem's next update.
  for (Mesh3D &m : meshes3d)
    if (m.videoTexture == it->second.descriptor)
      m.videoTexture = VK_NULL_HANDLE;
  FreeDynamicTexture(it->second);
  dynamicTextures.erase(it);
}

void SceneRenderer::RecordDynamicTextureUploads(VkCommandBuffer cmd) {
  for (auto &[id, t] : dynamicTextures) {
    if (!t.pending)
      continue;
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.oldLayout = t.uploaded ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL
                             : VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = t.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.srcAccessMask = t.uploaded ? VK_ACCESS_SHADER_READ_BIT : 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,
                         t.uploaded ? VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
                                    : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &b);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {(uint32_t)t.width, (uint32_t)t.height, 1};
    vkCmdCopyBufferToImage(cmd, t.staging, t.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &b);
    t.pending = false;
    t.uploaded = true;
  }
}
