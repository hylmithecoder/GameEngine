#include "../../include/vulkan/VulkanBase.hpp"
#include "../../include/vulkan/VulkanDiagnostics.hpp"
#include <algorithm>
#include <chrono>
#include <core_engine/UserDataDir.hpp>
#include <set>
#include <stdexcept>
#include <string_view>

namespace vkhandler {

VulkanBase::VulkanBase() {}

VulkanBase::~VulkanBase() { Cleanup(); }

bool VulkanBase::Init(const std::string &title, int width, int height) {
  windowWidth = width;
  windowHeight = height;

  // 1. Initialize SDL
  if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_AUDIO)) {
    ::Log("SDL could not initialize! SDL Error: " + std::string(SDL_GetError()),
          Debug::LogLevel::CRASH);
    return false;
  }

  // 2. Create Window
  window = SDL_CreateWindow(title.c_str(), width, height,
                            SDL_WINDOW_VULKAN | SDL_WINDOW_RESIZABLE);
  if (!window) {
    const std::string err = SDL_GetError();
    ::Log("Window could not be created! SDL Error: " + err, Debug::LogLevel::CRASH);
    // SDL loads Vulkan while creating a Vulkan window: most "no driver"
    // problems end here. Say what is missing instead of just the SDL text.
    ReportVulkanFailure("create the Vulkan window", err);
    return false;
  }

  // 3. Initialize Vulkan core
  if (!CreateInstance())
    return false;
  if (!SDL_Vulkan_CreateSurface(window, ctx.instance, nullptr, &surface)) {
    const std::string err = SDL_GetError();
    ::Log("Failed to create surface: " + err, Debug::LogLevel::CRASH);
    ReportVulkanFailure("create the Vulkan surface", err);
    return false;
  }
  if (!SelectPhysicalDevice()) {
    ReportVulkanFailure("find a GPU that supports Vulkan", "no Vulkan device available");
    return false;
  }
  if (!CreateLogicalDevice())
    return false;

  // 4. Create Swapchain and rendering resources
  if (const VkResult result = CreateSwapChain(); result != VK_SUCCESS) {
    ReportVulkanFailure("create the window's images (swapchain)",
                        tools::errorString(result));
    return false;
  }
  if (!CreateImageViews())
    return false;
  if (!CreateRenderPass())
    return false;
  if (!CreateFramebuffers())
    return false;
  if (!CreateCommandPool())
    return false;
  if (!CreateDescriptorPool())
    return false;
  if (!CreateSyncPrimitives())
    return false;

  // 5. Initialize ImGui
  if (!InitImGui())
    return false;

  OnInit();
  isRunning = true;
  return true;
}

void VulkanBase::Run() {
  auto lastTime = std::chrono::high_resolution_clock::now();

  try {
  while (isRunning && !quitRequested) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      ImGui_ImplSDL3_ProcessEvent(&event);
      if (event.type == SDL_EVENT_QUIT) {
        isRunning = false;
      }
      if (event.type == SDL_EVENT_WINDOW_RESIZED ||
          event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
        framebufferResized = true;
      }
      if (event.type == SDL_EVENT_DID_ENTER_BACKGROUND) {
        suspended = true;
      } else if (event.type == SDL_EVENT_DID_ENTER_FOREGROUND && suspended) {
        suspended = false;
#if defined(__ANDROID__)
        RecreateSurface();
#endif
      }
      OnEvent(event);
    }
    if (suspended) {
      // Nothing to draw into; don't spin the CPU while in the background.
      SDL_Delay(50);
      lastTime = std::chrono::high_resolution_clock::now();
      continue;
    }

    auto currentTime = std::chrono::high_resolution_clock::now();
    float deltaTime =
        std::chrono::duration<float, std::chrono::seconds::period>(currentTime -
                                                                   lastTime)
            .count();
    lastTime = currentTime;

    OnUpdate(deltaTime);
    DrawFrame();
  }

  vkDeviceWaitIdle(ctx.device);
  } catch (const std::exception &e) {
    isRunning = false;
    try {
      OnFatalError(e.what());
    } catch (const std::exception &again) {
      ::Log(std::string("While saving work: ") + again.what(),
            Debug::LogLevel::CRASH);
    }
    throw;
  }
}

void VulkanBase::Cleanup() {
  // Idempotent: an explicit Cleanup() is followed by the one in ~VulkanBase,
  // so every handle is cleared once it has been destroyed.
  OnCleanup();

  // Init may have stopped at any step, so everything here can still be null
  // (vkDestroy* accepts that).
  if (ctx.device != VK_NULL_HANDLE) {
    vkDeviceWaitIdle(ctx.device);

    if (ImGui::GetCurrentContext()) {
      if (ImGui::GetIO().BackendRendererUserData)
        ImGui_ImplVulkan_Shutdown();
      if (ImGui::GetIO().BackendPlatformUserData)
        ImGui_ImplSDL3_Shutdown();
      ImGui::DestroyContext();
    }

    CleanupSwapChain();
    vkDestroyRenderPass(ctx.device, renderPass, nullptr);
    renderPass = VK_NULL_HANDLE;

    for (VkSemaphore s : presentSemaphores)
      vkDestroySemaphore(ctx.device, s, nullptr);
    presentSemaphores.clear();
    for (VkSemaphore s : renderFinishedSemaphores)
      vkDestroySemaphore(ctx.device, s, nullptr);
    renderFinishedSemaphores.clear();
    for (VkSemaphore s : imageAvailableSemaphores)
      vkDestroySemaphore(ctx.device, s, nullptr);
    imageAvailableSemaphores.clear();
    for (VkFence f : inFlightFences)
      vkDestroyFence(ctx.device, f, nullptr);
    inFlightFences.clear();

    vkDestroyDescriptorPool(ctx.device, ctx.descriptorPool, nullptr);
    ctx.descriptorPool = VK_NULL_HANDLE;
    vkDestroyCommandPool(ctx.device, ctx.commandPool, nullptr); // and buffers
    ctx.commandPool = VK_NULL_HANDLE;
    frameCommandBuffers.clear();
    vkDestroyDevice(ctx.device, nullptr);
    ctx.device = VK_NULL_HANDLE;
  }

  if (ctx.instance != VK_NULL_HANDLE) {
    if (surface != VK_NULL_HANDLE)
      vkDestroySurfaceKHR(ctx.instance, surface, nullptr);
    vkDestroyInstance(ctx.instance, nullptr);
    surface = VK_NULL_HANDLE;
    ctx.instance = VK_NULL_HANDLE;
  }

  if (window) {
    SDL_DestroyWindow(window);
    window = nullptr;
  }
  SDL_Quit();
}

