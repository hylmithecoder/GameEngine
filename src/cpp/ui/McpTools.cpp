#include "../../../include/core_engine/CharacterReference.hpp"
#include "../../../include/core_engine/Prefab.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "ColliderGizmoPrefs.hpp"
#include "core_engine/AnimationPreview.hpp"
#include "core_engine/AnimationTooling.hpp"
#include "core_engine/AnimationController.hpp"
#include "core_engine/GifWriter.hpp"
#include "core_engine/PMXLoader.hpp"
#include "core_engine/ProjectIdentity.hpp"
#include "core_engine/ScriptApiDocs.hpp"
#include "core_engine/ScriptWorkspace.hpp"
#include "core_engine/SoftwareRaster.hpp"
#include "core_engine/SpringBone.hpp"
#include "core_engine/UserDataDir.hpp"
#include "CharacterCreatorPanel.hpp"
#include "EnvironmentCreatorPanel.hpp"
#include <algorithm>
#include <core_engine/ModelFormats.hpp>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <limits>
#include "../../../include/core_engine/Process.hpp"
#include <sstream>
#include <type_traits>

namespace {
using json = ilmeee::net::json;

json Error(const std::string &message) { return {{"error", message}}; }

bool Index(const json &args, const char *key, size_t limit, size_t &out) {
  auto it = args.find(key);
  if (it == args.end() || !it->is_number_integer())
    return false;
  if (it->is_number_unsigned()) {
    const auto n = it->get<std::uint64_t>();
    if (n >= limit)
      return false;
    out = static_cast<size_t>(n);
    return true;
  }
  const auto n = it->get<std::int64_t>();
  if (n < 0 || static_cast<std::uint64_t>(n) >= limit)
    return false;
  out = static_cast<size_t>(n);
  return true;
}

bool Vec3(const json &args, const char *key, glm::vec3 &out) {
  auto it = args.find(key);
  if (it == args.end())
    return true;
  if (!it->is_array() || it->size() != 3)
    return false;
  float values[3];
  for (int i = 0; i < 3; ++i) {
    if (!(*it)[i].is_number())
      return false;
    const double n = (*it)[i].get<double>();
    if (!std::isfinite(n) || std::abs(n) > 100000.0)
      return false;
    values[i] = static_cast<float>(n);
  }
  out = {values[0], values[1], values[2]};
  return true;
}

json Array(const glm::vec3 &v) { return json::array({v.x, v.y, v.z}); }

// Optional [x, y] argument; false when present but malformed.
bool Vec2(const json &args, const char *key, float &x, float &y) {
  auto it = args.find(key);
  if (it == args.end())
    return true;
  if (!it->is_array() || it->size() != 2 || !(*it)[0].is_number() ||
      !(*it)[1].is_number())
    return false;
  const double a = (*it)[0].get<double>(), b = (*it)[1].get<double>();
  if (!std::isfinite(a) || !std::isfinite(b) || std::abs(a) > 100000.0 ||
      std::abs(b) > 100000.0)
    return false;
  x = static_cast<float>(a);
  y = static_cast<float>(b);
  return true;
}

// Optional typed argument; false when present with the wrong type.
template <class T> bool Optional(const json &args, const char *key, T &out) {
  auto it = args.find(key);
  if (it == args.end())
    return true;
  if constexpr (std::is_same_v<T, bool>) {
    if (!it->is_boolean()) return false;
  } else if constexpr (std::is_same_v<T, std::string>) {
    if (!it->is_string()) return false;
  } else {
    if (!it->is_number() || !std::isfinite(it->get<double>())) return false;
  }
  out = it->get<T>();
  return true;
}

const char *UiTypeName(ilmeee::UiKind kind) {
  switch (kind) {
  case ilmeee::UiKind::Text: return "text";
  case ilmeee::UiKind::Image: return "image";
  case ilmeee::UiKind::Button: return "button";
  case ilmeee::UiKind::Joystick: return "joystick";
  }
  return "text";
}

const char *UiAnchorName(ilmeee::UiAnchor anchor) {
  switch (anchor) {
  case ilmeee::UiAnchor::TopLeft: return "top_left";
  case ilmeee::UiAnchor::TopRight: return "top_right";
  case ilmeee::UiAnchor::BottomLeft: return "bottom_left";
  case ilmeee::UiAnchor::BottomRight: return "bottom_right";
  case ilmeee::UiAnchor::Center: return "center";
  case ilmeee::UiAnchor::TopCenter: return "top_center";
  case ilmeee::UiAnchor::BottomCenter: return "bottom_center";
  case ilmeee::UiAnchor::CenterLeft: return "center_left";
  case ilmeee::UiAnchor::CenterRight: return "center_right";
  case ilmeee::UiAnchor::StretchTop: return "stretch_top";
  case ilmeee::UiAnchor::StretchBottom: return "stretch_bottom";
  case ilmeee::UiAnchor::StretchCenter: return "stretch_center";
  case ilmeee::UiAnchor::StretchFull: return "stretch_full";
  }
  return "top_left";
}

bool ParseUiAnchor(const std::string &s, ilmeee::UiAnchor &out) {
  if (s == "top_left") { out = ilmeee::UiAnchor::TopLeft; return true; }
  if (s == "top_right") { out = ilmeee::UiAnchor::TopRight; return true; }
  if (s == "bottom_left") { out = ilmeee::UiAnchor::BottomLeft; return true; }
  if (s == "bottom_right") { out = ilmeee::UiAnchor::BottomRight; return true; }
  if (s == "center") { out = ilmeee::UiAnchor::Center; return true; }
  if (s == "top_center") { out = ilmeee::UiAnchor::TopCenter; return true; }
  if (s == "bottom_center") { out = ilmeee::UiAnchor::BottomCenter; return true; }
  if (s == "center_left") { out = ilmeee::UiAnchor::CenterLeft; return true; }
  if (s == "center_right") { out = ilmeee::UiAnchor::CenterRight; return true; }
  if (s == "stretch_top") { out = ilmeee::UiAnchor::StretchTop; return true; }
  if (s == "stretch_bottom") { out = ilmeee::UiAnchor::StretchBottom; return true; }
  if (s == "stretch_center") { out = ilmeee::UiAnchor::StretchCenter; return true; }
  if (s == "stretch_full" || s == "stretch") { out = ilmeee::UiAnchor::StretchFull; return true; }
  return false;
}

bool Color4(const json &args, const char *key, ImVec4 &out) {
  auto it = args.find(key);
  if (it == args.end())
    return true;
  if (!it->is_array() || (it->size() != 3 && it->size() != 4))
    return false;
  float v[4] = {out.x, out.y, out.z, 1.0f};
  for (size_t k = 0; k < it->size(); ++k) {
    if (!(*it)[k].is_number())
      return false;
    const double d = (*it)[k].get<double>();
    if (!std::isfinite(d))
      return false;
    v[k] = std::clamp(static_cast<float>(d), 0.0f, 1.0f);
  }
  out = ImVec4(v[0], v[1], v[2], v[3]);
  return true;
}

bool RunProcessCapture(const std::vector<std::string> &argv, std::string &output,
                       int &exitCode) {
  output.clear();
  exitCode = -1;
  if (argv.empty())
    return false;
  ilmeee::ProcessOptions o;
  o.program = argv[0]; // bare names are looked up on PATH
  o.args.assign(argv.begin() + 1, argv.end());
  ilmeee::Process p;
  std::string error;
  if (!p.Start(o, error))
    return false;
  char buf[4096];
  long n;
  while ((n = p.Read(buf, sizeof(buf))) > 0) {
    if (output.size() < 512 * 1024)
      output.append(buf, static_cast<size_t>(n));
  }
  exitCode = p.Wait();
  return exitCode == 0;
}

bool SafeArchiveEntries(const std::string &listing, std::string &badEntry) {
  std::istringstream ss(listing);
  std::string line;
  while (std::getline(ss, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line.empty())
      continue;
    if (line[0] == '/' || line[0] == '\\' || line.find('\\') != std::string::npos) {
      badEntry = line;
      return false;
    }
    std::filesystem::path p(line);
    for (const auto &part : p) {
      if (part == "..") {
        badEntry = line;
        return false;
      }
    }
  }
  return true;
}

bool LoadCharacterTemplates(ilmeee::chargen::CharacterCatalog &catalog, std::string &error) {
  const std::string root = ilmeee::chargen::DefaultTemplatesRoot();
  if (root.empty()) {
    error = "assets/character_templates was not found next to the editor";
    return false;
  }
  return ilmeee::chargen::LoadCharacterCatalog(root, catalog, error);
}

// The recipe fields a character tool may change; the other arguments (index,
// position, ...) are not part of a recipe.
json CharacterLook(const json &args) {
  json look = json::object();
  for (const char *key : {"template", "preset", "body", "face", "parts", "colors", "details"})
    if (args.contains(key))
      look[key] = args[key];
  return look;
}

// faceStyle: a built-in face; sliders given in the same call win over its own.
bool ApplyStyleArgument(const json &args, ilmeee::chargen::CharacterRecipe &recipe,
                        const ilmeee::chargen::CharacterCatalog &catalog, std::string &error) {
  if (!args.contains("faceStyle"))
    return true;
  if (!args["faceStyle"].is_string()) {
    error = "faceStyle must be a string";
    return false;
  }
  const std::map<std::string, float> own = recipe.faceMorphs;
  if (!ilmeee::chargen::ApplyFaceStyle(recipe, catalog, args["faceStyle"].get<std::string>(), 1.0f, error))
    return false;
  if (args.contains("face") && args["face"].is_object())
    for (const auto &[id, value] : args["face"].items())
      if (const auto it = own.find(id); it != own.end())
        recipe.faceMorphs[id] = it->second;
  return true;
}

json ReferenceJson(const ilmeee::chargen::CharacterReference &reference) {
  json out = json::object();
  for (const auto &[view, v] : reference.views)
    out[view] = {{"kind", v.kind}, {"source", v.source}};
  return out;
}

const char *TriggerName(ilmeee::DialogTrigger trigger) {
  switch (trigger) {
  case ilmeee::DialogTrigger::OnStart: return "on_start";
  case ilmeee::DialogTrigger::ScriptOnly: return "script_only";
  default: return "interact";
  }
}

// Component types addressable by list/add/remove_component. Light, camera,
// text_3d and audio emitters are object kinds, not components.
constexpr const char *kComponentTypes[] = {
    "movement", "physics", "collider", "audio_source", "video_player",
    "dialog",   "particles", "animation", "spring_bones", "script"};

constexpr const char *kColliderShapes[] = {"box", "sphere", "capsule", "mesh"};

constexpr const char *kCameraStyles[] = {"none", "third_person", "first_person",
                                         "side_scroller", "top_down"};

bool HasAnimation(const SceneRenderer::Mesh3D &mesh) {
  return mesh.animation.enabled || !mesh.animation.clip.empty() ||
         !mesh.animation.controller.empty();
}

bool HasMovement(const SceneRenderer::Mesh3D &mesh) {
  return !mesh.isLight && !mesh.isCamera &&
         (mesh.movable || !mesh.movementScript.empty());
}

// Compact "which components are attached" list for get_object.
json AttachedComponents(const SceneRenderer::Mesh3D &mesh) {
  json out = json::array();
  if (HasMovement(mesh)) out.push_back("movement");
  if (mesh.hasPhysics) out.push_back("physics");
  if (mesh.collider.enabled) out.push_back("collider");
  if (mesh.audio.enabled) out.push_back("audio_source");
  if (mesh.video.enabled) out.push_back("video_player");
  if (mesh.dialog.enabled) out.push_back("dialog");
  if (mesh.particle.enabled) out.push_back("particles");
  if (HasAnimation(mesh)) out.push_back("animation");
  if (mesh.springBones.enabled || !mesh.springBones.chains.empty())
    out.push_back("spring_bones");
  for (const auto &s : mesh.scripts) out.push_back("script:" + s.className);
  return out;
}

// Rejects keys outside `allowed` so typos surface instead of being ignored.
std::string UnknownKey(const json &props,
                       std::initializer_list<const char *> allowed) {
  for (const auto &[key, value] : props.items())
    if (std::none_of(allowed.begin(), allowed.end(),
                     [&](const char *k) { return key == k; }))
      return key;
  return {};
}

const char *ScriptTypeName(ilmeee::ScriptValueType type) {
  switch (type) {
  case ilmeee::ScriptValueType::Float: return "float";
  case ilmeee::ScriptValueType::Bool: return "bool";
  case ilmeee::ScriptValueType::Object: return "GameObject";
  case ilmeee::ScriptValueType::Vec3: return "Vec3";
  case ilmeee::ScriptValueType::String: return "string";
  case ilmeee::ScriptValueType::Asset: return "Asset";
  default: return "List";
  }
}

// GameObject fields: scene object index, UI element name, or null.
using ObjectNamer = std::function<json(uint64_t)>;
using ObjectResolver = std::function<bool(const json &, uint64_t &)>;

json ScalarJson(ilmeee::ScriptValueType type, const ilmeee::ScriptValue &v,
                const ObjectNamer &object) {
  using T = ilmeee::ScriptValueType;
  switch (type) {
  case T::Float: return v.number;
  case T::Bool: return v.boolean;
  case T::Vec3: return json::array({v.vec3[0], v.vec3[1], v.vec3[2]});
  case T::String: return v.string;
  case T::Object: return object(v.object);
  case T::Asset: // project-relative .ilmeeeasset path
    return v.string.empty() ? json(nullptr) : json(v.string);
  default: return nullptr;
  }
}

std::string ScalarFromJson(ilmeee::ScriptValueType type, const json &in,
                           ilmeee::ScriptValue &v, const ObjectResolver &object) {
  using T = ilmeee::ScriptValueType;
  switch (type) {
  case T::Float:
    if (!in.is_number() || !std::isfinite(in.get<double>()))
      return "expects a number";
    v.number = in.get<float>();
    return {};
  case T::Bool:
    if (!in.is_boolean()) return "expects a boolean";
    v.boolean = in.get<bool>();
    return {};
  case T::Vec3: {
    glm::vec3 vec;
    if (!Vec3(json{{"v", in}}, "v", vec)) return "expects [x, y, z]";
    v.vec3[0] = vec.x, v.vec3[1] = vec.y, v.vec3[2] = vec.z;
    return {};
  }
  case T::String:
    if (!in.is_string()) return "expects a string";
    v.string = in.get<std::string>();
    return {};
  case T::Object:
    if (!object(in, v.object))
      return "expects a scene object index, a UI element name, or null";
    return {};
  case T::Asset:
    if (in.is_null()) {
      v.string.clear();
      return {};
    }
    if (!in.is_string() || in.get<std::string>().empty() ||
        std::filesystem::path(in.get<std::string>()).is_absolute() ||
        std::filesystem::path(in.get<std::string>()).extension() != ".ilmeeeasset")
      return "expects a project-relative .ilmeeeasset path or null";
    v.string = in.get<std::string>();
    return {};
  default: return "has an unsupported type";
  }
}

constexpr size_t kMaxScriptBytes = 256 * 1024;

// Accepts "Door", "Door.cpp", "Door.hpp", or "assets/scripts/Door.cpp".
std::string NormalizeScriptName(const std::string &raw, std::string &className) {
  std::string s = raw;
  const std::string prefix = "assets/scripts/";
  if (s.rfind(prefix, 0) == 0)
    s.erase(0, prefix.size());
  if (s.size() > 4 &&
      (s.substr(s.size() - 4) == ".cpp" || s.substr(s.size() - 4) == ".hpp"))
    s.resize(s.size() - 4);
  className = s;
  return ilmeee::ValidateScriptName(className);
}

bool ReadScriptFile(const std::filesystem::path &path, std::string &out,
                    std::string &error) {
  std::error_code ec;
  if (std::filesystem::is_symlink(path, ec)) {
    error = "Refusing to read symlink " + path.filename().string();
    return false;
  }
  if (!std::filesystem::is_regular_file(path, ec)) {
    error = "Missing file " + path.filename().string();
    return false;
  }
  const auto bytes = std::filesystem::file_size(path, ec);
  if (ec || bytes > kMaxScriptBytes) {
    error = path.filename().string() + " exceeds the 256 KiB script limit";
    return false;
  }
  std::ifstream in(path, std::ios::binary);
  if (!in) {
    error = "Could not read " + path.filename().string();
    return false;
  }
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

bool WriteScriptFile(const std::filesystem::path &path,
                     const std::string &content, std::string &error) {
  if (content.size() > kMaxScriptBytes) {
    error = path.filename().string() + " exceeds the 256 KiB script limit";
    return false;
  }
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec || std::filesystem::is_symlink(path.parent_path(), ec) ||
      std::filesystem::is_symlink(path, ec)) {
    error = "Invalid destination for " + path.filename().string();
    return false;
  }
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    error = "Could not write " + path.filename().string();
    return false;
  }
  out << content;
  if (!out.good()) {
    error = "Failed while writing " + path.filename().string();
    return false;
  }
  return true;
}

std::string Base64Bytes(const std::vector<unsigned char> &bytes) {
  return ilmeee::collab::Base64Encode(std::string_view(
      reinterpret_cast<const char *>(bytes.data()), bytes.size()));
}

std::string SanitizeSlug(const std::string &raw, const std::string &fallback) {
  std::string out;
  for (unsigned char c : raw) {
    if (std::isalnum(c) || c == '-' || c == '_')
      out.push_back(static_cast<char>(c));
    else if (out.empty() || out.back() != '_')
      out.push_back('_');
  }
  while (!out.empty() && out.back() == '_')
    out.pop_back();
  return out.empty() ? fallback : out;
}

std::string LowerExt(const std::filesystem::path &p) {
  std::string ext = p.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return ext;
}

bool WriteBinarySafe(const std::filesystem::path &path,
                     const std::vector<unsigned char> &bytes,
                     std::string &error) {
  std::error_code ec;
  if (!path.parent_path().empty()) {
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec || std::filesystem::is_symlink(path.parent_path(), ec)) {
      error = "Invalid output folder";
      return false;
    }
  }
  if (std::filesystem::is_symlink(path, ec)) {
    error = "Refusing to write through symlink";
    return false;
  }
  const std::filesystem::path tmp = path.string() + ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      error = "Could not write " + path.filename().string();
      return false;
    }
  }
  std::filesystem::rename(tmp, path, ec);
  if (ec) {
    std::error_code rmEc;
    std::filesystem::remove(tmp, rmEc);
    error = ec.message();
    return false;
  }
  return true;
}

std::string MeshKindName(const SceneRenderer &renderer, size_t i) {
  if (renderer.IsMesh3DLight(i))
    return "light";
  if (renderer.IsMesh3DCamera(i))
    return "camera";
  if (renderer.meshes3d[i].isAudioEmitter)
    return "audio_source";
  const std::string &path = renderer.GetMesh3DPath(i);
  if (path == "<primitive:cube>")
    return "cube";
  if (path == "<primitive:sphere>")
    return "sphere";
  if (path == "<primitive:plane>")
    return "plane";
  if (path == "<primitive:screen>")
    return "screen";
  if (path == "<primitive:sprite>")
    return "sprite";
  if (path == "<primitive:text>")
    return "text_3d";
  return "mesh";
}

bool ComputeWorldAabb(const SceneRenderer &r, size_t i, glm::vec3 &outMin,
                      glm::vec3 &outMax) {
  glm::vec3 bMin(-0.25f), bMax(0.25f);
  const bool hasBounds = r.GetMesh3DLocalBounds(i, bMin, bMax);
  if (!hasBounds) {
    const glm::vec3 p = r.GetMesh3DWorldPosition(i);
    outMin = p - glm::vec3(0.25f);
    outMax = p + glm::vec3(0.25f);
    return false;
  }
  // The local bounds already include autoFit, so without GetMesh3DWorldModel.
  const glm::mat4 model = r.GetMesh3DWorldTRS(i);
  outMin = glm::vec3(std::numeric_limits<float>::max());
  outMax = -outMin;
  for (int mask = 0; mask < 8; ++mask) {
    const glm::vec3 corner((mask & 1) ? bMax.x : bMin.x,
                           (mask & 2) ? bMax.y : bMin.y,
                           (mask & 4) ? bMax.z : bMin.z);
    const glm::vec3 w(model * glm::vec4(corner, 1.0f));
    outMin = glm::min(outMin, w);
    outMax = glm::max(outMax, w);
  }
  return true;
}

void ForwardToYawPitch(const glm::vec3 &fwd, float &yawDeg, float &pitchDeg) {
  const glm::vec3 n = glm::normalize(fwd);
  pitchDeg = glm::degrees(std::asin(std::clamp(n.y, -1.0f, 1.0f)));
  yawDeg = glm::degrees(std::atan2(n.z, n.x));
}

glm::vec3 YawPitchToForward(float yawDeg, float pitchDeg) {
  const float yawR = glm::radians(yawDeg);
  const float pitchR = glm::radians(std::clamp(pitchDeg, -89.0f, 89.0f));
  return glm::normalize(glm::vec3(std::cos(yawR) * std::cos(pitchR),
                                  std::sin(pitchR),
                                  std::sin(yawR) * std::cos(pitchR)));
}

bool ComputeSpectatorPose(const SceneRenderer &r,
                          const MainWindow::SpectatorCaptureJob &job,
                          glm::vec3 &outPos, glm::vec3 &outFwd, float &outFov,
                          float &outYaw, float &outPitch, glm::mat4 &outView,
                          glm::mat4 &outProj, std::string &error) {
  const float aspect =
      static_cast<float>(job.width) / static_cast<float>(job.height);
  if (job.viewMode == "game") {
    if (!r.ComputePlayerCameraMatrices(aspect, outView, outProj)) {
      error = "Scene has no Camera object for view=\"game\"";
      return false;
    }
    const glm::mat4 inv = glm::inverse(outView);
    outPos = glm::vec3(inv[3]);
    outFwd = -glm::normalize(glm::vec3(inv[2]));
    outFov = 60.0f;
    for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
      if (r.IsMesh3DCamera(i)) {
        outFov = r.GetMesh3DCameraFov(i);
        break;
      }
    }
    ForwardToYawPitch(outFwd, outYaw, outPitch);
    return true;
  }

  outFov = job.fov;
  if (job.viewMode == "editor") {
    outPos = r.camera3d.Eye();
    outFwd = r.GetCameraForward();
    outYaw = r.camera3d.yaw;
    outPitch = r.camera3d.pitch;
    if (r.camera3d.ortho) { // the 2D view as the user sees it
      outView = r.camera3d.View();
      outProj = r.camera3d.Proj(aspect);
      return true;
    }
  } else if (job.viewMode == "target") {
    if (job.targetIndex < 0 ||
        static_cast<size_t>(job.targetIndex) >= r.GetMesh3DCount()) {
      error = "Invalid target object index";
      return false;
    }
    glm::vec3 wMin, wMax;
    ComputeWorldAabb(r, static_cast<size_t>(job.targetIndex), wMin, wMax);
    const glm::vec3 center = (wMin + wMax) * 0.5f;
    const float radius = std::max(0.25f, glm::length(wMax - wMin) * 0.5f);
    const float halfFov = glm::radians(std::clamp(outFov, 10.0f, 150.0f) * 0.5f);
    const float dist =
        job.hasDistance ? job.distance : (radius / std::sin(halfFov)) * 1.25f;
    const float yawR = glm::radians(job.yaw);
    const float pitchR = glm::radians(std::clamp(job.pitch, -89.0f, 89.0f));
    const glm::vec3 dir(std::sin(yawR) * std::cos(pitchR), std::sin(pitchR),
                        std::cos(yawR) * std::cos(pitchR));
    outPos = center + dir * dist;
    outFwd = glm::normalize(center - outPos);
    ForwardToYawPitch(outFwd, outYaw, outPitch);
  } else if (job.viewMode == "overview") {
    glm::vec3 wMin(std::numeric_limits<float>::max());
    glm::vec3 wMax(-std::numeric_limits<float>::max());
    bool any = false;
    for (int pass = 0; pass < 2 && !any; ++pass) {
      for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
        const auto &m = r.meshes3d[i];
        if (pass == 0 && (m.isLight || m.isCamera || m.isAudioEmitter))
          continue;
        glm::vec3 oMin, oMax;
        ComputeWorldAabb(r, i, oMin, oMax);
        wMin = glm::min(wMin, oMin);
        wMax = glm::max(wMax, oMax);
        any = true;
      }
    }
    if (!any) {
      wMin = glm::vec3(-2.0f, 0.0f, -2.0f);
      wMax = glm::vec3(2.0f, 2.0f, 2.0f);
    }
    const glm::vec3 center = (wMin + wMax) * 0.5f;
    const float radius = std::max(1.0f, glm::length(wMax - wMin) * 0.5f);
    const float halfFov = glm::radians(std::clamp(outFov, 10.0f, 150.0f) * 0.5f);
    const float dist =
        job.hasDistance ? job.distance : (radius / std::sin(halfFov)) * 1.25f;
    const float yawR = glm::radians(job.yaw);
    const float pitchR = glm::radians(std::clamp(job.pitch, -89.0f, 89.0f));
    const glm::vec3 dir(std::sin(yawR) * std::cos(pitchR), std::sin(pitchR),
                        std::cos(yawR) * std::cos(pitchR));
    outPos = center + dir * dist;
    outFwd = glm::normalize(center - outPos);
    ForwardToYawPitch(outFwd, outYaw, outPitch);
  } else {
    outPos = job.camPos;
    outFwd = glm::normalize(job.camForward);
    ForwardToYawPitch(outFwd, outYaw, outPitch);
  }

  glm::vec3 up(0.0f, 1.0f, 0.0f);
  if (std::abs(glm::dot(outFwd, up)) > 0.999f)
    up = glm::vec3(0.0f, 0.0f, 1.0f);
  outView = glm::lookAt(outPos, outPos + outFwd, up);
  outProj = glm::perspective(glm::radians(outFov), aspect, 0.01f, 500.0f);
  return true;
}

