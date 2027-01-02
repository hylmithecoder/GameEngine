#include "../../../include/core_engine/TextureManager.hpp"
#include "../../../include/core_engine/Debugger.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include <VkTools.hpp>
#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#ifndef ILMEEE_NO_KTX
#include <ktx.h>
#endif
#include <stb/stb_image.h>
#include <stdexcept>
#include <vector>

using namespace Debug;

TextureManager::~TextureManager() {
  ClearTextures();
  if (device != VK_NULL_HANDLE && mipSampler != VK_NULL_HANDLE) {
    vkDestroySampler(device, mipSampler, nullptr);
    mipSampler = VK_NULL_HANDLE;
  }
}

void TextureManager::SetCacheDir(const std::string &dir) { cacheDir = dir; }

void TextureManager::SetVulkanContext(VkDevice device,
                                      VkPhysicalDevice physicalDevice,
                                      VkQueue graphicsQueue,
                                      VkCommandPool commandPool,
                                      VkDescriptorPool descriptorPool,
                                      VkSampler sampler) {
  this->device = device;
  this->physicalDevice = physicalDevice;
  this->graphicsQueue = graphicsQueue;
  this->commandPool = commandPool;
  this->descriptorPool = descriptorPool;
  this->defaultSampler = sampler;
}

VkDescriptorSet TextureManager::GetTextureDescriptor(const std::string &path) {
  if (path.empty())
    return VK_NULL_HANDLE;

  auto it = textureCache.find(path);
  if (it != textureCache.end()) {
    it->second.lastScene = sceneCounter;
    return it->second.descriptorSet;
  }

  TextureResource res{};
  if (!LoadTexture(path, res))
    return VK_NULL_HANDLE;
  res.lastScene = sceneCounter;
  textureCache[path] = res;
  return res.descriptorSet;
}

bool TextureManager::ReloadTexture(const std::string &path) {
  auto it = textureCache.find(path);
  if (it == textureCache.end())
    return GetTextureDescriptor(path) != VK_NULL_HANDLE;
  TextureResource &old = it->second;
  const FileStamp now = StampOf(path);
  if (now == old.stamp)
    return true;
  // The generated .ktx2 is keyed by modified time only; drop one left by an
  // earlier version of the file with the same time.
  if (useKtxCache && now.mtime == old.stamp.mtime) {
    std::error_code ec;
    const std::string ktx = CacheKtxPathFor(path);
    if (!ktx.empty())
      std::filesystem::remove(ktx, ec);
  }
  TextureResource fresh{};
  if (!LoadTexture(path, fresh))
    return false; // unreadable (still being written?): keep the old image

  // Point the existing descriptor at the new image, so every surface, sprite
  // or UI element that holds it is refreshed too.
  vkDeviceWaitIdle(device);
  VkDescriptorImageInfo image{};
  image.sampler = mipSampler;
  image.imageView = fresh.view;
  image.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.dstSet = old.descriptorSet;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &image;
  vkUpdateDescriptorSets(device, 1, &write, 0, nullptr);
  // The .ktx2 made from the previous version can never be read again. Props
  // and environments are baked over and over, so these would pile up.
  if (useKtxCache && now.mtime != old.stamp.mtime) {
    const std::string stale = CacheKtxPathFor(path, old.stamp.mtime);
    std::error_code ec;
    if (!stale.empty())
      std::filesystem::remove(stale, ec);
  }
  ImGui_ImplVulkan_RemoveTexture(fresh.descriptorSet);
  fresh.descriptorSet = old.descriptorSet;
  fresh.lastScene = old.lastScene;

  vkDestroyImageView(device, old.view, nullptr);
  vkDestroyImage(device, old.image, nullptr);
  vkFreeMemory(device, old.memory, nullptr);
  old = fresh;
  return true;
}

TextureManager::FileStamp TextureManager::StampOf(const std::string &path) {
  FileStamp stamp;
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(path, ec);
  if (!ec)
    stamp.mtime = (int64_t)time.time_since_epoch().count();
  const auto size = std::filesystem::file_size(path, ec);
  if (!ec)
    stamp.size = (uint64_t)size;
  return stamp;
}

// Live previews of a prop are baked into the system's temp folder several
// times a second: no use writing a cache file for each.
static bool IsTemporary(const std::string &path) {
  std::error_code ec;
  const std::string temp = std::filesystem::temp_directory_path(ec).string();
  return !ec && temp.size() > 1 && path.starts_with(temp);
}