bool VulkanBase::CreateInstance() {
  VkApplicationInfo appInfo{};
  appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  appInfo.pApplicationName = "GameEngineSDL";
  appInfo.applicationVersion = VK_MAKE_VERSION(1, 0, 0);
  appInfo.pEngineName = "IlmeeEngine";
  appInfo.engineVersion = VK_MAKE_VERSION(1, 0, 0);
  appInfo.apiVersion = VK_API_VERSION_1_2;

  uint32_t extensionCount = 0;
  const char *const *sdlExtensions =
      SDL_Vulkan_GetInstanceExtensions(&extensionCount);
  if (!sdlExtensions) {
    ReportVulkanFailure("query the Vulkan window extensions", SDL_GetError());
    return false;
  }
  std::vector<const char *> extensions(sdlExtensions,
                                       sdlExtensions + extensionCount);

  VkInstanceCreateInfo createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  createInfo.pApplicationInfo = &appInfo;
#ifdef __APPLE__
  // MoltenVK is a "portability" driver: since loader 1.3.216 it is hidden
  // (vkCreateInstance -> VK_ERROR_INCOMPATIBLE_DRIVER) unless the app opts in.
  {
    uint32_t available = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &available, nullptr);
    std::vector<VkExtensionProperties> props(available);
    vkEnumerateInstanceExtensionProperties(nullptr, &available, props.data());
    for (const auto &p : props) {
      if (std::string_view(p.extensionName) ==
          VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) {
        extensions.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        createInfo.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        break;
      }
    }
  }
#endif
  createInfo.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
  createInfo.ppEnabledExtensionNames = extensions.data();

  // Not VK_CHECK_RESULT: that asserts, and a missing driver is a user's
  // setup problem to explain, not a crash.
  const VkResult res =
      vkProvider ? vkProvider->CreateInstance(createInfo, ctx.instance)
                 : vkCreateInstance(&createInfo, nullptr, &ctx.instance);
  if (res != VK_SUCCESS) {
    ctx.instance = VK_NULL_HANDLE;
    ReportVulkanFailure("create the Vulkan instance",
                        "vkCreateInstance returned " + tools::errorString(res));
    return false;
  }
  return true;
}

bool VulkanBase::SelectPhysicalDevice() {
  uint32_t deviceCount = 0;
  vkEnumeratePhysicalDevices(ctx.instance, &deviceCount, nullptr);
  if (deviceCount == 0)
    return false;

  std::vector<VkPhysicalDevice> devices(deviceCount);
  vkEnumeratePhysicalDevices(ctx.instance, &deviceCount, devices.data());

  if (vkProvider) {
    // The headset is wired to one GPU: any other choice cannot show anything.
    ctx.physicalDevice = vkProvider->PickPhysicalDevice(ctx.instance);
    if (ctx.physicalDevice == VK_NULL_HANDLE)
      return false;
  } else {
    // Simple selection: pick discrete GPU if available, else first one
    for (const auto &device : devices) {
      VkPhysicalDeviceProperties properties;
      vkGetPhysicalDeviceProperties(device, &properties);
      if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        ctx.physicalDevice = device;
        break;
      }
    }
    if (ctx.physicalDevice == VK_NULL_HANDLE)
      ctx.physicalDevice = devices[0];
  }

  // Find queue families
  uint32_t queueFamilyCount = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(ctx.physicalDevice,
                                           &queueFamilyCount, nullptr);
  std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
  vkGetPhysicalDeviceQueueFamilyProperties(
      ctx.physicalDevice, &queueFamilyCount, queueFamilies.data());

  for (uint32_t i = 0; i < queueFamilyCount; i++) {
    if (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
      ctx.graphicsQueueFamily = i;
    VkBool32 presentSupport = false;
    vkGetPhysicalDeviceSurfaceSupportKHR(ctx.physicalDevice, i, surface,
                                         &presentSupport);
    if (presentSupport)
      ctx.presentQueueFamily = i;
  }

  return true;
}