bool ProjectWorldBoxToScreen(const glm::mat4 &vp, const glm::vec3 &wMin,
                             const glm::vec3 &wMax, int width, int height,
                             float outRect[4], float &outCoverage) {
  glm::vec4 clip[8];
  for (int mask = 0; mask < 8; ++mask) {
    const glm::vec3 p((mask & 1) ? wMax.x : wMin.x,
                      (mask & 2) ? wMax.y : wMin.y,
                      (mask & 4) ? wMax.z : wMin.z);
    clip[mask] = vp * glm::vec4(p, 1.0f);
  }

  constexpr float kEpsW = 1e-4f;
  std::vector<glm::vec3> ndcPoints;
  ndcPoints.reserve(20);
  for (int i = 0; i < 8; ++i) {
    if (clip[i].w > kEpsW)
      ndcPoints.push_back(glm::vec3(clip[i]) / clip[i].w);
  }
  static constexpr int kEdges[12][2] = {
      {0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
      {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  for (const auto &e : kEdges) {
    const glm::vec4 &a = clip[e[0]];
    const glm::vec4 &b = clip[e[1]];
    if ((a.w > kEpsW) != (b.w > kEpsW)) {
      const float t = (kEpsW - a.w) / (b.w - a.w);
      const glm::vec4 c = glm::mix(a, b, t);
      ndcPoints.push_back(glm::vec3(c) / kEpsW);
    }
  }
  if (ndcPoints.empty())
    return false;

  float minX = std::numeric_limits<float>::infinity();
  float minY = std::numeric_limits<float>::infinity();
  float maxX = -std::numeric_limits<float>::infinity();
  float maxY = -std::numeric_limits<float>::infinity();
  float minZ = std::numeric_limits<float>::infinity();
  for (const auto &ndc : ndcPoints) {
    const float px = (ndc.x + 1.0f) * 0.5f * static_cast<float>(width);
    const float py = (1.0f - ndc.y) * 0.5f * static_cast<float>(height);
    minX = std::min(minX, px);
    maxX = std::max(maxX, px);
    minY = std::min(minY, py);
    maxY = std::max(maxY, py);
    minZ = std::min(minZ, ndc.z);
  }
  if (minZ > 1.0f || maxX <= 0.0f || minX >= width || maxY <= 0.0f ||
      minY >= height)
    return false;

  outRect[0] = std::clamp(minX, 0.0f, static_cast<float>(width));
  outRect[1] = std::clamp(minY, 0.0f, static_cast<float>(height));
  outRect[2] = std::clamp(maxX, 0.0f, static_cast<float>(width));
  outRect[3] = std::clamp(maxY, 0.0f, static_cast<float>(height));
  if (outRect[2] <= outRect[0] || outRect[3] <= outRect[1])
    return false;
  outCoverage = ((outRect[2] - outRect[0]) * (outRect[3] - outRect[1])) /
                static_cast<float>(width * height);
  return true;
}

std::string DirectionFromCamera(const glm::vec3 &camPos,
                                const glm::vec3 &camFwd,
                                const glm::vec3 &objPos) {
  const glm::vec3 delta = objPos - camPos;
  const float len = glm::length(delta);
  if (len < 1e-5f)
    return "at_camera";
  const glm::vec3 d = delta / len;
  glm::vec3 up(0.0f, 1.0f, 0.0f);
  if (std::abs(glm::dot(camFwd, up)) > 0.999f)
    up = glm::vec3(0.0f, 0.0f, 1.0f);
  const glm::vec3 right = glm::normalize(glm::cross(camFwd, up));
  const glm::vec3 camUp = glm::normalize(glm::cross(right, camFwd));
  const float f = glm::dot(d, camFwd);
  const float r = glm::dot(d, right);
  const float u = glm::dot(d, camUp);
  std::string out = f < -0.25f ? "behind" : (f > 0.25f ? "ahead" : "");
  auto append = [&](const char *tag) {
    if (!out.empty())
      out.push_back('-');
    out += tag;
  };
  if (r > 0.35f)
    append("right");
  else if (r < -0.35f)
    append("left");
  if (u > 0.35f)
    append("above");
  else if (u < -0.35f)
    append("below");
  return out.empty() ? "edge" : out;
}

void DrawSpectatorBoxes(std::vector<unsigned char> &rgba, int w, int h,
                        const json &visibleObjects) {
  static constexpr unsigned char kPalette[6][4] = {
      {80, 210, 255, 255},  {110, 240, 140, 255}, {255, 200, 75, 255},
      {255, 120, 145, 255}, {185, 145, 255, 255}, {255, 165, 90, 255}};
  const unsigned char bg[4] = {12, 16, 24, 210};
  int drawn = 0;
  for (const auto &obj : visibleObjects) {
    if (drawn >= 32)
      break;
    if (!obj.value("rendered", true))
      continue;
    if (obj.value("screenCoverage", 0.0f) > 0.90f)
      continue;
    const auto &rect = obj["screenRect"];
    const int x0 = static_cast<int>(std::lround(rect[0].get<float>()));
    const int y0 = static_cast<int>(std::lround(rect[1].get<float>()));
    const int x1 = static_cast<int>(std::lround(rect[2].get<float>()));
    const int y1 = static_cast<int>(std::lround(rect[3].get<float>()));
    if (x1 - x0 < 4 || y1 - y0 < 4)
      continue;
    const size_t idx = obj["index"].get<size_t>();
    const unsigned char *col = kPalette[idx % 6];
    ilmeee::raster::DrawRectOutline(rgba, w, h, x0, y0, x1, y1, col, 2);
    std::string label = "[" + std::to_string(idx) + "] " +
                        obj["name"].get<std::string>();
    if (label.size() > 20)
      label.resize(20);
    const int scale = w >= 480 ? 2 : 1;
    const int lw = static_cast<int>(label.size()) * 6 * scale + 6;
    const int lh = 7 * scale + 6;
    const int lx = std::clamp(x0, 0, std::max(0, w - lw));
    const int ly = std::clamp(y0 >= lh ? y0 - lh : y0 + 2, 0,
                              std::max(0, h - lh));
    ilmeee::raster::DrawFilledRect(rgba, w, h, lx, ly, lx + lw, ly + lh, bg);
    ilmeee::raster::DrawTinyText(rgba, w, h, lx + 3, ly + 3, label, col, scale);
    ++drawn;
  }
}

} // namespace

ilmeee::net::json MainWindow::HandleMcpTool(const std::string &name,
                                            const ilmeee::net::json &args) {
  if (!args.is_object())
    return Error("Arguments must be an object");
  if (name == "get_project_info") {
    return {
        {"projectPath", projectHandler.projectPath},
        {"sceneName", projectHandler.currentScene.sceneName},
        {"sceneLoaded", sceneRenderer != nullptr},
        {"playing", !builder.IsStopped()},
        {"objectCount", sceneRenderer ? sceneRenderer->GetMesh3DCount() : 0}};
  }
  if (name == "get_scripting_api") {
    const auto opts =
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath);
    return ilmeee::HandleScriptingApiTool(args, opts.sdkInclude,
                                          ilmeee::MovementScriptNames());
  }
  if (name == "get_device_stats") {
    size_t samples = 20;
    if (args.contains("samples") && !Index(args, "samples", 601, samples))
      return Error("samples must be 0..600");
    return deviceMonitor.ToJson(ImGui::GetTime(), samples);
  }
  if (name == "get_editor_log") {
    // Console > Output of the editor: script Log(), compile output and
    // engine messages, including everything printed during Play in the
    // editor (get_game_log only sees a game started via Build > Run).
    size_t lines = 200;
    if (args.contains("lines") &&
        (!Index(args, "lines", 2001, lines) || lines == 0))
      return Error("lines must be 1..2000");
    std::string contains;
    bool errorsOnly = false, scriptOnly = false;
    if (!Optional(args, "contains", contains) ||
        !Optional(args, "errorsOnly", errorsOnly) ||
        !Optional(args, "scriptOnly", scriptOnly))
      return Error("Invalid argument type");
    std::vector<std::string> snapshot;
    {
      std::lock_guard<std::mutex> lock(messagesMutex);
      snapshot = messages;
    }
    json out = json::array();
    for (auto it = snapshot.rbegin(); it != snapshot.rend() && out.size() < lines;
         ++it) {
      const std::string &line = *it;
      if (!contains.empty() && line.find(contains) == std::string::npos)
        continue;
      if (scriptOnly && line.find("[Script") == std::string::npos)
        continue;
      if (errorsOnly && line.find("[ERROR]") == std::string::npos &&
          line.find("error:") == std::string::npos &&
          line.find("[WARNING]") == std::string::npos)
        continue;
      out.push_back(line);
    }
    std::reverse(out.begin(), out.end());
    return {{"playing", !builder.IsStopped()},
            {"totalBuffered", snapshot.size()},
            {"lines", std::move(out)}};
  }
  if (name == "get_game_log") {
    size_t lines = 200;
    if (args.contains("lines") &&
        (!Index(args, "lines", 2001, lines) || lines == 0))
      return Error("lines must be 1..2000");
    std::string contains;
    if (auto it = args.find("contains"); it != args.end()) {
      if (!it->is_string())
        return Error("contains must be a string");
      contains = it->get<std::string>();
    }
    bool errorsOnly = false;
    if (auto it = args.find("errorsOnly"); it != args.end()) {
      if (!it->is_boolean())
        return Error("errorsOnly must be a boolean");
      errorsOnly = it->get<bool>();
    }
    const auto &log = deviceMonitor.Log();
    json out = json::array();
    for (auto it = log.rbegin(); it != log.rend() && out.size() < lines;
         ++it) {
      const std::string &line = *it;
      if (!contains.empty() && line.find(contains) == std::string::npos)
        continue;
      if (errorsOnly &&
          !(line.size() > 2 && line[1] == '/' &&
            (line[0] == 'E' || line[0] == 'F')) &&
          line.find("FATAL") == std::string::npos &&
          line.find("Fatal signal") == std::string::npos)
        continue;
      out.push_back(line);
    }
    std::reverse(out.begin(), out.end());
    return {{"target", deviceMonitor.Target()},
            {"running", deviceMonitor.Running()},
            {"totalBuffered", log.size()},
            {"lines", std::move(out)}};
  }
  if (name == "list_prefabs") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    json prefabs = json::array();
    for (const auto &path : ilmeee::FindPrefabs(projectHandler.projectPath)) {
      ilmeee::IlmeeeScene prefab;
      const bool ok = ilmeee::LoadPrefab(
          (std::filesystem::path(projectHandler.projectPath) / path).string(),
          prefab);
      prefabs.push_back({{"path", path},
                         {"valid", ok},
                         {"root", ok ? prefab.entities[0].name : ""},
                         {"objects", ok ? prefab.entities.size() : 0}});
    }
    return {{"prefabs", prefabs}, {"count", prefabs.size()}};
  }
  if (name == "list_assets") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    std::string category = "all", contains;
    if (!Optional(args, "category", category) ||
        !Optional(args, "contains", contains))
      return Error("Invalid argument type");
    if (category != "all" && category != "model" && category != "audio" &&
        category != "video" && category != "image" &&
        category != "animation" && category != "expression" &&
        category != "script")
      return Error("category must be all, model, audio, video, image, animation, expression or script");
    std::string containsLower = contains;
    std::transform(containsLower.begin(), containsLower.end(),
                   containsLower.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    const std::filesystem::path root(projectHandler.projectPath);
    std::error_code ec;
    json assets = json::array();
    auto classify = [](const std::string &ext) -> const char * {
      if (ilmeee::IsModelPath(ext))
        return "model";
      if (ext == ".wav" || ext == ".ogg" || ext == ".mp3" || ext == ".flac" ||
          ext == ".m4a" || ext == ".aac" || ext == ".opus")
        return "audio";
      if (ext == ".mp4" || ext == ".mkv" || ext == ".webm" || ext == ".mov" ||
          ext == ".avi" || ext == ".m3u8")
        return "video";
      if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
          ext == ".tga" || ext == ".gif" || ext == ".psd")
        return "image";
      if (ext == ".ilmeeeanim" || ext == ".vmd" || ext == ".ilmeeecontroller")
        return "animation";
      if (ext == ilmeee::kExpressionExtension)
        return "expression";
      if (ext == ".cpp" || ext == ".hpp")
        return "script";
      return nullptr;
    };
    for (auto it = std::filesystem::recursive_directory_iterator(
             root, std::filesystem::directory_options::skip_permission_denied,
             ec);
         !ec && it != std::filesystem::recursive_directory_iterator();
         it.increment(ec)) {
      const auto fname = it->path().filename().string();
      if (it->is_directory(ec)) {
        if (fname == "build" || fname == ".git" ||
            fname == ".native-script-build")
          it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(ec))
        continue;
      std::string ext = it->path().extension().string();
      std::transform(ext.begin(), ext.end(), ext.begin(),
                     [](unsigned char c) { return (char)std::tolower(c); });
      const char *cat = classify(ext);
      if (!cat)
        continue;
      if (category != "all" && category != cat)
        continue;
      const std::string rel =
          it->path().lexically_relative(root).generic_string();
      if (!containsLower.empty()) {
        std::string relLower = rel;
        std::transform(relLower.begin(), relLower.end(), relLower.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (relLower.find(containsLower) == std::string::npos)
          continue;
      }
      assets.push_back(
          {{"path", rel}, {"category", cat}, {"extension", ext}});
    }
    return {{"projectPath", projectHandler.projectPath},
            {"assets", std::move(assets)}};
  }
  if (name == "download_asset") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad = UnknownKey(
            args, {"url", "destination", "extract", "overwrite", "spawn",
                   "name", "position", "rotation", "scale", "parent"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    std::string url, destination, spawnName;
    bool extract = true, overwrite = false, spawn = false;
    if (!Optional(args, "url", url) ||
        !Optional(args, "destination", destination) ||
        !Optional(args, "extract", extract) ||
        !Optional(args, "overwrite", overwrite) ||
        !Optional(args, "spawn", spawn) ||
        !Optional(args, "name", spawnName))
      return Error("Invalid argument type");
    if (!ilmeee::IsMediaUrl(url))
      return Error("url must start with http:// or https://");
    for (unsigned char c : url) {
      if (c <= 0x20 || c == 0x7f)
        return Error("url must not contain spaces or control characters");
    }
    if (spawn) {
      if (!sceneRenderer)
        return Error("Scene is not ready");
      if (SceneStructureLocked())
        return Error("Stop play mode before spawning downloaded models into the scene");
    }

    auto urlFilename = [](const std::string &u) -> std::string {
      const auto schemePos = u.find("://");
      const auto pathStart = u.find('/', schemePos == std::string::npos ? 0 : schemePos + 3);
      if (pathStart == std::string::npos)
        return "asset.bin";
      const auto endPos = u.find_first_of("?#", pathStart);
      std::string urlPath = u.substr(
          pathStart, endPos == std::string::npos ? std::string::npos : endPos - pathStart);
      std::string fname = std::filesystem::path(urlPath).filename().string();
      // Sanitize characters outside safe filename set.
      std::string clean;
      for (unsigned char c : fname) {
        if (std::isalnum(c) || c == '.' || c == '_' || c == '-')
          clean.push_back((char)c);
        else
          clean.push_back('_');
      }
      while (!clean.empty() && clean.front() == '.')
        clean.erase(clean.begin());
      return clean.empty() ? "asset.bin" : clean;
    };

    const std::string defaultFile = urlFilename(url);
    auto lowerStr = [](std::string s) {
      std::transform(s.begin(), s.end(), s.begin(),
                     [](unsigned char c) { return (char)std::tolower(c); });
      return s;
    };
    const std::string lowerFile = lowerStr(defaultFile);
    auto isArchiveName = [&](const std::string &n) {
      const std::string l = lowerStr(n);
      auto endsWith = [&](const char *suf) {
        const size_t len = std::strlen(suf);
        return l.size() >= len && l.compare(l.size() - len, len, suf) == 0;
      };
      return endsWith(".zip") || endsWith(".tar.gz") || endsWith(".tgz") ||
             endsWith(".tar.xz") || endsWith(".tar");
    };

    const std::filesystem::path root =
        std::filesystem::path(projectHandler.projectPath).lexically_normal();
    const std::filesystem::path assetsRoot = (root / "assets").lexically_normal();
    std::filesystem::path targetPath;
    if (destination.empty()) {
      const std::string ext = lowerStr(std::filesystem::path(defaultFile).extension().string());
      std::string subdir = "downloads";
      if (ilmeee::IsModelPath(defaultFile) || isArchiveName(defaultFile))
        subdir = "models";
      else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" ||
               ext == ".tga" || ext == ".gif" || ext == ".psd")
        subdir = "textures";
      else if (ilmeee::IsAudioClipPath(defaultFile))
        subdir = "audio";
      else if (ilmeee::IsVideoClipPath(defaultFile))
        subdir = "video";
      else if (ext == ".ilmeeeanim" || ext == ".vmd" || ext == ".ilmeeecontroller")
        subdir = "animations";
      targetPath = assetsRoot / subdir / defaultFile;
    } else {
      std::filesystem::path rel(destination);
      if (rel.is_absolute())
        return Error("destination must be a project-relative path under assets/");
      // Prepend assets/ if caller gave e.g. "models/city.obj".
      std::string generic = rel.generic_string();
      if (generic != "assets" && generic.rfind("assets/", 0) != 0)
        rel = std::filesystem::path("assets") / rel;
      targetPath = (root / rel).lexically_normal();
      std::error_code ec;
      if ((!generic.empty() && generic.back() == '/') ||
          std::filesystem::is_directory(targetPath, ec) ||
          targetPath.extension().empty()) {
        targetPath = (targetPath / defaultFile).lexically_normal();
      }
    }

    // Verify targetPath stays strictly under <project>/assets/.
    const std::string relToAssets =
        targetPath.lexically_relative(assetsRoot).generic_string();
    if (relToAssets.empty() || relToAssets == "." ||
        relToAssets.rfind("..", 0) == 0)
      return Error("destination must stay inside the project's assets/ directory");

    std::error_code ec;
    if (std::filesystem::exists(targetPath, ec) && !overwrite)
      return Error("Destination already exists: " +
                   targetPath.lexically_relative(root).generic_string() +
                   " (pass overwrite=true to replace)");
    std::filesystem::create_directories(targetPath.parent_path(), ec);
    if (ec || std::filesystem::is_symlink(targetPath.parent_path(), ec))
      return Error("Could not create destination directory");

    std::string curlOut;
    int curlCode = -1;
    if (!RunProcessCapture({"curl", "-fL", "-sS", "--max-time", "90",
                            "--max-filesize", "536870912", "-o",
                            targetPath.string(), "--", url},
                           curlOut, curlCode)) {
      std::filesystem::remove(targetPath, ec);
      return Error("Download failed (curl exit " + std::to_string(curlCode) +
                   "): " + (curlOut.empty() ? url : curlOut));
    }

    const auto downloadedBytes = std::filesystem::file_size(targetPath, ec);
    const std::string relDownloaded =
        targetPath.lexically_relative(root).generic_string();

    json extractedFiles = json::array();
    json discoveredModels = json::array();
    json discoveredTextures = json::array();
    bool wasExtracted = false;

    const std::string targetName = targetPath.filename().string();
    if (extract && isArchiveName(targetName)) {
      const bool isZip = lowerStr(targetPath.extension().string()) == ".zip";
      std::string listOut;
      int listCode = -1;
      const bool listed =
          isZip ? RunProcessCapture({"unzip", "-Z1", "--", targetPath.string()},
                                    listOut, listCode)
                : RunProcessCapture({"tar", "-tf", targetPath.string()},
                                    listOut, listCode);
      if (!listed)
        return Error("Failed to inspect downloaded archive: " + listOut);
      std::string badEntry;
      if (!SafeArchiveEntries(listOut, badEntry)) {
        std::filesystem::remove(targetPath, ec);
        return Error("Refusing to extract archive with unsafe path entry: " +
                     badEntry);
      }
      // Extract into a subdirectory named after the archive stem (or parent if destination was specific).
      std::string stem = targetPath.stem().string();
      if (lowerStr(std::filesystem::path(stem).extension().string()) == ".tar")
        stem = std::filesystem::path(stem).stem().string();
      const std::filesystem::path extractDir =
          (targetPath.parent_path() / stem).lexically_normal();
      std::filesystem::create_directories(extractDir, ec);
      std::string extOut;
      int extCode = -1;
      const bool extracted =
          isZip ? RunProcessCapture({"unzip", "-q", "-o", "--",
                                     targetPath.string(), "-d",
                                     extractDir.string()},
                                    extOut, extCode)
                : RunProcessCapture({"tar", "-xf", targetPath.string(), "-C",
                                     extractDir.string()},
                                    extOut, extCode);
      if (!extracted)
        return Error("Archive extraction failed: " + extOut);
      wasExtracted = true;
      for (auto it = std::filesystem::recursive_directory_iterator(
               extractDir,
               std::filesystem::directory_options::skip_permission_denied, ec);
           !ec && it != std::filesystem::recursive_directory_iterator();
           it.increment(ec)) {
        if (!it->is_regular_file(ec))
          continue;
        const std::string rel =
            it->path().lexically_relative(root).generic_string();
        extractedFiles.push_back(rel);
        const std::string ext = lowerStr(it->path().extension().string());
        if (ilmeee::IsModelPath(ext))
          discoveredModels.push_back(rel);
        else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
                 ext == ".bmp" || ext == ".tga" || ext == ".gif" ||
                 ext == ".psd")
          discoveredTextures.push_back(rel);
      }
    } else {
      const std::string ext = lowerStr(targetPath.extension().string());
      if (ilmeee::IsModelPath(ext))
        discoveredModels.push_back(relDownloaded);
      else if (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
               ext == ".bmp" || ext == ".tga" || ext == ".gif" ||
               ext == ".psd")
        discoveredTextures.push_back(relDownloaded);
    }

    // Refresh Explorer asset tree so newly downloaded files appear immediately.
    projectHandler.rootAsset =
        projectHandler.BuildAssetTree(projectHandler.projectPath);

    json out = {{"ok", true},
                {"url", url},
                {"path", relDownloaded},
                {"bytes", ec ? 0 : downloadedBytes},
                {"extracted", wasExtracted},
                {"extractedFiles", std::move(extractedFiles)},
                {"models", discoveredModels},
                {"textures", std::move(discoveredTextures)}};

    if (spawn) {
      if (discoveredModels.empty())
        return Error("Asset downloaded to " + relDownloaded +
                     ", but no .pmx/.fbx/.obj/.gltf/.glb/.vrm 3D model was found to spawn");
      json spawnArgs = {{"kind", "model"},
                        {"path", discoveredModels.front().get<std::string>()}};
      if (!spawnName.empty())
        spawnArgs["name"] = spawnName;
      for (const char *k : {"position", "rotation", "scale", "parent"})
        if (args.contains(k))
          spawnArgs[k] = args[k];
      json spawned = HandleMcpTool("create_object", spawnArgs);
      if (spawned.contains("error"))
        return spawned;
      out["spawned"] = std::move(spawned);
    }
    return out;
  }
  if (name == "list_ui_elements") {
    LoadGameUiForProject();
    json elements = json::array();
    for (size_t i = 0; i < gameUi.elements.size(); ++i) {
      const auto &e = gameUi.elements[i];
      elements.push_back({{"index", i},
                          {"name", e.id},
                          {"type", UiTypeName(e.kind)},
                          {"anchor", UiAnchorName(e.anchor)},
                          {"visible", e.visible},
                          {"position", json::array({e.x, e.y})},
                          {"size", json::array({e.width, e.height})},
                          {"fontSize", e.fontSize},
                          {"color", json::array({e.color.x, e.color.y, e.color.z, e.color.w})},
                          {"background", json::array({e.background.x, e.background.y, e.background.z, e.background.w})},
                          {"text", e.text},
                          {"action", e.action},
                          {"image", e.imagePath}});
    }
    return {{"canvas", hasGameUiCanvas},
            {"referenceSize",
             json::array({gameUi.referenceWidth, gameUi.referenceHeight})},
            {"elements", std::move(elements)}};
  }
  if (name == "get_skeleton" || name == "get_animation" ||
      name == "sample_animation" || name == "create_animation" ||
      name == "edit_animation" || name == "generate_animation") {
    const bool writing = name == "create_animation" || name == "edit_animation" ||
                         name == "generate_animation";
    if (writing && SceneStructureLocked())
      return Error("Stop play mode before editing animation assets");
    const std::vector<ilmeee::SkeletonBone> *bones = nullptr;
    if (args.contains("index") || name == "get_skeleton" || name == "generate_animation") {
      size_t i;
      if (!sceneRenderer || !Index(args, "index", sceneRenderer->GetMesh3DCount(), i))
        return Error("Invalid object index");
      bones = &sceneRenderer->meshes3d[i].skeleton;
      if (bones->empty()) return Error("Select a skinned object with bones");
    }
    const std::vector<ilmeee::SkeletonBone> empty;
    json result = ilmeee::HandleAnimationTool(name, args, projectHandler.projectPath,
                                              bones ? *bones : empty);
    if (writing && !result.contains("error") && sceneRenderer) {
      // Controllers may share any edited clip. Reload their cached assets on
      // the next Play, as well as direct clip bindings.
      for (auto &mesh : sceneRenderer->meshes3d) {
        mesh.loadedAnimationPath.clear();
        mesh.animationError.clear();
        mesh.locomotion = {};
      }
    }
    return result;
  }
  if (name == "list_environment_catalog") {
    return ilmeee::envgen::CatalogToJson();
  }
  if (name == "list_character_catalog") {
    std::string id, error;
    if (!Optional(args, "template", id))
      return Error("template must be a string");
    ilmeee::chargen::CharacterCatalog catalog;
    if (!LoadCharacterTemplates(catalog, error))
      return Error(error);
    if (!id.empty()) {
      if (!catalog.FindTemplate(id))
        return Error("Unknown character template: " + id);
      std::erase_if(catalog.templates, [&](const auto &t) { return t.id != id; });
    }
    return ilmeee::chargen::CatalogToJson(catalog);
  }
  if (name == "get_face_guide") {
    using namespace ilmeee::chargen;
    std::string id, error;
    if (const std::string bad = UnknownKey(args, {"style"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    if (!Optional(args, "style", id))
      return Error("style must be a string");
    CharacterCatalog catalog;
    if (!LoadCharacterTemplates(catalog, error))
      return Error(error);
    const CharacterTemplate *tpl = catalog.DefaultTemplate();
    if (!tpl || tpl->faceStyles.empty())
      return Error("The character template has no face styles");
    const FaceStyle *one = tpl->FindFaceStyle(id);
    if (!id.empty() && !one)
      return Error("Unknown face style '" + id + "' (call get_face_guide without style for the list)");
    json styles = json::array();
    for (const FaceStyle &s : tpl->faceStyles)
      if (!one || &s == one)
        styles.push_back({{"id", s.id}, {"label", s.label}, {"description", s.description},
                          {"proportions", FaceProportions(s.shape)}});
    const FaceStyle &any = one ? *one : tpl->faceStyles.front();
    const std::filesystem::path picture =
        std::filesystem::path(any.folder) / ((one ? one->id : std::string("overview")) + ".png");
    std::ifstream file(picture, std::ios::binary);
    const std::vector<unsigned char> png((std::istreambuf_iterator<char>(file)), {});
    if (png.empty())
      return Error("Cannot read " + picture.string());
    return {{"principles", tpl->facePrinciples},
            {"styles", std::move(styles)},
            {"use", "faceStyle in generate_character or edit_character gives a character this face; in "
                    "set_character_reference it becomes the reference to compare with and to matchReference"},
            {"_mcpImages", json::array({{{"data", Base64Bytes(png)}, {"mimeType", "image/png"}}})}};
  }
  if (!sceneRenderer)
    return Error("Scene is not ready");
  const size_t count = sceneRenderer->GetMesh3DCount();
  const auto characterJson = [&](size_t i, const std::string &recipePath,
                                 const ilmeee::chargen::CharacterRecipe &recipe) -> json {
    const auto &mesh = sceneRenderer->meshes3d[i];
    return {{"index", i},
            {"objectId", mesh.objectId},
            {"name", mesh.displayName},
            {"gltfPath", ProjectMediaPath(projectHandler.projectPath, mesh.path)},
            {"recipePath", ProjectMediaPath(projectHandler.projectPath, recipePath)},
            {"vertexCount", mesh.vertexCount},
            {"triangleCount", mesh.indexCount / 3},
            {"boneCount", mesh.skeleton.size()},
            {"recipe", ilmeee::chargen::RecipeToJson(recipe)}};
  };
  if (name == "get_character_recipe") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    const std::string recipePath =
        ilmeee::chargen::FindCharacterRecipeForAsset(sceneRenderer->GetMesh3DPath(i));
    if (recipePath.empty())
      return Error("This object is not a generated character (no .ilmeeechar.json next to its model)");
    ilmeee::chargen::CharacterRecipe recipe;
    std::string error;
    if (!ilmeee::chargen::LoadCharacterRecipe(recipePath, recipe, error))
      return Error(error);
    json out = characterJson(i, recipePath, recipe);
    out["reference"] = ReferenceJson(ilmeee::chargen::LoadCharacterReference(
        ilmeee::chargen::ReferenceDirForAsset(sceneRenderer->GetMesh3DPath(i))));
    return out;
  }
  if (name == "set_character_reference" || name == "compare_character_reference") {
    const bool set = name == "set_character_reference";
    if (const std::string bad =
            set ? UnknownKey(args, {"index", "model", "faceStyle", "frontYaw", "images", "faceCrop", "clear"})
                : UnknownKey(args, {"index", "views", "overlay", "hideHair"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    const std::string modelPath = sceneRenderer->GetMesh3DPath(i);
    if (ilmeee::chargen::FindCharacterRecipeForAsset(modelPath).empty())
      return Error("This object is not a generated character (no .ilmeeechar.json next to its model)");
    const std::string dir = ilmeee::chargen::ReferenceDirForAsset(modelPath);
    std::string error;
    json out = {{"index", i}};
    json images = json::array();
    if (set) {
      if (CollabLockedByOther(i))
        return Error("This object is being edited by someone else in the room");
      const auto resolve = [&](const std::string &raw) {
        std::filesystem::path p(raw);
        if (p.is_relative() && !projectHandler.projectPath.empty())
          p = std::filesystem::path(projectHandler.projectPath) / p;
        return p.string();
      };
      ilmeee::chargen::ReferenceInput input;
      if (!Optional(args, "model", input.model) || !Optional(args, "frontYaw", input.frontYaw) ||
          !Optional(args, "clear", input.clear) || !std::isfinite(input.frontYaw))
        return Error("Invalid argument type");
      if (!input.model.empty())
        input.model = resolve(input.model);
      if (!Optional(args, "faceStyle", input.styleId))
        return Error("faceStyle must be a string");
      if (!input.styleId.empty()) {
        ilmeee::chargen::CharacterCatalog catalog;
        ilmeee::chargen::CharacterRecipe recipe;
        if (!LoadCharacterTemplates(catalog, error) ||
            !ilmeee::chargen::LoadCharacterRecipe(ilmeee::chargen::FindCharacterRecipeForAsset(modelPath),
                                                  recipe, error))
          return Error(error);
        const auto *tpl = catalog.FindTemplate(recipe.templateId);
        const auto *style = tpl ? tpl->FindFaceStyle(input.styleId) : nullptr;
        if (!style)
          return Error("Unknown face style '" + input.styleId + "' (see get_face_guide)");
        input.styleFolder = style->folder;
        input.styleShape = style->shape;
      }
      if (args.contains("images")) {
        if (!args["images"].is_object())
          return Error("images must be an object: view -> path");
        for (const auto &[view, path] : args["images"].items()) {
          if (!path.is_string() || path.get<std::string>().empty())
            return Error("images." + view + " must be a file path");
          input.images[view] = resolve(path.get<std::string>());
        }
      }
      if (args.contains("faceCrop")) {
        const json &crop = args["faceCrop"];
        if (!crop.is_array() || crop.size() != 4 ||
            !std::all_of(crop.begin(), crop.end(), [](const json &v) { return v.is_number(); }))
          return Error("faceCrop must be [x, y, width, height]");
        for (size_t k = 0; k < 4; ++k)
          input.faceCrop[k] = crop[k].get<float>();
        input.hasFaceCrop = true;
      }
      ilmeee::chargen::CharacterReference reference;
      if (!ilmeee::chargen::SetCharacterReference(dir, input, reference, error))
        return Error(error);
      out["reference"] = ReferenceJson(reference);
      if (reference.views.empty())
        return out;
      out["referenceDir"] = ProjectMediaPath(projectHandler.projectPath, dir);
      out["note"] = "Pictures show reference | current character; refine with edit_character, "
                    "then compare_character_reference";
    }
    ilmeee::chargen::CompareOptions options;
    std::vector<std::string> &views = options.views;
    if (!Optional(args, "overlay", options.overlay) || !Optional(args, "hideHair", options.hideHair))
      return Error("overlay and hideHair must be booleans");
    if (!set && args.contains("views")) {
      if (!args["views"].is_array())
        return Error("views must be an array");
      for (const json &v : args["views"]) {
        if (!v.is_string())
          return Error("views must contain strings");
        views.push_back(v.get<std::string>());
      }
    }
    ilmeee::chargen::ReferenceComparison comparison;
    if (!ilmeee::chargen::CompareCharacterReference(modelPath, dir, options, comparison, error))
      return Error(error);
    out["faceShape"] = std::move(comparison.faceShape);
    if (!comparison.note.empty())
      out["faceShapeNote"] = comparison.note;
    json shown = json::array();
    for (const auto &p : comparison.pictures) {
      shown.push_back(p.view);
      images.push_back({{"data", Base64Bytes(p.png)}, {"mimeType", "image/png"}});
    }
    out["pictures"] = std::move(shown); // same order as the images
    out["_mcpImages"] = std::move(images);
    return out;
  }
  const auto uiName = [&](uint64_t id) -> json {
    if (!id)
      return nullptr;
    const auto *e = ilmeee::FindUiElement(gameUi, id);
    return e ? json(e->id) : json("(missing)");
  };
  const auto dialogJson = [&](size_t i) -> json {
    const auto &mesh = sceneRenderer->meshes3d[i];
    const auto &d = mesh.dialog;
    json out = {{"index", i},
                {"name", mesh.displayName},
                {"enabled", d.enabled}};
    if (!d.enabled)
      return out;
    json choiceLinks = json::array();
    for (uint64_t cid : d.choices)
      choiceLinks.push_back(uiName(cid));
    out.update({{"trigger", TriggerName(d.trigger)},
                {"range", d.range},
                {"box", uiName(d.box)},
                {"text", uiName(d.text)},
                {"speaker", uiName(d.speaker)},
                {"prompt", uiName(d.prompt)},
                {"choices", std::move(choiceLinks)},
                {"lines", d.lines},
                {"file", d.file},
                {"lineCount",
                 ilmeee::ParseDialogScript(d.lines, mesh.displayName).size()},
                {"typingSpeed", d.charsPerSecond},
                {"repeatable", d.repeatable},
                {"freezePlayer", d.freezePlayer},
                {"talking", dialogSystem.Owner() == mesh.objectId}});
    if (dialogSystem.Owner() == mesh.objectId) {
      out["lineIndex"] = dialogSystem.LineIndex();
      out["label"] = dialogSystem.CurrentLabel();
      json active = json::array();
      for (const auto &c : dialogSystem.ActiveChoices())
        active.push_back({{"text", c.text}, {"target", c.target}});
      out["activeChoices"] = std::move(active);
      json flags = json::array();
      for (const auto &f : dialogSystem.Flags())
        flags.push_back(f);
      out["flags"] = std::move(flags);
    }
    return out;
  };
  auto object = [&](size_t i) -> json {
    const std::string kind = MeshKindName(*sceneRenderer, i);
    std::string modelPath;
    if (kind == "mesh") {
      const std::string &path = sceneRenderer->GetMesh3DPath(i);
      if (!path.empty())
        modelPath = ProjectMediaPath(projectHandler.projectPath, path);
    }
    json surfaces = json::array();
    const uint32_t subCount = sceneRenderer->GetMesh3DSubmeshCount(i);
    for (uint32_t s = 0; s < subCount; ++s) {
      std::string tex = sceneRenderer->GetMesh3DSubmeshTexture(i, s);
      if (!tex.empty() && std::filesystem::path(tex).is_absolute())
        tex = ProjectMediaPath(projectHandler.projectPath, tex);
      surfaces.push_back({{"index", s},
                          {"name", sceneRenderer->GetMesh3DSubmeshName(i, s)},
                          {"texture", std::move(tex)}});
    }
    glm::vec3 bMin(-0.5f), bMax(0.5f);
    sceneRenderer->GetMesh3DLocalBounds(i, bMin, bMax);
    json out = {{"index", i},
                {"name", sceneRenderer->GetMesh3DName(i)},
                {"kind", kind},
                {"parent", sceneRenderer->GetMesh3DParent(i)},
                {"visible", sceneRenderer->meshes3d[i].visible},
                {"tint", Array(sceneRenderer->meshes3d[i].tint)},
                {"position", Array(sceneRenderer->GetMesh3DPosition(i))},
                {"rotation", Array(sceneRenderer->GetMesh3DRotation(i))},
                {"scale", Array(sceneRenderer->GetMesh3DScale(i))},
                {"bounds", {{"min", Array(bMin)},
                            {"max", Array(bMax)},
                            {"size", Array(bMax - bMin)}}},
                {"hasDialog", sceneRenderer->meshes3d[i].dialog.enabled},
                {"bones", sceneRenderer->meshes3d[i].skeleton.size()},
                {"surfaces", std::move(surfaces)},
                {"animation", {{"enabled", sceneRenderer->meshes3d[i].animation.enabled},
                               {"clip", sceneRenderer->meshes3d[i].animation.clip},
                               {"controller", sceneRenderer->meshes3d[i].animation.controller},
                               {"loop", sceneRenderer->meshes3d[i].animation.loop},
                               {"speed", sceneRenderer->meshes3d[i].animation.speed},
                               {"time", sceneRenderer->meshes3d[i].animationTime},
                               {"error", sceneRenderer->meshes3d[i].animationError}}},
                {"springBones", sceneRenderer->meshes3d[i].springBones.enabled},
                {"components", AttachedComponents(sceneRenderer->meshes3d[i])}};
    if (!modelPath.empty())
      out["path"] = std::move(modelPath);
    if (sceneRenderer->IsMesh3DLight(i)) {
      const int lt = sceneRenderer->GetMesh3DLightType(i);
      const char *ltName = (lt == 0) ? "directional" : (lt == 2) ? "spot" : "point";
      out["light"] = {{"type", ltName},
                      {"color", Array(sceneRenderer->GetMesh3DLightColor(i))},
                      {"intensity", sceneRenderer->GetMesh3DLightIntensity(i)},
                      {"range", sceneRenderer->GetMesh3DLightRange(i)},
                      {"spotAngle", sceneRenderer->GetMesh3DLightSpotAngle(i)},
                      {"gamma", sceneRenderer->GetMesh3DLightGamma(i)}};
    } else if (sceneRenderer->IsMesh3DCamera(i)) {
      const int cp = sceneRenderer->GetMesh3DCameraProjection(i);
      out["camera"] = {{"projection", cp == 1 ? "orthographic" : "perspective"},
                       {"fov", sceneRenderer->GetMesh3DCameraFov(i)},
                       {"orthoSize", sceneRenderer->GetMesh3DCameraOrthoSize(i)},
                       {"near", sceneRenderer->GetMesh3DCameraNear(i)},
                       {"far", sceneRenderer->GetMesh3DCameraFar(i)}};
    } else if (sceneRenderer->meshes3d[i].isWorldText) {
      const auto &wt = sceneRenderer->meshes3d[i].worldText;
      const char *align = (wt.alignment == 0) ? "left" : (wt.alignment == 2) ? "right" : "center";
      out["text3d"] = {{"text", wt.text},
                       {"size", wt.size},
                       {"color", json::array({wt.color.r, wt.color.g, wt.color.b, wt.color.a})},
                       {"alignment", align},
                       {"visible", wt.visible}};
    }
    return out;
  };
  const auto springJson = [&](size_t i) {
    const auto &mesh = sceneRenderer->meshes3d[i];
    const auto &spring = mesh.springBones;
    json chains = json::array(), colliders = json::array();
    for (const auto &c : spring.chains)
      chains.push_back({{"rootBone", c.rootBone}, {"stiffness", c.stiffness},
                        {"drag", c.drag}, {"gravity", c.gravity},
                        {"hitRadius", c.hitRadius}, {"useColliders", c.useColliders}});
    for (const auto &c : spring.colliders)
      colliders.push_back({{"bone", c.bone}, {"offset", Array(c.offset)},
                           {"tailOffset", Array(c.tailOffset)}, {"radius", c.radius}});
    return json{{"index", i}, {"name", sceneRenderer->GetMesh3DName(i)},
                {"bones", mesh.skeleton.size()}, {"enabled", spring.enabled},
                {"wind", Array(spring.wind)},
                {"simulatedBones", ilmeee::CountSpringJoints(mesh.skeleton, spring)},
                {"chains", std::move(chains)}, {"colliders", std::move(colliders)}};
  };
  if (name == "list_components" || name == "add_component" ||
      name == "remove_component")
    return HandleMcpComponentTool(name, args);
  const auto scriptInfoJson = [&](const std::string &relSource) -> json {
    const std::string className =
        std::filesystem::path(relSource).stem().string();
    const ObjectNamer objectName = [&](uint64_t id) -> json {
      if (!id) return nullptr;
      for (size_t m = 0; m < sceneRenderer->meshes3d.size(); ++m)
        if (sceneRenderer->meshes3d[m].objectId == id)
          return {{"index", m}, {"name", sceneRenderer->meshes3d[m].displayName}};
      if (const auto *e = ilmeee::FindUiElement(gameUi, id))
        return {{"ui", e->id}};
      return "(missing)";
    };
    ilmeee::NativeScriptBinding probe;
    probe.source = relSource;
    probe.className = className;
    json fields = json::object();
    for (const auto &value : nativeScripts.Properties(probe)) {
      json field = {{"type", ScriptTypeName(value.type)}};
      if (value.type == ilmeee::ScriptValueType::List) {
        field["elementType"] = ScriptTypeName(value.elementType);
        json items = json::array();
        for (const auto &item : value.items)
          items.push_back(ScalarJson(value.elementType, item, objectName));
        field["default"] = std::move(items);
      } else {
        field["default"] = ScalarJson(value.type, value, objectName);
      }
      fields[value.name] = std::move(field);
    }
    json attachedTo = json::array();
    for (size_t m = 0; m < sceneRenderer->meshes3d.size(); ++m) {
      for (const auto &b : sceneRenderer->meshes3d[m].scripts) {
        if (b.source == relSource || b.className == className) {
          attachedTo.push_back({{"index", m},
                                {"name", sceneRenderer->meshes3d[m].displayName},
                                {"enabled", b.enabled}});
        }
      }
    }
    return {{"className", className},
            {"source", relSource},
            {"header", "assets/scripts/" + className + ".hpp"},
            {"ready", nativeScripts.Ready(relSource)},
            {"diagnostics", nativeScripts.Diagnostics(relSource)},
            {"fields", std::move(fields)},
            {"attachedTo", std::move(attachedTo)}};
  };
  if (name == "list_scripts") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    LoadGameUiForProject();
    nativeScripts.Configure(
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath));
    json scripts = json::array();
    for (const auto &source :
         ilmeee::DiscoverNativeScripts(projectHandler.projectPath))
      scripts.push_back(scriptInfoJson(source));
    const auto tc = nativeScripts.ToolchainStatus();
    const char *tcState =
        tc.state == ilmeee::ScriptToolchainState::Ready         ? "ready"
        : tc.state == ilmeee::ScriptToolchainState::InstallingZig ? "installing_zig"
        : tc.state == ilmeee::ScriptToolchainState::Probing       ? "probing"
        : tc.state == ilmeee::ScriptToolchainState::Unavailable   ? "unavailable"
                                                                  : "unknown";
    return {{"scripts", std::move(scripts)},
            {"compiling", nativeScripts.IsCompiling()},
            {"toolchain",
             {{"state", tcState},
              {"hostAbi", tc.hostAbi},
              {"compiler", tc.compiler},
              {"compilerKind", tc.compilerKind},
              {"summary", tc.summary},
              {"isZig", tc.isZig},
              {"bundledZig", tc.bundledZig},
              {"error", tc.error}}}};
  }
  if (name == "get_compile_status") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    nativeScripts.Configure(
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath));
    json scripts = json::array();
    std::string rawName, className;
    if (!Optional(args, "name", rawName))
      return Error("name must be a string");
    if (!rawName.empty()) {
      if (const std::string err = NormalizeScriptName(rawName, className);
          !err.empty())
        return Error(err);
      json info = scriptInfoJson("assets/scripts/" + className + ".cpp");
      info.erase("fields");
      scripts.push_back(std::move(info));
    } else {
      for (const auto &source :
           ilmeee::DiscoverNativeScripts(projectHandler.projectPath)) {
        json info = scriptInfoJson(source);
        info.erase("fields");
        scripts.push_back(std::move(info));
      }
    }
    return {{"compiling", nativeScripts.IsCompiling()},
            {"scripts", std::move(scripts)}};
  }
  if (name == "get_script") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    std::string rawName, className;
    if (!Optional(args, "name", rawName) || rawName.empty())
      return Error("name is required");
    if (const std::string err = NormalizeScriptName(rawName, className);
        !err.empty())
      return Error(err);
    const std::filesystem::path scriptsDir =
        std::filesystem::path(projectHandler.projectPath) / "assets" / "scripts";
    const std::filesystem::path hppPath = scriptsDir / (className + ".hpp");
    const std::filesystem::path cppPath = scriptsDir / (className + ".cpp");
    std::string headerContent, sourceContent, readErr;
    if (!ReadScriptFile(cppPath, sourceContent, readErr))
      return Error(readErr);
    if (std::filesystem::exists(hppPath) &&
        !ReadScriptFile(hppPath, headerContent, readErr))
      return Error(readErr);
    LoadGameUiForProject();
    nativeScripts.Configure(
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath));
    const std::string relSource = "assets/scripts/" + className + ".cpp";
    json out = scriptInfoJson(relSource);
    out["headerContent"] = std::move(headerContent);
    out["sourceContent"] = std::move(sourceContent);
    return out;
  }
  if (name == "list_scene_objects") {
    json objects = json::array();
    for (size_t i = 0; i < count; ++i)
      objects.push_back(object(i));
    return {{"objects", std::move(objects)}};
  }
  if (name == "get_object") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    return object(i);
  }
  if (name == "get_spring_bones") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    return springJson(i);
  }
  if (name == "get_dialog") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    LoadGameUiForProject();
    return dialogJson(i);
  }
  if (name == "start_dialog") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    if (!builder.IsPlaying())
      return Error("Press Play first; dialogs only run in play mode");
    if (!sceneRenderer->meshes3d[i].dialog.enabled)
      return Error("This object has no Dialog component");
    if (dialogSystem.IsTalking())
      return Error("Another dialog is open");
    if (!dialogSystem.Begin(*sceneRenderer, gameUi, i))
      return Error("Dialog did not start (no lines?); see get_game_log or "
                   "the Console");
    return dialogJson(i);
  }
  const auto envJson = [&]() -> json {
    const glm::vec4 bg = sceneRenderer->GetBackgroundColor();
    const auto &npr = sceneRenderer->GetNpr();
    const auto &bloom = sceneRenderer->GetBloom();
    return {{"backgroundColor", json::array({bg.r, bg.g, bg.b, bg.a})},
            {"bloom",
             {{"enabled", bloom.enabled},
              {"threshold", bloom.threshold},
              {"softKnee", bloom.softKnee},
              {"intensity", bloom.intensity},
              {"radius", bloom.radius},
              {"iterations", bloom.iterations},
              {"tint", Array(bloom.tint)},
              {"sceneView", bloom.sceneView},
              {"available", sceneRenderer->BloomAvailable()},
              {"note", "Shown in the Game tab / built game; sceneView also "
                       "applies it to the Scene view (and its screenshots)"}}},
            {"sunDirection", Array(sceneRenderer->sunLight.direction)},
            {"sunColor", Array(sceneRenderer->sunLight.color)},
            {"sunIntensity", sceneRenderer->sunLight.intensity},
            {"sunVisible", sceneRenderer->IsSunVisible()},
            {"gridVisible", sceneRenderer->IsGrid3DVisible()},
            {"npr",
             {{"enabled", npr.enabled},
              {"bands", npr.bands},
              {"softness", npr.softness},
              {"shadowColor", Array(npr.shadowColor)},
              {"rim", npr.rim},
              {"rimColor", Array(npr.rimColor)},
              {"rimWidth", npr.rimWidth},
              {"rimStrength", npr.rimStrength},
              {"specular", npr.specular},
              {"specularSize", npr.specularSize},
              {"specularStrength", npr.specularStrength},
              {"outline", npr.outline},
              {"outlineColor", Array(npr.outlineColor)},
              {"outlineWidth", npr.outlineWidth}}}};
  };
  if (name == "get_scene_environment")
    return envJson();
  const auto fogJson = [&]() -> json {
    const auto &fog = sceneRenderer->GetFog();
    return {{"enabled", fog.enabled},
            {"mode", ilmeee::FogModeId(fog.mode)},
            {"color", Array(fog.color)},
            {"density", fog.density},
            {"start", fog.start},
            {"end", fog.end},
            {"heightFog", fog.heightFog},
            {"heightDensity", fog.heightDensity},
            {"heightBase", fog.heightBase},
            {"heightFalloff", fog.heightFalloff},
            {"note", "start/end are used by mode linear, density by the "
                     "exponential modes. While enabled, the sky is drawn in "
                     "the fog color instead of backgroundColor."}};
  };
  if (name == "get_scene_fog")
    return fogJson();
  if (name == "get_selection") {
    const int selIdx = SelectedMeshIndex();
    json out = {
        {"hasObjectSelection", selIdx >= 0 && (size_t)selIdx < count},
        {"selectedObject",
         (selIdx >= 0 && (size_t)selIdx < count) ? object((size_t)selIdx)
                                                 : json(nullptr)},
        {"selectedSurface", selectedSurface},
        {"hasUiSelection", false},
        {"selectedUiElement", nullptr}};
    LoadGameUiForProject();
    if (selectedUiElement >= 0 &&
        (size_t)selectedUiElement < gameUi.elements.size()) {
      const auto &el = gameUi.elements[(size_t)selectedUiElement];
      out["hasUiSelection"] = true;
      out["selectedUiElement"] = {{"index", selectedUiElement},
                                  {"name", el.id},
                                  {"text", el.text},
                                  {"visible", el.visible}};
    }
    return out;
  }
  if (name == "select_object") {
    bool clear = false;
    if (!Optional(args, "clear", clear))
      return Error("clear must be a boolean");
    if (clear) {
      objectName[0] = '\0';
      selectedSurface = -1;
      selectedUiElement = -1;
      return {{"cleared", true}, {"selectedObject", nullptr}};
    }
    size_t idx = count;
    if (args.contains("index")) {
      if (!Index(args, "index", count, idx))
        return Error("Invalid object index");
    } else if (args.contains("name")) {
      std::string wanted;
      if (!Optional(args, "name", wanted) || wanted.empty())
        return Error("name must be a non-empty string");
      for (size_t i = 0; i < count; ++i) {
        if (sceneRenderer->GetMesh3DName(i) == wanted) {
          idx = i;
          break;
        }
      }
      if (idx >= count)
        return Error("No scene object named '" + wanted + "'");
    } else {
      return Error("Provide index, name, or clear=true");
    }
    SelectMesh(idx, -1);
    bool focusCamera = false;
    if (!Optional(args, "focusCamera", focusCamera))
      return Error("focusCamera must be a boolean");
    if (focusCamera && !sceneRenderer->camera3d.ortho) {
      glm::vec3 targetPos = sceneRenderer->GetMesh3DWorldPosition(idx);
      const glm::vec3 camPos = targetPos + glm::vec3(0.0f, 1.5f, 4.0f);
      const glm::vec3 dir = glm::normalize(targetPos - camPos);
      const float yaw = glm::degrees(std::atan2(dir.z, dir.x));
      const float pitch =
          glm::degrees(std::asin(std::clamp(dir.y, -0.99f, 0.99f)));
      sceneRenderer->camera3d.Set3DPose(camPos, yaw, pitch);
    }
    return {{"selected", true},
            {"focusedCamera", focusCamera},
            {"object", object(idx)}};
  }
  if (name == "list_scenes") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(projectHandler.projectPath, ec);
    json scenes = json::array();
    if (!ec && fs::exists(root, ec)) {
      for (auto it = fs::recursive_directory_iterator(
               root, fs::directory_options::skip_permission_denied, ec);
           !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        const fs::path p = it->path();
        if (it->is_directory(ec)) {
          const std::string dirName = p.filename().string();
          if (dirName == "build" || dirName == ".git" || dirName == ".ilmeee")
            it.disable_recursion_pending();
          continue;
        }
        if (p.extension() == ".ilmeeescene") {
          const fs::path rel = fs::relative(p, root, ec);
          if (!ec) {
            scenes.push_back({{"path", rel.generic_string()},
                              {"name", p.stem().string()}});
          }
        }
      }
    }
    std::string currentRel;
    if (!projectHandler.currentScenePath.empty()) {
      const fs::path cur =
          fs::relative(fs::path(projectHandler.currentScenePath), root, ec);
      currentRel = ec ? projectHandler.currentScenePath : cur.generic_string();
    }
    return {{"currentScene", currentRel},
            {"currentSceneName", projectHandler.currentSceneName},
            {"startScene", ilmeee::ReadProjectStartScene(projectHandler.projectPath)},
            {"scenes", std::move(scenes)}};
  }
  if (name == "list_cinematics" || name == "get_cinematic" || name == "save_cinematic") {
    namespace fs = std::filesystem;
    const std::string &root = projectHandler.projectPath;
    if (root.empty())
      return Error("No project is open");
    const auto file = [&](const std::string &rel) {
      return fs::path(root) / fs::path(std::u8string(rel.begin(), rel.end()));
    };
    const auto shortName = [](const std::string &rel) {
      return ilmeee::ProjectFileName(rel, ilmeee::kCinematicFolder,
                                     ilmeee::kCinematicExtension);
    };
    if (name == "list_cinematics") {
      json list = json::array();
      for (const auto &rel : ilmeee::ListProjectFiles(root, ilmeee::kCinematicFolder,
                                                      ilmeee::kCinematicExtension)) {
        json entry = {{"path", rel}, {"name", shortName(rel)}};
        ilmeee::Cinematic c;
        if (std::string error; ilmeee::LoadCinematic(file(rel), c, &error)) {
          entry["scene"] = c.scene;
          entry["duration"] = c.duration;
          entry["playOnStart"] = c.playOnStart;
          entry["nextScene"] = c.nextScene;
          entry["shots"] = c.shots.size();
        } else {
          entry["error"] = error;
        }
        list.push_back(std::move(entry));
      }
      return {{"cinematics", std::move(list)}};
    }
    std::string cinematic, error;
    if (!Optional(args, "name", cinematic) || cinematic.empty())
      return Error("name is required");
    if (name == "get_cinematic") {
      const std::string rel = ilmeee::FindProjectFile(
          root, cinematic, ilmeee::kCinematicFolder, ilmeee::kCinematicExtension, &error);
      ilmeee::Cinematic c;
      if (rel.empty() || !ilmeee::LoadCinematic(file(rel), c, &error))
        return Error(error);
      return {{"path", rel},
              {"name", shortName(rel)},
              {"cinematic", json::parse(ilmeee::CinematicToJson(c))}};
    }
    if (SceneStructureLocked())
      return Error("Stop play mode before editing the scene");
    const auto body = args.find("cinematic");
    if (body == args.end() || !body->is_object())
      return Error("cinematic must be an object; get_cinematic shows the format");
    ilmeee::Cinematic c;
    if (!ilmeee::CinematicFromJson(body->dump(), c, &error))
      return Error("cinematic: " + error);
    cinematic = shortName(cinematic);
    if (!ilmeee::ValidProjectFileName(cinematic, &error))
      return Error("name: " + error);
    // A scene given by its short name is stored as the path the engine uses.
    if (c.scene.empty() && !body->contains("scene")) {
      c.scene = CurrentSceneRel();
    } else if (!c.scene.empty()) {
      c.scene = ilmeee::FindScene(root, c.scene, &error);
      if (c.scene.empty())
        return Error("cinematic.scene: " + error);
    }
    if (!c.nextScene.empty() && ilmeee::FindScene(root, c.nextScene, &error).empty())
      return Error("cinematic.nextScene: " + error);
    // Objects are found by id first: names an agent wrote get their id here.
    json warnings = json::array();
    const auto resolve = [&](ilmeee::CinematicObjectRef &ref) {
      if (!ref.IsSet() || c.scene != CurrentSceneRel())
        return;
      for (const auto &mesh : sceneRenderer->meshes3d)
        if (ref.id ? mesh.objectId == ref.id : mesh.displayName == ref.name) {
          ref = {mesh.objectId, mesh.displayName};
          return;
        }
      warnings.push_back("No object '" + ref.name + "' in the open scene");
    };
    for (auto &shot : c.shots)
      resolve(shot.track);
    for (auto &track : c.objects)
      resolve(track.object);
    for (auto &cue : c.animations)
      resolve(cue.object);
    const auto checkClip = [&](const std::string &clip) {
      std::error_code ec;
      if (!clip.empty() && !ilmeee::IsMediaUrl(clip) && !fs::exists(file(clip), ec))
        warnings.push_back("Missing file: " + clip);
    };
    for (const auto &cue : c.animations)
      checkClip(cue.clip);
    for (const auto &cue : c.audio)
      checkClip(cue.clip);
    const std::string rel = std::string(ilmeee::kCinematicFolder) + "/" + cinematic +
                            ilmeee::kCinematicExtension;
    if (!ilmeee::SaveCinematic(file(rel), c, &error))
      return Error("Could not write " + rel + ": " + error);
    projectHandler.rootAsset = projectHandler.BuildAssetTree(root);
    CollabKickFiles();
    PushMessage("[INFO] Cinematic " + rel + " saved via MCP");
    return {{"saved", true}, {"path", rel}, {"name", cinematic}, {"warnings", warnings}};
  }
  if (name == "set_play_mode") {
    std::string state;
    if (!Optional(args, "state", state) || state.empty())
      return Error("state is required (play, pause or stop)");
    if (state == "play") {
      if (builder.IsStopped()) {
        if (nativeScripts.IsCompiling())
          return Error("Scripts are still compiling; wait and retry");
        if (SceneStructureLocked())
          return Error("The game is still stopping; retry");
        builder.Play();
        focusGameTab = true;
        showConsole = true;
        focusOutputTab = true;
        PushMessage("[INFO] Game started via MCP");
      } else if (builder.IsPaused()) {
        builder.Resume();
        focusGameTab = true;
        PushMessage("[INFO] Game resumed via MCP");
      }
    } else if (state == "pause") {
      if (builder.IsPlaying()) {
        builder.Pause();
        PushMessage("[INFO] Game paused via MCP");
      } else if (builder.IsStopped()) {
        return Error("Game is stopped; start Play mode first");
      }
    } else if (state == "stop") {
      if (!builder.IsStopped()) {
        nativeScripts.Stop();
        builder.Stop();
        focusSceneTab = true;
        PushMessage("[INFO] Game stopped via MCP");
      }
    } else {
      return Error("state must be play, pause or stop");
    }
    const char *cur = builder.IsPlaying()  ? "play"
                      : builder.IsPaused() ? "pause"
                                           : "stop";
    return {{"state", cur},
            {"playing", builder.IsPlaying()},
            {"paused", builder.IsPaused()},
            {"stopped", builder.IsStopped()}};
  }
  if (name == "spectate_world") {
    SpectatorCaptureJob job;
    std::string err;
    if (!PrepareSpectatorJob(args, job, err))
      return Error(err);
    if (job.totalFrames > 1)
      return Error("Multi-frame spectate_world requires async MCP dispatch");
    if (!CaptureSpectatorFrame(job, err))
      return Error(err);
    return FinishSpectatorCapture(job);
  }
  if (name == "set_transform" && SceneStructureLocked()) {
    // Play mode: debug teleport. Builder restores transforms on Stop, so no
    // history entry; the movement controller and physics are told to
    // forget their momentum so they don't snap the object back.
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    glm::vec3 position = sceneRenderer->GetMesh3DPosition(i);
    glm::vec3 rotation = sceneRenderer->GetMesh3DRotation(i);
    glm::vec3 scale = sceneRenderer->GetMesh3DScale(i);
    if (!Vec3(args, "position", position) ||
        !Vec3(args, "rotation", rotation) || !Vec3(args, "scale", scale))
      return Error("Invalid transform vector");
    if (scale.x <= 0 || scale.y <= 0 || scale.z <= 0)
      return Error("Scale values must be positive");
    sceneRenderer->SetMesh3DTransform(i, position, rotation, scale);
    movementSystem.Teleport(i, position.y);
    physicsSystem.SetVelocity(*sceneRenderer, i, glm::vec3(0.0f));
    json out = object(i);
    out["teleported"] = true;
    return out;
  }
  if (name == "get_character_state" || name == "set_blend_shapes" ||
      name == "set_expression" || name == "edit_expression_presets" ||
      name == "play_character_animation") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    return HandleMcpCharacterTool(name, args, i);
  }
  if (name == "get_audio_mixer" || name == "set_audio_mixer" ||
      name == "get_post_process" || name == "set_post_process" ||
      name == "set_scene_environment" || name == "set_scene_fog" ||
      name == "list_settings" || name == "fade_setting")
    return HandleMcpEffectsTool(name, args);
  if (name == "get_collider_display" || name == "set_collider_display") {
    // Display only and per user, so Play mode and scene locks don't matter.
    ilmeee::ColliderGizmoSettings settings = sceneRenderer->GetColliderGizmos();
    std::string error;
    if (name == "get_collider_display") {
      if (!args.empty())
        return Error("get_collider_display takes no arguments");
    } else {
      if (args.empty())
        return Error("Give at least one of show, selectedOnly, opacity, color, triggerColor");
      if (!ilmeee::PatchColliderGizmo(settings, args, error))
        return Error(error);
      SetColliderGizmos(settings);
    }
    return ilmeee::ColliderGizmoToJson(settings);
  }
  if (name == "list_prop_types" || name == "get_prop" ||
      name == "set_prop_params" || name == "randomize_prop" ||
      name == "save_prop_preset" || name == "apply_prop_preset")
    return HandleMcpPropTool(name, args);
  if (SceneStructureLocked())
    return Error("Stop play mode before editing the scene");
  if (name == "create_script") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad =
            UnknownKey(args, {"name", "header", "source", "attachTo", "overwrite"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    std::string rawName, className;
    if (!Optional(args, "name", rawName) || rawName.empty())
      return Error("name is required");
    if (const std::string err = NormalizeScriptName(rawName, className);
        !err.empty())
      return Error(err);
    std::string headerContent, sourceContent;
    bool overwrite = false;
    if (!Optional(args, "header", headerContent) ||
        !Optional(args, "source", sourceContent) ||
        !Optional(args, "overwrite", overwrite))
      return Error("Invalid argument type");
    const bool hasHeader = args.contains("header");
    const bool hasSource = args.contains("source");
    if (hasHeader != hasSource)
      return Error("Provide both header and source, or omit both to use the "
                   "default template");
    size_t attachIndex = 0;
    const bool hasAttach = args.contains("attachTo");
    if (hasAttach && !Index(args, "attachTo", count, attachIndex))
      return Error("Invalid attachTo object index");
    const std::filesystem::path scriptsDir =
        std::filesystem::path(projectHandler.projectPath) / "assets" / "scripts";
    const std::filesystem::path hppPath = scriptsDir / (className + ".hpp");
    const std::filesystem::path cppPath = scriptsDir / (className + ".cpp");
    std::error_code ec;
    const bool exists = std::filesystem::exists(hppPath, ec) ||
                        std::filesystem::exists(cppPath, ec);
    if (exists && !overwrite)
      return Error("Script " + className +
                   " already exists (pass overwrite: true to replace)");
    std::string ioErr;
    const auto opts =
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath);
    if (hasHeader) {
      if (!WriteScriptFile(hppPath, headerContent, ioErr) ||
          !WriteScriptFile(cppPath, sourceContent, ioErr))
        return Error(ioErr);
      std::string dbErr;
      ilmeee::WriteScriptCompilationDatabase(opts, dbErr);
    } else {
      if (overwrite) {
        std::filesystem::remove(hppPath, ec);
        std::filesystem::remove(cppPath, ec);
      }
      if (!ilmeee::CreateScriptFiles(scriptsDir, className, ioErr))
        return Error(ioErr);
    }
    LoadGameUiForProject();
    nativeScripts.Configure(opts);
    const std::string relSource = "assets/scripts/" + className + ".cpp";
    const auto compiled = nativeScripts.CompileAndLoad(relSource);
    const bool ready = compiled.ok && nativeScripts.Ready(relSource);
    bool attached = false;
    if (hasAttach && ready) {
      auto &mesh = sceneRenderer->meshes3d[attachIndex];
      auto it = std::find_if(mesh.scripts.begin(), mesh.scripts.end(),
                             [&](const auto &b) {
                               return b.source == relSource ||
                                      b.className == className;
                             });
      ilmeee::NativeScriptBinding binding;
      binding.source = relSource;
      binding.className = className;
      binding.enabled = it != mesh.scripts.end() ? it->enabled : true;
      if (it != mesh.scripts.end())
        binding.values = it->values;
      binding.values = nativeScripts.Properties(binding);
      if (it != mesh.scripts.end())
        *it = std::move(binding);
      else
        mesh.scripts.push_back(std::move(binding));
      RecordEditorHistory();
      attached = true;
    }
    json out = scriptInfoJson(relSource);
    out["ok"] = ready;
    if (hasAttach) {
      out["attached"] = attached;
      out["saved"] = false;
    }
    return out;
  }
  if (name == "edit_script") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad = UnknownKey(args, {"name", "header", "source"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    std::string rawName, className;
    if (!Optional(args, "name", rawName) || rawName.empty())
      return Error("name is required");
    if (const std::string err = NormalizeScriptName(rawName, className);
        !err.empty())
      return Error(err);
    std::string headerContent, sourceContent;
    if (!Optional(args, "header", headerContent) ||
        !Optional(args, "source", sourceContent))
      return Error("Invalid argument type");
    const bool hasHeader = args.contains("header");
    const bool hasSource = args.contains("source");
    if (!hasHeader && !hasSource)
      return Error("Provide header and/or source to update");
    const std::filesystem::path scriptsDir =
        std::filesystem::path(projectHandler.projectPath) / "assets" / "scripts";
    const std::filesystem::path hppPath = scriptsDir / (className + ".hpp");
    const std::filesystem::path cppPath = scriptsDir / (className + ".cpp");
    std::error_code ec;
    if (!std::filesystem::exists(cppPath, ec) &&
        !std::filesystem::exists(hppPath, ec))
      return Error("No script named " + className +
                   "; use create_script first");
    std::string ioErr;
    if (hasHeader && !WriteScriptFile(hppPath, headerContent, ioErr))
      return Error(ioErr);
    if (hasSource && !WriteScriptFile(cppPath, sourceContent, ioErr))
      return Error(ioErr);
    LoadGameUiForProject();
    const auto opts =
        ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath);
    nativeScripts.Configure(opts);
    const std::string relSource = "assets/scripts/" + className + ".cpp";
    const auto compiled = nativeScripts.CompileAndLoad(relSource);
    json out = scriptInfoJson(relSource);
    out["ok"] = compiled.ok && nativeScripts.Ready(relSource);
    return out;
  }
  if (name == "create_ui_element") {
    LoadGameUiForProject();
    std::string typeStr, customName;
    if (!Optional(args, "type", typeStr) || typeStr.empty() ||
        !Optional(args, "name", customName))
      return Error("type is required (text, image, button or joystick)");
    if (!hasGameUiCanvas) {
      hasGameUiCanvas = true;
      gameUi.elements.clear();
    }
    ilmeee::UiElement e;
    std::string baseName = "Text";
    if (typeStr == "text") {
      e.kind = ilmeee::UiKind::Text;
      e.text = "New Text";
      e.width = 240.0f;
      e.height = 44.0f;
      baseName = "Text";
    } else if (typeStr == "image") {
      e.kind = ilmeee::UiKind::Image;
      e.width = 160.0f;
      e.height = 160.0f;
      baseName = "Image";
    } else if (typeStr == "button") {
      e.kind = ilmeee::UiKind::Button;
      e.text = "Button";
      e.width = 180.0f;
      e.height = 48.0f;
      baseName = "Button";
    } else if (typeStr == "joystick") {
      e.kind = ilmeee::UiKind::Joystick;
      e.anchor = ilmeee::UiAnchor::BottomLeft;
      e.x = 40.0f;
      e.y = -40.0f;
      e.width = 160.0f;
      e.height = 160.0f;
      baseName = "Joystick";
    } else {
      return Error("type must be text, image, button or joystick");
    }
    const std::string desired = customName.empty() ? baseName : customName;
    auto taken = [&](const std::string &id) {
      for (const auto &item : gameUi.elements)
        if (item.id == id)
          return true;
      return false;
    };
    std::string uniqueId = desired;
    for (int n = 1; taken(uniqueId); ++n)
      uniqueId = desired + " " + std::to_string(n);
    e.id = uniqueId;
    std::string anchorStr;
    float fontSize = e.fontSize;
    if (!Optional(args, "text", e.text) ||
        !Optional(args, "action", e.action) ||
        !Optional(args, "image", e.imagePath) ||
        !Optional(args, "anchor", anchorStr) ||
        !Optional(args, "visible", e.visible) ||
        !Optional(args, "fontSize", fontSize) ||
        !Vec2(args, "position", e.x, e.y) ||
        !Vec2(args, "size", e.width, e.height) ||
        !Color4(args, "color", e.color) ||
        !Color4(args, "background", e.background))
      return Error("Invalid argument type");
    if (!anchorStr.empty() && !ParseUiAnchor(anchorStr, e.anchor))
      return Error("Invalid anchor value");
    if (e.width < 1 || e.height < 1 || fontSize < 1 || fontSize > 512)
      return Error("size must be >= 1 and fontSize 1..512");
    e.fontSize = fontSize;
    if (!e.imagePath.empty() && std::filesystem::path(e.imagePath).is_absolute())
      e.imagePath = ProjectMediaPath(projectHandler.projectPath, e.imagePath);
    gameUi.elements.push_back(e);
    selectedUiElement = static_cast<int>(gameUi.elements.size()) - 1;
    RecordEditorHistory();
    return {{"index", gameUi.elements.size() - 1},
            {"name", e.id},
            {"type", UiTypeName(e.kind)},
            {"anchor", UiAnchorName(e.anchor)},
            {"visible", e.visible},
            {"position", json::array({e.x, e.y})},
            {"size", json::array({e.width, e.height})},
            {"fontSize", e.fontSize},
            {"color", json::array({e.color.x, e.color.y, e.color.z, e.color.w})},
            {"background", json::array({e.background.x, e.background.y, e.background.z, e.background.w})},
            {"text", e.text},
            {"action", e.action},
            {"image", e.imagePath},
            {"saved", false},
            {"note", "Call save_scene to keep the change"}};
  }
  if (name == "delete_ui_element") {
    LoadGameUiForProject();
    bool clearCanvas = false;
    std::string elementName;
    if (!Optional(args, "clearCanvas", clearCanvas) ||
        !Optional(args, "name", elementName))
      return Error("Invalid argument type");
    if (clearCanvas) {
      gameUi.elements.clear();
      hasGameUiCanvas = false;
      selectedUiElement = -1;
      for (auto &mesh : sceneRenderer->meshes3d) {
        mesh.dialog.box = 0;
        mesh.dialog.text = 0;
        mesh.dialog.speaker = 0;
        mesh.dialog.prompt = 0;
        mesh.dialog.choices.fill(0);
      }
      RecordEditorHistory();
      return {{"clearedCanvas", true}, {"saved", false}};
    }
    if (elementName.empty())
      return Error("Provide name or clearCanvas=true");
    auto it = std::find_if(gameUi.elements.begin(), gameUi.elements.end(),
                           [&](const auto &e) { return e.id == elementName; });
    if (it == gameUi.elements.end())
      return Error("No UI element named " + elementName);
    const uint64_t removedId = it->objectId;
    gameUi.elements.erase(it);
    selectedUiElement = -1;
    for (auto &mesh : sceneRenderer->meshes3d) {
      if (mesh.dialog.box == removedId) mesh.dialog.box = 0;
      if (mesh.dialog.text == removedId) mesh.dialog.text = 0;
      if (mesh.dialog.speaker == removedId) mesh.dialog.speaker = 0;
      if (mesh.dialog.prompt == removedId) mesh.dialog.prompt = 0;
      for (uint64_t &cid : mesh.dialog.choices)
        if (cid == removedId) cid = 0;
    }
    RecordEditorHistory();
    return {{"deleted", elementName},
            {"remainingElements", gameUi.elements.size()},
            {"saved", false}};
  }
  if (name == "set_ui_element") {
    LoadGameUiForProject();
    std::string elementName;
    if (!Optional(args, "name", elementName) || elementName.empty())
      return Error("name is required");
    auto it = std::find_if(gameUi.elements.begin(), gameUi.elements.end(),
                           [&](const auto &e) { return e.id == elementName; });
    if (it == gameUi.elements.end())
      return Error("No UI element named " + elementName);
    ilmeee::UiElement e = *it;
    float fontSize = e.fontSize;
    std::string anchorStr;
    if (!Optional(args, "text", e.text) || !Optional(args, "action", e.action) ||
        !Optional(args, "image", e.imagePath) ||
        !Optional(args, "anchor", anchorStr) ||
        !Optional(args, "visible", e.visible) ||
        !Optional(args, "fontSize", fontSize) ||
        !Vec2(args, "position", e.x, e.y) ||
        !Vec2(args, "size", e.width, e.height) ||
        !Color4(args, "color", e.color) ||
        !Color4(args, "background", e.background))
      return Error("Invalid argument type");
    if (!anchorStr.empty()) {
      ilmeee::UiAnchor nextAnchor = e.anchor;
      if (!ParseUiAnchor(anchorStr, nextAnchor))
        return Error("Invalid anchor value");
      if (!args.contains("position"))
        ilmeee::SetUiElementAnchor(gameUi, e, nextAnchor);
      else
        e.anchor = nextAnchor;
    }
    if (e.width < 1 || e.height < 1 || fontSize < 1 || fontSize > 512)
      return Error("size must be >= 1 and fontSize 1..512");
    e.fontSize = fontSize;
    // Relative paths are already project-relative; absolute ones inside the
    // project are made relative so built games find them.
    if (std::filesystem::path(e.imagePath).is_absolute())
      e.imagePath = ProjectMediaPath(projectHandler.projectPath, e.imagePath);
    *it = std::move(e);
    RecordEditorHistory();
    return {{"name", it->id}, {"saved", false},
            {"note", "Call save_scene to keep the change"}};
  }
  if (name == "set_dialog") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    LoadGameUiForProject();
    ilmeee::DialogComponent d = sceneRenderer->meshes3d[i].dialog;
    d.enabled = true;
    std::string trigger = TriggerName(d.trigger);
    float range = d.range, speed = d.charsPerSecond;
    bool createUi = false;
    if (!Optional(args, "enabled", d.enabled) ||
        !Optional(args, "trigger", trigger) || !Optional(args, "range", range) ||
        !Optional(args, "lines", d.lines) || !Optional(args, "file", d.file) ||
        !Optional(args, "typingSpeed", speed) ||
        !Optional(args, "repeatable", d.repeatable) ||
        !Optional(args, "freezePlayer", d.freezePlayer) ||
        !Optional(args, "createUi", createUi))
      return Error("Invalid argument type");
    if (!d.enabled) {
      sceneRenderer->meshes3d[i].dialog = {};
      RecordEditorHistory();
      return dialogJson(i);
    }
    if (trigger == "interact")
      d.trigger = ilmeee::DialogTrigger::Interact;
    else if (trigger == "on_start")
      d.trigger = ilmeee::DialogTrigger::OnStart;
    else if (trigger == "script_only")
      d.trigger = ilmeee::DialogTrigger::ScriptOnly;
    else
      return Error("trigger must be interact, on_start or script_only");
    if (range < 0 || speed < 0 || range > 100000 || speed > 100000)
      return Error("range and typingSpeed must be >= 0");
    d.range = range;
    d.charsPerSecond = speed;
    if (std::filesystem::path(d.file).is_absolute())
      d.file = ProjectMediaPath(projectHandler.projectPath, d.file);
    for (auto [key, link] :
         {std::pair<const char *, uint64_t *>{"box", &d.box},
          {"text", &d.text}, {"speaker", &d.speaker}, {"prompt", &d.prompt}}) {
      std::string element;
      if (!Optional(args, key, element))
        return Error(std::string(key) + " must be a UI element name");
      if (!args.contains(key))
        continue;
      if (element.empty()) {
        *link = 0;
        continue;
      }
      auto it = std::find_if(gameUi.elements.begin(), gameUi.elements.end(),
                             [&](const auto &e) { return e.id == element; });
      if (it == gameUi.elements.end())
        return Error("No UI element named " + element);
      *link = it->objectId;
    }
    if (auto cit = args.find("choices"); cit != args.end()) {
      if (!cit->is_array() || cit->size() > ilmeee::kMaxDialogChoices)
        return Error("choices must be an array of up to 4 UI element names");
      d.choices.fill(0);
      for (size_t k = 0; k < cit->size(); ++k) {
        if (!(*cit)[k].is_string())
          return Error("choices entries must be UI element names");
        const std::string element = (*cit)[k].get<std::string>();
        if (element.empty())
          continue;
        auto it = std::find_if(gameUi.elements.begin(), gameUi.elements.end(),
                               [&](const auto &e) { return e.id == element; });
        if (it == gameUi.elements.end())
          return Error("No UI element named " + element);
        d.choices[k] = it->objectId;
      }
    }
    if (createUi)
      CreateDialogUi(d);
    sceneRenderer->meshes3d[i].dialog = d;
    RecordEditorHistory();
    return dialogJson(i);
  }
  if (name == "create_object") {
    if (!args.contains("kind") || !args["kind"].is_string())
      return Error("kind is required");
    const std::string kind = args["kind"].get<std::string>();
    std::string rawPath, customName;
    if (!Optional(args, "path", rawPath) || !Optional(args, "name", customName))
      return Error("Invalid argument type");
    glm::vec3 position(0.0f), rotation(0.0f), scale(1.0f);
    if (!Vec3(args, "position", position) ||
        !Vec3(args, "rotation", rotation) || !Vec3(args, "scale", scale))
      return Error("Invalid transform vector");
    if (scale.x <= 0 || scale.y <= 0 || scale.z <= 0)
      return Error("Scale values must be positive");
    int parent = -1;
    if (args.contains("parent")) {
      size_t p;
      if (!Index(args, "parent", count, p) ||
          p > static_cast<size_t>(std::numeric_limits<int>::max()))
        return Error("Invalid parent index");
      parent = static_cast<int>(p);
    }
    auto ensureUniqueName = [&](std::string desired) {
      if (desired.empty())
        return;
      auto taken = [&](const std::string &s, size_t skip) {
        for (size_t k = 0; k < sceneRenderer->GetMesh3DCount(); ++k)
          if (k != skip && sceneRenderer->GetMesh3DName(k) == s)
            return true;
        return false;
      };
      const size_t idx = sceneRenderer->GetMesh3DCount() - 1;
      std::string unique = desired;
      for (int n = 1; taken(unique, idx); ++n)
        unique = desired + " " + std::to_string(n);
      sceneRenderer->meshes3d[idx].displayName = unique;
      std::snprintf(objectName, sizeof(objectName), "%s", unique.c_str());
    };

    if (kind == "model") {
      if (rawPath.empty())
        return Error("path (.pmx/.fbx/.obj/.gltf/.glb/.vrm) is required when kind is \"model\"");
      std::filesystem::path resolved(rawPath);
      if (resolved.is_relative() && !projectHandler.projectPath.empty())
        resolved = std::filesystem::path(projectHandler.projectPath) / resolved;
      std::error_code ec;
      if (!std::filesystem::is_regular_file(resolved, ec))
        return Error("Model file not found: " + rawPath);
      if (!ilmeee::IsModelPath(resolved.string()))
        return Error("Model path must be .pmx, .fbx, .obj, .gltf, .glb or .vrm");
      const bool ok = sceneRenderer->LoadModelFile(resolved.string());
      if (!ok || sceneRenderer->GetMesh3DCount() <= count)
        return Error("Failed to load model: " + rawPath);
      const size_t createdIdx = sceneRenderer->GetMesh3DCount() - 1;
      // Models are auto-fitted to ~1.5 units. normalize=false keeps the
      // file's real size by folding the inverse fit scale into `scale` (the
      // fit is recomputed on every load, the scale is what gets saved).
      bool normalize = true;
      if (!Optional(args, "normalize", normalize))
        return Error("normalize must be a boolean");
      float fitScale = 1.0f;
      {
        const glm::mat4 &fit = sceneRenderer->meshes3d[createdIdx].autoFit;
        fitScale = glm::length(glm::vec3(fit[0]));
      }
      if (!normalize && std::isfinite(fitScale) && fitScale > 1e-8f)
        scale /= fitScale;
      sceneRenderer->SetMesh3DTransform(createdIdx, position, rotation, scale);
      if (parent >= 0)
        sceneRenderer->SetMesh3DParent(createdIdx, parent, false);
      sceneRenderer->SetMesh3DDebugSource(createdIdx, __FILE__, __LINE__);
      if (!customName.empty())
        ensureUniqueName(customName);
      else
        ensureUniqueName(sceneRenderer->GetMesh3DName(createdIdx));
      selectedUiElement = -1;
      RecordEditorHistory();
      json out = object(createdIdx);
      out["normalized"] = normalize;
      out["autoFitScale"] = fitScale;
      return out;
    }

    int kindIndex = -1;
    if (kind == "cube")
      kindIndex = 0;
    else if (kind == "sphere")
      kindIndex = 1;
    else if (kind == "plane")
      kindIndex = 2;
    else if (kind == "light")
      kindIndex = 3;
    else if (kind == "camera")
      kindIndex = 4;
    else if (kind == "audio_source")
      kindIndex = 5;
    else if (kind == "screen")
      kindIndex = 6;
    else if (kind == "text_3d")
      kindIndex = 7;
    else if (kind == "sprite")
      kindIndex = 8;
    else if (kind == "particles")
      kindIndex = 9;
    if (kindIndex < 0)
      return Error("Unsupported object kind");
    if (!rawPath.empty()) {
      if (kind == "audio_source" && !ilmeee::IsAudioClipPath(rawPath))
        return Error("path for audio_source must be a supported audio file or http(s):// stream URL");
      if (kind == "screen" && !ilmeee::IsVideoClipPath(rawPath))
        return Error("path for screen must be a supported video file or http(s):// stream URL");
    }
    std::string spriteImage;
    if (kind == "sprite" && !rawPath.empty()) {
      std::filesystem::path resolved(rawPath);
      if (resolved.is_relative() && !projectHandler.projectPath.empty())
        resolved = std::filesystem::path(projectHandler.projectPath) / resolved;
      std::error_code ec;
      if (!std::filesystem::is_regular_file(resolved, ec))
        return Error("Image file not found: " + rawPath);
      spriteImage = resolved.string();
    }
    const int created = SpawnSceneObject(kindIndex, parent, position);
    if (created < 0)
      return Error("Could not create object");
    const size_t createdIdx = static_cast<size_t>(created);
    if (args.contains("rotation") || args.contains("scale")) {
      const glm::vec3 pos = sceneRenderer->GetMesh3DPosition(createdIdx);
      const glm::vec3 rot = args.contains("rotation")
                                ? rotation
                                : sceneRenderer->GetMesh3DRotation(createdIdx);
      sceneRenderer->SetMesh3DTransform(createdIdx, pos, rot, scale);
    }
    if (!customName.empty())
      ensureUniqueName(customName);
    if (!spriteImage.empty() &&
        !sceneRenderer->BindMesh3DSubmeshTexture(createdIdx, 0, spriteImage)) {
      DeleteSceneObject(createdIdx);
      return Error("Failed to load image: " + rawPath);
    }
    if (!rawPath.empty()) {
      const std::string clip =
          ilmeee::IsMediaUrl(rawPath)
              ? rawPath
              : ProjectMediaPath(projectHandler.projectPath, rawPath);
      if (kind == "audio_source") {
        sceneRenderer->meshes3d[createdIdx].audio.enabled = true;
        sceneRenderer->meshes3d[createdIdx].audio.clip = clip;
      } else if (kind == "screen") {
        sceneRenderer->meshes3d[createdIdx].video.enabled = true;
        sceneRenderer->meshes3d[createdIdx].video.clip = clip;
      } else if (kind == "particles") {
        if (!ilmeee::ApplyParticlePreset(
                sceneRenderer->meshes3d[createdIdx].particle, rawPath)) {
          DeleteSceneObject(createdIdx);
          return Error("particle preset must be dust, smoke, mist or ash");
        }
        sceneRenderer->meshes3d[createdIdx].particleRuntime.Reset(
            sceneRenderer->meshes3d[createdIdx].objectId);
      }
    }
    if (args.contains("rotation") || args.contains("scale") ||
        !customName.empty() || !rawPath.empty())
      RecordEditorHistory();
    return object(createdIdx);
  }
  if (name == "generate_character") {
    if (const std::string bad = UnknownKey(
            args, {"name", "template", "preset", "body", "face", "parts", "colors", "details", "faceStyle",
                   "position", "rotation", "scale", "parent", "autoIdleAnimation",
                   "enableSpringBones"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    CharacterCreatorPanel::SpawnOptions options;
    std::string customName = "Character";
    if (!Optional(args, "name", customName) ||
        !Optional(args, "autoIdleAnimation", options.idleAnimation) ||
        !Optional(args, "enableSpringBones", options.springBones))
      return Error("Invalid argument type");
    if (customName.find_first_not_of(" \t\r\n") == std::string::npos || customName.size() > 63)
      return Error("name must be 1..63 characters");
    if (!Vec3(args, "position", options.feet) || !Vec3(args, "rotation", options.rotation) ||
        !Vec3(args, "scale", options.scale))
      return Error("Invalid transform vector");
    if (options.scale.x <= 0 || options.scale.y <= 0 || options.scale.z <= 0)
      return Error("Scale values must be positive");
    if (args.contains("parent")) {
      size_t p;
      if (!Index(args, "parent", count, p) ||
          p > static_cast<size_t>(std::numeric_limits<int>::max()))
        return Error("Invalid parent index");
      options.parentIndex = static_cast<int>(p);
    }
    std::string error, warning;
    ilmeee::chargen::CharacterCatalog catalog;
    if (!LoadCharacterTemplates(catalog, error))
      return Error(error);
    ilmeee::chargen::CharacterRecipe recipe; // default template / heroine_school
    recipe.name = customName;
    json look = CharacterLook(args);
    if (!look.contains("template"))
      look["template"] = catalog.DefaultTemplate()->id;
    if (!look.contains("preset") && look["template"].is_string()) {
      const auto *tpl = catalog.FindTemplate(look["template"].get<std::string>());
      if (tpl && !tpl->presets.empty())
        look["preset"] =
            tpl->FindPreset(recipe.presetId) ? recipe.presetId : tpl->presets.front().id;
    }
    ilmeee::chargen::BakeResult baked;
    if (!ilmeee::chargen::ApplyCharacterRecipePatch(recipe, look, &catalog, error))
      return Error(error + " (see list_character_catalog)");
    if (!ApplyStyleArgument(args, recipe, catalog, error))
      return Error(error);
    const int created = CharacterCreatorPanel::Spawn(*this, recipe, catalog, options, baked,
                                                     warning, error);
    if (created < 0)
      return Error(error);
    RecordEditorHistory();
    json out = characterJson(static_cast<size_t>(created), baked.recipePath, recipe);
    if (!warning.empty())
      out["warning"] = warning;
    out["saved"] = false;
    out["note"] = "Inspect with spectate_world, refine with edit_character; call save_scene to keep it";
    return out;
  }
  if (name == "generate_environment") {
    if (const std::string bad = UnknownKey(
            args, {"name", "preset", "kind", "seed", "width", "length",
                   "height", "wallThickness", "hillHeight", "pathWidth",
                   "terrainResolution", "ceiling", "beams", "baseboards",
                   "pillars", "lightCount", "propDensity", "wear", "materials",
                   "openings", "props", "position", "rotation", "scale",
                   "parent", "autoCollider", "spawnLights", "spawnParticles",
                   "applyAtmosphere"});
        !bad.empty())
      return Error("Unknown argument: " + bad);

    EnvironmentCreatorPanel::SpawnOptions options;
    if (!Optional(args, "autoCollider", options.autoCollider) ||
        !Optional(args, "spawnLights", options.spawnLights) ||
        !Optional(args, "spawnParticles", options.spawnParticles) ||
        !Optional(args, "applyAtmosphere", options.applyAtmosphere))
      return Error("Invalid boolean option");
    if (!Vec3(args, "position", options.position) ||
        !Vec3(args, "rotation", options.rotation) ||
        !Vec3(args, "scale", options.scale))
      return Error("Invalid transform vector");
    if (options.scale.x <= 0 || options.scale.y <= 0 || options.scale.z <= 0)
      return Error("Scale values must be positive");
    if (args.contains("parent")) {
      size_t p;
      if (!Index(args, "parent", count, p) ||
          p > static_cast<size_t>(std::numeric_limits<int>::max()))
        return Error("Invalid parent index");
      options.parentIndex = static_cast<int>(p);
    }

    ilmeee::envgen::EnvironmentRecipe recipe;
    std::string error;
    if (!ilmeee::envgen::ApplyEnvironmentRecipePatch(recipe, args, error))
      return Error(error + " (see list_environment_catalog)");
    if (recipe.name.find_first_not_of(" \t\r\n") == std::string::npos ||
        recipe.name.size() > 63)
      return Error("name must be 1..63 characters");

    ilmeee::envgen::BakeResult baked;
    EnvironmentCreatorPanel::SpawnOutput spawnOut;
    if (!EnvironmentCreatorPanel::Spawn(*this, recipe, options, baked, spawnOut,
                                        error))
      return Error(error);
    RecordEditorHistory();

    json anchorsObj = json::object();
    for (const auto &[k, v] : spawnOut.worldAnchors)
      anchorsObj[k] = json::array({v.x, v.y, v.z});

    json out = object(static_cast<size_t>(spawnOut.rootIndex));
    out["recipePath"] =
        ProjectMediaPath(projectHandler.projectPath, baked.recipePath);
    out["kind"] = recipe.kind;
    out["preset"] = recipe.presetId;
    out["triangleCount"] = baked.triangleCount;
    out["materialCount"] = baked.materialCount;
    out["lightIndices"] = spawnOut.lightIndices;
    out["particleIndices"] = spawnOut.particleIndices;
    out["atmosphereApplied"] = spawnOut.atmosphereApplied;
    out["playerSpawn"] = json::array({spawnOut.worldPlayerSpawn.x,
                                      spawnOut.worldPlayerSpawn.y,
                                      spawnOut.worldPlayerSpawn.z});
    out["anchors"] = std::move(anchorsObj);
    out["saved"] = false;
    out["note"] =
        "Inspect with spectate_world, refine with edit_environment; call save_scene to keep it";
    return out;
  }
  if (name == "edit_environment") {
    if (const std::string bad = UnknownKey(
            args, {"index", "preset", "kind", "propType", "seed", "width",
                   "length", "height", "wallThickness", "hillHeight",
                   "pathWidth", "terrainResolution", "ceiling", "beams",
                   "baseboards", "pillars", "lightCount", "propDensity", "wear",
                   "materials", "openings", "props", "applyAtmosphere",
                   "version", "prop"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    bool applyAtmo = false;
    if (!Optional(args, "applyAtmosphere", applyAtmo))
      return Error("applyAtmosphere must be a boolean");
    const std::string recipePath =
        ilmeee::envgen::FindEnvironmentRecipeForAsset(
            sceneRenderer->GetMesh3DPath(i));
    if (recipePath.empty())
      return Error(
          "This object is not a generated environment or prop (no .ilmeeeenv.json next to its model)");
    if (CollabLockedByOther(i))
      return Error("This object is being edited by someone else in the room");
    ilmeee::envgen::EnvironmentRecipe recipe;
    std::string error;
    if (!ilmeee::envgen::LoadEnvironmentRecipe(recipePath, recipe, error))
      return Error(error);
    if (!ilmeee::envgen::ApplyEnvironmentRecipePatch(recipe, args, error))
      return Error(error + " (see list_environment_catalog)");
    ilmeee::envgen::BakeResult baked;
    if (!EnvironmentCreatorPanel::Rebake(*this, i, recipe, baked, error))
      return Error(error);
    if (applyAtmo && baked.atmosphere.valid)
      EnvironmentCreatorPanel::ApplyAtmosphere(*this, baked.atmosphere);
    RecordEditorHistory();
    json out = object(i);
    out["recipePath"] =
        ProjectMediaPath(projectHandler.projectPath, baked.recipePath);
    out["kind"] = recipe.kind;
    out["triangleCount"] = baked.triangleCount;
    out["materialCount"] = baked.materialCount;
    out["atmosphereApplied"] = applyAtmo && baked.atmosphere.valid;
    return out;
  }
  if (name == "generate_prop") {
    if (const std::string bad = UnknownKey(
            args, {"type", "preset", "name", "seed", "wear", "material", "color",
                   "params", "locks", "parts", "decals", "textureSize",
                   "position", "rotation", "scale", "parent", "autoCollider"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    std::string propType, presetId;
    if (!Optional(args, "type", propType) || !Optional(args, "preset", presetId))
      return Error("type and preset must be strings");
    ilmeee::envgen::PropPreset preset;
    if (!presetId.empty()) {
      if (!ilmeee::envgen::FindPropPreset(projectHandler.projectPath, presetId, preset))
        return Error("Unknown prop preset '" + presetId + "' (see list_prop_types)");
      if (!propType.empty() && propType != preset.type)
        return Error("Preset '" + presetId + "' is a " + preset.type + ", not a " + propType);
      propType = preset.type;
    }
    const auto *propInfo = ilmeee::envgen::FindPropType(propType);
    if (propType.empty())
      return Error("type or preset is required");
    if (!propInfo)
      return Error("Unknown prop type '" + propType + "' (see list_prop_types)");
    std::string customName = presetId.empty() ? propType : presetId;
    std::string matType, colorHex;
    EnvironmentCreatorPanel::SpawnOptions options;
    options.spawnLights = false;
    options.spawnParticles = false;
    options.applyAtmosphere = false;
    if (!Optional(args, "name", customName) ||
        !Optional(args, "material", matType) ||
        !Optional(args, "color", colorHex) ||
        !Optional(args, "autoCollider", options.autoCollider))
      return Error("Invalid argument type");
    if (customName.find_first_not_of(" \t\r\n") == std::string::npos ||
        customName.size() > 63)
      return Error("name must be 1..63 characters");
    if (!Vec3(args, "position", options.position) ||
        !Vec3(args, "rotation", options.rotation) ||
        !Vec3(args, "scale", options.scale))
      return Error("Invalid transform vector");
    if (options.scale.x <= 0 || options.scale.y <= 0 || options.scale.z <= 0)
      return Error("Scale values must be positive");
    if (args.contains("parent")) {
      size_t p;
      if (!Index(args, "parent", count, p) ||
          p > static_cast<size_t>(std::numeric_limits<int>::max()))
        return Error("Invalid parent index");
      options.parentIndex = static_cast<int>(p);
    }

    ilmeee::envgen::EnvironmentRecipe recipe;
    std::string error;
    recipe.kind = "prop";
    recipe.propType = propType;
    if (!presetId.empty())
      ilmeee::envgen::ApplyPropPreset(preset, recipe.propType, recipe.prop,
                                      recipe.seed, recipe.wear);
    json patch = {{"name", customName}};
    if (args.contains("seed"))
      patch["seed"] = args["seed"];
    if (args.contains("wear"))
      patch["wear"] = args["wear"];
    json prop = json::object();
    for (const char *key : {"params", "locks", "parts", "decals", "textureSize"})
      if (args.contains(key))
        prop[key] = args[key];
    if (args.contains("params") && !args["params"].is_object())
      return Error("params must be an object of parameter name -> value");
    // Shorthands for the two parameters nearly every type has.
    const auto shorthand = [&](const char *arg, const std::string &value) {
      if (value.empty())
        return std::string();
      for (const auto &p : propInfo->params)
        if (p.key == arg) {
          prop["params"][arg] = value;
          return std::string();
        }
      return "A " + propType + " has no '" + arg + "' parameter (see list_prop_types)";
    };
    if (const std::string bad = shorthand("material", matType); !bad.empty())
      return Error(bad);
    if (const std::string bad = shorthand("color", colorHex); !bad.empty())
      return Error(bad);
    if (!prop.empty())
      patch["prop"] = std::move(prop);
    if (!ilmeee::envgen::ApplyEnvironmentRecipePatch(recipe, patch, error))
      return Error(error + " (see list_environment_catalog)");

    ilmeee::envgen::BakeResult baked;
    EnvironmentCreatorPanel::SpawnOutput spawnOut;
    if (!EnvironmentCreatorPanel::Spawn(*this, recipe, options, baked, spawnOut,
                                        error))
      return Error(error);
    RecordEditorHistory();
    json out = object(static_cast<size_t>(spawnOut.rootIndex));
    out["recipePath"] =
        ProjectMediaPath(projectHandler.projectPath, baked.recipePath);
    out["propType"] = propType;
    out["seed"] = recipe.seed;
    out["params"] = ilmeee::envgen::ResolvePropParams(propType, recipe.prop, recipe.seed);
    out["partNames"] = ilmeee::envgen::PropPartNames(propType, recipe.prop, recipe.seed);
    out["triangleCount"] = baked.triangleCount;
    out["saved"] = false;
    out["note"] = "Change it with set_prop_params, randomize_prop or apply_prop_preset; call save_scene to keep it";
    return out;
  }
  if (name == "edit_character") {
    if (const std::string bad = UnknownKey(args, {"index", "preset", "body", "face", "parts",
                                                  "colors", "details", "faceStyle", "refreshSpringBones"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    bool refreshSprings = false;
    if (!Optional(args, "refreshSpringBones", refreshSprings))
      return Error("refreshSpringBones must be a boolean");
    const json look = CharacterLook(args);
    if (look.empty() && !refreshSprings && !args.contains("faceStyle"))
      return Error("Provide preset, body, face, parts, colors, details, faceStyle or refreshSpringBones");
    const std::string recipePath =
        ilmeee::chargen::FindCharacterRecipeForAsset(sceneRenderer->GetMesh3DPath(i));
    if (recipePath.empty())
      return Error("This object is not a generated character (no .ilmeeechar.json next to its model)");
    if (CollabLockedByOther(i))
      return Error("This object is being edited by someone else in the room");
    ilmeee::chargen::CharacterRecipe recipe;
    ilmeee::chargen::CharacterCatalog catalog;
    std::string error;
    if (!ilmeee::chargen::LoadCharacterRecipe(recipePath, recipe, error) ||
        !LoadCharacterTemplates(catalog, error))
      return Error(error);
    if (!ilmeee::chargen::ApplyCharacterRecipePatch(recipe, look, &catalog, error))
      return Error(error + " (see list_character_catalog)");
    if (!ApplyStyleArgument(args, recipe, catalog, error))
      return Error(error);
    ilmeee::chargen::BakeResult baked;
    if (!CharacterCreatorPanel::Rebake(*this, i, recipe, catalog, baked, error))
      return Error(error);
    std::string warning;
    if (refreshSprings) {
      auto &mesh = sceneRenderer->meshes3d[i];
      auto spring = ilmeee::AutoSetupSpringBones(mesh.skeleton);
      if (spring.chains.empty()) {
        warning = "Spring bones were kept: auto setup found no hair/skirt bones";
      } else {
        mesh.springBones = std::move(spring);
        mesh.springRuntime.Reset();
      }
    }
    RecordEditorHistory();
    json out = characterJson(i, baked.recipePath, recipe);
    if (!warning.empty())
      out["warning"] = warning;
    return out;
  }
  if (name == "sculpt_character" || name == "paint_character") {
    // Same workflow; painting draws on the surface instead of moving it.
    const bool painting = name == "paint_character";
    if (const std::string bad =
            UnknownKey(args, {"index", "strokes", "remove", "clear", "views", "closeup", "overlay",
                              "hideHair", "matchReference"});
        !bad.empty() || (painting && args.contains("matchReference")))
      return Error("Unknown argument: " + (bad.empty() ? "matchReference" : bad));
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    const std::string modelPath = sceneRenderer->GetMesh3DPath(i);
    const std::string recipePath = ilmeee::chargen::FindCharacterRecipeForAsset(modelPath);
    if (recipePath.empty())
      return Error("This object is not a generated character (no .ilmeeechar.json next to its model)");
    bool clear = false, overlay = !painting, hideHair = false;
    float match = -1.0f; // keep
    if (args.contains("matchReference") &&
        (!Optional(args, "matchReference", match) || !(match >= 0.0f && match <= 1.0f)))
      return Error("matchReference must be a number from 0 to 1");
    if (!Optional(args, "clear", clear) || !Optional(args, "overlay", overlay) ||
        !Optional(args, "hideHair", hideHair))
      return Error("clear, overlay and hideHair must be booleans");
    for (const char *key : {"strokes", "remove", "views"})
      if (args.contains(key) && !args[key].is_array())
        return Error(std::string(key) + " must be an array");
    using namespace ilmeee::chargen;
    try {
      CharacterRecipe recipe;
      CharacterCatalog catalog;
      Landmarks landmarks;
      SculptReport report;
      CharacterViewer before;
      std::string error;
      if (!LoadCharacterRecipe(recipePath, recipe, error) || !LoadCharacterTemplates(catalog, error) ||
          !CharacterLandmarks(recipe, catalog, landmarks, error, &report) ||
          !before.Load(modelPath, 0.0f, error))
        return Error(error);

      const auto spot = [&](const json &j, const char *what) {
        glm::vec3 at(0.0f);
        if (j.contains("anchor")) {
          const auto it = j["anchor"].is_string() ? landmarks.find(j["anchor"].get<std::string>())
                                                  : landmarks.end();
          if (it == landmarks.end())
            throw std::runtime_error(std::string(what) + ": unknown anchor");
          at = it->second;
        } else if (!j.contains("position") || !Vec3(j, "position", at)) {
          throw std::runtime_error(std::string(what) + " needs anchor or position [x, y, z]");
        }
        return at;
      };
      CharacterViewer::Closeup closeup;
      const CharacterViewer::Closeup *camera = nullptr;
      if (args.contains("closeup")) {
        const json &c = args["closeup"];
        if (!c.is_object() || !Optional(c, "size", closeup.size) || !Optional(c, "yaw", closeup.yaw) ||
            !Optional(c, "pitch", closeup.pitch) || !(closeup.size >= 0.02f && closeup.size <= 3.0f) ||
            !std::isfinite(closeup.yaw) || !(std::abs(closeup.pitch) <= 89.0f))
          return Error("Invalid closeup (size 0.02..3, pitch -89..89)");
        closeup.center = spot(c, "closeup");
        camera = &closeup;
      }
      const auto checkView = [&](const json &v) {
        const auto &known = CharacterViewer::Views();
        if (!v.is_string() || std::find(known.begin(), known.end(), v.get<std::string>()) == known.end())
          throw std::runtime_error("unknown view " + v.dump());
        if (v == "closeup" && !camera)
          throw std::runtime_error("view closeup needs the closeup argument");
        return v.get<std::string>();
      };
      std::vector<std::string> views;
      if (args.contains("views"))
        for (const json &v : args["views"])
          views.push_back(checkView(v));
      if (views.empty())
        views = camera ? std::vector<std::string>{"closeup"}
                       : std::vector<std::string>{"face", "face_side"};
      if (views.size() > 4)
        return Error("At most 4 views");

      // Strokes to drop, by their current number.
      std::vector<bool> drop(painting ? recipe.paint.size() : recipe.sculpt.size(), clear);
      if (args.contains("remove"))
        for (const json &v : args["remove"]) {
          if (!v.is_number_integer() || v.get<int64_t>() < 0 ||
              v.get<int64_t>() >= (int64_t)drop.size())
            return Error("remove: there is no stroke " + v.dump());
          drop[(size_t)v.get<int64_t>()] = true;
        }
      const bool dropped = std::find(drop.begin(), drop.end(), true) != drop.end();
      std::vector<SculptStroke> strokes;
      std::vector<PaintStroke> paint;
      for (size_t k = 0; k < drop.size(); ++k)
        if (!drop[k] && painting)
          paint.push_back(recipe.paint[k]);
        else if (!drop[k])
          strokes.push_back(recipe.sculpt[k]);
      const size_t firstNew = painting ? paint.size() : strokes.size();
      const auto place = [&](const SculptStroke &s, const json &at) {
        glm::vec3 center(0.0f);
        if (at.is_array()) // checked by StrokeFromJson
          return glm::vec3(at[0].get<float>(), at[1].get<float>(), at[2].get<float>());
        float x = -1.0f, y = -1.0f;
        if (!at.is_object() || !at.contains("view") || !Optional(at, "x", x) ||
            !Optional(at, "y", y) || !(x >= 0 && x <= 1 && y >= 0 && y <= 1))
          throw std::runtime_error("pick needs view, x and y (0..1)");
        std::vector<std::string> materials;
        for (const std::string &id : SculptSurfaces())
          if (StrokeTouchesSurface(s, id))
            materials.push_back(SurfaceMaterial(id));
        if (!before.Pick(checkView(at["view"]), camera, x, y, materials, center))
          throw std::runtime_error("pick " + at.dump() + " does not hit the character (or not "
                                   "the surfaces of this stroke)");
        return center;
      };
      if (args.contains("strokes"))
        for (const json &j : args["strokes"]) {
          if (painting)
            paint.push_back(PaintFromJson(j, &landmarks, place));
          else
            strokes.push_back(StrokeFromJson(j, &landmarks, place));
        }
      const size_t total = painting ? paint.size() : strokes.size(),
                   most = painting ? kMaxPaintStrokes : kMaxSculptStrokes;
      const bool changed = dropped || total > firstNew || match >= 0.0f;
      if (total > most)
        return Error("A character can have at most " + std::to_string(most) + " strokes");
      const std::string referenceDir = ReferenceDirForAsset(modelPath);
      const CharacterReference reference = LoadCharacterReference(referenceDir);
      if (match > 0.0f && !reference.face.Valid())
        return Error("matchReference needs a 3D model with a recognizable face or a faceStyle as reference" +
                     (reference.faceNote.empty() ? std::string(" (set_character_reference with model or faceStyle)")
                                                 : ": " + reference.faceNote));

      BakeResult baked;
      CharacterViewer after;
      if (changed) {
        if (CollabLockedByOther(i))
          return Error("This object is being edited by someone else in the room");
        if (painting)
          recipe.paint = paint;
        else
          recipe.sculpt = strokes;
        if (match >= 0.0f && !FitFaceToReference(recipe, catalog, reference.face, match, error))
          return Error(error);
        if (!CharacterCreatorPanel::Rebake(*this, i, recipe, catalog, baked, error) ||
            !after.Load(modelPath, 0.0f, error))
          return Error(error);
        RecordEditorHistory();
        report = baked.sculpt;
      }

      json out = {{"index", i}, {"changed", changed}};
      json list = json::array();
      // Just looking: about every stroke; else about the new ones.
      std::vector<std::string> warnings;
      if (!painting)
        warnings = SculptWarnings(recipe, report, changed ? firstNew : 0);
      for (size_t k = 0; k < paint.size(); ++k) {
        json j = PaintToJson(paint[k]);
        j["number"] = k;
        list.push_back(std::move(j));
        if (k >= firstNew && k < baked.painted.size() && baked.painted[k] == 0)
          warnings.push_back("stroke " + std::to_string(k) + " colored nothing: check its surface and width");
      }
      for (size_t k = 0; k < strokes.size(); ++k) {
        json j = StrokeToJson(strokes[k]);
        j["number"] = k;
        if (k < report.touched.size())
          j["points"] = report.touched[k];
        list.push_back(std::move(j));
      }
      out["strokes"] = std::move(list);
      if (!painting)
        out["matchedToReference"] = !recipe.faceFit.Empty();
      if (!painting && !reference.views.empty()) {
        const CharacterViewer &now = changed ? after : before;
        if (const std::string note = FaceShapeProblem(reference, now); !note.empty()) {
          out["faceShapeNote"] = note;
        } else {
          out["faceShape"] = CompareFaceShapes(reference.face, now.Face());
          if (changed && before.Face().Valid()) {
            const glm::vec2 was = FaceShapeError(reference.face, before.Face()),
                            is = FaceShapeError(reference.face, now.Face());
            out["faceShape"]["meanDifferenceBefore"] = {{"front", std::round(was.x * 10.0f) / 10.0},
                                                        {"profile", std::round(was.y * 10.0f) / 10.0}};
            if (reference.face.HasEyes() && before.Face().HasEyes())
              out["faceShape"]["meanDifferenceBefore"]["eyesAndMouth"] =
                  std::round(FaceDetailError(reference.face, before.Face()) * 10.0f) / 10.0;
            if (is.x > was.x + 0.1f || is.y > was.y + 0.1f)
              warnings.push_back(std::string("this call moved the ") +
                                 (is.x > was.x + 0.1f ? "front outline" : "profile") +
                                 " of the face away from the reference (see faceShape)");
          }
        }
      }
      if (!warnings.empty())
        out["warnings"] = std::move(warnings);
      json marks = json::object();
      const auto rounded = [](const glm::vec3 &v) -> json {
        return {std::round(v.x * 1e4) / 1e4, std::round(v.y * 1e4) / 1e4, std::round(v.z * 1e4) / 1e4};
      };
      json shift = json::object();
      for (const auto &[id, at] : changed ? baked.landmarks : landmarks) {
        marks[id] = rounded(at);
        if (const glm::vec3 d = at - landmarks[id]; glm::length(d) > 1e-4f)
          shift[id] = rounded(d);
      }
      out["landmarks"] = std::move(marks);
      if (changed) {
        out["landmarkShift"] = std::move(shift);
        out["vertexCount"] = baked.vertexCount;
      }
      json shown = json::array(), images = json::array();
      for (const std::string &view : views) {
        std::vector<std::pair<std::string, std::vector<unsigned char>>> cells;
        if (auto reference = ReferenceCell(referenceDir, view); !reference.empty())
          cells.push_back({"REFERENCE", std::move(reference)});
        cells.push_back({changed ? "BEFORE" : "CURRENT", before.Render(view, camera, hideHair)});
        if (changed)
          cells.push_back({"AFTER", after.Render(view, camera, hideHair)});
        if (overlay)
          if (auto lines = (changed ? after : before).RenderOverlay(referenceDir, view, camera); !lines.empty())
            cells.push_back({"OVERLAY", std::move(lines)});
        images.push_back({{"data", Base64Bytes(JoinPictures(view, cells).png)},
                          {"mimeType", "image/png"}});
        shown.push_back(view);
      }
      out["pictures"] = std::move(shown);
      out["_mcpImages"] = std::move(images);
      return out;
    } catch (const std::exception &e) {
      return Error(e.what());
    }
  }
  if (name == "set_surface_texture") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    const uint32_t subCount = sceneRenderer->GetMesh3DSubmeshCount(i);
    if (subCount == 0)
      return Error("This object has no textureable surfaces");
    size_t surface;
    if (!Index(args, "surface", subCount, surface))
      return Error("Invalid surface index");
    std::string texPath;
    if (!Optional(args, "texture", texPath) || !args.contains("texture"))
      return Error("texture is required");
    if (texPath.empty()) {
      sceneRenderer->ClearMesh3DSubmeshTexture(i, (uint32_t)surface);
      RecordEditorHistory();
      return object(i);
    }
    std::filesystem::path resolved(texPath);
    if (resolved.is_relative() && !projectHandler.projectPath.empty())
      resolved = std::filesystem::path(projectHandler.projectPath) / resolved;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(resolved, ec))
      return Error("Texture file not found: " + texPath);
    if (!sceneRenderer->BindMesh3DSubmeshTexture(i, (uint32_t)surface,
                                                 resolved.string()))
      return Error("Failed to bind texture: " + texPath);
    RecordEditorHistory();
    return object(i);
  }
  if (name == "set_transform") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    if (!args.contains("position") && !args.contains("rotation") &&
        !args.contains("scale"))
      return Error("Provide position, rotation, or scale");
    glm::vec3 position = sceneRenderer->GetMesh3DPosition(i);
    glm::vec3 rotation = sceneRenderer->GetMesh3DRotation(i);
    glm::vec3 scale = sceneRenderer->GetMesh3DScale(i);
    if (!Vec3(args, "position", position) ||
        !Vec3(args, "rotation", rotation) || !Vec3(args, "scale", scale))
      return Error("Invalid transform vector");
    if (scale.x <= 0 || scale.y <= 0 || scale.z <= 0)
      return Error("Scale values must be positive");
    sceneRenderer->SetMesh3DTransform(i, position, rotation, scale);
    RecordEditorHistory();
    return object(i);
  }
  if (name == "set_spring_bones") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    auto &mesh = sceneRenderer->meshes3d[i];
    if (mesh.skeleton.empty())
      return Error("Spring bones need a skinned (PMX) model with bones");
    ilmeee::SpringBoneComponent spring = mesh.springBones;
    bool autoSetup = false;
    if (!Optional(args, "auto", autoSetup))
      return Error("auto must be a boolean");
    if (autoSetup) {
      spring = ilmeee::AutoSetupSpringBones(mesh.skeleton);
      if (spring.chains.empty())
        return Error("Auto setup found no hair/breast/skirt/ribbon/tail bones");
    }
    if (!Optional(args, "enabled", spring.enabled) || !Vec3(args, "wind", spring.wind))
      return Error("Invalid enabled or wind");
    const auto hasBone = [&](const std::string &bone) {
      for (const auto &b : mesh.skeleton) if (b.name == bone) return true;
      return false;
    };
    if (auto it = args.find("chains"); it != args.end()) {
      if (!it->is_array() || it->size() > 256) return Error("chains must be an array");
      spring.chains.clear();
      for (const auto &item : *it) {
        ilmeee::SpringBoneChain c;
        if (!item.is_object() || !Optional(item, "rootBone", c.rootBone) ||
            !Optional(item, "stiffness", c.stiffness) || !Optional(item, "drag", c.drag) ||
            !Optional(item, "gravity", c.gravity) || !Optional(item, "hitRadius", c.hitRadius) ||
            !Optional(item, "useColliders", c.useColliders))
          return Error("Invalid chain entry");
        if (!hasBone(c.rootBone)) return Error("Unknown chain root bone: " + c.rootBone);
        c.stiffness = std::clamp(c.stiffness, 0.0f, 100.0f);
        c.drag = std::clamp(c.drag, 0.0f, 1.0f);
        c.gravity = std::clamp(c.gravity, -10.0f, 10.0f);
        c.hitRadius = std::clamp(c.hitRadius, 0.0f, 10.0f);
        spring.chains.push_back(c);
      }
    }
    if (auto it = args.find("colliders"); it != args.end()) {
      if (!it->is_array() || it->size() > 256) return Error("colliders must be an array");
      spring.colliders.clear();
      for (const auto &item : *it) {
        ilmeee::SpringCollider c;
        if (!item.is_object() || !Optional(item, "bone", c.bone) ||
            !Vec3(item, "offset", c.offset) || !Optional(item, "radius", c.radius))
          return Error("Invalid collider entry");
        c.tailOffset = c.offset; // sphere unless a tail is given
        if (!Vec3(item, "tailOffset", c.tailOffset)) return Error("Invalid collider tailOffset");
        if (!hasBone(c.bone)) return Error("Unknown collider bone: " + c.bone);
        c.radius = std::clamp(c.radius, 0.0f, 100.0f);
        spring.colliders.push_back(c);
      }
    }
    mesh.springBones = std::move(spring);
    mesh.springRuntime.Reset();
    RecordEditorHistory();
    json result = springJson(i);
    result["saved"] = false;
    result["note"] = "Runs in Play mode; call save_scene to keep it";
    return result;
  }
  if (name == "set_animation") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    auto &mesh = sceneRenderer->meshes3d[i];
    if (mesh.skeleton.empty())
      return Error("Animation needs a skinned (PMX) model with bones");
    ilmeee::AnimationComponent animation = mesh.animation;
    if (!Optional(args, "clip", animation.clip) ||
        !Optional(args, "controller", animation.controller) ||
        !Optional(args, "enabled", animation.enabled) ||
        !Optional(args, "loop", animation.loop) ||
        !Optional(args, "speed", animation.speed))
      return Error("Invalid animation field");
    if (!std::isfinite(animation.speed) || animation.speed < 0 || animation.speed > 4)
      return Error("speed must be 0..4");
    // Supplying a clip selects direct playback unless the caller explicitly
    // also supplies a controller, which continues to take precedence.
    if (args.contains("clip") && !args.contains("controller")) animation.controller.clear();
    if ((args.contains("clip") || args.contains("controller")) && !args.contains("enabled"))
      animation.enabled = !animation.clip.empty() || !animation.controller.empty();
    for (std::string *asset : {&animation.clip, &animation.controller}) {
      if (asset->empty()) continue;
      std::string path, relative, error;
      if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, *asset, false, path, relative, error))
        return Error(error);
      if (asset == &animation.clip) {
        ilmeee::AnimationClip clip;
        if (!ilmeee::IsAnimationPath(path) || !ilmeee::LoadAnimationClip(path, clip, error))
          return Error(error.empty() ? "Expected .ilmeeeanim or .vmd" : error);
        bool matched = clip.tracks.empty();
        for (const auto &t : clip.tracks)
          for (const auto &b : mesh.skeleton) if (t.bone == b.name) matched = true;
        if (!matched) return Error("Clip has no matching bone tracks on this object");
      } else {
        ilmeee::AnimationController controller;
        if (!ilmeee::IsAnimationControllerPath(path) || !ilmeee::LoadAnimationController(path, controller, error))
          return Error(error.empty() ? "Expected .ilmeeecontroller" : error);
      }
      *asset = relative;
    }
    mesh.animation = animation;
    mesh.loadedAnimationPath.clear();
    mesh.animationError.clear();
    mesh.animationTime = 0;
    mesh.springRuntime.Reset();
    mesh.locomotion = {};
    RecordEditorHistory();
    return {{"index", i}, {"name", sceneRenderer->GetMesh3DName(i)},
            {"enabled", animation.enabled}, {"clip", animation.clip},
            {"controller", animation.controller}, {"loop", animation.loop},
            {"speed", animation.speed}, {"saved", false},
            {"note", "Plays in Play mode; call save_scene to keep it"}};
  }
  if (name == "create_prefab") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad = UnknownKey(args, {"index", "folder"}); !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    std::string folder;
    if (!Optional(args, "folder", folder))
      return Error("folder must be a string");
    namespace fs = std::filesystem;
    const fs::path project(projectHandler.projectPath);
    if (!folder.empty()) {
      const fs::path rel = fs::path(folder).lexically_normal();
      if (rel.is_absolute() || rel.empty() || *rel.begin() == "..")
        return Error("folder must be a project-relative path");
      folder = (project / rel).string();
    }
    const auto before = ilmeee::FindPrefabs(project);
    const ilmeee::IlmeeeScene captured =
        ilmeee::CapturePrefab(*sceneRenderer, i, project);
    if (!CreatePrefabFromObject(i, folder))
      return Error("Could not create the prefab (see the editor Console)");
    std::string created;
    for (const auto &path : ilmeee::FindPrefabs(project))
      if (std::find(before.begin(), before.end(), path) == before.end())
        created = path;
    return {{"created", true},
            {"path", created},
            {"objects", captured.entities.size()},
            {"externalReferences", ilmeee::ExternalReferences(captured)}};
  }
  if (name == "instantiate_prefab") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad = UnknownKey(args, {"path", "position", "parent"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    std::string path;
    if (!Optional(args, "path", path) || path.empty())
      return Error("path is required");
    namespace fs = std::filesystem;
    const fs::path rel = fs::path(path).lexically_normal();
    if (rel.is_absolute() || rel.empty() || *rel.begin() == ".." ||
        !ilmeee::IsPrefabPath(rel))
      return Error("path must be a project-relative .ilmeeeprefab");
    int parent = -1;
    if (args.contains("parent")) {
      if (!args["parent"].is_number_integer())
        return Error("parent must be an integer (-1 or object index)");
      const auto p = args["parent"].get<std::int64_t>();
      if (p < -1 || p >= static_cast<std::int64_t>(count))
        return Error("parent must be -1 (root) or a valid object index");
      parent = static_cast<int>(p);
    }
    glm::vec3 position(0.0f);
    if (!Vec3(args, "position", position))
      return Error("position must be [x, y, z]");
    const size_t before = sceneRenderer->GetMesh3DCount();
    const int root = SpawnPrefabAsset(rel.generic_string(), parent,
                                      args.contains("position") ? &position
                                                                : nullptr);
    if (root < 0)
      return Error("Could not spawn " + rel.generic_string() +
                   " (missing, damaged, or its root failed to load)");
    return {{"index", root},
            {"name", sceneRenderer->GetMesh3DName((size_t)root)},
            {"objectsSpawned", sceneRenderer->GetMesh3DCount() - before},
            {"saved", false}};
  }
  if (name == "delete_object") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    if (DeletingRemovesLastCamera(i))
      return Error("Scene must keep at least one camera.");
    const std::string deletedName = sceneRenderer->GetMesh3DName(i);
    DeleteSceneObject(i);
    return {{"deleted", true},
            {"index", i},
            {"name", deletedName},
            {"remainingObjects", sceneRenderer->GetMesh3DCount()},
            {"saved", false}};
  }
  if (name == "set_object_properties") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    if (const std::string bad = UnknownKey(
            args, {"index", "name", "parent", "keepWorld", "lightType", "color",
                   "intensity", "range", "spotAngle", "gamma", "projection",
                   "fov", "orthoSize", "near", "far", "text", "textSize",
                   "textColor", "alignment", "visible", "tint", "collision"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    bool changed = false;
    auto &target = sceneRenderer->meshes3d[i];
    // visible: text_3d keeps its own flag (as before); every other object
    // uses the mesh-level one (hidden meshes still collide and update).
    if (args.contains("visible") && !target.isWorldText) {
      if (!Optional(args, "visible", target.visible))
        return Error("visible must be a boolean");
      changed = true;
    }
    if (args.contains("collision")) {
      bool collide = false;
      if (!Optional(args, "collision", collide))
        return Error("collision must be a boolean");
      if (sceneRenderer->SetCollisionEnabled(i, collide, true) > 0)
        changed = true;
    }
    if (args.contains("tint")) {
      glm::vec3 tint = target.tint;
      if (!Vec3(args, "tint", tint) || !std::isfinite(tint.x) ||
          !std::isfinite(tint.y) || !std::isfinite(tint.z))
        return Error("tint must be [r, g, b] (1 = unchanged, up to 8)");
      target.tint = glm::clamp(tint, 0.0f, 8.0f);
      changed = true;
    }
    if (args.contains("name")) {
      std::string newName;
      if (!Optional(args, "name", newName) || newName.empty())
        return Error("name must be a non-empty string");
      if (RenameMesh(i, newName))
        changed = true;
    }
    if (args.contains("parent")) {
      if (!args["parent"].is_number_integer())
        return Error("parent must be an integer (-1 or object index)");
      const auto p = args["parent"].get<std::int64_t>();
      if (p < -1 || p >= static_cast<std::int64_t>(count))
        return Error("parent must be -1 (root) or a valid object index");
      bool keepWorld = true;
      if (!Optional(args, "keepWorld", keepWorld))
        return Error("keepWorld must be a boolean");
      if (!sceneRenderer->SetMesh3DParent(i, static_cast<int>(p), keepWorld))
        return Error("Invalid parent assignment (cannot parent an object to itself or its descendant)");
      changed = true;
    }

    if (args.contains("lightType") || args.contains("color") ||
        args.contains("intensity") || args.contains("range") ||
        args.contains("spotAngle") || args.contains("gamma")) {
      if (!sceneRenderer->IsMesh3DLight(i))
        return Error("Light properties require a Light object");
      std::string lightType;
      glm::vec3 color = sceneRenderer->GetMesh3DLightColor(i);
      float intensity = sceneRenderer->GetMesh3DLightIntensity(i);
      float range = sceneRenderer->GetMesh3DLightRange(i);
      float spotAngle = sceneRenderer->GetMesh3DLightSpotAngle(i);
      float gamma = sceneRenderer->GetMesh3DLightGamma(i);
      if (!Optional(args, "lightType", lightType) ||
          !Vec3(args, "color", color) ||
          !Optional(args, "intensity", intensity) ||
          !Optional(args, "range", range) ||
          !Optional(args, "spotAngle", spotAngle) ||
          !Optional(args, "gamma", gamma))
        return Error("Invalid light property value");
      if (!lightType.empty()) {
        if (lightType == "directional")
          sceneRenderer->SetMesh3DLightType(i, 0);
        else if (lightType == "point")
          sceneRenderer->SetMesh3DLightType(i, 1);
        else if (lightType == "spot")
          sceneRenderer->SetMesh3DLightType(i, 2);
        else
          return Error("lightType must be directional, point or spot");
      }
      sceneRenderer->SetMesh3DLightColor(i, glm::clamp(color, 0.0f, 10.0f));
      sceneRenderer->SetMesh3DLightIntensity(i, std::clamp(intensity, 0.0f, 100.0f));
      sceneRenderer->SetMesh3DLightRange(i, std::clamp(range, 0.1f, 1000.0f));
      sceneRenderer->SetMesh3DLightSpotAngle(i, std::clamp(spotAngle, 1.0f, 89.0f));
      sceneRenderer->SetMesh3DLightGamma(i, std::clamp(gamma, 0.1f, 5.0f));
      changed = true;
    }

    if (args.contains("projection") || args.contains("fov") ||
        args.contains("orthoSize") || args.contains("near") ||
        args.contains("far")) {
      if (!sceneRenderer->IsMesh3DCamera(i))
        return Error("Camera properties require a Camera object");
      std::string projection;
      float fov = sceneRenderer->GetMesh3DCameraFov(i);
      float orthoSize = sceneRenderer->GetMesh3DCameraOrthoSize(i);
      float nearPlane = sceneRenderer->GetMesh3DCameraNear(i);
      float farPlane = sceneRenderer->GetMesh3DCameraFar(i);
      if (!Optional(args, "projection", projection) ||
          !Optional(args, "fov", fov) ||
          !Optional(args, "orthoSize", orthoSize) ||
          !Optional(args, "near", nearPlane) ||
          !Optional(args, "far", farPlane))
        return Error("Invalid camera property value");
      if (!projection.empty()) {
        if (projection == "perspective")
          sceneRenderer->SetMesh3DCameraProjection(i, 0);
        else if (projection == "orthographic")
          sceneRenderer->SetMesh3DCameraProjection(i, 1);
        else
          return Error("projection must be perspective or orthographic");
      }
      if (nearPlane <= 0.0f || farPlane <= nearPlane)
        return Error("require 0 < near < far");
      sceneRenderer->SetMesh3DCameraFov(i, std::clamp(fov, 10.0f, 170.0f));
      sceneRenderer->SetMesh3DCameraOrthoSize(i, std::clamp(orthoSize, 0.1f, 1000.0f));
      sceneRenderer->SetMesh3DCameraNear(i, nearPlane);
      sceneRenderer->SetMesh3DCameraFar(i, farPlane);
      changed = true;
    }

    if (args.contains("text") || args.contains("textSize") ||
        args.contains("textColor") || args.contains("alignment") ||
        (args.contains("visible") && target.isWorldText)) {
      if (!sceneRenderer->meshes3d[i].isWorldText)
        return Error("3D text properties require a text_3d object");
      auto &wt = sceneRenderer->meshes3d[i].worldText;
      std::string alignStr;
      ImVec4 col(wt.color.r, wt.color.g, wt.color.b, wt.color.a);
      if (!Optional(args, "text", wt.text) ||
          !Optional(args, "textSize", wt.size) ||
          !Color4(args, "textColor", col) ||
          !Optional(args, "alignment", alignStr) ||
          !Optional(args, "visible", wt.visible))
        return Error("Invalid 3D text property value");
      if (!alignStr.empty()) {
        if (alignStr == "left")
          wt.alignment = 0;
        else if (alignStr == "center")
          wt.alignment = 1;
        else if (alignStr == "right")
          wt.alignment = 2;
        else
          return Error("alignment must be left, center or right");
      }
      wt.size = std::clamp(wt.size, 0.05f, 50.0f);
      wt.color = glm::vec4(col.x, col.y, col.z, col.w);
      changed = true;
    }

    if (changed)
      RecordEditorHistory();
    return object(i);
  }
  if (name == "create_animation_controller") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (const std::string bad = UnknownKey(
            args, {"path", "idle", "walk", "run", "walkSpeed", "runSpeed",
                   "idleThreshold", "transition", "inPlace", "rootBone",
                   "overwrite", "attachTo"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    std::string rawPath;
    bool overwrite = false;
    if (!Optional(args, "path", rawPath) || rawPath.empty() ||
        !Optional(args, "overwrite", overwrite))
      return Error("path is required");
    if (std::filesystem::path(rawPath).extension().empty())
      rawPath += ".ilmeeecontroller";
    std::string absPath, relPath, err;
    if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, rawPath, true,
                                       absPath, relPath, err))
      return Error(err);
    if (!ilmeee::IsAnimationControllerPath(absPath))
      return Error("Controller path must end with .ilmeeecontroller");
    std::error_code ec;
    if (std::filesystem::exists(absPath, ec) && !overwrite)
      return Error("Controller already exists: " + relPath +
                   " (pass overwrite=true to replace)");
    size_t attachIdx = 0;
    const bool hasAttach = args.contains("attachTo");
    if (hasAttach) {
      if (!Index(args, "attachTo", count, attachIdx))
        return Error("Invalid attachTo object index");
      if (sceneRenderer->meshes3d[attachIdx].skeleton.empty())
        return Error("attachTo target must be a skinned (PMX) model with bones");
    }
    ilmeee::AnimationController ctrl;
    if (!Optional(args, "idle", ctrl.idle) ||
        !Optional(args, "walk", ctrl.walk) ||
        !Optional(args, "run", ctrl.run) ||
        !Optional(args, "walkSpeed", ctrl.walkSpeed) ||
        !Optional(args, "runSpeed", ctrl.runSpeed) ||
        !Optional(args, "idleThreshold", ctrl.idleThreshold) ||
        !Optional(args, "transition", ctrl.transition) ||
        !Optional(args, "inPlace", ctrl.inPlace) ||
        !Optional(args, "rootBone", ctrl.rootBone))
      return Error("Invalid animation controller field");
    for (std::string *clip : {&ctrl.idle, &ctrl.walk, &ctrl.run}) {
      if (clip->empty())
        continue;
      std::string cAbs, cRel, cErr;
      if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, *clip,
                                         false, cAbs, cRel, cErr))
        return Error(cErr);
      if (!ilmeee::IsAnimationPath(cAbs))
        return Error("Controller clip must be .ilmeeeanim or .vmd: " + *clip);
      *clip = cRel;
    }
    if (!ilmeee::SaveAnimationController(absPath, ctrl, err))
      return Error(err.empty() ? "Could not save animation controller" : err);
    projectHandler.rootAsset =
        projectHandler.BuildAssetTree(projectHandler.projectPath);
    if (hasAttach) {
      auto &mesh = sceneRenderer->meshes3d[attachIdx];
      mesh.animation.controller = relPath;
      mesh.animation.enabled = true;
      mesh.loadedAnimationPath.clear();
      mesh.animationError.clear();
      mesh.animationTime = 0;
      mesh.locomotion = {};
      RecordEditorHistory();
    }
    return {{"ok", true},
            {"path", relPath},
            {"idle", ctrl.idle},
            {"walk", ctrl.walk},
            {"run", ctrl.run},
            {"walkSpeed", ctrl.walkSpeed},
            {"runSpeed", ctrl.runSpeed},
            {"attachedTo", hasAttach ? json(attachIdx) : json(nullptr)}};
  }
  if (name == "build_game") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (gameBuildRunning.load())
      return Error("A game build is already running");
    std::string target = ilmeee::BuildTargetFolder(gameBuildTarget);
    bool runWhenDone = false;
    bool vr = false;
    bool portable = gameBuildPortable;
    bool includeUnused = gameBuildIncludeUnused;
    int maxVideoHeight = gameBuildAndroidVideoHeight;
    if (!Optional(args, "target", target) ||
        !Optional(args, "run", runWhenDone) ||
        !Optional(args, "vr", vr) ||
        !Optional(args, "portable", portable) ||
        !Optional(args, "includeUnusedAssets", includeUnused) ||
        !Optional(args, "androidMaxVideoHeight", maxVideoHeight))
      return Error("Invalid build_game argument");
    if (target == "android")
      gameBuildTarget = ilmeee::BuildTarget::Android;
    else if (target == "desktop" ||
             target == ilmeee::BuildTargetFolder(ilmeee::kDesktopTarget))
      gameBuildTarget = ilmeee::kDesktopTarget;
    else
      return Error(std::string("target must be ") +
                   ilmeee::BuildTargetFolder(ilmeee::kDesktopTarget) +
                   ", desktop or android (a desktop game is built for the "
                   "OS the editor runs on)");
    if (maxVideoHeight != 0 && maxVideoHeight != 720 && maxVideoHeight != 1080)
      return Error("androidMaxVideoHeight must be 0, 720 or 1080");
    gameBuildPortable = portable;
    gameBuildIncludeUnused = includeUnused;
    gameBuildAndroidVideoHeight = maxVideoHeight;
    if (vr) {
      if (gameBuildTarget != ilmeee::kDesktopTarget)
        return Error("vr needs the desktop target");
      if (GameRunning())
        return Error("The game is already running");
      runWhenDone = true;
      PlayInVr(true);
      if (!gameBuildRunning.load())
        return Error(xrLog.empty() ? "Could not start the VR simulator"
                                   : xrLog.back());
    } else {
      StartGameBuild(runWhenDone);
    }
    return {{"started", gameBuildRunning.load()},
            {"target", target},
            {"vr", vr},
            {"runWhenDone", runWhenDone},
            {"portable", gameBuildPortable},
            {"includeUnusedAssets", gameBuildIncludeUnused},
            {"androidMaxVideoHeight", gameBuildAndroidVideoHeight}};
  }
  if (name == "duplicate_object") {
    size_t i;
    if (!Index(args, "index", count, i))
      return Error("Invalid object index");
    const std::string project = projectHandler.projectPath;
    ilmeee::IlmeeeScene subtree =
        ilmeee::CapturePrefab(*sceneRenderer, i, project);
    if (!ilmeee::ValidPrefab(subtree))
      return Error("Could not capture object for duplication");

    std::string customName;
    if (!Optional(args, "name", customName))
      return Error("name must be a string");
    if (!customName.empty())
      subtree.entities[0].name = customName;

    std::unordered_set<std::string> taken;
    for (size_t m = 0; m < sceneRenderer->GetMesh3DCount(); ++m)
      taken.insert(sceneRenderer->GetMesh3DName(m));
    for (auto &e : subtree.entities) {
      const std::string base = e.name.empty() ? std::string("Object") : e.name;
      std::string unique = base;
      for (int n = 1; taken.contains(unique); ++n)
        unique = base + " " + std::to_string(n);
      taken.insert(unique);
      e.name = unique;
    }

    int parent = sceneRenderer->GetMesh3DParent(i);
    if (args.contains("parent")) {
      int64_t pVal = -1;
      if (!args["parent"].is_number_integer())
        return Error("parent must be -1 or a valid object index");
      pVal = args["parent"].get<int64_t>();
      if (pVal < -1 || (pVal >= 0 && (size_t)pVal >= count))
        return Error("parent must be -1 or a valid object index");
      parent = static_cast<int>(pVal);
    }

    glm::vec3 pos = sceneRenderer->GetMesh3DPosition(i);
    bool overridePos = false;
    if (args.contains("position")) {
      if (!Vec3(args, "position", pos))
        return Error("position must be [x, y, z]");
      overridePos = true;
    } else if (args.contains("offset")) {
      glm::vec3 off(0.0f);
      if (!Vec3(args, "offset", off))
        return Error("offset must be [x, y, z]");
      pos += off;
      overridePos = true;
    }

    ilmeee::PrefabSpawnOptions opts;
    opts.parent = parent;
    if (overridePos) {
      opts.overridePosition = true;
      opts.position = pos;
    }
    sceneRenderer->SetAnimationProjectRoot(project);
    const auto spawned =
        ilmeee::InstantiatePrefab(*sceneRenderer, subtree, project, opts);
    if (!spawned.ok())
      return Error("Failed to instantiate duplicated object");
    for (const size_t mesh : spawned.meshes)
      sceneRenderer->SetMesh3DDebugSource(mesh, __FILE__, __LINE__);
    const size_t newRoot = spawned.meshes[0];
    SelectMesh(newRoot, -1);
    RecordEditorHistory();
    return {{"duplicated", true},
            {"sourceIndex", i},
            {"index", newRoot},
            {"name", sceneRenderer->GetMesh3DName(newRoot)},
            {"objectsSpawned", spawned.meshes.size()},
            {"object", object(newRoot)},
            {"saved", false}};
  }
  if (name == "undo") {
    const bool canBefore = editorSessionHistory.CanUndo();
    if (!canBefore) {
      return {{"undone", false},
              {"canUndo", false},
              {"canRedo", editorSessionHistory.CanRedo()},
              {"objectCount", sceneRenderer->GetMesh3DCount()}};
    }
    UndoEditor();
    return {{"undone", true},
            {"canUndo", editorSessionHistory.CanUndo()},
            {"canRedo", editorSessionHistory.CanRedo()},
            {"historyCursor", editorSessionHistory.Cursor()},
            {"historySize", editorSessionHistory.Size()},
            {"objectCount", sceneRenderer->GetMesh3DCount()}};
  }
  if (name == "redo") {
    const bool canBefore = editorSessionHistory.CanRedo();
    if (!canBefore) {
      return {{"redone", false},
              {"canUndo", editorSessionHistory.CanUndo()},
              {"canRedo", false},
              {"objectCount", sceneRenderer->GetMesh3DCount()}};
    }
    RedoEditor();
    return {{"redone", true},
            {"canUndo", editorSessionHistory.CanUndo()},
            {"canRedo", editorSessionHistory.CanRedo()},
            {"historyCursor", editorSessionHistory.Cursor()},
            {"historySize", editorSessionHistory.Size()},
            {"objectCount", sceneRenderer->GetMesh3DCount()}};
  }
  if (name == "load_scene") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    std::string reqPath;
    if (!Optional(args, "path", reqPath) || reqPath.empty())
      return Error("path is required");
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path root = fs::weakly_canonical(projectHandler.projectPath, ec);
    if (ec || root.empty())
      return Error("Invalid project root");
    fs::path candidate(reqPath);
    if (candidate.is_relative()) {
      if (candidate.extension().empty())
        candidate.replace_extension(".ilmeeescene");
      if (!fs::exists(root / candidate, ec) &&
          fs::exists(root / "scenes" / candidate, ec)) {
        candidate = root / "scenes" / candidate;
      } else {
        candidate = root / candidate;
      }
    }
    const fs::path resolved = fs::weakly_canonical(candidate, ec);
    // A scene of the collab room can be opened before its file is here.
    if (ec || resolved.empty() ||
        (!fs::is_regular_file(resolved, ec) &&
         !(CollabJoined() && CollabHasScene(SceneRelPath(resolved.string())))))
      return Error("Scene file not found: " + reqPath);
    auto rIt = root.begin();
    auto tIt = resolved.begin();
    for (; rIt != root.end(); ++rIt, ++tIt) {
      if (tIt == resolved.end() || *rIt != *tIt)
        return Error("Scene path must stay inside the active project");
    }
    const std::string rel = SceneRelPath(resolved.string());
    ilmeee::SceneLoadReport report;
    std::string error;
    if (!OpenSceneFile(rel, error, &report))
      return Error(error);
    return {{"loaded", true},
            {"path", rel},
            {"name", projectHandler.currentSceneName},
            {"objectCount", sceneRenderer->GetMesh3DCount()},
            {"failedObjects", report.failed}};
  }
  if (name == "save_scene") {
    if (projectHandler.projectPath.empty())
      return Error("No project is open");
    if (!Save3DScene())
      return Error("Could not save scene");
    return {{"saved", true},
            {"path", projectHandler.currentScenePath},
            {"scene", CurrentSceneRel()}};
  }
  if (name == "create_scene") {
    std::string sceneName, rel, error;
    bool copy = false, open = true, start = false;
    if (!Optional(args, "name", sceneName) || sceneName.empty())
      return Error("name is required");
    if (!Optional(args, "copyCurrent", copy) || !Optional(args, "open", open) ||
        !Optional(args, "startScene", start))
      return Error("copyCurrent, open and startScene must be true or false");
    if (open && !CollabJoined() && SceneDirty()) // in a room it is saved on the way
      return Error("The open scene has unsaved changes; call save_scene first, or pass "
                   "open=false");
    if (!CreateSceneFile(sceneName, copy, rel, error))
      return Error(error);
    if (start && !SetStartScene(rel))
      return Error("Created " + rel + " but could not make it the start scene");
    if (open && !OpenSceneFile(rel, error))
      return Error("Created " + rel + " but could not open it: " + error);
    return {{"created", true},
            {"path", rel},
            {"open", open},
            {"startScene", ilmeee::ReadProjectStartScene(projectHandler.projectPath)}};
  }
  return Error("Unknown tool");
}

ilmeee::net::json MainWindow::McpComponentList(size_t i) {
  const auto &mesh = sceneRenderer->meshes3d[i];
  const ObjectNamer objectName = [&](uint64_t id) -> json {
    if (!id) return nullptr;
    for (size_t m = 0; m < sceneRenderer->meshes3d.size(); ++m)
      if (sceneRenderer->meshes3d[m].objectId == id)
        return {{"index", m}, {"name", sceneRenderer->meshes3d[m].displayName}};
    if (const auto *e = ilmeee::FindUiElement(gameUi, id))
      return {{"ui", e->id}};
    return "(missing)";
  };
  json components = json::array();
  if (HasMovement(mesh)) {
    const auto &rig = mesh.movementRig;
    components.push_back(
        {{"type", "movement"}, {"movable", mesh.movable},
         {"script", mesh.movementScript}, {"speed", mesh.movementSpeed},
         {"camera", rig.camera}, {"cameraStyle", kCameraStyles[(int)rig.style]},
         {"distance", rig.distance}, {"height", rig.height},
         {"moveJoystick", rig.moveJoystick}, {"lookJoystick", rig.lookJoystick}});
  }
  if (mesh.hasPhysics)
    components.push_back({{"type", "physics"}, {"useGravity", mesh.useGravity},
                          {"isKinematic", mesh.isKinematic}, {"mass", mesh.mass},
                          {"drag", mesh.drag}, {"gravityY", mesh.gravityY}});
  if (mesh.collider.enabled) {
    const auto &c = mesh.collider;
    components.push_back({{"type", "collider"},
                          {"shape", kColliderShapes[static_cast<int>(c.shape)]},
                          {"center", Array(c.center)}, {"size", Array(c.size)},
                          {"radius", c.radius}, {"height", c.height},
                          {"isTrigger", c.isTrigger}, {"friction", c.friction},
                          {"bounciness", c.bounciness}});
  }
  if (mesh.audio.enabled) {
    const auto &a = mesh.audio;
    components.push_back({{"type", "audio_source"}, {"clip", a.clip},
                          {"volume", a.volume}, {"loop", a.loop},
                          {"playOnStart", a.playOnStart}, {"spatial", a.spatial},
                          {"minDistance", a.minDistance},
                          {"maxDistance", a.maxDistance},
                          {"bus", ilmeee::kAudioBusIds[a.bus]},
                          {"pitch", a.fx.pitch}, {"lowPass", a.fx.lowPass},
                          {"highPass", a.fx.highPass}, {"reverb", a.fx.reverb},
                          {"reverbSize", a.fx.reverbSize},
                          {"removable", !mesh.isAudioEmitter}});
  }
  if (mesh.video.enabled) {
    const auto &v = mesh.video;
    components.push_back({{"type", "video_player"}, {"clip", v.clip},
                          {"loop", v.loop}, {"playOnStart", v.playOnStart},
                          {"volume", v.volume}, {"unlit", v.unlit},
                          {"surface", v.surface}});
  }
  if (mesh.dialog.enabled)
    components.push_back({{"type", "dialog"},
                          {"trigger", TriggerName(mesh.dialog.trigger)},
                          {"note", "Details: get_dialog"}});
  if (HasAnimation(mesh))
    components.push_back({{"type", "animation"},
                          {"enabled", mesh.animation.enabled},
                          {"clip", mesh.animation.clip},
                          {"controller", mesh.animation.controller},
                          {"loop", mesh.animation.loop},
                          {"speed", mesh.animation.speed},
                          {"error", mesh.animationError}});
  if (mesh.springBones.enabled || !mesh.springBones.chains.empty())
    components.push_back({{"type", "spring_bones"},
                          {"enabled", mesh.springBones.enabled},
                          {"chains", mesh.springBones.chains.size()},
                          {"colliders", mesh.springBones.colliders.size()},
                          {"note", "Details: get_spring_bones"}});
  if (mesh.particle.enabled) {
    const auto &p = mesh.particle;
    components.push_back(
        {{"type", "particles"},
         {"playing", p.playing},
         {"prewarm", p.prewarm},
         {"additive", p.additive},
         {"rate", p.rate},
         {"maxParticles", p.maxParticles},
         {"lifetime", p.lifetime},
         {"lifetimeVariance", p.lifetimeVariance},
         {"boxSize", Array(p.boxSize)},
         {"velocity", Array(p.velocity)},
         {"velocitySpread", p.velocitySpread},
         {"gravity", p.gravity},
         {"turbulence", p.turbulence},
         {"sizeStart", p.sizeStart},
         {"sizeEnd", p.sizeEnd},
         {"colorStart", json::array({p.colorStart.r, p.colorStart.g,
                                     p.colorStart.b, p.colorStart.a})},
         {"colorEnd", json::array({p.colorEnd.r, p.colorEnd.g, p.colorEnd.b,
                                   p.colorEnd.a})},
         {"softness", p.softness},
         {"spin", p.spin}});
  }
  for (const auto &binding : mesh.scripts) {
    json fields = json::object();
    for (const auto &value : nativeScripts.Properties(binding)) {
      json field = {{"type", ScriptTypeName(value.type)}};
      if (value.type == ilmeee::ScriptValueType::List) {
        field["elementType"] = ScriptTypeName(value.elementType);
        json items = json::array();
        for (const auto &item : value.items)
          items.push_back(ScalarJson(value.elementType, item, objectName));
        field["value"] = std::move(items);
      } else {
        field["value"] = ScalarJson(value.type, value, objectName);
      }
      fields[value.name] = std::move(field);
    }
    components.push_back({{"type", "script"}, {"source", binding.source},
                          {"className", binding.className},
                          {"enabled", binding.enabled},
                          {"ready", nativeScripts.Ready(binding.source)},
                          {"fields", std::move(fields)}});
  }

  // What add_component can attach here.
  const bool skinned = !mesh.skeleton.empty();
  json addable = json::array();
  for (const char *type : kComponentTypes) {
    const std::string t = type;
    if ((t == "movement" || t == "physics" || t == "collider") &&
        (mesh.isLight || mesh.isCamera)) continue;
    if ((t == "animation" || t == "spring_bones") && !skinned) continue;
    addable.push_back(t);
  }
  json scripts = json::array();
  for (const auto &source : nativeScripts.Sources())
    scripts.push_back({{"source", source},
                       {"className", std::filesystem::path(source).stem().string()},
                       {"ready", nativeScripts.Ready(source)},
                       {"diagnostics", nativeScripts.Diagnostics(source)},
                       {"attached", std::any_of(mesh.scripts.begin(), mesh.scripts.end(),
                                                [&](const auto &b) { return b.source == source; })}});
  return {{"index", i},
          {"name", mesh.displayName},
          {"components", std::move(components)},
          {"addable", std::move(addable)},
          {"movementScripts", ilmeee::MovementScriptNames()},
          {"projectScripts", std::move(scripts)},
          {"compiling", nativeScripts.IsCompiling()}};
}

ilmeee::net::json MainWindow::HandleMcpComponentTool(const std::string &name,
                                                     const ilmeee::net::json &args) {
  const size_t count = sceneRenderer->GetMesh3DCount();
  size_t i;
  if (!Index(args, "index", count, i))
    return Error("Invalid object index");
  LoadGameUiForProject();
  if (name == "list_components")
    return McpComponentList(i);
  if (SceneStructureLocked())
    return Error("Stop play mode before editing components");

  std::string type;
  if (!Optional(args, "type", type) || type.empty())
    return Error("type is required");
  if (std::none_of(std::begin(kComponentTypes), std::end(kComponentTypes),
                   [&](const char *t) { return type == t; }))
    return Error("Unknown component type: " + type);
  auto &mesh = sceneRenderer->meshes3d[i];

  // Script components are addressed by project-relative source or class name.
  const auto matchesScript = [](const ilmeee::NativeScriptBinding &b,
                                const std::string &key) {
    return b.source == key || b.className == key;
  };
  const auto saved = [&]() {
    json result = McpComponentList(i);
    result["saved"] = false;
    result["note"] = "Call save_scene to keep the change";
    return result;
  };

  if (name == "remove_component") {
    std::string script;
    if (!Optional(args, "script", script))
      return Error("script must be a string");
    if (type == "movement") {
      if (!HasMovement(mesh)) return Error("No movement component");
      mesh.movable = false;
      mesh.movementScript.clear();
      mesh.movementSpeed = 3.0f;
      mesh.movementRig = {};
    } else if (type == "physics") {
      if (!mesh.hasPhysics) return Error("No physics component");
      mesh.hasPhysics = false;
      mesh.velocity = glm::vec3(0.0f);
    } else if (type == "collider") {
      if (!mesh.collider.enabled) return Error("No collider component");
      mesh.collider.enabled = false;
    } else if (type == "audio_source") {
      if (!mesh.audio.enabled) return Error("No audio_source component");
      if (mesh.isAudioEmitter)
        return Error("This is an Audio Source object; delete the object instead");
      mesh.audio.enabled = false;
    } else if (type == "video_player") {
      if (!mesh.video.enabled) return Error("No video_player component");
      mesh.video.enabled = false;
    } else if (type == "dialog") {
      if (!mesh.dialog.enabled) return Error("No dialog component");
      mesh.dialog = {};
    } else if (type == "particles") {
      if (!mesh.particle.enabled) return Error("No particles component");
      mesh.particle = {};
      mesh.particleRuntime.Reset(mesh.objectId);
    } else if (type == "animation") {
      if (!HasAnimation(mesh)) return Error("No animation component");
      mesh.animation = {};
      mesh.loadedAnimationPath.clear();
      mesh.animationError.clear();
      mesh.animationTime = 0;
      mesh.locomotion = {};
    } else if (type == "spring_bones") {
      if (!mesh.springBones.enabled && mesh.springBones.chains.empty())
        return Error("No spring_bones component");
      mesh.springBones = {};
      mesh.springRuntime.Reset();
    } else { // script
      if (script.empty())
        return Error("script (source path or class name) is required");
      auto it = std::find_if(mesh.scripts.begin(), mesh.scripts.end(),
                             [&](const auto &b) { return matchesScript(b, script); });
      if (it == mesh.scripts.end())
        return Error("No script " + script + " on this object");
      mesh.scripts.erase(it);
    }
    RecordEditorHistory();
    return saved();
  }

  // add_component: attach, or update an attached component (merge).
  json props = json::object();
  if (auto it = args.find("properties"); it != args.end()) {
    if (!it->is_object()) return Error("properties must be an object");
    props = *it;
  }
  const auto badKey = [&](std::initializer_list<const char *> allowed) -> json {
    const std::string key = UnknownKey(props, allowed);
    if (key.empty()) return nullptr;
    std::string list;
    for (const char *k : allowed) list += (list.empty() ? "" : ", ") + std::string(k);
    return Error("Unknown " + type + " property '" + key + "' (allowed: " + list + ")");
  };
  const auto fitCollider = [&](ilmeee::ColliderComponent &collider) {
    sceneRenderer->FitColliderToMesh(i, collider);
  };

  // These already have dedicated tools; forward so validation stays in one place.
  if (type == "dialog" || type == "animation" || type == "spring_bones") {
    json forwarded = props;
    forwarded.erase("index");
    forwarded["index"] = i;
    if (type == "dialog") {
      if (!forwarded.contains("enabled")) forwarded["enabled"] = true;
      return HandleMcpTool("set_dialog", forwarded);
    }
    if (type == "spring_bones") {
      if (!forwarded.contains("auto") && !forwarded.contains("chains") &&
          mesh.springBones.chains.empty())
        forwarded["auto"] = true;
      if (!forwarded.contains("enabled")) forwarded["enabled"] = true;
      return HandleMcpTool("set_spring_bones", forwarded);
    }
    if (mesh.skeleton.empty())
      return Error("Animation needs a skinned (PMX) model with bones");
    if (!HasAnimation(mesh) && !forwarded.contains("clip") &&
        !forwarded.contains("controller"))
      return Error("animation needs properties.clip (.ilmeeeanim/.vmd) or "
                   "properties.controller (.ilmeeecontroller); create one with "
                   "create_animation or generate_animation");
    return HandleMcpTool("set_animation", forwarded);
  }

  if (type == "movement") {
    if (mesh.isLight || mesh.isCamera)
      return Error("Lights and cameras cannot take a movement component");
    if (json e = badKey({"movable", "script", "speed", "camera", "cameraStyle",
                         "distance", "height", "moveJoystick", "lookJoystick"});
        !e.is_null())
      return e;
    bool movable = true;
    std::string script = mesh.movementScript.empty() ? "WASD XZ" : mesh.movementScript;
    float speed = mesh.movementSpeed;
    ilmeee::MovementRig rig = mesh.movementRig;
    std::string style = kCameraStyles[(int)rig.style];
    if (!Optional(props, "movable", movable) || !Optional(props, "script", script) ||
        !Optional(props, "speed", speed) || !Optional(props, "cameraStyle", style) ||
        !Optional(props, "distance", rig.distance) ||
        !Optional(props, "height", rig.height) ||
        !Optional(props, "moveJoystick", rig.moveJoystick) ||
        !Optional(props, "lookJoystick", rig.lookJoystick))
      return Error("Invalid movement property type");
    const auto names = ilmeee::MovementScriptNames();
    if (std::find(names.begin(), names.end(), script) == names.end())
      return Error("Unknown movement script '" + script + "'; see movementScripts in list_components");
    if (speed < 0 || speed > 100) return Error("speed must be 0..100");
    if (rig.distance < 0 || rig.distance > 100 || rig.height < -10 || rig.height > 50)
      return Error("distance must be 0..100 and height -10..50");
    if (props.contains("camera")) {
      const json &c = props["camera"];
      if (c.is_number_integer() && c.get<std::int64_t>() == -1) {
        rig.camera = -1;
      } else {
        size_t cam;
        if (!Index(props, "camera", count, cam) || !sceneRenderer->IsMesh3DCamera(cam))
          return Error("camera must be -1 (Game view) or the index of a camera object");
        rig.camera = static_cast<int>(cam);
      }
    }
    const auto styleIt = std::find_if(std::begin(kCameraStyles), std::end(kCameraStyles),
                                      [&](const char *s) { return style == s; });
    if (styleIt == std::end(kCameraStyles))
      return Error("cameraStyle must be none, third_person, first_person, side_scroller or top_down");
    rig.style = static_cast<ilmeee::CameraStyle>(styleIt - std::begin(kCameraStyles));
    // Same pairing as the Inspector's POV Style combo.
    if (props.contains("cameraStyle") && !props.contains("script")) {
      if (rig.style == ilmeee::CameraStyle::SideScroller)
        script = "Platformer";
      else if (rig.style != ilmeee::CameraStyle::None && script == "WASD XZ")
        script = "Camera Relative";
    }
    for (const std::string *joystick : {&rig.moveJoystick, &rig.lookJoystick})
      if (!joystick->empty() &&
          std::none_of(gameUi.elements.begin(), gameUi.elements.end(), [&](const auto &e) {
            return e.kind == ilmeee::UiKind::Joystick && e.id == *joystick;
          }))
        return Error("No UI joystick named " + *joystick);
    mesh.movable = movable;
    mesh.movementScript = script;
    mesh.movementSpeed = speed;
    mesh.movementRig = rig;
  } else if (type == "physics") {
    if (json e = badKey({"useGravity", "isKinematic", "mass", "drag", "gravityY"});
        !e.is_null())
      return e;
    bool gravity = mesh.useGravity, kinematic = mesh.isKinematic;
    float mass = mesh.mass, drag = mesh.drag, gravityY = mesh.gravityY;
    if (!Optional(props, "useGravity", gravity) ||
        !Optional(props, "isKinematic", kinematic) || !Optional(props, "mass", mass) ||
        !Optional(props, "drag", drag) || !Optional(props, "gravityY", gravityY))
      return Error("Invalid physics property type");
    if (mass <= 0 || mass > 100000 || drag < 0 || drag > 1000 || std::abs(gravityY) > 1000)
      return Error("mass must be > 0, drag >= 0, |gravityY| <= 1000");
    if (mesh.isLight || mesh.isCamera)
      return Error("Lights and cameras cannot have physics");
    mesh.hasPhysics = true;
    mesh.useGravity = gravity;
    mesh.isKinematic = kinematic;
    mesh.mass = mass;
    mesh.drag = drag;
    mesh.gravityY = gravityY;
    // Same as the Inspector: a body without a collider falls through all.
    if (!mesh.collider.enabled) {
      mesh.collider.enabled = true;
      fitCollider(mesh.collider);
    }
  } else if (type == "collider") {
    if (json e = badKey({"shape", "center", "size", "radius", "height", "isTrigger",
                         "friction", "bounciness", "fit"});
        !e.is_null())
      return e;
    if (mesh.isLight || mesh.isCamera)
      return Error("Lights and cameras cannot have a collider");
    ilmeee::ColliderComponent c = mesh.collider;
    std::string shape = kColliderShapes[static_cast<int>(c.shape)];
    bool fit = !c.enabled; // a new collider starts sized to the mesh
    if (!Optional(props, "shape", shape) || !Optional(props, "fit", fit) ||
        !Vec3(props, "center", c.center) || !Vec3(props, "size", c.size) ||
        !Optional(props, "radius", c.radius) || !Optional(props, "height", c.height) ||
        !Optional(props, "isTrigger", c.isTrigger) ||
        !Optional(props, "friction", c.friction) ||
        !Optional(props, "bounciness", c.bounciness))
      return Error("Invalid collider property type");
    const auto shapeIt = std::find(std::begin(kColliderShapes), std::end(kColliderShapes), shape);
    if (shapeIt == std::end(kColliderShapes))
      return Error("shape must be box, sphere, capsule or mesh");
    if (glm::any(glm::lessThan(c.size, glm::vec3(0.0f))) || c.radius < 0 || c.height < 0 ||
        c.friction < 0 || c.friction > 1 || c.bounciness < 0 || c.bounciness > 1)
      return Error("size/radius/height must be >= 0, friction and bounciness 0..1");
    const auto newShape = static_cast<ilmeee::ColliderShape>(shapeIt - std::begin(kColliderShapes));
    if (newShape != c.shape && !props.contains("center") && !props.contains("size") &&
        !props.contains("radius") && !props.contains("height"))
      fit = true;
    c.shape = newShape;
    c.enabled = true;
    // Explicit dimensions win over the fitted ones.
    if (fit) {
      ilmeee::ColliderComponent fitted = c;
      fitCollider(fitted);
      if (!props.contains("center")) c.center = fitted.center;
      if (!props.contains("size")) c.size = fitted.size;
      if (!props.contains("radius")) c.radius = fitted.radius;
      if (!props.contains("height")) c.height = fitted.height;
    }
    c.Clamp();
    mesh.collider = c;
  } else if (type == "audio_source") {
    if (json e = badKey({"clip", "volume", "loop", "playOnStart", "spatial",
                         "minDistance", "maxDistance", "bus", "pitch",
                         "lowPass", "highPass", "reverb", "reverbSize"});
        !e.is_null())
      return e;
    ilmeee::AudioSourceComponent a = mesh.audio;
    std::string bus = ilmeee::kAudioBusIds[a.bus];
    if (!Optional(props, "bus", bus) || (a.bus = ilmeee::FindAudioBus(bus)) < 1)
      return Error("bus must be music, sfx, voice or ambience");
    if (!Optional(props, "pitch", a.fx.pitch) ||
        !Optional(props, "lowPass", a.fx.lowPass) ||
        !Optional(props, "highPass", a.fx.highPass) ||
        !Optional(props, "reverb", a.fx.reverb) ||
        !Optional(props, "reverbSize", a.fx.reverbSize))
      return Error("Invalid audio_source property type");
    if (a.fx.pitch < 0 || a.fx.pitch > 4 || a.fx.lowPass < 20 || a.fx.lowPass > 20000 ||
        a.fx.highPass < 20 || a.fx.highPass > 20000 || a.fx.reverb < 0 ||
        a.fx.reverb > 1 || a.fx.reverbSize < 0 || a.fx.reverbSize > 1)
      return Error("pitch must be 0..4, lowPass and highPass 20..20000 Hz, reverb and reverbSize 0..1");
    if (!Optional(props, "clip", a.clip) || !Optional(props, "volume", a.volume) ||
        !Optional(props, "loop", a.loop) || !Optional(props, "playOnStart", a.playOnStart) ||
        !Optional(props, "spatial", a.spatial) ||
        !Optional(props, "minDistance", a.minDistance) ||
        !Optional(props, "maxDistance", a.maxDistance))
      return Error("Invalid audio_source property type");
    if (!a.clip.empty() && !ilmeee::IsAudioClipPath(a.clip))
      return Error("clip must be .wav/.ogg/.mp3/.flac/.m4a/.aac/.opus or an http(s):// stream URL");
    if (a.volume < 0 || a.volume > 2 || a.minDistance < 0 || a.maxDistance <= a.minDistance ||
        a.maxDistance > 1000)
      return Error("volume must be 0..2 and 0 <= minDistance < maxDistance <= 1000");
    if (!ilmeee::IsMediaUrl(a.clip) && std::filesystem::path(a.clip).is_absolute())
      a.clip = ProjectMediaPath(projectHandler.projectPath, a.clip);
    a.enabled = true;
    mesh.audio = std::move(a);
  } else if (type == "video_player") {
    if (json e = badKey({"clip", "loop", "playOnStart", "volume", "unlit", "surface"});
        !e.is_null())
      return e;
    ilmeee::VideoPlayerComponent v = mesh.video;
    if (!Optional(props, "clip", v.clip) || !Optional(props, "loop", v.loop) ||
        !Optional(props, "playOnStart", v.playOnStart) ||
        !Optional(props, "volume", v.volume) || !Optional(props, "unlit", v.unlit))
      return Error("Invalid video_player property type");
    if (props.contains("surface")) {
      const json &s = props["surface"];
      size_t surface;
      if (s.is_number_integer() && s.get<std::int64_t>() == -1)
        v.surface = -1;
      else if (Index(props, "surface", sceneRenderer->GetMesh3DSubmeshCount(i), surface))
        v.surface = static_cast<int>(surface);
      else
        return Error("surface must be -1 (all) or a submesh index");
    }
    if (!v.clip.empty() && !ilmeee::IsVideoClipPath(v.clip))
      return Error("clip must be .mp4/.mkv/.webm/.mov/.avi/.m3u8 or an http(s):// stream URL");
    if (v.volume < 0 || v.volume > 2) return Error("volume must be 0..2");
    if (!ilmeee::IsMediaUrl(v.clip) && std::filesystem::path(v.clip).is_absolute())
      v.clip = ProjectMediaPath(projectHandler.projectPath, v.clip);
    v.enabled = true;
    mesh.video = std::move(v);
  } else if (type == "particles") {
    if (json e = badKey({"preset", "playing", "prewarm", "additive", "rate",
                         "maxParticles", "lifetime", "lifetimeVariance",
                         "boxSize", "velocity", "velocitySpread", "gravity",
                         "turbulence", "sizeStart", "sizeEnd", "colorStart",
                         "colorEnd", "softness", "spin"});
        !e.is_null())
      return e;
    ilmeee::ParticleEmitterComponent p = mesh.particle;
    if (props.contains("preset")) {
      std::string preset;
      if (!Optional(props, "preset", preset) ||
          !ilmeee::ApplyParticlePreset(p, preset))
        return Error("preset must be dust, smoke, mist or ash");
    } else if (!p.enabled && p == ilmeee::ParticleEmitterComponent{}) {
      ilmeee::ApplyParticlePreset(p, "dust");
    }
    ImVec4 cs(p.colorStart.r, p.colorStart.g, p.colorStart.b, p.colorStart.a);
    ImVec4 ce(p.colorEnd.r, p.colorEnd.g, p.colorEnd.b, p.colorEnd.a);
    if (!Optional(props, "playing", p.playing) ||
        !Optional(props, "prewarm", p.prewarm) ||
        !Optional(props, "additive", p.additive) ||
        !Optional(props, "rate", p.rate) ||
        !Optional(props, "maxParticles", p.maxParticles) ||
        !Optional(props, "lifetime", p.lifetime) ||
        !Optional(props, "lifetimeVariance", p.lifetimeVariance) ||
        !Vec3(props, "boxSize", p.boxSize) ||
        !Vec3(props, "velocity", p.velocity) ||
        !Optional(props, "velocitySpread", p.velocitySpread) ||
        !Optional(props, "gravity", p.gravity) ||
        !Optional(props, "turbulence", p.turbulence) ||
        !Optional(props, "sizeStart", p.sizeStart) ||
        !Optional(props, "sizeEnd", p.sizeEnd) ||
        !Color4(props, "colorStart", cs) || !Color4(props, "colorEnd", ce) ||
        !Optional(props, "softness", p.softness) ||
        !Optional(props, "spin", p.spin))
      return Error("Invalid particles property type");
    p.colorStart = {cs.x, cs.y, cs.z, cs.w};
    p.colorEnd = {ce.x, ce.y, ce.z, ce.w};
    p.enabled = true;
    p.Clamp();
    mesh.particle = p;
    mesh.particleRuntime.Reset(mesh.objectId);
  } else { // script
    if (json e = badKey({"source", "enabled", "values"}); !e.is_null())
      return e;
    std::string source;
    if (!Optional(props, "source", source) || source.empty())
      return Error("properties.source (project-relative .cpp or class name) is required; "
                   "see projectScripts in list_components");
    auto binding = std::find_if(mesh.scripts.begin(), mesh.scripts.end(),
                                [&](const auto &b) { return matchesScript(b, source); });
    ilmeee::NativeScriptBinding updated;
    if (binding != mesh.scripts.end()) {
      updated = *binding;
    } else {
      const auto sources = nativeScripts.Sources();
      auto it = std::find_if(sources.begin(), sources.end(), [&](const std::string &s) {
        return s == source || std::filesystem::path(s).stem().string() == source;
      });
      if (it == sources.end())
        return Error(nativeScripts.IsCompiling()
                         ? "Scripts are compiling; retry shortly"
                         : "No project script " + source + "; see projectScripts in list_components");
      if (!nativeScripts.Ready(*it))
        return Error(nativeScripts.IsCompiling()
                         ? "Script is compiling; retry shortly"
                         : "Script failed to compile; see get_game_log or Console > Output");
      updated.source = *it;
      updated.className = std::filesystem::path(*it).stem().string();
      updated.values = nativeScripts.Properties(updated);
    }
    if (!Optional(props, "enabled", updated.enabled))
      return Error("enabled must be a boolean");
    if (auto it = props.find("values"); it != props.end()) {
      if (!it->is_object()) return Error("values must be an object {field: value}");
      const ObjectResolver resolve = [&](const json &in, uint64_t &out) {
        if (in.is_null()) { out = 0; return true; }
        if (in.is_string()) {
          const std::string id = in.get<std::string>();
          for (const auto &e : gameUi.elements)
            if (e.id == id) { out = e.objectId; return true; }
          return false;
        }
        size_t target;
        if (!Index(json{{"i", in}}, "i", count, target)) return false;
        out = sceneRenderer->meshes3d[target].objectId;
        return true;
      };
      auto fields = nativeScripts.Properties(updated);
      for (const auto &[field, value] : it->items()) {
        auto f = std::find_if(fields.begin(), fields.end(),
                              [&](const auto &v) { return v.name == field; });
        if (f == fields.end())
          return Error("Script " + updated.className + " has no field " + field);
        ilmeee::ScriptValue next = *f;
        std::string error;
        if (next.type == ilmeee::ScriptValueType::List) {
          if (!value.is_array() || value.size() > ilmeee::kMaxScriptListItems)
            return Error("Field " + field + " expects an array");
          next.items.clear();
          for (const auto &item : value) {
            ilmeee::ScriptValue element;
            element.type = next.elementType;
            if (!(error = ScalarFromJson(next.elementType, item, element, resolve)).empty())
              return Error("Field " + field + " item " + error);
            next.items.push_back(std::move(element));
          }
        } else if (!(error = ScalarFromJson(next.type, value, next, resolve)).empty()) {
          return Error("Field " + field + " " + error);
        }
        auto stored = std::find_if(updated.values.begin(), updated.values.end(),
                                   [&](const auto &v) { return v.name == field; });
        if (stored == updated.values.end())
          updated.values.push_back(std::move(next));
        else
          *stored = std::move(next);
      }
    }
    if (binding != mesh.scripts.end())
      *binding = std::move(updated);
    else
      mesh.scripts.push_back(std::move(updated));
  }
  RecordEditorHistory();
  return saved();
}

bool MainWindow::PrepareSpectatorJob(const ilmeee::net::json &args,
                                     SpectatorCaptureJob &job,
                                     std::string &error) {
  error.clear();
  if (!args.is_object()) {
    error = "Arguments must be an object";
    return false;
  }
  if (const std::string bad = UnknownKey(
          args, {"view", "target", "position", "lookAt", "yaw", "pitch",
                 "distance", "fov", "width", "height", "overlays", "bloom",
                 "postProcess", "drawBoxes", "applyToEditorCamera", "savePath",
                 "frames", "duration", "fps", "gifPath", "visionFormat"});
      !bad.empty()) {
    error = "Unknown argument '" + bad + "'";
    return false;
  }
  if (!sceneRenderer) {
    error = "Scene is not ready";
    return false;
  }

  const size_t count = sceneRenderer->GetMesh3DCount();
  std::string viewMode;
  if (!Optional(args, "view", viewMode)) {
    error = "view must be a string";
    return false;
  }
  if (viewMode.empty()) {
    if (args.contains("target"))
      viewMode = "target";
    else if (args.contains("position") || args.contains("lookAt"))
      viewMode = "custom";
    else
      viewMode = "editor";
  }
  if (viewMode != "editor" && viewMode != "game" && viewMode != "target" &&
      viewMode != "overview" && viewMode != "custom") {
    error = "view must be editor, game, target, overview or custom";
    return false;
  }
  job.viewMode = viewMode;

  if (args.contains("target")) {
    size_t idx = 0;
    if (!Index(args, "target", count, idx)) {
      error = "Invalid target object index";
      return false;
    }
    job.targetIndex = static_cast<int>(idx);
  } else if (viewMode == "target") {
    error = "target (object index) is required when view=\"target\"";
    return false;
  }

  int frames = 1;
  if (args.contains("frames")) {
    size_t f = 1;
    if (!Index(args, "frames", 17, f) || f == 0) {
      error = "frames must be 1..16";
      return false;
    }
    frames = static_cast<int>(f);
  }
  job.totalFrames = frames;

  int width = frames > 1 ? 320 : 640;
  int height = frames > 1 ? 180 : 360;
  if (args.contains("width")) {
    size_t w = 0;
    if (!Index(args, "width", 1281, w) || w < 128) {
      error = "width must be 128..1280";
      return false;
    }
    width = static_cast<int>(w);
  }
  if (args.contains("height")) {
    size_t h = 0;
    if (!Index(args, "height", 721, h) || h < 128) {
      error = "height must be 128..720";
      return false;
    }
    height = static_cast<int>(h);
  }
  if (frames > 1) {
    width = std::min(width, 640);
    height = std::min(height, 360);
  }
  job.width = width;
  job.height = height;

  float duration = 1.5f;
  if (!Optional(args, "duration", duration) || duration < 0.2f ||
      duration > 6.0f) {
    error = "duration must be 0.2..6.0";
    return false;
  }
  job.duration = duration;

  float fps = frames > 1 ? std::clamp(static_cast<float>(frames) / duration,
                                      4.0f, 15.0f)
                         : 6.0f;
  if (args.contains("fps")) {
    if (!Optional(args, "fps", fps) || fps < 4.0f || fps > 15.0f) {
      error = "fps must be 4..15";
      return false;
    }
  }
  job.fps = fps;

  float fov = viewMode == "editor" ? sceneRenderer->camera3d.fovDeg : 60.0f;
  if (args.contains("fov")) {
    if (!Optional(args, "fov", fov) || fov < 10.0f || fov > 150.0f) {
      error = "fov must be 10..150";
      return false;
    }
  }
  job.fov = fov;

  if (args.contains("distance")) {
    if (!Optional(args, "distance", job.distance) || job.distance < 0.05f ||
        job.distance > 500.0f) {
      error = "distance must be 0.05..500";
      return false;
    }
    job.hasDistance = true;
  }

  job.yaw = (viewMode == "overview") ? 35.0f
            : (viewMode == "target") ? 25.0f
                                     : sceneRenderer->camera3d.yaw;
  job.pitch = (viewMode == "overview") ? 25.0f
              : (viewMode == "target") ? 15.0f
                                       : std::clamp(sceneRenderer->camera3d.pitch,
                                                    -89.0f, 89.0f);
  if (!Optional(args, "yaw", job.yaw) || !Optional(args, "pitch", job.pitch)) {
    error = "yaw and pitch must be numbers";
    return false;
  }
  // The editor camera's yaw accumulates past +-360 while orbiting and its
  // pitch can sit on the clamp edge; only reject values the caller passed.
  if (!args.contains("yaw"))
    job.yaw = std::remainder(job.yaw, 360.0f);
  if (!args.contains("pitch"))
    job.pitch = std::clamp(job.pitch, -89.0f, 89.0f);
  if (!std::isfinite(job.yaw) || !std::isfinite(job.pitch) ||
      job.yaw < -360.0f || job.yaw > 360.0f || job.pitch < -89.0f ||
      job.pitch > 89.0f) {
    error = "yaw must be -360..360 and pitch -89..89";
    return false;
  }

  job.camPos = sceneRenderer->camera3d.Eye();
  if (args.contains("position") && !Vec3(args, "position", job.camPos)) {
    error = "position must be [x, y, z]";
    return false;
  }

  if (args.contains("lookAt")) {
    glm::vec3 lookTarget(0.0f);
    if (!Vec3(args, "lookAt", lookTarget)) {
      error = "lookAt must be [x, y, z]";
      return false;
    }
    const glm::vec3 diff = lookTarget - job.camPos;
    if (glm::length(diff) < 1e-5f) {
      error = "lookAt must differ from position";
      return false;
    }
    job.camForward = glm::normalize(diff);
  } else if (viewMode == "custom" && job.targetIndex >= 0) {
    glm::vec3 wMin, wMax;
    ComputeWorldAabb(*sceneRenderer, static_cast<size_t>(job.targetIndex), wMin,
                     wMax);
    const glm::vec3 diff = (wMin + wMax) * 0.5f - job.camPos;
    job.camForward = glm::length(diff) > 1e-5f
                         ? glm::normalize(diff)
                         : YawPitchToForward(job.yaw, job.pitch);
  } else {
    job.camForward = YawPitchToForward(job.yaw, job.pitch);
  }

  job.overlays = (viewMode != "game");
  if (!Optional(args, "overlays", job.overlays)) {
    error = "overlays must be a boolean";
    return false;
  }
  const auto &bloomCfg = sceneRenderer->GetBloom();
  job.applyBloom =
      bloomCfg.enabled && (viewMode == "game" || bloomCfg.sceneView);
  if (!Optional(args, "bloom", job.applyBloom)) {
    error = "bloom must be a boolean";
    return false;
  }
  const auto &postCfg = sceneRenderer->GetPostProcess();
  job.applyPostProcess =
      postCfg.Active() && (viewMode == "game" || postCfg.sceneView);
  if (!Optional(args, "postProcess", job.applyPostProcess)) {
    error = "postProcess must be a boolean";
    return false;
  }
  if (!Optional(args, "drawBoxes", job.drawBoxes)) {
    error = "drawBoxes must be a boolean";
    return false;
  }
  bool applyToEditorCamera = false;
  if (!Optional(args, "applyToEditorCamera", applyToEditorCamera)) {
    error = "applyToEditorCamera must be a boolean";
    return false;
  }

  if (!Optional(args, "visionFormat", job.visionFormat)) {
    error = "visionFormat must be a string";
    return false;
  }
  if (job.visionFormat != "sheet" && job.visionFormat != "gif" &&
      job.visionFormat != "both") {
    error = "visionFormat must be sheet, gif or both";
    return false;
  }

  std::string savePath;
  if (!Optional(args, "savePath", savePath)) {
    error = "savePath must be a string";
    return false;
  }
  if (!savePath.empty()) {
    if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, savePath,
                                       true, job.saveAbsPath, job.saveRelPath,
                                       error))
      return false;
    if (LowerExt(job.saveAbsPath) != ".png") {
      error = "savePath must end with .png";
      return false;
    }
  }

  std::string gifPath;
  if (!Optional(args, "gifPath", gifPath)) {
    error = "gifPath must be a string";
    return false;
  }
  if (frames > 1) {
    if (!gifPath.empty()) {
      if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, gifPath,
                                         true, job.gifAbsPath, job.gifRelPath,
                                         error))
        return false;
      if (LowerExt(job.gifAbsPath) != ".gif") {
        error = "gifPath must end with .gif";
        return false;
      }
    } else if (!projectHandler.projectPath.empty()) {
      const std::string defRel =
          ".ilmeee/previews/spectate_" + SanitizeSlug(viewMode, "world") + ".gif";
      if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, defRel,
                                         true, job.gifAbsPath, job.gifRelPath,
                                         error))
        return false;
    } else {
      const auto p = ilmeee::UserDataRoot() / "previews" / "spectate.gif";
      job.gifAbsPath = p.string();
      job.gifRelPath = p.string();
    }
  }

  // Probe camera pose early so invalid view="game" (no camera) fails before queueing.
  glm::mat4 probeView, probeProj;
  glm::vec3 pos, fwd;
  float usedFov = job.fov, outYaw = job.yaw, outPitch = job.pitch;
  if (!ComputeSpectatorPose(*sceneRenderer, job, pos, fwd, usedFov, outYaw,
                            outPitch, probeView, probeProj, error))
    return false;

  if (applyToEditorCamera && viewMode != "game" &&
      !(viewMode == "editor" && sceneRenderer->camera3d.ortho)) {
    sceneRenderer->camera3d.Set3DPose(pos, outYaw, outPitch);
    sceneRenderer->camera3d.fovDeg = usedFov;
  }
  return true;
}