bool TextureManager::LoadTexture(const std::string &path,
                                 TextureResource &out) {
  // Taken before reading: a write during the load is seen as a change later.
  const FileStamp stamp = StampOf(path);
  std::string lower = path;
  std::transform(lower.begin(), lower.end(), lower.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  auto endsWith = [&](const char *suf) {
    size_t n = std::strlen(suf);
    return lower.size() >= n && lower.compare(lower.size() - n, n, suf) == 0;
  };
  const bool isKtx = endsWith(".ktx") || endsWith(".ktx2");

  // Strategy: .ktx files load directly; other images go through the
  // mipmapped KTX cache when enabled, falling back to a plain stb upload if
  // any step of the KTX path fails — so texturing can never regress.
  try {
    TextureResource res{};
    if (isKtx) {
      res = LoadTextureFromKTX(path);
    } else if (useKtxCache && !IsTemporary(path)) {
      std::string ktxPath = CacheKtxPathFor(path);
      if (ktxPath.empty())
        throw std::runtime_error("no cache path available");
      std::error_code ec;
      if (!std::filesystem::exists(ktxPath, ec)) {
        if (!BuildKtxCache(path, ktxPath))
          throw std::runtime_error("KTX cache build failed");
      }
      res = LoadTextureFromKTX(ktxPath);
    } else {
      res = LoadTextureVulkan(path);
    }
    out = res;
    out.stamp = stamp;
    return true;
  } catch (const std::exception &e) {
    if (!isKtx) {
      ::Log("KTX path failed for " + path + " (" + e.what() +
                "); falling back to stb",
            Debug::LogLevel::WARNING);
      try {
        out = LoadTextureVulkan(path);
        out.stamp = stamp;
        return true;
      } catch (const std::exception &e2) {
        ::Log("Failed to load texture: " + path + " - " + e2.what(),
              Debug::LogLevel::CRASH);
        return false;
      }
    }
    ::Log("Failed to load texture: " + path + " - " + e.what(),
          Debug::LogLevel::CRASH);
    return false;
  }
}

bool TextureManager::GetTextureSize(const std::string &path, int &width,
                                    int &height) const {
  const auto it = textureCache.find(path);
  if (it == textureCache.end() || it->second.width <= 0 ||
      it->second.height <= 0)
    return false;
  width = it->second.width;
  height = it->second.height;
  return true;
}

void TextureManager::ClearTextures() {
  if (device == VK_NULL_HANDLE)
    return;

  for (auto &pair : textureCache)
    DestroyTexture(pair.second);
  textureCache.clear();
}

void TextureManager::DestroyTexture(TextureResource &res) {
  if (res.descriptorSet != VK_NULL_HANDLE && ImGui::GetCurrentContext() &&
      ImGui::GetIO().BackendRendererUserData)
    ImGui_ImplVulkan_RemoveTexture(res.descriptorSet);
  if (res.view != VK_NULL_HANDLE)
    vkDestroyImageView(device, res.view, nullptr);
  if (res.image != VK_NULL_HANDLE)
    vkDestroyImage(device, res.image, nullptr);
  if (res.memory != VK_NULL_HANDLE)
    vkFreeMemory(device, res.memory, nullptr);
  res = {};
}

void TextureManager::BeginScene() {
  ++sceneCounter;
  if (device == VK_NULL_HANDLE)
    return;
  for (auto it = textureCache.begin(); it != textureCache.end();) {
    if (sceneCounter - it->second.lastScene > kKeepScenes) {
      DestroyTexture(it->second);
      it = textureCache.erase(it);
    } else {
      ++it;
    }
  }
}

namespace {
// What a half-finished texture upload still has to give back when a step in
// the middle fails.
struct UploadGuard {
  VkDevice device;
  VkBuffer &staging;
  VkDeviceMemory &stagingMemory;
  VkImage *image = nullptr;
  VkDeviceMemory *memory = nullptr;
  VkImageView *view = nullptr;
  bool done = false;
  ~UploadGuard() {
    vkDestroyBuffer(device, staging, nullptr);
    vkFreeMemory(device, stagingMemory, nullptr);
    if (done)
      return;
    if (view)
      vkDestroyImageView(device, *view, nullptr);
    if (image)
      vkDestroyImage(device, *image, nullptr);
    if (memory)
      vkFreeMemory(device, *memory, nullptr);
  }
};
} // namespace

uint32_t TextureManager::findMemoryType(uint32_t typeFilter,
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

TextureManager::TextureResource
TextureManager::LoadTextureVulkan(const std::string &path) {
  int texWidth, texHeight, texChannels;
  stbi_uc *pixels = stbi_load(path.c_str(), &texWidth, &texHeight, &texChannels,
                              STBI_rgb_alpha);
  VkDeviceSize imageSize = texWidth * texHeight * 4;

  if (!pixels) {
    throw std::runtime_error("failed to load texture image!");
  }

  // 1. Staging Buffer
  VkBuffer stagingBuffer = VK_NULL_HANDLE;
  VkDeviceMemory stagingBufferMemory = VK_NULL_HANDLE;
  TextureResource res;
  UploadGuard guard{device, stagingBuffer, stagingBufferMemory,
                    &res.image, &res.memory, &res.view};
  std::unique_ptr<stbi_uc, void (*)(void *)> pixelOwner(pixels,
                                                        stbi_image_free);

  VkBufferCreateInfo bufferInfo{};
  bufferInfo.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferInfo.size = imageSize;
  bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

  VK_CHECK_RESULT(vkCreateBuffer(device, &bufferInfo, nullptr, &stagingBuffer));

  VkMemoryRequirements memReqs;
  vkGetBufferMemoryRequirements(device, stagingBuffer, &memReqs);

  VkMemoryAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocInfo.allocationSize = memReqs.size;
  allocInfo.memoryTypeIndex = findMemoryType(
      memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                  VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

  VK_CHECK_RESULT(vkAllocateMemory(device, &allocInfo, nullptr, &stagingBufferMemory));
  VK_CHECK_RESULT(vkBindBufferMemory(device, stagingBuffer, stagingBufferMemory, 0));

  void *data;
  VK_CHECK_RESULT(vkMapMemory(device, stagingBufferMemory, 0, imageSize, 0, &data));
  memcpy(data, pixels, static_cast<size_t>(imageSize));
  vkUnmapMemory(device, stagingBufferMemory);
  pixelOwner.reset();

  // Full mip chain, generated on the GPU by blitting each level from the one
  // above (when the format supports linear blits). Without mips, distant
  // surfaces sample full-size textures: shimmering and heavy on mobile GPUs.
  uint32_t mipLevels = 1;
  {
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(physicalDevice,
                                        VK_FORMAT_R8G8B8A8_UNORM, &fp);
    const VkFormatFeatureFlags need =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    if ((fp.optimalTilingFeatures & need) == need)
      mipLevels = (uint32_t)std::floor(
                      std::log2((double)std::max(texWidth, texHeight))) +
                  1;
  }

  // 2. Create Image
  res.width = texWidth;
  res.height = texHeight;
  VkImageCreateInfo imageInfo{};
  imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.extent.width = static_cast<uint32_t>(texWidth);
  imageInfo.extent.height = static_cast<uint32_t>(texHeight);
  imageInfo.extent.depth = 1;
  imageInfo.mipLevels = mipLevels;
  imageInfo.arrayLayers = 1;
  imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                    VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                    VK_IMAGE_USAGE_SAMPLED_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;

  VK_CHECK_RESULT(vkCreateImage(device, &imageInfo, nullptr, &res.image));
  vkGetImageMemoryRequirements(device, res.image, &memReqs);

  allocInfo.allocationSize = memReqs.size;
  allocInfo.memoryTypeIndex = findMemoryType(
      memReqs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);

  VK_CHECK_RESULT(vkAllocateMemory(device, &allocInfo, nullptr, &res.memory));
  VK_CHECK_RESULT(vkBindImageMemory(device, res.image, res.memory, 0));

  // 3. Staging→image upload via a one-shot graphics-queue command
  // buffer. Two barriers: UNDEFINED→TRANSFER_DST around the copy, then
  // TRANSFER_DST→SHADER_READ_ONLY before sampling. Synchronous (queue
  // wait idle) since texture loads are cold-path / load-time.
  {
    VkCommandBufferAllocateInfo cmdAllocInfo{};
    cmdAllocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmdAllocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmdAllocInfo.commandPool = commandPool;
    cmdAllocInfo.commandBufferCount = 1;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VK_CHECK_RESULT(vkAllocateCommandBuffers(device, &cmdAllocInfo, &cmd));

    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK_RESULT(vkBeginCommandBuffer(cmd, &beginInfo));

    VkImageMemoryBarrier toDst{};
    toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toDst.image = res.image;
    toDst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toDst.subresourceRange.baseMipLevel = 0;
    toDst.subresourceRange.levelCount = mipLevels;
    toDst.subresourceRange.baseArrayLayer = 0;
    toDst.subresourceRange.layerCount = 1;
    toDst.srcAccessMask = 0;
    toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &toDst);

    VkBufferImageCopy region{};
    region.bufferOffset = 0;
    region.bufferRowLength = 0;
    region.bufferImageHeight = 0;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = 0;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageOffset = {0, 0, 0};
    region.imageExtent = {static_cast<uint32_t>(texWidth),
                          static_cast<uint32_t>(texHeight), 1};
    vkCmdCopyBufferToImage(cmd, stagingBuffer, res.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    // Level i-1 (just written) → source; blit it half-size into level i;
    // then level i-1 is final and goes to shader-read.
    int32_t mw = texWidth, mh = texHeight;
    VkImageMemoryBarrier level = toDst;
    level.subresourceRange.levelCount = 1;
    for (uint32_t i = 1; i < mipLevels; ++i) {
      level.subresourceRange.baseMipLevel = i - 1;
      level.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
      level.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      level.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      level.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                           nullptr, 1, &level);
      VkImageBlit blit{};
      blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i - 1, 0, 1};
      blit.srcOffsets[1] = {mw, mh, 1};
      const int32_t nw = std::max(1, mw / 2), nh = std::max(1, mh / 2);
      blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
      blit.dstOffsets[1] = {nw, nh, 1};
      vkCmdBlitImage(cmd, res.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     res.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                     VK_FILTER_LINEAR);
      level.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
      level.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
      level.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
      level.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
      vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0,
                           nullptr, 0, nullptr, 1, &level);
      mw = nw;
      mh = nh;
    }
    // Last level was only ever a blit destination.
    level.subresourceRange.baseMipLevel = mipLevels - 1;
    level.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    level.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    level.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    level.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                         0, nullptr, 1, &level);

    VK_CHECK_RESULT(vkEndCommandBuffer(cmd));

    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cmd;
    VK_CHECK_RESULT(vkQueueSubmit(graphicsQueue, 1, &submit, VK_NULL_HANDLE));
    VK_CHECK_RESULT(vkQueueWaitIdle(graphicsQueue));
    vkFreeCommandBuffers(device, commandPool, 1, &cmd);
  }

  VkImageViewCreateInfo viewInfo{};
  viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  viewInfo.image = res.image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
  viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  viewInfo.subresourceRange.levelCount = mipLevels;
  viewInfo.subresourceRange.layerCount = 1;

  VK_CHECK_RESULT(vkCreateImageView(device, &viewInfo, nullptr, &res.view));

  // Our own trilinear sampler (also outlives viewport resizes, unlike the
  // offscreen sampler handed in as defaultSampler).
  EnsureMipSampler();
  res.descriptorSet = ImGui_ImplVulkan_AddTexture(
      mipSampler, res.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

  guard.done = true; // the staging buffer goes away with it
  return res;
}