bool VulkanBase::CreateLogicalDevice() {
  std::set<uint32_t> uniqueQueueFamilies = {ctx.graphicsQueueFamily,
                                            ctx.presentQueueFamily};
  std::vector<VkDeviceQueueCreateInfo> queueCreateInfos;
  float queuePriority = 1.0f;

  for (uint32_t queueFamily : uniqueQueueFamilies) {
    VkDeviceQueueCreateInfo queueCreateInfo{};
    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = queueFamily;
    queueCreateInfo.queueCount = 1;
    queueCreateInfo.pQueuePriorities = &queuePriority;
    queueCreateInfos.push_back(queueCreateInfo);
  }

  VkPhysicalDeviceFeatures deviceFeatures{};
  VkPhysicalDeviceFeatures supported{};
  vkGetPhysicalDeviceFeatures(ctx.physicalDevice, &supported);
  deviceFeatures.fillModeNonSolid = supported.fillModeNonSolid;
  ctx.fillModeNonSolid = supported.fillModeNonSolid == VK_TRUE;
  std::vector<const char *> deviceExtensions = {
      VK_KHR_SWAPCHAIN_EXTENSION_NAME};
#ifdef __APPLE__
  // The spec requires enabling VK_KHR_portability_subset whenever the device
  // exposes it (MoltenVK always does). Named literally: the macro lives in
  // vulkan_beta.h.
  {
    uint32_t available = 0;
    vkEnumerateDeviceExtensionProperties(ctx.physicalDevice, nullptr,
                                         &available, nullptr);
    std::vector<VkExtensionProperties> props(available);
    vkEnumerateDeviceExtensionProperties(ctx.physicalDevice, nullptr,
                                         &available, props.data());
    for (const auto &p : props)
      if (std::string_view(p.extensionName) == "VK_KHR_portability_subset")
        deviceExtensions.push_back("VK_KHR_portability_subset");
  }
#endif

  VkDeviceCreateInfo createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  createInfo.queueCreateInfoCount =
      static_cast<uint32_t>(queueCreateInfos.size());
  createInfo.pQueueCreateInfos = queueCreateInfos.data();
  createInfo.pEnabledFeatures = &deviceFeatures;
  createInfo.enabledExtensionCount =
      static_cast<uint32_t>(deviceExtensions.size());
  createInfo.ppEnabledExtensionNames = deviceExtensions.data();

  if (vkProvider) {
    const VkResult res =
        vkProvider->CreateDevice(ctx.physicalDevice, createInfo, ctx.device);
    if (res != VK_SUCCESS) {
      ctx.device = VK_NULL_HANDLE;
      ReportVulkanFailure("create the Vulkan device for the VR headset",
                          tools::errorString(res));
      return false;
    }
  } else {
    VK_CHECK_RESULT(
        vkCreateDevice(ctx.physicalDevice, &createInfo, nullptr, &ctx.device));
  }
  vkGetDeviceQueue(ctx.device, ctx.graphicsQueueFamily, 0, &ctx.graphicsQueue);
  vkGetDeviceQueue(ctx.device, ctx.presentQueueFamily, 0, &ctx.presentQueue);

  return true;
}

VkResult VulkanBase::CreateSwapChain(VkSwapchainKHR old) {
  VkSurfaceCapabilitiesKHR capabilities{};
  VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
      ctx.physicalDevice, surface, &capabilities);
  if (result != VK_SUCCESS)
    return result;

  uint32_t formatCount = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.physicalDevice, surface,
                                       &formatCount, nullptr);
  std::vector<VkSurfaceFormatKHR> formats(formatCount);
  vkGetPhysicalDeviceSurfaceFormatsKHR(ctx.physicalDevice, surface,
                                       &formatCount, formats.data());
  if (formats.empty())
    return VK_ERROR_SURFACE_LOST_KHR;

  VkSurfaceFormatKHR surfaceFormat = formats[0];
  for (const auto &availableFormat : formats) {
    if (availableFormat.format == VK_FORMAT_B8G8R8A8_UNORM &&
        availableFormat.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
      surfaceFormat = availableFormat;
      break;
    }
  }

  swapChainImageFormat = surfaceFormat.format;
  swapChainExtent = capabilities.currentExtent;
  if (swapChainExtent.width == 0xFFFFFFFF) {
    swapChainExtent.width =
        std::clamp((uint32_t)windowWidth, capabilities.minImageExtent.width,
                   capabilities.maxImageExtent.width);
    swapChainExtent.height =
        std::clamp((uint32_t)windowHeight, capabilities.minImageExtent.height,
                   capabilities.maxImageExtent.height);
  }

  // Target triple-buffering (3 images) bila driver mengizinkan, dengan
  // floor di minImageCount + 1 supaya tidak block presentation. Penting
  // bahwa nilai ini stabil antar recreate — ImGui mengasumsikan
  // ImageCount tidak berubah setelah Init.
  uint32_t imageCount = std::max<uint32_t>(capabilities.minImageCount + 1, 3);
  if (capabilities.maxImageCount > 0 &&
      imageCount > capabilities.maxImageCount) {
    imageCount = capabilities.maxImageCount;
  }

  VkSwapchainCreateInfoKHR createInfo{};
  createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  createInfo.surface = surface;
  createInfo.minImageCount = imageCount;
  createInfo.imageFormat = surfaceFormat.format;
  createInfo.imageColorSpace = surfaceFormat.colorSpace;
  createInfo.imageExtent = swapChainExtent;
  createInfo.imageArrayLayers = 1;
  createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;

  uint32_t queueFamilyIndices[] = {ctx.graphicsQueueFamily,
                                   ctx.presentQueueFamily};
  if (ctx.graphicsQueueFamily != ctx.presentQueueFamily) {
    createInfo.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
    createInfo.queueFamilyIndexCount = 2;
    createInfo.pQueueFamilyIndices = queueFamilyIndices;
  } else {
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  }

  // Identity lets the compositor rotate for us (Android reports a rotated
  // currentTransform in landscape, which would need rotated rendering).
  createInfo.preTransform =
      (capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
          : capabilities.currentTransform;
  // Android surfaces often only offer INHERIT, desktop ones OPAQUE.
  createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  for (VkCompositeAlphaFlagBitsKHR alpha :
       {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
        VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR}) {
    if (capabilities.supportedCompositeAlpha & alpha) {
      createInfo.compositeAlpha = alpha;
      break;
    }
  }
  createInfo.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  if (vkProvider) {
    // The headset sets the pace: waiting for the monitor as well would drop
    // headset frames.
    uint32_t modeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.physicalDevice, surface,
                                              &modeCount, nullptr);
    std::vector<VkPresentModeKHR> modes(modeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(ctx.physicalDevice, surface,
                                              &modeCount, modes.data());
    for (VkPresentModeKHR wanted :
         {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR})
      if (std::find(modes.begin(), modes.end(), wanted) != modes.end()) {
        createInfo.presentMode = wanted;
        break;
      }
  }
  createInfo.clipped = VK_TRUE;

  createInfo.oldSwapchain = old;

  // On failure the handle is not usable: nothing below may see it.
  swapChain = VK_NULL_HANDLE;
  swapChainImages.clear();
  VkSwapchainKHR made = VK_NULL_HANDLE;
  result = vkCreateSwapchainKHR(ctx.device, &createInfo, nullptr, &made);
  if (result != VK_SUCCESS)
    return result;
  swapChain = made;

  result = vkGetSwapchainImagesKHR(ctx.device, swapChain, &imageCount, nullptr);
  if (result == VK_SUCCESS) {
    swapChainImages.resize(imageCount);
    result = vkGetSwapchainImagesKHR(ctx.device, swapChain, &imageCount,
                                     swapChainImages.data());
  }
  if (result < 0) {
    swapChainImages.clear();
    vkDestroySwapchainKHR(ctx.device, swapChain, nullptr);
    swapChain = VK_NULL_HANDLE;
    return result;
  }
  return VK_SUCCESS;
}