bool MainWindow::CaptureSpectatorFrame(SpectatorCaptureJob &job,
                                       std::string &error) {
  if (!sceneRenderer) {
    error = "Scene is not ready";
    return false;
  }
  glm::mat4 view, proj;
  if (!ComputeSpectatorPose(*sceneRenderer, job, job.lastPos, job.lastFwd,
                            job.lastFov, job.lastYaw, job.lastPitch, view, proj,
                            error))
    return false;
  job.lastViewProj = proj * view;

  std::vector<uint8_t> rgba;
  if (!sceneRenderer->RenderSpectatorView(view, proj, job.width, job.height,
                                          job.overlays, job.applyBloom, rgba,
                                          job.applyPostProcess,
                                          job.viewMode == "game")) {
    error = "Vulkan spectator offscreen render failed";
    return false;
  }
  if (job.drawBoxes) {
    const json report = BuildSpectatorReport(job);
    DrawSpectatorBoxes(rgba, job.width, job.height, report["visibleObjects"]);
  }
  job.frames.push_back(std::move(rgba));
  job.frameTimes.push_back(job.elapsed);
  return true;
}

// Face and body of a character; the same layers as the Character panel and
// CharacterGameObject. Works stopped (live preview) and in Play.
ilmeee::net::json MainWindow::HandleMcpCharacterTool(const std::string &name,
                                                     const json &args, size_t i) {
  using namespace ilmeee;
  if (!sceneRenderer->IsCharacter(i))
    return Error("The object has no bones or blend shapes");
  auto &r = *sceneRenderer;
  const auto rounded = [](float value) { return std::round(value * 10000.0) / 10000.0; };
  const auto asJson = [&](const std::vector<std::pair<std::string, float>> &weights) {
    json out = json::object();
    for (const auto &[morph, weight] : weights)
      out[morph] = rounded(weight);
    return out;
  };
  const auto shown = [&] {
    std::vector<std::pair<std::string, float>> out;
    const auto &mesh = r.meshes3d[i];
    for (size_t m = 0; m < mesh.morphs.size(); ++m)
      if (const float w = mesh.face.Weight((int)m); w > 0.001f)
        out.emplace_back(mesh.morphs[m].name, w);
    return out;
  };
  const auto state = [&](bool listShapes, bool nonZeroOnly) {
    const auto &mesh = r.meshes3d[i];
    json out = {{"index", i}, {"name", r.GetMesh3DName(i)},
                {"playing", !builder.IsStopped()},
                {"expression", mesh.face.Expression()},
                {"blending", mesh.face.Blending()},
                {"startingFace", asJson(mesh.faceSettings.weights)}};
    if (listShapes) {
      json shapes = json::array();
      for (size_t m = 0; m < mesh.morphs.size(); ++m) {
        const auto &morph = mesh.morphs[m];
        const float weight = mesh.face.Weight((int)m);
        if (nonZeroOnly && weight <= 0.001f)
          continue;
        json entry = {{"name", morph.name}, {"part", MorphPanelName(morph.panel)},
                      {"weight", rounded(weight)}};
        if (const char *hint = MorphHint(morph.name); *hint)
          entry["hint"] = hint;
        else if (!morph.altName.empty())
          entry["hint"] = morph.altName;
        shapes.push_back(std::move(entry));
      }
      out["blendShapeCount"] = mesh.morphs.size();
      out["blendShapes"] = std::move(shapes);
    } else {
      out["weights"] = asJson(shown());
    }
    json presets = json::array();
    std::string error;
    if (const auto *set = r.GetExpressions(i, error))
      for (const auto &preset : set->expressions)
        presets.push_back({{"name", preset.name}, {"weights", asJson(preset.morphs)}});
    else if (!mesh.faceSettings.expressions.empty())
      out["expressionsError"] = error;
    out["expressionsFile"] = mesh.faceSettings.expressions;
    out["expressions"] = std::move(presets);
    const auto body = r.GetBodyStatus(i);
    out["animation"] = {{"clip", body.clip}, {"playing", body.playing},
                        {"source", body.scripted ? "script" : body.clip.empty() ? "none" : "component"},
                        {"time", body.time}, {"length", body.length},
                        {"crossfade", mesh.body.Blend()}, {"speed", mesh.bodySpeed}};
    if (!mesh.animationError.empty())
      out["animation"]["error"] = mesh.animationError;
    return out;
  };
  if (name == "get_character_state") {
    bool nonZeroOnly = false;
    if (!Optional(args, "nonZeroOnly", nonZeroOnly))
      return Error("nonZeroOnly must be a boolean");
    return state(true, nonZeroOnly);
  }

  const bool stopped = builder.IsStopped();
  float duration = name == "play_character_animation" ? 0.25f : 0.0f;
  std::string easingName = "easeInOut";
  if (!Optional(args, "duration", duration) || duration < 0 || duration > 60)
    return Error("duration must be 0..60 seconds");
  if (!Optional(args, "easing", easingName))
    return Error("easing must be a string");
  int easing = -1;
  for (int k = 0; k < (int)std::size(kFaceEasingNames); ++k)
    if (easingName == kFaceEasingNames[k])
      easing = k;
  if (easing < 0)
    return Error("easing must be linear, easeIn, easeOut or easeInOut");
  // Name -> weight, checked against the model.
  const auto readWeights = [&](const json &from, std::vector<std::pair<std::string, float>> &out) {
    if (!from.is_object())
      return std::string("weights must be an object of blend shape: 0..1");
    for (const auto &[morph, weight] : from.items()) {
      const int found = FindMorph(r.meshes3d[i].morphs, morph);
      if (found < 0)
        return "Unknown blend shape '" + morph + "'; see get_character_state";
      if (!weight.is_number() || weight.get<double>() < 0 || weight.get<double>() > 1)
        return "The weight of '" + morph + "' must be 0..1";
      out.emplace_back(r.meshes3d[i].morphs[(size_t)found].name, weight.get<float>());
    }
    return std::string();
  };

  if (name == "set_blend_shapes") {
    if (const std::string bad = UnknownKey(args, {"index", "weights", "duration", "easing",
                                                  "reset", "save"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    bool reset = false, save = false;
    if (!Optional(args, "reset", reset) || !Optional(args, "save", save))
      return Error("reset and save must be booleans");
    std::vector<std::pair<std::string, float>> weights;
    if (args.contains("weights"))
      if (const std::string bad = readWeights(args["weights"], weights); !bad.empty())
        return Error(bad);
    if (save && SceneStructureLocked())
      return Error("save needs the stopped editor");
    BeginCharacterPreview(i, false);
    auto &mesh = r.meshes3d[i];
    if (save)
      duration = 0;
    if (reset)
      mesh.face.Clear(duration, (FaceEasing)easing);
    for (const auto &[morph, weight] : weights)
      mesh.face.Blend(FindMorph(mesh.morphs, morph), weight, duration, (FaceEasing)easing);
    if (!stopped || duration <= 0)
      r.RefreshMesh3DFace(i); // also while the game is paused
    if (save) {
      mesh.faceSettings.weights = shown();
      RecordEditorHistory();
    }
    json out = state(false, false);
    out["saved"] = save;
    out["note"] = save ? "Starting face set; call save_scene to keep it"
                  : stopped ? "Preview only; pass save=true to keep it"
                            : "Lasts until Stop";
    return out;
  }
  if (name == "set_expression") {
    std::string expression, error;
    if (!Optional(args, "name", expression) || !args.contains("name"))
      return Error("name is required (\"\" = the saved face)");
    BeginCharacterPreview(i, false);
    if (expression.empty())
      r.meshes3d[i].face.Clear(duration, (FaceEasing)easing);
    else if (!r.SetExpression(i, expression, duration, (FaceEasing)easing, error))
      return Error(error);
    if (!stopped || duration <= 0)
      r.RefreshMesh3DFace(i);
    return state(false, false);
  }
  if (name == "edit_expression_presets") {
    if (const std::string bad = UnknownKey(args, {"index", "path", "starter", "presets",
                                                  "saveCurrentAs", "remove"});
        !bad.empty())
      return Error("Unknown argument '" + bad + "'");
    if (r.meshes3d[i].morphs.empty())
      return Error("The model has no blend shapes");
    std::string path, current, error;
    bool starter = false;
    if (!Optional(args, "path", path) || !Optional(args, "saveCurrentAs", current) ||
        !Optional(args, "starter", starter))
      return Error("Invalid argument type");
    // Start from the file that will be written, when it exists.
    ExpressionSet set;
    const std::string source = path.empty() ? r.meshes3d[i].faceSettings.expressions : path;
    if (!source.empty()) {
      std::string absolute, relative;
      if (!ResolveAnimationAsset(projectHandler.projectPath, source, true, absolute, relative, error))
        return Error(error);
      if (!IsExpressionPath(source))
        return Error(std::string("path must end with ") + kExpressionExtension);
      if (std::filesystem::exists(absolute) && !LoadExpressions(absolute, set, error))
        return Error(error); // never overwrite a file that cannot be read
    }
    const auto put = [&](ExpressionPreset preset) {
      if (auto *existing = set.Find(preset.name))
        *existing = std::move(preset);
      else
        set.expressions.push_back(std::move(preset));
    };
    if (starter)
      for (auto &preset : StarterExpressions(r.meshes3d[i].morphs).expressions)
        if (!set.Find(preset.name))
          put(std::move(preset));
    if (const auto it = args.find("presets"); it != args.end()) {
      if (!it->is_array())
        return Error("presets must be an array");
      for (const auto &item : *it) {
        ExpressionPreset preset;
        if (!item.is_object() || !Optional(item, "name", preset.name) || preset.name.empty() ||
            !item.contains("weights"))
          return Error("Each preset needs a name and weights");
        if (const std::string bad = readWeights(item["weights"], preset.morphs); !bad.empty())
          return Error(preset.name + ": " + bad);
        put(std::move(preset));
      }
    }
    if (!current.empty())
      put({current, shown()});
    if (const auto it = args.find("remove"); it != args.end()) {
      if (!it->is_array())
        return Error("remove must be an array of names");
      for (const auto &item : *it) {
        if (!item.is_string() || !set.Find(item.get<std::string>()))
          return Error("remove: no expression " + item.dump());
        std::erase_if(set.expressions, [&](const ExpressionPreset &preset) {
          return preset.name == item.get<std::string>();
        });
      }
    }
    const std::string before = r.meshes3d[i].faceSettings.expressions;
    if (!SaveCharacterExpressions(i, set, path, error))
      return Error(error);
    PushMessage("[INFO] Expression presets " + r.meshes3d[i].faceSettings.expressions +
                " saved via MCP");
    json out = state(false, false);
    out["assigned"] = before != r.meshes3d[i].faceSettings.expressions;
    if (out["assigned"])
      out["note"] = "The object now uses this file; call save_scene to keep that";
    return out;
  }
  // play_character_animation
  std::string action, clip, error;
  bool loop = true;
  float speed = r.meshes3d[i].bodySpeed;
  if (!Optional(args, "action", action) || !Optional(args, "clip", clip) ||
      !Optional(args, "loop", loop) || !Optional(args, "speed", speed) || speed < 0 || speed > 10)
    return Error("Invalid argument (speed is 0..10)");
  if (r.meshes3d[i].skeleton.empty())
    return Error("The object has no bones to animate");
  if (action == "stop") {
    r.StopBodyClip(i, duration);
    if (stopped && characterPreview.target == r.meshes3d[i].objectId && duration <= 0)
      EndCharacterPreview();
  } else if (action == "play" || action == "crossfade") {
    if (clip.empty())
      return Error("clip is required");
    BeginCharacterPreview(i, false, true);
    if (!r.PlayBodyClip(i, clip, loop, action == "play" ? 0.0f : duration, error))
      return Error(error);
  } else {
    return Error("action must be play, crossfade or stop");
  }
  r.meshes3d[i].bodySpeed = speed;
  return state(false, false);
}

ilmeee::net::json MainWindow::BuildSpectatorReport(
    const SpectatorCaptureJob &job) {
  const auto &r = *sceneRenderer;
  const size_t count = r.GetMesh3DCount();
  json visible = json::array();
  json offscreen = json::array();

  struct Entry {
    float distance;
    json data;
  };
  std::vector<Entry> visEntries, offEntries;

  const auto objectState = [&](size_t i) -> json {
    const auto &m = r.meshes3d[i];
    json state = json::object();
    if (HasAnimation(m) || m.poseActive) {
      json anim = {{"enabled", m.animation.enabled},
                   {"clip", m.animation.clip},
                   {"controller", m.animation.controller},
                   {"time", m.animationTime},
                   {"speed", m.animation.speed},
                   {"loop", m.animation.loop}};
      if (!m.animation.controller.empty() &&
          m.locomotion.loadedPath == m.animation.controller) {
        anim["locomotionState"] =
            ilmeee::LocomotionName(m.locomotion.player.State());
        anim["measuredSpeed"] = m.locomotion.measuredSpeed;
      }
      if (!m.animationError.empty())
        anim["error"] = m.animationError;
      if (m.body.Active()) { // PlayAnimation/CrossFade, over the component
        anim["scriptClip"] = m.body.Clip();
        anim["scriptClipTime"] = m.body.Time();
        anim["scriptClipFinished"] = m.body.Finished();
      }
      state["animation"] = std::move(anim);
    }
    if (!m.face.Expression().empty())
      state["expression"] = m.face.Expression();
    if (m.springBones.enabled)
      state["springBones"] = true;
    if (m.hasPhysics) {
      state["physics"] = {{"velocity", Array(m.velocity)},
                          {"isKinematic", m.isKinematic},
                          {"useGravity", m.useGravity}};
    }
    if (HasMovement(m)) {
      state["movement"] = {{"script", m.movementScript},
                           {"speed", m.movementSpeed}};
    }
    if (m.dialog.enabled) {
      const bool talking = dialogSystem.Owner() == m.objectId;
      json d = {{"talking", talking}};
      if (talking) {
        d["lineIndex"] = dialogSystem.LineIndex();
        if (const auto *line = dialogSystem.CurrentLine()) {
          d["speaker"] = line->speaker;
          d["line"] = line->text;
        }
      }
      state["dialog"] = std::move(d);
    }
    if (m.audio.enabled) {
      state["audio"] = {{"clip", m.audio.clip},
                        {"playing", media.IsAudioPlaying(r, i)},
                        {"volume", m.audio.volume},
                        {"bus", ilmeee::kAudioBusIds[m.audio.bus]},
                        {"pitch", m.audio.fx.pitch}, {"lowPass", m.audio.fx.lowPass},
                        {"highPass", m.audio.fx.highPass}, {"reverb", m.audio.fx.reverb}};
    }
    if (m.video.enabled) {
      state["video"] = {{"clip", m.video.clip},
                        {"playing", media.IsVideoPlaying(r, i)}};
    }
    if (m.isWorldText) {
      state["text3d"] = {{"text", m.worldText.text},
                         {"visible", m.worldText.visible}};
    }
    if (!m.scripts.empty()) {
      json scripts = json::array();
      for (const auto &s : m.scripts)
        scripts.push_back({{"className", s.className}, {"enabled", s.enabled}});
      state["scripts"] = std::move(scripts);
    }
    return state;
  };

  for (size_t i = 0; i < count; ++i) {
    const auto &m = r.meshes3d[i];
    glm::vec3 wMin, wMax;
    ComputeWorldAabb(r, i, wMin, wMax);
    const glm::vec3 center = (wMin + wMax) * 0.5f;
    const float dist = glm::length(center - job.lastPos);
    const bool rendered =
        (job.overlays || !(m.isLight || m.isCamera || m.isAudioEmitter)) &&
        (!m.isWorldText || (m.worldText.visible && m.worldText.color.a > 0));

    float rect[4] = {0, 0, 0, 0};
    float coverage = 0.0f;
    const bool inView = ProjectWorldBoxToScreen(
        job.lastViewProj, wMin, wMax, job.width, job.height, rect, coverage);

    json entry = {{"index", i},
                  {"name", r.GetMesh3DName(i)},
                  {"kind", MeshKindName(r, i)},
                  {"worldPosition", Array(r.GetMesh3DWorldPosition(i))},
                  {"distance", dist},
                  {"rendered", rendered}};
    json state = objectState(i);
    if (!state.empty())
      entry["state"] = std::move(state);

    if (inView) {
      entry["screenRect"] = {rect[0], rect[1], rect[2], rect[3]};
      entry["normalizedRect"] = {rect[0] / job.width, rect[1] / job.height,
                                 rect[2] / job.width, rect[3] / job.height};
      entry["screenCenter"] = {(rect[0] + rect[2]) * 0.5f,
                               (rect[1] + rect[3]) * 0.5f};
      entry["screenCoverage"] = coverage;
      visEntries.push_back({dist, std::move(entry)});
    } else {
      entry["directionFromCamera"] =
          DirectionFromCamera(job.lastPos, job.lastFwd, center);
      offEntries.push_back({dist, std::move(entry)});
    }
  }

  auto byDist = [](const Entry &a, const Entry &b) {
    return a.distance < b.distance;
  };
  std::sort(visEntries.begin(), visEntries.end(), byDist);
  std::sort(offEntries.begin(), offEntries.end(), byDist);
  for (auto &e : visEntries)
    visible.push_back(std::move(e.data));
  for (auto &e : offEntries)
    offscreen.push_back(std::move(e.data));

  json activeDialog = nullptr;
  if (dialogSystem.IsTalking()) {
    int ownerIdx = -1;
    std::string ownerName;
    for (size_t i = 0; i < count; ++i) {
      if (r.meshes3d[i].objectId == dialogSystem.Owner()) {
        ownerIdx = static_cast<int>(i);
        ownerName = r.GetMesh3DName(i);
        break;
      }
    }
    activeDialog = {{"objectIndex", ownerIdx},
                    {"name", ownerName},
                    {"lineIndex", dialogSystem.LineIndex()}};
    if (const auto *line = dialogSystem.CurrentLine()) {
      activeDialog["speaker"] = line->speaker;
      activeDialog["line"] = line->text;
    }
  }

  LoadGameUiForProject();
  json visibleUi = json::array();
  if (hasGameUiCanvas) {
    for (const auto &e : gameUi.elements) {
      if (!e.visible)
        continue;
      visibleUi.push_back({{"name", e.id},
                           {"type", UiTypeName(e.kind)},
                           {"text", e.text},
                           {"action", e.action}});
    }
  }

  const char *playState = builder.IsPlaying() ? "playing"
                          : builder.IsPaused() ? "paused"
                                               : "stopped";
  return {{"playState", playState},
          {"view", job.viewMode},
          {"width", job.width},
          {"height", job.height},
          {"overlays", job.overlays},
          {"bloom", job.applyBloom},
          {"postProcess", job.applyPostProcess},
          {"camera",
           {{"position", Array(job.lastPos)},
            {"forward", Array(job.lastFwd)},
            {"yaw", job.lastYaw},
            {"pitch", job.lastPitch},
            {"fov", job.lastFov}}},
          {"objectCount", count},
          {"visibleObjects", std::move(visible)},
          {"offscreenObjects", std::move(offscreen)},
          {"activeDialog", std::move(activeDialog)},
          {"visibleUiElements", std::move(visibleUi)}};
}

ilmeee::net::json MainWindow::FinishSpectatorCapture(SpectatorCaptureJob &job) {
  if (job.frames.empty())
    return Error("No spectator frames captured");

  json out = BuildSpectatorReport(job);
  json mcpImages = json::array();
  std::vector<unsigned char> pngBytes;

  if (job.frames.size() == 1) {
    pngBytes =
        ilmeee::raster::EncodePng(job.frames[0], job.width, job.height);
    if (pngBytes.empty())
      return Error("Failed to encode spectator PNG");
    mcpImages.push_back(
        {{"data", Base64Bytes(pngBytes)}, {"mimeType", "image/png"}});
  } else {
    const int cols = std::min(4, static_cast<int>(job.frames.size()));
    std::vector<std::string> labels;
    labels.reserve(job.frames.size());
    for (size_t i = 0; i < job.frames.size(); ++i) {
      char buf[32];
      const float t = i < job.frameTimes.size() ? job.frameTimes[i] : 0.0f;
      std::snprintf(buf, sizeof(buf), "#%zu %.2fs", i + 1, t);
      labels.emplace_back(buf);
    }
    int sheetW = 0, sheetH = 0;
    const int labelScale = job.width >= 240 ? 2 : 1;
    const std::vector<unsigned char> sheetRgba =
        ilmeee::raster::BuildContactSheet(job.frames, job.width, job.height,
                                          cols, labels, sheetW, sheetH,
                                          labelScale);
    pngBytes = ilmeee::raster::EncodePng(sheetRgba, sheetW, sheetH);
    if (pngBytes.empty())
      return Error("Failed to encode spectator contact-sheet PNG");

    const int delayCs =
        std::clamp(static_cast<int>(std::lround(100.0f / job.fps)), 2, 65535);
    const std::vector<unsigned char> gifBytes =
        ilmeee::EncodeGif(job.frames, job.width, job.height, delayCs);
    if (gifBytes.empty())
      return Error("Failed to encode spectator GIF");
    if (!job.gifAbsPath.empty()) {
      std::string writeErr;
      if (!WriteBinarySafe(job.gifAbsPath, gifBytes, writeErr))
        return Error(writeErr);
    }
    out["frames"] = job.frames.size();
    out["duration"] = job.elapsed;
    out["fps"] = job.fps;
    out["sheetWidth"] = sheetW;
    out["sheetHeight"] = sheetH;
    out["columns"] = cols;
    out["rows"] = (static_cast<int>(job.frames.size()) + cols - 1) / cols;
    out["sheetTimes"] = job.frameTimes;
    out["gifPath"] = job.gifRelPath;
    out["gifBytes"] = gifBytes.size();
    out["visionFormat"] = job.visionFormat;

    if (job.visionFormat == "sheet" || job.visionFormat == "both") {
      mcpImages.push_back(
          {{"data", Base64Bytes(pngBytes)}, {"mimeType", "image/png"}});
    }
    if (job.visionFormat == "gif" || job.visionFormat == "both") {
      mcpImages.push_back(
          {{"data", Base64Bytes(gifBytes)}, {"mimeType", "image/gif"}});
    }
  }

  if (!job.saveAbsPath.empty()) {
    std::string writeErr;
    if (!WriteBinarySafe(job.saveAbsPath, pngBytes, writeErr))
      return Error(writeErr);
    out["savedPath"] = job.saveRelPath;
  }

  out["_mcpImages"] = std::move(mcpImages);
  return out;
}

void MainWindow::StartAnimationPreviewAsync(
    const ilmeee::net::json &args, ilmeee::net::McpServer::AsyncReply reply) {
  if (!args.is_object()) {
    reply(Error("Arguments must be an object"));
    return;
  }
  if (const std::string bad = UnknownKey(
          args, {"index", "path", "model", "controllerState", "moveSpeed",
                 "start", "duration", "fps", "size", "yaw", "pitch", "physics",
                 "sheetFrames", "sheetColumns", "gifPath", "visionFormat"});
      !bad.empty()) {
    reply(Error("Unknown argument '" + bad + "'"));
    return;
  }
  if (mcpPreviewRunning.load()) {
    reply(Error("Another animation preview render is already in progress"));
    return;
  }
  if (mcpPreviewThread.joinable())
    mcpPreviewThread.join();

  ilmeee::AnimationPreviewRequest req;
  req.yaw = 25.0f;
  req.pitch = 10.0f;

  std::string modelRel;
  std::string defaultAsset;
  std::vector<ilmeee::SkeletonBone> sceneSkeleton;
  bool hasSceneObject = false;

  if (args.contains("index")) {
    size_t idx = 0;
    if (!sceneRenderer ||
        !Index(args, "index", sceneRenderer->GetMesh3DCount(), idx)) {
      reply(Error("Invalid object index"));
      return;
    }
    const auto &mesh = sceneRenderer->meshes3d[idx];
    if (mesh.skeleton.empty() ||
        ilmeee::ModelExtension(mesh.path) != ".pmx") {
      reply(Error(
          "preview_animation requires a skinned PMX object (for non-skeletal "
          "object motion during Play mode, use spectate_world with frames > 1)"));
      return;
    }
    hasSceneObject = true;
    req.modelPath = mesh.path;
    modelRel = ProjectMediaPath(projectHandler.projectPath, mesh.path);
    req.springBones = mesh.springBones;
    sceneSkeleton = mesh.skeleton;
    for (const auto &sm : mesh.submeshes)
      req.textureOverrides.push_back(sm.texturePath);
    defaultAsset = !mesh.animation.controller.empty()
                       ? mesh.animation.controller
                       : mesh.animation.clip;
  } else if (args.contains("model")) {
    std::string rawModel;
    if (!Optional(args, "model", rawModel) || rawModel.empty()) {
      reply(Error("model must be a non-empty .pmx path"));
      return;
    }
    std::string err;
    if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, rawModel,
                                       false, req.modelPath, modelRel, err)) {
      reply(Error(err));
      return;
    }
    if (ilmeee::ModelExtension(req.modelPath) != ".pmx") {
      reply(Error("model must be a .pmx file"));
      return;
    }
  } else {
    reply(Error("Provide index (a skinned PMX scene object) or model (.pmx path)"));
    return;
  }

  std::string rawPath = defaultAsset;
  if (!Optional(args, "path", rawPath) || rawPath.empty()) {
    reply(Error("path (.ilmeeeanim/.vmd/.ilmeeecontroller) is required when the "
                "object has no assigned animation"));
    return;
  }
  std::string animAbs, animRel, err;
  if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, rawPath, false,
                                     animAbs, animRel, err)) {
    reply(Error(err));
    return;
  }

  if (!Optional(args, "start", req.start) ||
      !Optional(args, "duration", req.duration) ||
      !Optional(args, "fps", req.fps) || !Optional(args, "yaw", req.yaw) ||
      !Optional(args, "pitch", req.pitch) ||
      !Optional(args, "physics", req.physics)) {
    reply(Error("Invalid animation preview parameter type"));
    return;
  }
  if (req.start < 0.0f || req.start > 3600.0f ||
      (args.contains("duration") && (req.duration < 0.1f || req.duration > 12.0f)) ||
      req.fps < 4.0f || req.fps > 30.0f || req.yaw < -360.0f ||
      req.yaw > 360.0f || req.pitch < -80.0f || req.pitch > 80.0f) {
    reply(Error("Parameter out of range (start 0..3600, duration 0.1..12, "
                "fps 4..30, yaw -360..360, pitch -80..80)"));
    return;
  }
  if (args.contains("size")) {
    size_t sz = 256;
    if (!Index(args, "size", 513, sz) || sz < 64) {
      reply(Error("size must be 64..512"));
      return;
    }
    req.size = static_cast<int>(sz);
  }
  if (args.contains("sheetFrames")) {
    size_t sf = 8;
    if (!Index(args, "sheetFrames", 17, sf) || sf < 1) {
      reply(Error("sheetFrames must be 1..16"));
      return;
    }
    req.sheetFrames = static_cast<int>(sf);
  }
  if (args.contains("sheetColumns")) {
    size_t sc = 4;
    if (!Index(args, "sheetColumns", 9, sc) || sc < 1) {
      reply(Error("sheetColumns must be 1..8"));
      return;
    }
    req.sheetColumns = static_cast<int>(sc);
  }

  std::string visionFormat = "sheet";
  if (!Optional(args, "visionFormat", visionFormat) ||
      (visionFormat != "sheet" && visionFormat != "gif" &&
       visionFormat != "both")) {
    reply(Error("visionFormat must be sheet, gif or both"));
    return;
  }

  std::string rawGifPath;
  if (!Optional(args, "gifPath", rawGifPath)) {
    reply(Error("gifPath must be a string"));
    return;
  }
  std::string gifRel;
  if (!rawGifPath.empty()) {
    if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, rawGifPath,
                                       true, req.gifPath, gifRel, err)) {
      reply(Error(err));
      return;
    }
    if (LowerExt(req.gifPath) != ".gif") {
      reply(Error("gifPath must end with .gif"));
      return;
    }
  } else {
    const std::string defRel =
        ".ilmeee/previews/" +
        SanitizeSlug(std::filesystem::path(animRel).stem().string(), "anim") +
        ".gif";
    if (!ilmeee::ResolveAnimationAsset(projectHandler.projectPath, defRel, true,
                                       req.gifPath, gifRel, err)) {
      reply(Error(err));
      return;
    }
  }
  req.encodeGif = true;

  std::string ctrlState;
  float moveSpeed = -1.0f;
  const bool hasMoveSpeed = args.contains("moveSpeed");
  if (!Optional(args, "controllerState", ctrlState) ||
      (hasMoveSpeed &&
       (!Optional(args, "moveSpeed", moveSpeed) || moveSpeed < 0.0f ||
        moveSpeed > 100.0f))) {
    reply(Error("Invalid controllerState or moveSpeed"));
    return;
  }
  if (!ctrlState.empty() && ctrlState != "idle" && ctrlState != "walk" &&
      ctrlState != "run") {
    reply(Error("controllerState must be idle, walk or run"));
    return;
  }

  std::string resolvedState;
  if (ilmeee::IsAnimationPath(animAbs)) {
    if (!ilmeee::LoadAnimationClip(animAbs, req.clip, err)) {
      reply(Error(err));
      return;
    }
  } else if (ilmeee::IsAnimationControllerPath(animAbs)) {
    ilmeee::AnimationController ctrl;
    std::array<ilmeee::AnimationClip, 3> clips;
    if (!ilmeee::LoadAnimationController(animAbs, ctrl, err) ||
        !ilmeee::LoadControllerClips(animAbs, ctrl, clips, err)) {
      reply(Error(err));
      return;
    }
    if (!hasSceneObject) {
      pmx::PMXModel pmxModel;
      if (!pmx::LoadPMX(req.modelPath, pmxModel)) {
        reply(Error("Failed to load PMX model for controller preview"));
        return;
      }
      sceneSkeleton = ilmeee::SkeletonFromPmx(pmxModel);
    }
    float simSpeed = 0.0f;
    if (hasMoveSpeed) {
      simSpeed = moveSpeed;
    } else {
      if (ctrlState.empty())
        ctrlState = !ctrl.walk.empty() ? "walk" : "idle";
      simSpeed = (ctrlState == "run")    ? ctrl.runSpeed
                 : (ctrlState == "walk") ? ctrl.walkSpeed
                                         : 0.0f;
    }
    const size_t clipIdx =
        simSpeed > (ctrl.walkSpeed + ctrl.runSpeed) * 0.5f && !ctrl.run.empty()
            ? 2
            : (simSpeed > ctrl.idleThreshold * 1.5f && !ctrl.walk.empty() ? 1
                                                                          : 0);
    const float bakedDuration =
        (req.duration > 0.0f)
            ? req.duration
            : std::clamp(clips[clipIdx].duration, 0.5f, 4.0f);
    const float bakeFps = std::max(24.0f, req.fps);
    const int bakeSamples =
        std::clamp(static_cast<int>(std::lround(bakedDuration * bakeFps)), 2,
                   300);

    ilmeee::LocomotionPlayer player;
    ilmeee::AnimationClip baked;
    baked.name = ctrlState.empty() ? "Controller Preview" : ctrlState;
    baked.duration = bakedDuration;
    baked.fps = bakeFps;
    // Prime state immediately so the preview doesn't blend from rest pose.
    const ilmeee::AnimationClip firstPose =
        player.Update(sceneSkeleton, ctrl, clips, simSpeed, 0.0f, 1.0f);
    resolvedState = ilmeee::LocomotionName(player.State());
    std::unordered_map<std::string, size_t> trackIndex;
    for (int s = 0; s < bakeSamples; ++s) {
      const float t =
          bakedDuration * static_cast<float>(s) / static_cast<float>(bakeSamples - 1);
      const float dt = s == 0 ? 0.0f : bakedDuration / static_cast<float>(bakeSamples - 1);
      const ilmeee::AnimationClip pose =
          s == 0 ? firstPose
                 : player.Update(sceneSkeleton, ctrl, clips, simSpeed, dt, 1.0f);
      for (const auto &pt : pose.tracks) {
        if (pt.keys.empty())
          continue;
        auto [it, inserted] = trackIndex.emplace(pt.bone, baked.tracks.size());
        if (inserted)
          baked.tracks.push_back({pt.bone, {}});
        ilmeee::BoneKeyframe k = pt.keys.front();
        k.time = t;
        baked.tracks[it->second].keys.push_back(k);
      }
    }
    req.clip = std::move(baked);
    req.start = 0.0f;
    req.duration = bakedDuration;
  } else {
    reply(Error("path must be .ilmeeeanim, .vmd, or .ilmeeecontroller"));
    return;
  }

  mcpPreviewRunning = true;
  mcpPreviewThread = std::thread(
      [this, req = std::move(req), animRel, modelRel, gifRel, visionFormat,
       resolvedState, reply = std::move(reply)]() mutable {
        ilmeee::AnimationPreviewResult res;
        std::string renderErr;
        if (!ilmeee::RenderAnimationPreview(req, res, renderErr)) {
          mcpPreviewRunning = false;
          reply(Error(renderErr));
          return;
        }
        json out = {{"path", animRel},
                    {"model", modelRel},
                    {"start", req.start},
                    {"duration", res.duration},
                    {"fps", req.fps},
                    {"size", req.size},
                    {"frames", res.frames},
                    {"sheetWidth", res.sheetWidth},
                    {"sheetHeight", res.sheetHeight},
                    {"columns", res.columns},
                    {"rows", res.rows},
                    {"sheetTimes", res.sheetTimes},
                    {"matchedTracks", res.matchedTracks},
                    {"totalTracks", res.totalTracks},
                    {"unmatchedBones", res.unmatchedBones},
                    {"physics", req.physics && req.springBones.enabled},
                    {"gifPath", gifRel},
                    {"gifBytes", res.gifBytes},
                    {"renderSeconds", res.seconds},
                    {"visionFormat", visionFormat}};
        if (!resolvedState.empty())
          out["controllerState"] = resolvedState;

        json mcpImages = json::array();
        if (visionFormat == "sheet" || visionFormat == "both") {
          mcpImages.push_back({{"data", Base64Bytes(res.sheetPng)},
                               {"mimeType", "image/png"}});
        }
        if ((visionFormat == "gif" || visionFormat == "both") &&
            !res.gifData.empty()) {
          mcpImages.push_back({{"data", Base64Bytes(res.gifData)},
                               {"mimeType", "image/gif"}});
        }
        out["_mcpImages"] = std::move(mcpImages);
        mcpPreviewRunning = false;
        reply(std::move(out));
      });
}

