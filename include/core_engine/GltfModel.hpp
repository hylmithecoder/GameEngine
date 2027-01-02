// glTF 2.0 (.gltf + .bin + images, or binary .glb) import via vendored cgltf.
//
// Renderer-independent: produces indexed triangles + one part per material,
// already in the engine's space. glTF is right-handed, Y-up, meters with a
// top-left UV origin -- the same conventions the engine uses -- so nothing is
// flipped or rescaled here; SceneRenderer applies its usual auto-fit.
//
// Node transforms are baked into the vertices. Skinned primitives are baked in
// the file's rest pose (joint world * inverse bind, as glTF specifies), so
// vertices and `skeleton` bind positions share one model space. Morph target
// deltas are in that space too. Embedded animations are ignored (reported in
// `warnings`). Textures embedded in a .glb (or as data: URIs) are written once
// to <UserDataRoot>/cache/gltf/<key>/ so the path-based TextureManager can load
// them. Files that need Draco / meshopt decompression are refused with a clear
// error rather than drawn wrong.
#pragma once

#include <core_engine/SkeletalAnimation.hpp>
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace ilmeee::gltf {

struct Vertex {
  glm::vec3 pos{0.0f};
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  glm::vec2 uv{0.0f}; // top-left origin (same as Vulkan)
  // Indices into Model::skeleton; weights sum to 1 when the model has a skin,
  // all zero otherwise.
  glm::ivec4 joints{0};
  glm::vec4 weights{0.0f};
};

// Offsets from the base mesh, aligned 1:1 with Model::vertices (zero where a
// primitive lacks the target). Targets with the same name in several
// primitives / meshes are merged.
struct MorphTarget {
  std::string name;
  std::vector<glm::vec3> positionDeltas;
  std::vector<glm::vec3> normalDeltas;
};

struct Part {
  std::string name;          // material name ("" if none)
  glm::vec4 baseColor{1.0f}; // base color factor (linear)
  std::string texturePath;   // absolute path of the base color image, "" = none
  // Texels with less alpha are holes; 0 = opaque. MASK uses the file's value;
  // BLEND is drawn as a cut-out too, which needs no sorting.
  float alphaCutoff = 0.0f;
  // Normal map and occlusion/roughness/metallic map, read only from materials
  // marked with `"extras": {"ilmeeeSurface": 1}` (the prop and environment
  // generators write it). Other files keep the look they always had.
  bool detailed = false;
  std::string normalPath, ormPath; // absolute, "" = none
  float normalScale = 1.0f, roughness = 1.0f, metallic = 1.0f, occlusion = 1.0f;
  uint32_t indexOffset = 0;
  uint32_t indexCount = 0;
};

struct Model {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<Part> parts;
  glm::vec3 boundsMin{0.0f}, boundsMax{0.0f};
  bool hasSkin = false;
  // Joints of every skin in use, each node once. parent = nearest ancestor that
  // is also a joint, -1 if there is none.
  std::vector<ilmeee::SkeletonBone> skeleton;
  std::vector<MorphTarget> morphTargets;
  std::vector<std::string> warnings; // features that were skipped
};

// True for .gltf / .glb / .vrm (case-insensitive).
bool IsGltfPath(const std::string &path);

// VRM 0.x avatars face -Z by specification; they are turned to +Z like VRM 1.0
// and every other model. Only the glTF part of a VRM is read (no MToon,
// expressions or VRM spring bones).
//
// Loads every mesh instance of the default scene (all scenes if none is
// marked default) with its node transform baked in.
bool Load(const std::string &path, Model &out, std::string &error);

// Files a .gltf needs besides itself: external buffers (.bin) and images,
// as {absolute source, path relative to the .gltf}. A .glb with everything
// embedded has none. Used to package / sync models.
struct Dependency {
  std::filesystem::path source;
  std::filesystem::path relative;
};
bool ListDependencies(const std::string &path, std::vector<Dependency> &out,
                      std::string &error);

} // namespace ilmeee::gltf