bool VulkanBase::CreateImageViews() {
  swapChainImageViews.assign(swapChainImages.size(), VK_NULL_HANDLE);
  for (size_t i = 0; i < swapChainImages.size(); i++) {
    VkImageViewCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    createInfo.image = swapChainImages[i];
    createInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    createInfo.format = swapChainImageFormat;
    createInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    createInfo.subresourceRange.levelCount = 1;
    createInfo.subresourceRange.layerCount = 1;
    VK_CHECK_RESULT(vkCreateImageView(ctx.device, &createInfo, nullptr,
                                      &swapChainImageViews[i]));
  }
  return true;
}

bool VulkanBase::CreateRenderPass() {
  VkAttachmentDescription colorAttachment{};
  colorAttachment.format = swapChainImageFormat;
  colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
  colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

  VkAttachmentReference colorAttachmentRef{};
  colorAttachmentRef.attachment = 0;
  colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colorAttachmentRef;

  VkRenderPassCreateInfo renderPassInfo{};
  renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  renderPassInfo.attachmentCount = 1;
  renderPassInfo.pAttachments = &colorAttachment;
  renderPassInfo.subpassCount = 1;
  renderPassInfo.pSubpasses = &subpass;

  VK_CHECK_RESULT(
      vkCreateRenderPass(ctx.device, &renderPassInfo, nullptr, &renderPass));
  return true;
}

bool VulkanBase::CreateFramebuffers() {
  framebuffers.assign(swapChainImageViews.size(), VK_NULL_HANDLE);
  for (size_t i = 0; i < swapChainImageViews.size(); i++) {
    VkImageView attachments[] = {swapChainImageViews[i]};
    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = renderPass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = attachments;
    framebufferInfo.width = swapChainExtent.width;
    framebufferInfo.height = swapChainExtent.height;
    framebufferInfo.layers = 1;
    VK_CHECK_RESULT(vkCreateFramebuffer(ctx.device, &framebufferInfo, nullptr,
                                        &framebuffers[i]));
  }
  return true;
}

bool VulkanBase::CreateCommandPool() {
  VkCommandPoolCreateInfo poolInfo{};
  poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  poolInfo.queueFamilyIndex = ctx.graphicsQueueFamily;
  poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
  VK_CHECK_RESULT(
      vkCreateCommandPool(ctx.device, &poolInfo, nullptr, &ctx.commandPool));
  return true;
}

bool VulkanBase::CreateDescriptorPool() {
  std::vector<VkDescriptorPoolSize> pool_sizes = {
      {VK_DESCRIPTOR_TYPE_SAMPLER, 1000},
      {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1000},
      {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1000},
      {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1000},
      {VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER, 1000},
      {VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER, 1000},
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1000},
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1000},
      {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 1000},
      {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC, 1000},
      {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT, 1000}};
  VkDescriptorPoolCreateInfo pool_info = {};
  pool_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  pool_info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
  pool_info.maxSets = 1000 * static_cast<uint32_t>(pool_sizes.size());
  pool_info.poolSizeCount = static_cast<uint32_t>(pool_sizes.size());
  pool_info.pPoolSizes = pool_sizes.data();
  VK_CHECK_RESULT(vkCreateDescriptorPool(ctx.device, &pool_info, nullptr,
                                         &ctx.descriptorPool));
  return true;
}

bool VulkanBase::CreateSyncPrimitives() {
  imageAvailableSemaphores.resize(MAX_FRAMES_IN_FLIGHT);
  renderFinishedSemaphores.resize(MAX_FRAMES_IN_FLIGHT);
  inFlightFences.resize(MAX_FRAMES_IN_FLIGHT);

  VkSemaphoreCreateInfo semaphoreInfo{};
  semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;

  VkFenceCreateInfo fenceInfo{};
  fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

  for (size_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
    VK_CHECK_RESULT(vkCreateSemaphore(ctx.device, &semaphoreInfo, nullptr,
                                      &imageAvailableSemaphores[i]));
    VK_CHECK_RESULT(vkCreateSemaphore(ctx.device, &semaphoreInfo, nullptr,
                                      &renderFinishedSemaphores[i]));
    VK_CHECK_RESULT(
        vkCreateFence(ctx.device, &fenceInfo, nullptr, &inFlightFences[i]));
  }
  return true;
}

bool VulkanBase::InitImGui() {
  IMGUI_CHECKVERSION();
  ImGui::CreateContext();
  ImGuiIO &io = ImGui::GetIO();
  static std::string imguiPath = (ilmeee::IlmeeeDir() / "imgui.ini").string();
  io.IniFilename = imguiPath.c_str();
  ImGui::StyleColorsDark();

  ImGui_ImplSDL3_InitForVulkan(window);

  ImGui_ImplVulkan_InitInfo init_info = {};
  init_info.Instance = ctx.instance;
  init_info.PhysicalDevice = ctx.physicalDevice;
  init_info.Device = ctx.device;
  init_info.QueueFamily = ctx.graphicsQueueFamily;
  init_info.Queue = ctx.graphicsQueue;
  init_info.DescriptorPool = ctx.descriptorPool;
  init_info.MinImageCount = 2;
  init_info.ImageCount = static_cast<uint32_t>(swapChainImages.size());
  init_info.RenderPass = renderPass;
  init_info.CheckVkResultFn = [](VkResult result) { VK_CHECK_RESULT(result); };

  ImGui_ImplVulkan_Init(&init_info);

  return true;
}

