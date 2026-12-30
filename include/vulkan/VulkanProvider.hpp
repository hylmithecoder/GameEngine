#pragma once
#include <vulkan/vulkan.h>

namespace vkhandler {
class IVulkanProvider {
public:
  virtual ~IVulkanProvider() = default;
  virtual VkResult CreateInstance(const VkInstanceCreateInfo &, VkInstance &) = 0;
  virtual VkPhysicalDevice PickPhysicalDevice(VkInstance) = 0;
  virtual VkResult CreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo &,
                                VkDevice &) = 0;
};
}
