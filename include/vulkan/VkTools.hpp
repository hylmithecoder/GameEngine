/*
 * Assorted Vulkan helper functions
 *
 * Copyright (C) 2016-2023 by Sascha Willems - www.saschawillems.de
 *
 * This code is licensed under the MIT license (MIT)
 * (http://opensource.org/licenses/MIT)
 */

#pragma once

#include "VkInitializer.hpp"
#include "vulkan/vulkan.h"

#include <algorithm>
#include <assert.h>
#include <cstring>
#include <fstream>
#include <iostream>
#include <math.h>
#include <stdexcept>
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <stdexcept>
#include <vector>
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#include "../core_engine/Platform.hpp"
#elif defined(__ANDROID__)
// Android reads shaders from files like desktop: the player extracts the
// APK's assets to internal storage before the renderer starts.
#include <android/log.h>
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "Ilmeee", __VA_ARGS__)
#endif

// Custom define for better code readability
#define VK_FLAGS_NONE 0
// Default fence timeout in nanoseconds
#define DEFAULT_FENCE_TIMEOUT 100000000000

// Checks a Vulkan call. A failed call throws vkhandler::VulkanError (in Release
// builds too): going on with a handle that was never created crashes later,
// inside the driver, where nobody can tell what went wrong.
// The name of the local is unusual on purpose: `f` may mention its own `res`.
#define VK_CHECK_RESULT(f)                                                     \
  do {                                                                         \
    const VkResult vkCheckResult_ = (f);                                       \
    if (vkCheckResult_ < 0)                                                    \
      vkhandler::tools::throwVkError(vkCheckResult_, #f, __FILE__, __LINE__);  \
  } while (0)

const std::string getAssetPath();
const std::string getShaderBasePath();

namespace vkhandler {
/** @brief A Vulkan call failed and the work that needed it was given up. */
class VulkanError : public std::runtime_error {
public:
  VulkanError(VkResult r, const std::string &what)
      : std::runtime_error(what), result(r) {}
  VkResult result;
};

namespace tools {
/** @brief Setting this path chnanges the place where the samples looks for
 * assets and shaders */
extern std::string resourcePath;

/** @brief Disable message boxes on fatal errors */
extern bool errorModeSilent;

/** @brief Returns an error code as a string */
std::string errorString(VkResult errorCode);

/** @brief Logs the failed call and throws VulkanError */
[[noreturn]] void throwVkError(VkResult result, const char *call,
                               const char *file, int line);

/** @brief Returns the device type as a string */
std::string physicalDeviceTypeString(VkPhysicalDeviceType type);

// Selected a suitable supported depth format starting with 32 bit down to 16
// bit Returns false if none of the depth formats in the list is supported by
// the device
VkBool32 getSupportedDepthFormat(VkPhysicalDevice physicalDevice,
                                 VkFormat *depthFormat);
// Same as getSupportedDepthFormat but will only select formats that also have
// stencil
VkBool32 getSupportedDepthStencilFormat(VkPhysicalDevice physicalDevice,
                                        VkFormat *depthStencilFormat);

// Returns true a given format support LINEAR filtering
VkBool32 formatIsFilterable(VkPhysicalDevice physicalDevice, VkFormat format,
                            VkImageTiling tiling);
// Returns true if a given format has a stencil part
VkBool32 formatHasStencil(VkFormat format);

// Put an image memory barrier for setting an image layout on the sub resource
// into the given command buffer
void setImageLayout(
    VkCommandBuffer cmdbuffer, VkImage image, VkImageLayout oldImageLayout,
    VkImageLayout newImageLayout, VkImageSubresourceRange subresourceRange,
    VkPipelineStageFlags srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
    VkPipelineStageFlags dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
// Uses a fixed sub resource layout with first mip level and layer
void setImageLayout(
    VkCommandBuffer cmdbuffer, VkImage image, VkImageAspectFlags aspectMask,
    VkImageLayout oldImageLayout, VkImageLayout newImageLayout,
    VkPipelineStageFlags srcStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
    VkPipelineStageFlags dstStageMask = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);

/** @brief Insert an image memory barrier into the command buffer */
void insertImageMemoryBarrier(VkCommandBuffer cmdbuffer, VkImage image,
                              VkAccessFlags srcAccessMask,
                              VkAccessFlags dstAccessMask,
                              VkImageLayout oldImageLayout,
                              VkImageLayout newImageLayout,
                              VkPipelineStageFlags srcStageMask,
                              VkPipelineStageFlags dstStageMask,
                              VkImageSubresourceRange subresourceRange);

// Display error message and exit on fatal error
void exitFatal(const std::string &message, int32_t exitCode);
void exitFatal(const std::string &message, VkResult resultCode);

// Load a SPIR-V shader (binary)
VkShaderModule loadShader(const char *fileName, VkDevice device);

/** @brief Checks if a file exists */
bool fileExists(const std::string &filename);

uint32_t alignedSize(uint32_t value, uint32_t alignment);
VkDeviceSize alignedVkSize(VkDeviceSize value, VkDeviceSize alignment);
void setRedIfNotSupport(const VkBool32 supported,
                        const std::string &featureName);
void checkAllFeatures(const VkPhysicalDeviceFeatures &features);

// struct HandleSaveFeatures {
extern std::vector<bool> allFeature;
// } handleSaveFeatures;
} // namespace tools
} // namespace vkhandler