// ---------------------------------------------------------------------------
// KTX2 cache path: image -> mipmapped .ktx2 (cached) -> Vulkan image.
// ---------------------------------------------------------------------------

void TextureManager::EnsureMipSampler() {
  if (mipSampler != VK_NULL_HANDLE || device == VK_NULL_HANDLE)
    return;
  VkSamplerCreateInfo s{};
  s.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  s.magFilter = VK_FILTER_LINEAR;
  s.minFilter = VK_FILTER_LINEAR;
  s.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  s.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  s.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  s.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
  s.minLod = 0.0f;
  s.maxLod = VK_LOD_CLAMP_NONE; // sample the whole mip chain
  s.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
  if (vkCreateSampler(device, &s, nullptr, &mipSampler) != VK_SUCCESS)
    throw std::runtime_error("failed to create mip sampler");
}

std::string TextureManager::CacheKtxPathFor(const std::string &srcPath,
                                           int64_t ofTime) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path abs = fs::absolute(srcPath, ec);
  std::string absStr = ec ? srcPath : abs.string();

  uint64_t mtime = 0;
  auto t = fs::last_write_time(srcPath, ec);
  if (ec)
    return ""; // source missing → let caller fall back to stb
  mtime = ofTime ? (uint64_t)ofTime : (uint64_t)t.time_since_epoch().count();

  std::string dir = cacheDir;
  if (dir.empty())
    dir = (fs::path(ilmeee::UserDataRoot()) / "texcache").string();
  fs::create_directories(dir, ec);

  size_t h = std::hash<std::string>{}(absStr);
  char name[80];
  std::snprintf(name, sizeof(name), "%016zx_%016llx.ktx2", h,
                (unsigned long long)mtime);
  return (fs::path(dir) / name).string();
}