void VulkanBase::DrawFrame() {
  // Skip rendering kalau window di-minimize/hide (cth. pindah workspace
  // di Hyprland/Wayland). Render dengan extent 0 atau surface ter-unmap
  // bisa bikin descriptor set jadi invalid → crash di driver.
  Uint64 winFlags = SDL_GetWindowFlags(window);
  if (winFlags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN)) {
    return;
  }
  if (!EnsureSwapChain()) {
    SDL_Delay(5); // no vsync to wait for: don't spin the CPU
    return;
  }

  vkWaitForFences(ctx.device, 1, &inFlightFences[currentFrame], VK_TRUE,
                  UINT64_MAX);
  // This frame slot's previous command buffer is done now.
  if (frameCommandBuffers.size() != (size_t)MAX_FRAMES_IN_FLIGHT)
    frameCommandBuffers.assign(MAX_FRAMES_IN_FLIGHT, VK_NULL_HANDLE);
  if (frameCommandBuffers[currentFrame] != VK_NULL_HANDLE) {
    vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1,
                         &frameCommandBuffers[currentFrame]);
    frameCommandBuffers[currentFrame] = VK_NULL_HANDLE;
  }

  uint32_t imageIndex;
  VkResult result = vkAcquireNextImageKHR(
      ctx.device, swapChain, UINT64_MAX, imageAvailableSemaphores[currentFrame],
      VK_NULL_HANDLE, &imageIndex);

  if (result == VK_ERROR_OUT_OF_DATE_KHR) {
    RecreateSwapChain();
    return;
  } else if (result == VK_ERROR_SURFACE_LOST_KHR) {
    RecreateSurface();
    return;
  } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
    VK_CHECK_RESULT(result); // throws, with the reason
  }
  // Catatan: kalau result == VK_SUBOPTIMAL_KHR, kita TETAP lanjut submit
  // & present supaya semaphore yang udah ke-signal nggak menggantung.
  // Recreate dilakukan setelah present.

  // The other frame in flight may still be drawing into this image.
  if (imagesInFlight.size() != swapChainImages.size())
    imagesInFlight.assign(swapChainImages.size(), VK_NULL_HANDLE);
  if (imagesInFlight[imageIndex] != VK_NULL_HANDLE &&
      imagesInFlight[imageIndex] != inFlightFences[currentFrame])
    vkWaitForFences(ctx.device, 1, &imagesInFlight[imageIndex], VK_TRUE,
                    UINT64_MAX);
  imagesInFlight[imageIndex] = inFlightFences[currentFrame];
  EnsurePresentSemaphores();

  vkResetFences(ctx.device, 1, &inFlightFences[currentFrame]);

  VkCommandBufferAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  allocInfo.commandPool = ctx.commandPool;
  allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocInfo.commandBufferCount = 1;

  VkCommandBuffer commandBuffer;
  VK_CHECK_RESULT(vkAllocateCommandBuffers(ctx.device, &allocInfo, &commandBuffer));

  // Start ImGui frame
  ImGui_ImplVulkan_NewFrame();
  ImGui_ImplSDL3_NewFrame();
  ImGui::NewFrame();

  {
    ImGuiIO &io = ImGui::GetIO();
    static bool warpedLastFrameX = false;
    static bool warpedLastFrameY = false;
    static float warpedToX = 0.0f;
    static float warpedToY = 0.0f;

    // 1. Correct the delta if warped last frame to avoid value jumping
    // Since this runs after ImGui::NewFrame(), ImGui has already processed
    // events and calculated MouseDelta. We overwrite it here so widgets read
    // the corrected delta.
    if (warpedLastFrameX) {
      io.MouseDelta.x = io.MousePos.x - warpedToX;
      warpedLastFrameX = false;
    }
    if (warpedLastFrameY) {
      io.MouseDelta.y = io.MousePos.y - warpedToY;
      warpedLastFrameY = false;
    }

    // 2. Wrap mouse cursor if active and dragging (not for a finger: it
    // can't be warped, and an on-screen stick near the edge would jump).
    if (ImGui::IsAnyItemActive() && ImGui::IsMouseDragging(0) &&
        io.MouseSource != ImGuiMouseSource_TouchScreen) {
      int w = 0, h = 0;
      SDL_GetWindowSize(window, &w, &h);
      if (w > 0 && h > 0) {
        const float margin = 10.0f;
        bool needWarpX = false;
        bool needWarpY = false;
        float nextX = io.MousePos.x;
        float nextY = io.MousePos.y;

        if (io.MousePos.x <= margin) {
          nextX = (float)w - margin - 5.0f;
          needWarpX = true;
        } else if (io.MousePos.x >= (float)w - margin) {
          nextX = margin + 5.0f;
          needWarpX = true;
        }

        if (io.MousePos.y <= margin) {
          nextY = (float)h - margin - 5.0f;
          needWarpY = true;
        } else if (io.MousePos.y >= (float)h - margin) {
          nextY = margin + 5.0f;
          needWarpY = true;
        }

        if (needWarpX || needWarpY) {
          SDL_WarpMouseInWindow(window, nextX, nextY);
          if (needWarpX) {
            warpedLastFrameX = true;
            warpedToX = nextX;
          }
          if (needWarpY) {
            warpedLastFrameY = true;
            warpedToY = nextY;
          }
        }
      }
    }
  }

  // 3. Render Debug Labels Overlay if debug mode is active
  if (Debug::g_DebugMode) {
    auto &labels = Debug::GetDebugLabels();
    double now = Debug::GetTimeSeconds();

    // Prune labels older than 5.0 seconds
    labels.erase(std::remove_if(labels.begin(), labels.end(),
                                [now](const Debug::DebugLabel &l) {
                                  return (now - l.timestamp) > 5.0;
                                }),
                 labels.end());

    if (!labels.empty()) {
      ImGui::SetNextWindowBgAlpha(0.7f); // Sleek translucent glassmorphic look
      ImGuiWindowFlags overlay_flags =
          ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
          ImGuiWindowFlags_NoSavedSettings |
          ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav;

      // Position in the bottom-right corner of the window
      ImVec2 window_pos((float)windowWidth - 20.0f,
                        (float)windowHeight - 20.0f);
      ImVec2 window_pos_pivot(1.0f, 1.0f);
      ImGui::SetNextWindowPos(window_pos, ImGuiCond_Always, window_pos_pivot);

      ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
      ImGui::PushStyleColor(
          ImGuiCol_Border,
          ImVec4(0.2f, 0.4f, 0.8f, 0.5f)); // Vibrant blue debug border

      if (ImGui::Begin("##DebugLabelOverlay", nullptr, overlay_flags)) {
        ImGui::TextColored(ImVec4(0.3f, 0.7f, 1.0f, 1.0f),
                           "DEBUG TRACE OVERLAY");
        ImGui::Separator();

        for (const auto &l : labels) {
          std::string filepath = l.file;
          size_t lastSlash = filepath.find_last_of("/\\");
          std::string filename = (lastSlash != std::string::npos)
                                     ? filepath.substr(lastSlash + 1)
                                     : filepath;

          ImGui::PushID(l.file.c_str());
          ImGui::Text("%s", l.message.c_str());
          ImGui::SameLine();
          ImGui::TextColored(ImVec4(0.6f, 0.6f, 0.6f, 1.0f), "-> %s:%d",
                             filename.c_str(), l.line);

          if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("File: %s\nLine: %d\nClick to copy location",
                              l.file.c_str(), l.line);
            if (ImGui::IsItemClicked()) {
              std::string loc = l.file + ":" + std::to_string(l.line);
              ImGui::SetClipboardText(loc.c_str());
            }
          }
          ImGui::PopID();
        }
      }
      ImGui::End();
      ImGui::PopStyleColor();
      ImGui::PopStyleVar();
    }
  }

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

  VK_CHECK_RESULT(vkBeginCommandBuffer(commandBuffer, &beginInfo));

  VkRenderPassBeginInfo renderPassInfo{};
  renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  renderPassInfo.renderPass = renderPass;
  renderPassInfo.framebuffer = framebuffers[imageIndex];
  renderPassInfo.renderArea.offset = {0, 0};
  renderPassInfo.renderArea.extent = swapChainExtent;

  VkClearValue clearColor = {{{0.0f, 0.0f, 0.0f, 1.0f}}};
  renderPassInfo.clearValueCount = 1;
  renderPassInfo.pClearValues = &clearColor;

  vkCmdBeginRenderPass(commandBuffer, &renderPassInfo,
                       VK_SUBPASS_CONTENTS_INLINE);

  // Call implementation render hook
  OnRender(commandBuffer);

  // Render ImGui
  ImGui::Render();
  ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), commandBuffer);

  vkCmdEndRenderPass(commandBuffer);
  VK_CHECK_RESULT(vkEndCommandBuffer(commandBuffer));

  VkSubmitInfo submitInfo{};
  submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

  VkSemaphore waitSemaphores[] = {imageAvailableSemaphores[currentFrame]};
  VkPipelineStageFlags waitStages[] = {
      VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT};
  submitInfo.waitSemaphoreCount = 1;
  submitInfo.pWaitSemaphores = waitSemaphores;
  submitInfo.pWaitDstStageMask = waitStages;
  submitInfo.commandBufferCount = 1;
  submitInfo.pCommandBuffers = &commandBuffer;

  VkSemaphore signalSemaphores[] = {presentSemaphores[imageIndex]};
  submitInfo.signalSemaphoreCount = 1;
  submitInfo.pSignalSemaphores = signalSemaphores;

  VK_CHECK_RESULT(vkQueueSubmit(ctx.graphicsQueue, 1, &submitInfo,
                                inFlightFences[currentFrame]));

  VkPresentInfoKHR presentInfo{};
  presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  presentInfo.waitSemaphoreCount = 1;
  presentInfo.pWaitSemaphores = signalSemaphores;
  presentInfo.swapchainCount = 1;
  presentInfo.pSwapchains = &swapChain;
  presentInfo.pImageIndices = &imageIndex;

  result = vkQueuePresentKHR(ctx.presentQueue, &presentInfo);