void MainWindow::HandleMcpToolAsync(const std::string &name,
                                    const ilmeee::net::json &args,
                                    ilmeee::net::McpServer::AsyncReply reply) {
  if (name == "preview_animation") {
    StartAnimationPreviewAsync(args, std::move(reply));
    return;
  }
  if (name == "spectate_world") {
    if (spectatorCapture.active) {
      reply(Error("A multi-frame spectate_world capture is already in progress"));
      return;
    }
    SpectatorCaptureJob job;
    std::string err;
    if (!PrepareSpectatorJob(args, job, err)) {
      reply(Error(err));
      return;
    }
    if (job.totalFrames == 1) {
      if (!CaptureSpectatorFrame(job, err)) {
        reply(Error(err));
        return;
      }
      reply(FinishSpectatorCapture(job));
      return;
    }
    spectatorCapture = std::move(job);
    spectatorCapture.active = true;
    spectatorCapture.reply = std::move(reply);
    spectatorCapture.elapsed = 0.0f;
    if (!CaptureSpectatorFrame(spectatorCapture, err)) {
      auto done = std::move(spectatorCapture.reply);
      spectatorCapture = {};
      done(Error(err));
      return;
    }
    spectatorCapture.nextCaptureTime =
        spectatorCapture.duration /
        static_cast<float>(spectatorCapture.totalFrames - 1);
    return;
  }
  reply(HandleMcpTool(name, args));
}

