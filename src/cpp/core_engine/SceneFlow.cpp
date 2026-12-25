#include "../../../include/core_engine/SceneFlow.hpp"
#include <algorithm>
#include <cctype>
#include <cmath>

namespace ilmeee {
namespace fs = std::filesystem;
namespace {
fs::path Utf8Path(const std::string &s) {
  return fs::path(std::u8string(s.begin(), s.end()));
}
std::string GenericUtf8(const fs::path &p) {
  const std::u8string s = p.generic_u8string();
  return std::string(s.begin(), s.end());
}
bool EndsWith(const std::string &s, const std::string &end) {
  return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}
} // namespace

std::string FindProjectFile(const fs::path &root, const std::string &ref,
                            const char *folder, const char *extension,
                            std::string *error) {
  const auto fail = [&](const std::string &why) {
    if (error) *error = why;
    return std::string();
  };
  if (root.empty() || ref.empty()) return fail("no name given");
  std::string name = ref;
  std::replace(name.begin(), name.end(), '\\', '/');
  if (!EndsWith(name, extension)) name += extension;
  const fs::path path = Utf8Path(name).lexically_normal();
  if (path.is_absolute() || name[0] == '/' || path.has_root_name() ||
      (!path.empty() && *path.begin() == ".."))
    return fail("'" + ref + "' is outside the project");
  std::error_code ec;
  for (const fs::path &candidate : {fs::path(folder) / path, path})
    if (fs::is_regular_file(root / candidate, ec)) return GenericUtf8(candidate);
  return fail("'" + ref + "' does not exist in " + folder + "/");
}

std::vector<std::string> ListProjectFiles(const fs::path &root, const char *folder,
                                          const char *extension) {
  std::vector<std::string> out;
  if (root.empty()) return out;
  std::error_code ec;
  const fs::path base = root / folder;
  for (fs::recursive_directory_iterator it(
           base, fs::directory_options::skip_permission_denied, ec), end;
       !ec && it != end; it.increment(ec)) {
    std::error_code fileEc;
    if (it->is_regular_file(fileEc) && it->path().extension() == extension)
      out.push_back(GenericUtf8(fs::path(folder) / it->path().lexically_relative(base)));
  }
  const std::string main = std::string(folder) + "/main" + extension;
  std::sort(out.begin(), out.end(), [&](const std::string &a, const std::string &b) {
    if ((a == main) != (b == main)) return a == main;
    return a < b;
  });
  return out;
}

std::string ProjectFileName(const std::string &path, const char *folder,
                            const char *extension) {
  std::string name = path;
  const std::string prefix = std::string(folder) + "/";
  if (name.rfind(prefix, 0) == 0) name.erase(0, prefix.size());
  if (EndsWith(name, extension)) name.resize(name.size() - std::string(extension).size());
  return name;
}

bool ValidProjectFileName(const std::string &name, std::string *error) {
  const auto fail = [&](const char *why) {
    if (error) *error = why;
    return false;
  };
  if (name.empty() || name.size() > 64) return fail("use 1 to 64 characters");
  if (name.front() == '.' || name.front() == ' ' || name.back() == '.' || name.back() == ' ')
    return fail("the name cannot start or end with a dot or space");
  for (const unsigned char c : name)
    if (!std::isalnum(c) && c != ' ' && c != '-' && c != '_' && c != '.')
      return fail("use only letters, digits, space, '-', '_' and '.'");
  return true;
}

void SceneFlow::Reset(const std::string &scene) {
  *this = {};
  current_ = scene;
}

void SceneFlow::Request(const std::string &scene, float fadeSeconds, float alpha,
                        const glm::vec3 &color) {
  pending_ = scene;
  seconds_ = std::isfinite(fadeSeconds) ? std::clamp(fadeSeconds, 0.0f, 10.0f) : 0.0f;
  if (alpha > alpha_) {
    alpha_ = std::clamp(alpha, 0.0f, 1.0f);
    color_ = color;
  }
  phase_ = seconds_ > 0.0f ? Phase::Out : Phase::Switch;
}

void SceneFlow::Update(float deltaSeconds) {
  // Loading blocks for a while; one long frame must not eat the fade.
  const float dt = std::isfinite(deltaSeconds) ? std::clamp(deltaSeconds, 0.0f, 0.05f) : 0.0f;
  if (phase_ == Phase::Out) {
    // Covered since the last frame, so that is what stays on screen while
    // the next scene loads.
    if (alpha_ >= 1.0f) phase_ = Phase::Switch;
    else alpha_ = std::min(1.0f, alpha_ + dt / seconds_);
  } else if (phase_ == Phase::In) {
    alpha_ = seconds_ > 0.0f ? std::max(0.0f, alpha_ - dt / seconds_) : 0.0f;
    if (alpha_ <= 0.0f) phase_ = Phase::Idle;
  }
}

void SceneFlow::Finish(bool switched) {
  if (switched) current_ = pending_;
  pending_.clear();
  phase_ = alpha_ > 0.0f ? Phase::In : Phase::Idle;
}

} // namespace ilmeee