#if defined(__ANDROID__)
  // Android reports SUBOPTIMAL on every present while the display is rotated
  // relative to our IDENTITY preTransform; real size changes still arrive
  // as OUT_OF_DATE or a resize event.
  if (result == VK_SUBOPTIMAL_KHR)
    result = VK_SUCCESS;
#endif
  if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR ||
      framebufferResized) {
    framebufferResized = false;
    RecreateSwapChain();
  } else if (result == VK_ERROR_SURFACE_LOST_KHR) {
    RecreateSurface();
  } else if (result != VK_SUCCESS) {
    VK_CHECK_RESULT(result); // throws, with the reason
  }

  if (waitIdleEachFrame) {
    VK_CHECK_RESULT(vkQueueWaitIdle(ctx.graphicsQueue));
    vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1, &commandBuffer);
  } else {
    frameCommandBuffers[currentFrame] = commandBuffer; // freed after its fence
  }
  currentFrame = (currentFrame + 1) % MAX_FRAMES_IN_FLIGHT;
}

void VulkanBase::EnsurePresentSemaphores() {
  if (presentSemaphores.size() == swapChainImages.size())
    return;
  // Only after (re)creating the swapchain, when the device is idle.
  for (VkSemaphore s : presentSemaphores)
    vkDestroySemaphore(ctx.device, s, nullptr);
  presentSemaphores.assign(swapChainImages.size(), VK_NULL_HANDLE);
  VkSemaphoreCreateInfo si{};
  si.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  for (VkSemaphore &s : presentSemaphores)
    VK_CHECK_RESULT(vkCreateSemaphore(ctx.device, &si, nullptr, &s));
}