void MainWindow::StepSpectatorCapture(float deltaTime) {
  if (!spectatorCapture.active)
    return;
  spectatorCapture.elapsed += deltaTime;
  if (spectatorCapture.elapsed + 1e-4f < spectatorCapture.nextCaptureTime)
    return;

  std::string err;
  if (!CaptureSpectatorFrame(spectatorCapture, err)) {
    auto done = std::move(spectatorCapture.reply);
    spectatorCapture = {};
    done(Error(err));
    return;
  }
  if (static_cast<int>(spectatorCapture.frames.size()) >=
      spectatorCapture.totalFrames) {
    auto done = std::move(spectatorCapture.reply);
    json result = FinishSpectatorCapture(spectatorCapture);
    spectatorCapture = {};
    done(std::move(result));
    return;
  }
  spectatorCapture.nextCaptureTime =
      spectatorCapture.duration *
      static_cast<float>(spectatorCapture.frames.size()) /
      static_cast<float>(spectatorCapture.totalFrames - 1);
}

ilmeee::net::json MainWindow::HandleMcpResourceList() {
  const auto opts =
      ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath);
  return ilmeee::ListScriptingApiResources(opts.sdkInclude);
}

ilmeee::net::json MainWindow::HandleMcpResourceRead(const std::string &uri) {
  const auto opts =
      ilmeee::DefaultScriptCompileOptions(projectHandler.projectPath);
  return ilmeee::ReadScriptingApiResource(uri, opts.sdkInclude,
                                          ilmeee::MovementScriptNames());
}

void MainWindow::CancelMcpAsyncJobs() {
  if (spectatorCapture.active) {
    auto done = std::move(spectatorCapture.reply);
    spectatorCapture = {};
    if (done)
      done(Error("Editor shutting down"));
  }
  if (mcpPreviewThread.joinable())
    mcpPreviewThread.join();
}
