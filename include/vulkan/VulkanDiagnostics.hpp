// Explains WHY Vulkan could not start and what to install, instead of only
// "Installed Vulkan doesn't implement the VK_KHR_surface extension".
//
// Called by VulkanBase when the Vulkan window, instance, surface or GPU
// cannot be created. On Linux it looks at the host itself: the distribution
// (/etc/os-release), the GPUs (/sys/class/drm), the Vulkan driver manifests
// the loader would read (icd.d), and whether each driver can actually be
// loaded into this process (dlopen) -- a driver that is installed but fails to
// load is usually a library conflict with the copies bundled in lib/.
#pragma once

#include <string>
#include <vector>

namespace vkhandler {

struct VulkanDiagnosis {
  std::string problem;            // one line: what is wrong
  std::vector<std::string> facts; // what was found (distro, GPUs, drivers)
  std::vector<std::string> fixes; // what to do, most likely first
  std::string Text() const;       // everything above as one readable block
};

// `stage` = the step that failed ("create the window", ...), `sdlError` = the
// SDL / Vulkan error text of that step (may be empty).
VulkanDiagnosis DiagnoseVulkan(const std::string &stage, const std::string &sdlError);

// Diagnoses, writes every line to the log and, unless ILMEEE_NO_DIALOGS is
// set, shows it in a message box (the editor has no window to show it in).
void ReportVulkanFailure(const std::string &stage, const std::string &sdlError);

} // namespace vkhandler
