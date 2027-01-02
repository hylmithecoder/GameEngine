#pragma once

#include <cstdint>
#include <imgui_impl_vulkan.h>
#include <string>
#include <unordered_map>
#include <vulkan/vulkan.h>

class TextureManager {
public:
  TextureManager() = default;
  ~TextureManager();

  void SetVulkanContext(VkDevice device, VkPhysicalDevice physicalDevice,
                        VkQueue graphicsQueue, VkCommandPool commandPool,
                        VkDescriptorPool descriptorPool, VkSampler sampler);

  VkDescriptorSet GetTextureDescriptor(const std::string &path);
  // Picks up a file that was overwritten since it was loaded (loads it if it
  // was not yet; no-op when unchanged). The descriptor stays the same, so all
  // users of the texture are refreshed. Waits for the device to be idle; call
  // it outside command buffer recording. False if the file cannot be loaded
  // (a previously loaded image is then kept).
  bool ReloadTexture(const std::string &path);
  // Pixel size of a texture GetTextureDescriptor has loaded.
  bool GetTextureSize(const std::string &path, int &width, int &height) const;
  void ClearTextures();
  // A scene was closed and nothing in the world holds a descriptor any more.
  // Frees the textures that were not asked for during the last
  // kKeepScenes scenes, so switching back and forth stays quick while a long
  // session does not collect the textures of the whole project. The device
  // must be idle.
  void BeginScene();
  static constexpr unsigned kKeepScenes = 3;
  size_t TextureCount() const { return textureCache.size(); }

  // Directory for the generated KTX2 texture cache. Defaults to
  // ~/.ilmeeeengine/texcache. Cached files are mipmapped and reused
  // across loads/sessions (keyed by source path + modified time).
  void SetCacheDir(const std::string &dir);
  // Toggle the KTX cache path. When off, textures load straight from the
  // source image via stb (the original behavior). Default: on.
  void SetUseKtxCache(bool on) { useKtxCache = on; }

private:
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
  VkQueue graphicsQueue = VK_NULL_HANDLE;
  VkCommandPool commandPool = VK_NULL_HANDLE;
  VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
  VkSampler defaultSampler = VK_NULL_HANDLE;
  // Trilinear sampler spanning the full mip range, used for KTX textures so
  // their generated mip levels are actually sampled.
  VkSampler mipSampler = VK_NULL_HANDLE;

  std::string cacheDir;
#ifdef ILMEEE_NO_KTX
  bool useKtxCache = false;
#else
  bool useKtxCache = true;
#endif

  // Identifies the version of a source file.
  struct FileStamp {
    int64_t mtime = 0;
    uint64_t size = 0;
    bool operator==(const FileStamp &) const = default;
  };
  static FileStamp StampOf(const std::string &path);

  struct TextureResource {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    int width = 0, height = 0;
    FileStamp stamp;
    unsigned lastScene = 0; // sceneCounter when last asked for
  };
  unsigned sceneCounter = 0;
  void DestroyTexture(TextureResource &res);

  std::unordered_map<std::string, TextureResource> textureCache;

  // Loads from disk without touching textureCache; logs and returns false on
  // failure.
  bool LoadTexture(const std::string &path, TextureResource &out);
  uint32_t findMemoryType(uint32_t typeFilter,
                          VkMemoryPropertyFlags properties);
  // Direct stb_image → VkImage upload (single mip). The reliable fallback.
  TextureResource LoadTextureVulkan(const std::string &path);
  // KTX cache path: build/reuse a mipmapped .ktx2 then upload all levels.
  void EnsureMipSampler();
  // `ofTime`: for the version of the file with that modified time, 0 = now.
  std::string CacheKtxPathFor(const std::string &srcPath, int64_t ofTime = 0);
  bool BuildKtxCache(const std::string &srcPath, const std::string &outKtx);
  TextureResource LoadTextureFromKTX(const std::string &ktxPath);
};