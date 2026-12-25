// Stable identity of a project: `projectId` in <project>/.ilmeee/project.json.
//
// Made once (UUID v4) the first time the Hub or the editor sees the project,
// then travels with it (the file is part of the synced project files and of
// git). A project shared as a workspace on several servers — the online one
// and a LAN one — is the same workspace everywhere because of this id: the
// server stores it with the room (room.join project_id), the Hub uses it to
// find the local folder of a workspace, and the editor keys its sync bases
// on it. Folder name and room name may differ between devices; the id not.
//
// Header-only so the Hub, the editor and tests use it without build changes.
#pragma once

#include "../../vendor/nlohmann/json.hpp"

#include <cctype>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

namespace ilmeee {

inline std::string NewProjectId() {
  std::random_device rd;
  std::mt19937_64 gen((static_cast<std::uint64_t>(rd()) << 32) ^ rd());
  unsigned char b[16];
  for (int i = 0; i < 16; i += 8) {
    const std::uint64_t v = gen();
    for (int k = 0; k < 8; ++k)
      b[i + k] = static_cast<unsigned char>(v >> (k * 8));
  }
  b[6] = static_cast<unsigned char>((b[6] & 0x0F) | 0x40); // version 4
  b[8] = static_cast<unsigned char>((b[8] & 0x3F) | 0x80); // RFC 4122 variant
  char out[37];
  std::snprintf(out, sizeof out,
                "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0],
                b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12],
                b[13], b[14], b[15]);
  return out;
}

// Same rule as the server (valid_project_id): 1-64 of [A-Za-z0-9_-].
inline bool ValidProjectId(const std::string &id) {
  if (id.empty() || id.size() > 64)
    return false;
  for (unsigned char c : id)
    if (!(std::isalnum(c) || c == '-' || c == '_'))
      return false;
  return true;
}

inline std::filesystem::path ProjectMetaPath(const std::filesystem::path &project) {
  return project / ".ilmeee" / "project.json";
}

// The project's id, or "" when it has none (or the file is unreadable).
inline std::string ReadProjectId(const std::filesystem::path &project) {
  std::ifstream in(ProjectMetaPath(project), std::ios::binary);
  if (!in)
    return {};
  const auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_object())
    return {};
  auto it = j.find("projectId");
  if (it == j.end() || !it->is_string())
    return {};
  std::string id = it->get<std::string>();
  return ValidProjectId(id) ? id : std::string();
}

// The scene a game starts in: `startScene` in the same file, picked in the
// editor ("Set as Start Scene"). Falls back to scenes/main.ilmeeescene, also
// when the chosen file is gone.
inline std::string ReadProjectStartScene(const std::filesystem::path &project) {
  const std::string fallback = "scenes/main.ilmeeescene";
  std::ifstream in(ProjectMetaPath(project), std::ios::binary);
  if (!in)
    return fallback;
  const auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_object())
    return fallback;
  const auto it = j.find("startScene");
  if (it == j.end() || !it->is_string())
    return fallback;
  const std::string scene = it->get<std::string>();
  const std::filesystem::path path =
      std::filesystem::path(std::u8string(scene.begin(), scene.end())).lexically_normal();
  std::error_code ec;
  if (path.empty() || path.is_absolute() || path.has_root_name() || *path.begin() == ".." ||
      path.extension() != ".ilmeeescene" ||
      !std::filesystem::is_regular_file(project / path, ec))
    return fallback;
  const std::u8string text = path.generic_u8string();
  return std::string(text.begin(), text.end());
}

// 2D or 3D project: `dimension` ("2d" / "3d") in the same file, picked in the
// Hub's New Project dialog. Projects from before it existed are 3D.
inline bool ReadProjectIs2D(const std::filesystem::path &project) {
  std::ifstream in(ProjectMetaPath(project), std::ios::binary);
  if (!in)
    return false;
  const auto j = nlohmann::json::parse(in, nullptr, false);
  if (!j.is_object())
    return false;
  const auto it = j.find("dimension");
  return it != j.end() && it->is_string() && it->get<std::string>() == "2d";
}

namespace detail {
// Set one key of project.json, keeping the others. Written to a temp file +
// rename (a full disk must not leave a truncated project.json).
inline bool SetProjectMeta(const std::filesystem::path &project,
                           const char *key, const std::string &value) {
  const std::filesystem::path file = ProjectMetaPath(project);
  nlohmann::json j = nlohmann::json::object();
  if (std::ifstream in(file, std::ios::binary); in) {
    auto old = nlohmann::json::parse(in, nullptr, false);
    if (old.is_object())
      j = std::move(old);
  }
  j[key] = value;
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::filesystem::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump(2);
    out.flush();
    if (!out) {
      std::filesystem::remove(tmp, ec);
      return false;
    }
  }
  std::filesystem::rename(tmp, file, ec);
  if (ec) {
    std::filesystem::remove(tmp, ec);
    return false;
  }
  return true;
}
} // namespace detail

inline bool WriteProjectStartScene(const std::filesystem::path &project,
                                   const std::string &scene) {
  return !project.empty() && detail::SetProjectMeta(project, "startScene", scene);
}

inline bool WriteProjectIs2D(const std::filesystem::path &project, bool is2D) {
  return !project.empty() &&
         detail::SetProjectMeta(project, "dimension", is2D ? "2d" : "3d");
}

// The project's id; gives it one first when it has none. Other keys of
// project.json are kept. "" only when nothing can be written.
inline std::string EnsureProjectId(const std::filesystem::path &project) {
  if (project.empty())
    return {};
  if (std::string id = ReadProjectId(project); !id.empty())
    return id;
  const std::string id = NewProjectId();
  return detail::SetProjectMeta(project, "projectId", id) ? id : std::string();
}

} // namespace ilmeee
