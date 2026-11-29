#include "../../include/vulkan/VulkanDiagnostics.hpp"

#include "../../include/core_engine/Debugger.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

#if defined(__linux__) && !defined(__ANDROID__)
#include <core_engine/UserDataDir.hpp>
#include <dlfcn.h>
#define ILMEEE_VK_DIAG_LINUX 1
#endif

namespace fs = std::filesystem;

namespace vkhandler {

std::string VulkanDiagnosis::Text() const {
  std::ostringstream o;
  o << problem << "\n";
  if (!facts.empty()) {
    o << "\nFound on this computer:\n";
    for (const auto &f : facts)
      o << "  - " << f << "\n";
  }
  if (!fixes.empty()) {
    o << "\nHow to fix:\n";
    for (size_t i = 0; i < fixes.size(); ++i)
      o << "  " << (i + 1) << ". " << fixes[i] << "\n";
  }
  return o.str();
}

#ifdef ILMEEE_VK_DIAG_LINUX
namespace {

std::string ReadFirstLine(const fs::path &p) {
  std::ifstream f(p);
  std::string s;
  std::getline(f, s);
  while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
    s.pop_back();
  return s;
}

std::string Unquote(std::string v) {
  if (v.size() >= 2 && (v.front() == '"' || v.front() == '\''))
    v = v.substr(1, v.size() - 2);
  return v;
}

struct Distro {
  std::string id, like, name;
  bool Is(const std::string &x) const {
    if (id == x)
      return true;
    std::istringstream s(like);
    std::string w;
    while (s >> w)
      if (w == x)
        return true;
    return false;
  }
};

Distro ReadDistro() {
  Distro d;
  for (const char *path : {"/etc/os-release", "/usr/lib/os-release"}) {
    std::ifstream f(path);
    if (!f)
      continue;
    std::string line;
    while (std::getline(f, line)) {
      const auto eq = line.find('=');
      if (eq == std::string::npos)
        continue;
      const std::string k = line.substr(0, eq), v = Unquote(line.substr(eq + 1));
      if (k == "ID")
        d.id = v;
      else if (k == "ID_LIKE")
        d.like = v;
      else if (k == "PRETTY_NAME")
        d.name = v;
    }
    break;
  }
  return d;
}

enum Vendor { kAmd, kIntel, kNvidia, kOther };

struct Gpus {
  std::set<Vendor> vendors;
  bool nvidiaProprietary = false; // nvidia.ko loaded (not nouveau)
};

Gpus ReadGpus() {
  Gpus g;
  std::error_code ec;
  for (const auto &e : fs::directory_iterator("/sys/class/drm", ec)) {
    const std::string n = e.path().filename().string();
    // card0, card1 ... (not the connectors card0-DP-1)
    if (n.rfind("card", 0) != 0 || n.find('-') != std::string::npos)
      continue;
    const std::string v = ReadFirstLine(e.path() / "device" / "vendor");
    if (v == "0x1002")
      g.vendors.insert(kAmd);
    else if (v == "0x8086")
      g.vendors.insert(kIntel);
    else if (v == "0x10de")
      g.vendors.insert(kNvidia);
    else if (!v.empty())
      g.vendors.insert(kOther);
  }
  g.nvidiaProprietary = fs::exists("/proc/driver/nvidia/version", ec);
  if (g.nvidiaProprietary)
    g.vendors.insert(kNvidia);
  return g;
}

// Directories the Vulkan loader reads driver manifests (ICDs) from, in the
// loader's order. VK_DRIVER_FILES / VK_ICD_FILENAMES replace the search.
struct Manifest {
  fs::path file;
  std::string library; // library_path as written
};

std::vector<std::string> SplitColon(const char *s) {
  std::vector<std::string> out;
  if (!s)
    return out;
  std::string cur;
  for (const char *p = s;; ++p) {
    if (*p == ':' || *p == '\0') {
      if (!cur.empty())
        out.push_back(cur);
      cur.clear();
      if (!*p)
        break;
    } else {
      cur += *p;
    }
  }
  return out;
}

std::string LibraryPathOf(const fs::path &manifest) {
  std::ifstream f(manifest);
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string s = ss.str();
  const auto k = s.find("\"library_path\"");
  if (k == std::string::npos)
    return {};
  const auto q1 = s.find('"', s.find(':', k) + 1);
  if (q1 == std::string::npos)
    return {};
  const auto q2 = s.find('"', q1 + 1);
  return q2 == std::string::npos ? std::string() : s.substr(q1 + 1, q2 - q1 - 1);
}

std::vector<Manifest> FindManifests(std::string &searchNote) {
  std::vector<fs::path> files;
  std::error_code ec;
  const char *forced = std::getenv("VK_DRIVER_FILES");
  if (!forced || !*forced)
    forced = std::getenv("VK_ICD_FILENAMES");
  if (forced && *forced) {
    searchNote = std::string("VK_DRIVER_FILES/VK_ICD_FILENAMES is set: ") + forced;
    for (const auto &p : SplitColon(forced)) {
      if (fs::is_directory(p, ec)) {
        for (const auto &e : fs::directory_iterator(p, ec))
          if (e.path().extension() == ".json")
            files.push_back(e.path());
      } else if (fs::is_regular_file(p, ec)) {
        files.emplace_back(p);
      }
    }
  } else {
    std::vector<std::string> dirs;
    const char *home = std::getenv("HOME");
    const char *xch = std::getenv("XDG_CONFIG_HOME");
    dirs.push_back(xch && *xch ? xch : (home ? std::string(home) + "/.config" : ""));
    auto xcd = SplitColon(std::getenv("XDG_CONFIG_DIRS"));
    if (xcd.empty())
      xcd = {"/etc/xdg"};
    dirs.insert(dirs.end(), xcd.begin(), xcd.end());
    dirs.push_back("/etc");
    const char *xdh = std::getenv("XDG_DATA_HOME");
    dirs.push_back(xdh && *xdh ? xdh : (home ? std::string(home) + "/.local/share" : ""));
    auto xdd = SplitColon(std::getenv("XDG_DATA_DIRS"));
    if (xdd.empty())
      xdd = {"/usr/local/share", "/usr/share"};
    dirs.insert(dirs.end(), xdd.begin(), xdd.end());
    std::set<fs::path> seen;
    for (const auto &d : dirs) {
      if (d.empty())
        continue;
      const fs::path icd = fs::path(d) / "vulkan" / "icd.d";
      if (!seen.insert(icd).second)
        continue;
      for (const auto &e : fs::directory_iterator(icd, ec))
        if (e.path().extension() == ".json")
          files.push_back(e.path());
    }
  }
  std::vector<Manifest> out;
  for (const auto &f : files)
    out.push_back({f, LibraryPathOf(f)});
  return out;
}

// The lib/ folder of this install (bundled libraries), "" in a dev build.
fs::path BundledLibDir() {
  std::error_code ec;
  const fs::path lib = ilmeee::ExecutableDir().parent_path() / "lib";
  return fs::is_directory(lib, ec) ? fs::weakly_canonical(lib, ec) : fs::path();
}

// "<path>: version `X' not found (required by ...)" -> <path>, when that file
// sits in our lib/ folder.
std::string BundledCulprit(const std::string &dlerr, const fs::path &libDir) {
  if (libDir.empty())
    return {};
  const auto colon = dlerr.find(':');
  if (colon == std::string::npos)
    return {};
  std::error_code ec;
  const fs::path p = fs::weakly_canonical(dlerr.substr(0, colon), ec);
  return (!ec && p.parent_path() == libDir) ? p.string() : std::string();
}

std::string VendorName(Vendor v) {
  switch (v) {
  case kAmd: return "AMD";
  case kIntel: return "Intel";
  case kNvidia: return "NVIDIA";
  default: return "other";
  }
}

// The install command for the Vulkan driver of each GPU found.
std::string InstallCommand(const Distro &d, const Gpus &g) {
  std::set<Vendor> v = g.vendors;
  if (v.empty())
    v = {kAmd, kIntel, kNvidia}; // unknown: name them all
  std::vector<std::string> pk;
  auto add = [&](const char *p) {
    if (std::find(pk.begin(), pk.end(), p) == pk.end())
      pk.emplace_back(p);
  };
  std::string cmd;
  if (d.Is("arch")) {
    if (v.count(kAmd)) add("vulkan-radeon");
    if (v.count(kIntel)) add("vulkan-intel");
    if (v.count(kNvidia)) add("nvidia-utils");
    add("vulkan-icd-loader");
    cmd = "sudo pacman -S --needed";
  } else if (d.Is("debian") || d.Is("ubuntu")) {
    if (v.count(kAmd) || v.count(kIntel) || v.count(kOther)) add("mesa-vulkan-drivers");
    add("libvulkan1");
    cmd = "sudo apt install";
    std::string s = cmd;
    for (const auto &p : pk)
      s += " " + p;
    if (v.count(kNvidia))
      s += d.Is("ubuntu") || d.id == "ubuntu" ? "   (NVIDIA: sudo ubuntu-drivers install)"
                                              : "   (NVIDIA: sudo apt install nvidia-driver)";
    return s;
  } else if (d.Is("fedora") || d.Is("rhel")) {
    if (v.count(kAmd) || v.count(kIntel) || v.count(kOther)) add("mesa-vulkan-drivers");
    add("vulkan-loader");
    cmd = "sudo dnf install";
    std::string s = cmd;
    for (const auto &p : pk)
      s += " " + p;
    if (v.count(kNvidia))
      s += "   (NVIDIA: enable RPM Fusion, then sudo dnf install akmod-nvidia)";
    return s;
  } else if (d.Is("suse") || d.Is("opensuse")) {
    if (v.count(kAmd)) add("libvulkan_radeon");
    if (v.count(kIntel)) add("libvulkan_intel");
    if (v.count(kNvidia)) add("nvidia-video-G06");
    add("libvulkan1");
    cmd = "sudo zypper install";
  } else if (d.id == "void") {
    if (v.count(kAmd)) add("mesa-vulkan-radeon");
    if (v.count(kIntel)) add("mesa-vulkan-intel");
    if (v.count(kNvidia)) add("nvidia");
    add("vulkan-loader");
    cmd = "sudo xbps-install";
  } else if (d.id == "alpine") {
    if (v.count(kAmd)) add("mesa-vulkan-ati");
    if (v.count(kIntel)) add("mesa-vulkan-intel");
    add("vulkan-loader");
    cmd = "doas apk add";
  } else if (d.id == "nixos") {
    return "add  hardware.graphics.enable = true;  to configuration.nix" +
           std::string(v.count(kNvidia) ? "  (NVIDIA: services.xserver.videoDrivers = [ \"nvidia\" ];)"
                                        : "") +
           ", then sudo nixos-rebuild switch";
  } else if (d.id == "gentoo") {
    return "set VIDEO_CARDS for your GPU in make.conf and emerge media-libs/mesa with "
           "USE=vulkan (NVIDIA: x11-drivers/nvidia-drivers)";
  } else {
    std::string s = "install the Vulkan driver of your GPU: ";
    bool first = true;
    for (Vendor x : v) {
      s += std::string(first ? "" : ", ") +
           (x == kNvidia ? "NVIDIA proprietary driver" : VendorName(x) + " Mesa Vulkan driver");
      first = false;
    }
    return s + " and the Vulkan loader (libvulkan.so.1)";
  }
  std::string s = cmd;
  for (const auto &p : pk)
    s += " " + p;
  return s;
}

} // namespace
#endif // ILMEEE_VK_DIAG_LINUX

VulkanDiagnosis DiagnoseVulkan(const std::string &stage, const std::string &sdlError) {
  VulkanDiagnosis d;
  d.problem = "Ilmeee Engine needs Vulkan, but could not " + stage +
              (sdlError.empty() ? "." : ": " + sdlError);

#ifdef ILMEEE_VK_DIAG_LINUX
  const Distro distro = ReadDistro();
  const Gpus gpus = ReadGpus();
  if (!distro.name.empty() || !distro.id.empty())
    d.facts.push_back("System: " + (distro.name.empty() ? distro.id : distro.name));
  {
    std::string s = "GPU: ";
    if (gpus.vendors.empty())
      s += "none found in /sys/class/drm (no GPU driver loaded at all?)";
    bool first = true;
    for (Vendor v : gpus.vendors) {
      s += (first ? "" : ", ") + VendorName(v);
      if (v == kNvidia)
        s += gpus.nvidiaProprietary ? " (proprietary driver loaded)" : " (nouveau / no driver)";
      first = false;
    }
    d.facts.push_back(s);
  }

  std::string searchNote;
  const auto manifests = FindManifests(searchNote);
  if (!searchNote.empty())
    d.facts.push_back(searchNote);

  const fs::path libDir = BundledLibDir();
  int loadable = 0;
  std::vector<std::string> culprits;
  std::string firstLoadError;
  for (const auto &m : manifests) {
    std::string line = "Vulkan driver " + m.file.filename().string() + " -> " +
                       (m.library.empty() ? "(no library_path)" : m.library);
    if (!m.library.empty()) {
      // Load it exactly as the Vulkan loader would, inside this process, so a
      // conflict with an already-loaded (bundled) library shows up here too.
      dlerror();
      void *h = dlopen(m.library.c_str(), RTLD_NOW | RTLD_LOCAL);
      if (h) {
        ++loadable;
        line += ": loads OK";
        dlclose(h);
      } else {
        const char *e = dlerror();
        const std::string err = e ? e : "unknown error";
        line += ": FAILS to load: " + err;
        if (firstLoadError.empty())
          firstLoadError = err;
        const std::string c = BundledCulprit(err, libDir);
        if (!c.empty() && std::find(culprits.begin(), culprits.end(), c) == culprits.end())
          culprits.push_back(c);
      }
    }
    d.facts.push_back(line);
  }

  const bool nixosDrivers = fs::exists("/run/opengl-driver/share/vulkan/icd.d");
  if (!searchNote.empty())
    d.fixes.push_back("VK_DRIVER_FILES / VK_ICD_FILENAMES overrides where Vulkan looks for "
                      "drivers; if you did not set it on purpose, unset it and try again.");
  if (manifests.empty()) {
    d.problem += "\nNo Vulkan driver is installed (no manifest in any vulkan/icd.d folder).";
    if (distro.id == "nixos" && nixosDrivers) {
      d.fixes.push_back("Start the engine through bin/ilmeee (or ilmeee-hub / ilmeee-editor): "
                        "it points Vulkan at /run/opengl-driver, where NixOS keeps the drivers.");
    }
    d.fixes.push_back("Install the Vulkan driver:  " + InstallCommand(distro, gpus));
    if (gpus.vendors.count(kNvidia) && !gpus.nvidiaProprietary)
      d.fixes.push_back("NVIDIA GPUs need the proprietary driver for Vulkan (nouveau has "
                        "only experimental Vulkan); reboot after installing it.");
    d.fixes.push_back("Check with:  vulkaninfo --summary   (package vulkan-tools)");
  } else if (loadable == 0) {
    d.problem += "\nA Vulkan driver is installed, but it cannot be loaded into the engine.";
    if (!culprits.empty()) {
      std::string list;
      for (const auto &c : culprits)
        list += (list.empty() ? "" : ", ") + c;
      d.fixes.push_back("The engine's bundled library is older than what your driver needs: " +
                        list + ". Delete it so your system's copy is used (please report this "
                               "too, so the next release leaves it out).");
    } else {
      d.fixes.push_back("Reinstall / update the GPU driver:  " + InstallCommand(distro, gpus));
    }
    d.fixes.push_back("Details:  VK_LOADER_DEBUG=error,warn ilmeee-editor");
  } else {
    // A driver loads, yet Vulkan still failed: session or window-system issue.
    const char *wl = std::getenv("WAYLAND_DISPLAY");
    const char *x11 = std::getenv("DISPLAY");
    d.fixes.push_back("A Vulkan driver loads fine, so try updating it first:  " +
                      InstallCommand(distro, gpus));
    if (wl && *wl)
      d.fixes.push_back("On Wayland, try the X11 path:  SDL_VIDEO_DRIVER=x11 ilmeee-editor");
    else if (!x11 || !*x11)
      d.fixes.push_back("No display found (DISPLAY / WAYLAND_DISPLAY unset): run it from a "
                        "desktop session.");
    d.fixes.push_back("Details:  VK_LOADER_DEBUG=error,warn ilmeee-editor   and   "
                      "vulkaninfo --summary");
  }
#elif defined(_WIN32)
  d.fixes.push_back("Install or update the graphics driver from your GPU maker (AMD Adrenalin, "
                    "Intel Graphics Driver, NVIDIA Game Ready / Studio). The Windows Update "
                    "driver often has no Vulkan.");
  d.fixes.push_back("Remote Desktop and some virtual machines have no Vulkan: run it "
                    "on the computer itself.");
#else
  d.fixes.push_back("This device's GPU driver does not offer Vulkan 1.2.");
#endif
  return d;
}

void ReportVulkanFailure(const std::string &stage, const std::string &sdlError) {
  const VulkanDiagnosis d = DiagnoseVulkan(stage, sdlError);
  Debug::Log("[VulkanCheck] " + d.problem, Debug::LogLevel::CRASH);
  for (const auto &f : d.facts)
    Debug::Log("[VulkanCheck]   " + f, Debug::LogLevel::WARNING);
  for (size_t i = 0; i < d.fixes.size(); ++i)
    Debug::Log("[VulkanCheck] Fix " + std::to_string(i + 1) + ": " + d.fixes[i],
          Debug::LogLevel::WARNING);
  const char *quiet = std::getenv("ILMEEE_NO_DIALOGS");
  if (!quiet || !*quiet)
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Ilmeee Engine - Vulkan is not available",
                             d.Text().c_str(), nullptr);
}

} // namespace vkhandler