#ifdef ILMEEE_NO_KTX
// Builds without libktx (Android): GetTextureDescriptor's stb fallback
// handles every image.
bool TextureManager::BuildKtxCache(const std::string &, const std::string &) {
  return false;
}
TextureManager::TextureResource
TextureManager::LoadTextureFromKTX(const std::string &) {
  throw std::runtime_error("KTX support not built in");
}
#else
bool TextureManager::BuildKtxCache(const std::string &srcPath,
                                   const std::string &outKtx) {
  int w = 0, h = 0, ch = 0;
  stbi_uc *pixels = stbi_load(srcPath.c_str(), &w, &h, &ch, STBI_rgb_alpha);
  if (!pixels || w <= 0 || h <= 0)
    return false;
  std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> guard(pixels,
                                                             stbi_image_free);

  uint32_t levels = 1;
  for (int m = (w > h ? w : h); m > 1; m >>= 1)
    ++levels;

  ktxTextureCreateInfo ci{};
  ci.vkFormat = VK_FORMAT_R8G8B8A8_UNORM;
  ci.baseWidth = (uint32_t)w;
  ci.baseHeight = (uint32_t)h;
  ci.baseDepth = 1;
  ci.numDimensions = 2;
  ci.numLevels = levels;
  ci.numLayers = 1;
  ci.numFaces = 1;
  ci.isArray = KTX_FALSE;
  ci.generateMipmaps = KTX_FALSE; // we supply the mip data ourselves

  ktxTexture2 *kt = nullptr;
  if (ktxTexture2_Create(&ci, KTX_TEXTURE_CREATE_ALLOC_STORAGE, &kt) !=
      KTX_SUCCESS)
    return false;
  ktxTexture *kbase = reinterpret_cast<ktxTexture *>(kt);

  std::vector<unsigned char> cur(pixels, pixels + (size_t)w * h * 4);
  if (ktxTexture_SetImageFromMemory(kbase, 0, 0, 0, cur.data(), cur.size()) !=
      KTX_SUCCESS) {
    ktxTexture_Destroy(kbase);
    return false;
  }

  // Box-filter downsample to fill each smaller mip level.
  int pw = w, ph = h;
  for (uint32_t lvl = 1; lvl < levels; ++lvl) {
    int nw = pw > 1 ? pw / 2 : 1;
    int nh = ph > 1 ? ph / 2 : 1;
    std::vector<unsigned char> next((size_t)nw * nh * 4);
    for (int y = 0; y < nh; ++y) {
      for (int x = 0; x < nw; ++x) {
        int x0 = x * 2, y0 = y * 2;
        int x1 = (x0 + 1 < pw) ? x0 + 1 : x0;
        int y1 = (y0 + 1 < ph) ? y0 + 1 : y0;
        for (int c = 0; c < 4; ++c) {
          int sum = cur[((size_t)y0 * pw + x0) * 4 + c] +
                    cur[((size_t)y0 * pw + x1) * 4 + c] +
                    cur[((size_t)y1 * pw + x0) * 4 + c] +
                    cur[((size_t)y1 * pw + x1) * 4 + c];
          next[((size_t)y * nw + x) * 4 + c] = (unsigned char)(sum / 4);
        }
      }
    }
    if (ktxTexture_SetImageFromMemory(kbase, lvl, 0, 0, next.data(),
                                      next.size()) != KTX_SUCCESS) {
      ktxTexture_Destroy(kbase);
      return false;
    }
    cur.swap(next);
    pw = nw;
    ph = nh;
  }

  KTX_error_code wr = ktxTexture_WriteToNamedFile(kbase, outKtx.c_str());
  ktxTexture_Destroy(kbase);
  if (wr != KTX_SUCCESS)
    return false;
  ::Log("KTX cache built (" + std::to_string(levels) + " mips): " + outKtx,
        Debug::LogLevel::SUCCESS);
  return true;
}