void VulkanBase::RecreateSwapChain() {
  swapChainStale = true;
  swapChainRetryAt = 0;
  EnsureSwapChain();
}

void VulkanBase::SwapChainFailed(VkResult result) {
  const Uint64 now = SDL_GetTicks();
  const std::string text =
      "Cannot create the window's images (vkCreateSwapchainKHR, " +
      std::to_string(swapChainExtent.width) + "x" +
      std::to_string(swapChainExtent.height) +
      "): " + tools::errorString(result);
  swapChainRetryAt = now + kSwapChainRetryMs;
  if (swapChainFailingSince == 0) {
    swapChainFailingSince = std::max<Uint64>(now, 1);
    ::Log(text + ". Drawing is paused, trying again...",
          Debug::LogLevel::ERROR);
  }
  // A lost device never comes back; anything else gets some time (memory
  // may be freed, the window may get its size).
  if (result == VK_ERROR_DEVICE_LOST ||
      now - swapChainFailingSince >= kSwapChainGiveUpMs)
    throw VulkanError(result, text + (result == VK_ERROR_DEVICE_LOST
                                          ? ". The graphics device was lost."
                                          : ". The graphics driver is out of "
                                            "memory or stopped responding."));
}

bool VulkanBase::EnsureSwapChain() {
  if (!swapChainStale)
    return true;
  if (SDL_GetTicks() < swapChainRetryAt)
    return false;
  vkDeviceWaitIdle(ctx.device);
  imagesInFlight.clear(); // new images, nothing in flight

  if (surfaceLost) {
    CleanupSwapChain();
    vkDestroySurfaceKHR(ctx.instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
    if (!SDL_Vulkan_CreateSurface(window, ctx.instance, nullptr, &surface)) {
      ::Log("Failed to recreate surface: " + std::string(SDL_GetError()),
            Debug::LogLevel::ERROR);
      SwapChainFailed(VK_ERROR_SURFACE_LOST_KHR);
      return false;
    }
    surfaceLost = false;
  }

  // Skip recreate kalau window atau surface punya extent 0 (minimized /
  // hidden): driver boleh menolak swapchain seperti itu. Jangan loop blocking
  // di sini — DrawFrame yang melewati frame sampai window terlihat lagi.
  // Loop blocking nggak reliable di Wayland.
  int w = 0, h = 0;
  SDL_GetWindowSize(window, &w, &h);
  VkSurfaceCapabilitiesKHR caps{};
  const VkResult asked = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
      ctx.physicalDevice, surface, &caps);
  if (asked != VK_SUCCESS) {
    surfaceLost = asked == VK_ERROR_SURFACE_LOST_KHR;
    SwapChainFailed(asked);
    return false;
  }
  if (w <= 0 || h <= 0 || caps.currentExtent.width == 0 ||
      caps.currentExtent.height == 0 || caps.maxImageExtent.width == 0 ||
      caps.maxImageExtent.height == 0) {
    swapChainFailingSince = 0; // waiting for a size is not an error
    return false;
  }
  windowWidth = w;
  windowHeight = h;

  DestroySwapChainViews();
  VkSwapchainKHR old = swapChain;
  swapChain = VK_NULL_HANDLE;
  VkResult result = CreateSwapChain(old);
  if (old != VK_NULL_HANDLE)
    vkDestroySwapchainKHR(ctx.device, old, nullptr);
  // The old images are free now; that may be what was missing.
  if (result == VK_ERROR_OUT_OF_HOST_MEMORY ||
      result == VK_ERROR_OUT_OF_DEVICE_MEMORY)
    result = CreateSwapChain();
  if (result != VK_SUCCESS) {
    surfaceLost = result == VK_ERROR_SURFACE_LOST_KHR;
    SwapChainFailed(result);
    return false;
  }
  try {
    CreateImageViews();
    CreateFramebuffers();
  } catch (const VulkanError &e) {
    CleanupSwapChain();
    SwapChainFailed(e.result);
    return false;
  }
  if (swapChainFailingSince != 0)
    ::Log("Drawing continues: the window has images again",
          Debug::LogLevel::SUCCESS);
  swapChainFailingSince = 0;
  swapChainStale = false;

  // Sengaja TIDAK memanggil ImGui_ImplVulkan_SetMinImageCount() di sini.
  // Backend ImGui versi yang dipakai project ini IM_ASSERT(0) ketika
  // count berbeda dari yang dipakai saat Init() (lihat
  // imgui_impl_vulkan.cpp:1289). Driver/compositor (terutama Wayland)
  // bisa kasih jumlah image yang berbeda antar resize, jadi memanggil
  // fungsi itu sama saja minta crash.
  //
  // Ring buffer internal ImGui (FrameRenderBuffers) di-alokasi sekali
  // saat Init pakai ImageCount awal. Selama vkDeviceWaitIdle dipanggil
  // sebelum recreate (lihat di atas), descriptor ImGui tetap valid;
  // wrb->Index akan terus berputar di rentang yang sah.

  OnResize(windowWidth, windowHeight);
  return true;
}

void VulkanBase::RecreateSurface() {
  surfaceLost = true;
  RecreateSwapChain();
}

void VulkanBase::DestroySwapChainViews() {
  for (auto framebuffer : framebuffers)
    vkDestroyFramebuffer(ctx.device, framebuffer, nullptr);
  framebuffers.clear();
  for (auto imageView : swapChainImageViews)
    vkDestroyImageView(ctx.device, imageView, nullptr);
  swapChainImageViews.clear();
}

void VulkanBase::CleanupSwapChain() {
  DestroySwapChainViews();
  swapChainImages.clear();
  vkDestroySwapchainKHR(ctx.device, swapChain, nullptr);
  swapChain = VK_NULL_HANDLE;
}

