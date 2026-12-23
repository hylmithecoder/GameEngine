// The one list of 3D model formats the engine imports. Everything that asks
// "is this a model?" (scene loading, Asset Explorer, drag & drop, MCP tools,
// thumbnails, packaging) goes through here, so a new format is added once.
#pragma once

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>

namespace ilmeee {

inline std::string ModelExtension(const std::string &path) {
  std::string e = std::filesystem::path(path).extension().string();
  std::transform(e.begin(), e.end(), e.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return e;
}

// .pmx (MMD), .fbx, .obj, .gltf / .glb (glTF 2.0), .vrm (a .glb humanoid avatar)
inline bool IsModelPath(const std::string &path) {
  const std::string e = ModelExtension(path);
  return e == ".pmx" || e == ".fbx" || e == ".obj" || e == ".gltf" || e == ".glb" ||
         e == ".vrm";
}

// For messages and tool descriptions.
inline const char *ModelFormatList() { return ".pmx/.fbx/.obj/.gltf/.glb/.vrm"; }

} // namespace ilmeee