TextureManager::TextureResource
TextureManager::LoadTextureFromKTX(const std::string &ktxPath) {
  EnsureMipSampler();

  ktxTexture *kt = nullptr;
  KTX_error_code r = ktxTexture_CreateFromNamedFile(
      ktxPath.c_str(), KTX_TEXTURE_CREATE_LOAD_IMAGE_DATA_BIT, &kt);
  if (r != KTX_SUCCESS || !kt)
    throw std::runtime_error("ktxTexture_CreateFromNamedFile failed");

  const uint32_t width = kt->baseWidth;
  const uint32_t height = kt->baseHeight;
  const uint32_t mipLevels = kt->numLevels;
  ktx_uint8_t *ktxData = ktxTexture_GetData(kt);
  ktx_size_t ktxSize = ktxTexture_GetDataSize(kt);
  const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;

  // Staging buffer holds all mip levels packed exactly as KTX laid them out.
  VkBuffer staging = VK_NULL_HANDLE;
  VkDeviceMemory stagingMem = VK_NULL_HANDLE;
  TextureResource res;
  UploadGuard guard{device, staging, stagingMem,
                    &res.image, &res.memory, &res.view};
  std::unique_ptr<ktxTexture, void (*)(ktxTexture *)> ktOwner(
      kt, [](ktxTexture *t) { ktxTexture_Destroy(t); });
  VkBufferCreateInfo bi{};
  bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bi.size = ktxSize;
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
  VK_CHECK_RESULT(vkMapMemory(device, stagingMem, 0, ktxSize, 0, &map));
  std::memcpy(map, ktxData, ktxSize);
  vkUnmapMemory(device, stagingMem);

  std::vector<VkBufferImageCopy> regions;
  for (uint32_t i = 0; i < mipLevels; ++i) {
    ktx_size_t off = 0;
    if (ktxTexture_GetImageOffset(kt, i, 0, 0, &off) != KTX_SUCCESS)
      continue;
    VkBufferImageCopy region{};
    region.bufferOffset = off;
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.mipLevel = i;
    region.imageSubresource.baseArrayLayer = 0;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {std::max(1u, width >> i), std::max(1u, height >> i),
                          1};
    regions.push_back(region);
  }
  ktOwner.reset(); // data already copied into the staging buffer

  res.width = (int)width;
  res.height = (int)height;
  VkImageCreateInfo ici{};
  ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ici.imageType = VK_IMAGE_TYPE_2D;
  ici.extent = {width, height, 1};
  ici.mipLevels = mipLevels;
  ici.arrayLayers = 1;
  ici.format = format;
  ici.tiling = VK_IMAGE_TILING_OPTIMAL;
  ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  ici.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  ici.samples = VK_SAMPLE_COUNT_1_BIT;
  VK_CHECK_RESULT(vkCreateImage(device, &ici, nullptr, &res.image));
  vkGetImageMemoryRequirements(device, res.image, &mr);
  ai.allocationSize = mr.size;
  ai.memoryTypeIndex =
      findMemoryType(mr.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VK_CHECK_RESULT(vkAllocateMemory(device, &ai, nullptr, &res.memory));
  VK_CHECK_RESULT(vkBindImageMemory(device, res.image, res.memory, 0));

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

  VkImageSubresourceRange range{};
  range.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  range.baseMipLevel = 0;
  range.levelCount = mipLevels; // barriers cover every mip level
  range.baseArrayLayer = 0;
  range.layerCount = 1;

  VkImageMemoryBarrier toDst{};
  toDst.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  toDst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  toDst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  toDst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toDst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  toDst.image = res.image;
  toDst.subresourceRange = range;
  toDst.srcAccessMask = 0;
  toDst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr,
                       1, &toDst);

  vkCmdCopyBufferToImage(cmd, staging, res.image,
                         VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                         (uint32_t)regions.size(), regions.data());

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
  vci.image = res.image;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = format;
  vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  vci.subresourceRange.baseMipLevel = 0;
  vci.subresourceRange.levelCount = mipLevels;
  vci.subresourceRange.baseArrayLayer = 0;
  vci.subresourceRange.layerCount = 1;
  VK_CHECK_RESULT(vkCreateImageView(device, &vci, nullptr, &res.view));

  res.descriptorSet = ImGui_ImplVulkan_AddTexture(
      mipSampler, res.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

  guard.done = true; // the staging buffer goes away with it
  return res;
}
#endif // ILMEEE_NO_KTX
