#include "ColliderGizmoPrefs.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

namespace fs = std::filesystem;
using nlohmann::json;

namespace ilmeee {
namespace {
constexpr const char *kKey = "colliderGizmos";

std::string ToHex(const glm::vec3 &c) {
  const auto byte = [](float v) {
    return (int)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
  };
  char text[8];
  std::snprintf(text, sizeof(text), "#%02X%02X%02X", byte(c.x), byte(c.y),
                byte(c.z));
  return text;
}

bool FromHex(const json &value, glm::vec3 &out) {
  if (!value.is_string())
    return false;
  const std::string text = value.get<std::string>();
  if (text.size() != 7 || text[0] != '#' ||
      text.find_first_not_of("0123456789abcdefABCDEF", 1) != std::string::npos)
    return false;
  const unsigned long rgb = std::stoul(text.substr(1), nullptr, 16);
  out = glm::vec3((float)((rgb >> 16) & 255), (float)((rgb >> 8) & 255),
                  (float)(rgb & 255)) /
        255.0f;
  return true;
}

json ReadFile(const fs::path &file) {
  std::ifstream input(file);
  json all = input ? json::parse(input, nullptr, false) : json::object();
  return all.is_object() ? all : json::object();
}
} // namespace

json ColliderGizmoToJson(const ColliderGizmoSettings &s) {
  return {{"show", s.show},
          {"selectedOnly", s.selectedOnly},
          {"opacity", std::round(s.opacity * 1000.0) / 1000.0},
          {"color", ToHex(s.color)},
          {"triggerColor", ToHex(s.triggerColor)}};
}

bool PatchColliderGizmo(ColliderGizmoSettings &settings, const json &patch,
                        std::string &error) {
  if (!patch.is_object()) {
    error = "Collider display settings must be an object";
    return false;
  }
  ColliderGizmoSettings next = settings;
  for (const auto &[key, value] : patch.items()) {
    if (key == "show" || key == "selectedOnly") {
      if (!value.is_boolean()) {
        error = key + " must be true or false";
        return false;
      }
      (key == "show" ? next.show : next.selectedOnly) = value.get<bool>();
    } else if (key == "opacity") {
      const double v = value.is_number() ? value.get<double>() : -1.0;
      if (!(v >= 0.0 && v <= 1.0)) {
        error = "opacity must be a number from 0 to 1";
        return false;
      }
      next.opacity = (float)v;
    } else if (key == "color" || key == "triggerColor") {
      if (!FromHex(value, key == "color" ? next.color : next.triggerColor)) {
        error = key + " must be a colour like #59FF73";
        return false;
      }
    } else {
      error = "Unknown argument '" + key + "'";
      return false;
    }
  }
  settings = next;
  return true;
}

ColliderGizmoSettings LoadColliderGizmo(const fs::path &file) {
  ColliderGizmoSettings settings;
  const json all = ReadFile(file);
  const auto saved = all.find(kKey);
  if (saved == all.end() || !saved->is_object())
    return settings;
  // One by one: a value from a newer or hand-edited file costs only itself.
  std::string ignored;
  for (const auto &[key, value] : saved->items())
    PatchColliderGizmo(settings, {{key, value}}, ignored);
  return settings;
}

bool SaveColliderGizmo(const fs::path &file,
                       const ColliderGizmoSettings &settings,
                       std::string &error) {
  std::error_code ec;
  if (!file.parent_path().empty())
    fs::create_directories(file.parent_path(), ec);
  json all = ReadFile(file);
  all[kKey] = ColliderGizmoToJson(settings);
  // Written aside first, so a crash or a full disk never costs the old file.
  const fs::path temp = file.string() + ".tmp";
  {
    std::ofstream output(temp, std::ios::trunc);
    output << all.dump(2) << '\n';
    output.close();
    if (!output) {
      error = "Could not write " + temp.string();
      fs::remove(temp, ec);
      return false;
    }
  }
  fs::rename(temp, file, ec);
  if (ec) {
    error = "Could not write " + file.string() + ": " + ec.message();
    std::error_code ignored;
    fs::remove(temp, ignored);
    return false;
  }
  return true;
}

} // namespace ilmeee