VkCommandBuffer VulkanBase::BeginSingleTimeCommands() {
  VkCommandBufferAllocateInfo allocInfo{};
  allocInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  allocInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  allocInfo.commandPool = ctx.commandPool;
  allocInfo.commandBufferCount = 1;

  VkCommandBuffer commandBuffer;
  VK_CHECK_RESULT(vkAllocateCommandBuffers(ctx.device, &allocInfo, &commandBuffer));

  VkCommandBufferBeginInfo beginInfo{};
  beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

  VK_CHECK_RESULT(vkBeginCommandBuffer(commandBuffer, &beginInfo));
  return commandBuffer;
}

void VulkanBase::EndSingleTimeCommands(VkCommandBuffer commandBuffer) {
  VK_CHECK_RESULT(vkEndCommandBuffer(commandBuffer));

  VkSubmitInfo submitInfo{};
  submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submitInfo.commandBufferCount = 1;
  submitInfo.pCommandBuffers = &commandBuffer;

  VK_CHECK_RESULT(vkQueueSubmit(ctx.graphicsQueue, 1, &submitInfo, VK_NULL_HANDLE));
  VK_CHECK_RESULT(vkQueueWaitIdle(ctx.graphicsQueue));

  vkFreeCommandBuffers(ctx.device, ctx.commandPool, 1, &commandBuffer);
}

uint32_t VulkanBase::FindMemoryType(uint32_t typeFilter,
                                    VkMemoryPropertyFlags properties) {
  VkPhysicalDeviceMemoryProperties memProperties;
  vkGetPhysicalDeviceMemoryProperties(ctx.physicalDevice, &memProperties);

  for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
    if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags &
                                    properties) == properties) {
      return i;
    }
  }
  throw std::runtime_error("failed to find suitable memory type!");
}

VkPipeline VulkanBase::CreateGraphicsPipeline(const PipelineConfig &config,
                                              VkPipelineLayout layout) {
  VkShaderModule vertShader =
      vkhandler::tools::loadShader(config.vertShader.c_str(), ctx.device);
  VkShaderModule fragShader =
      vkhandler::tools::loadShader(config.fragShader.c_str(), ctx.device);

  VkPipelineShaderStageCreateInfo shaderStages[] = {
      vkhandler::initializers::pipelineShaderStageCreateInfo(
          vertShader, VK_SHADER_STAGE_VERTEX_BIT),
      vkhandler::initializers::pipelineShaderStageCreateInfo(
          fragShader, VK_SHADER_STAGE_FRAGMENT_BIT)};

  VkPipelineVertexInputStateCreateInfo vertexInputInfo = {};
  vertexInputInfo.sType =
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
  vertexInputInfo.vertexBindingDescriptionCount = 1;
  vertexInputInfo.pVertexBindingDescriptions = &config.bindingDescription;
  vertexInputInfo.vertexAttributeDescriptionCount =
      static_cast<uint32_t>(config.attributeDescriptions.size());
  vertexInputInfo.pVertexAttributeDescriptions =
      config.attributeDescriptions.data();

  VkPipelineInputAssemblyStateCreateInfo inputAssembly =
      vkhandler::initializers::pipelineInputAssemblyStateCreateInfo(
          config.topology, 0, VK_FALSE);

  VkViewport viewport = vkhandler::initializers::viewport(
      (float)swapChainExtent.width, (float)swapChainExtent.height, 0.0f, 1.0f);
  VkRect2D scissor = vkhandler::initializers::rect2D(
      swapChainExtent.width, swapChainExtent.height, 0, 0);
  VkPipelineViewportStateCreateInfo viewportState =
      vkhandler::initializers::pipelineViewportStateCreateInfo(1, 1, 0);
  viewportState.pViewports = &viewport;
  viewportState.pScissors = &scissor;

  VkPipelineRasterizationStateCreateInfo rasterizer =
      vkhandler::initializers::pipelineRasterizationStateCreateInfo(
          config.polygonMode, config.cullMode, config.frontFace, 0);
  VkPipelineMultisampleStateCreateInfo multisampling =
      vkhandler::initializers::pipelineMultisampleStateCreateInfo(
          VK_SAMPLE_COUNT_1_BIT, 0);

  VkPipelineColorBlendAttachmentState colorBlendAttachment =
      vkhandler::initializers::pipelineColorBlendAttachmentState(
          VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
          VK_FALSE);
  VkPipelineColorBlendStateCreateInfo colorBlending =
      vkhandler::initializers::pipelineColorBlendStateCreateInfo(
          1, &colorBlendAttachment);

  VkPipelineDepthStencilStateCreateInfo depthStencil =
      vkhandler::initializers::pipelineDepthStencilStateCreateInfo(
          VK_TRUE, VK_TRUE, VK_COMPARE_OP_LESS_OR_EQUAL);

  VkGraphicsPipelineCreateInfo pipelineInfo = {};
  pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  pipelineInfo.stageCount = 2;
  pipelineInfo.pStages = shaderStages;
  pipelineInfo.pVertexInputState = &vertexInputInfo;
  pipelineInfo.pInputAssemblyState = &inputAssembly;
  pipelineInfo.pViewportState = &viewportState;
  pipelineInfo.pRasterizationState = &rasterizer;
  pipelineInfo.pMultisampleState = &multisampling;
  pipelineInfo.pColorBlendState = &colorBlending;
  pipelineInfo.pDepthStencilState = &depthStencil;
  pipelineInfo.layout = layout;
  pipelineInfo.renderPass = renderPass;
  pipelineInfo.subpass = 0;

  VkPipeline pipeline;
  VK_CHECK_RESULT(vkCreateGraphicsPipelines(ctx.device, VK_NULL_HANDLE, 1,
                                            &pipelineInfo, nullptr, &pipeline));

  vkDestroyShaderModule(ctx.device, fragShader, nullptr);
  vkDestroyShaderModule(ctx.device, vertShader, nullptr);

  return pipeline;
}

} // namespace vkhandler