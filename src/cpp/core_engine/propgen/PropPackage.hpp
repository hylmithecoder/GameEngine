#pragma once
#include "../../../../include/core_engine/EnvironmentGenerator.hpp"
#include "PropInternal.hpp"

namespace ilmeee::envgen::detail {

struct PackagePrimitive {
  std::string name; // material name and texture file suffix, "" = the prop itself
  std::vector<BakedVertex> verts;
  std::vector<uint32_t> tris;
  MaterialMaps maps;
  // Imported meshes instead use the image of their own file.
  std::string sourceTexture;
  glm::vec4 color{1.0f};
  float alphaCutoff = 0.0f;
};

// Writes <stem>.gltf/.bin and the textures; fills paths, bounds and counts.
bool WritePackage(const std::string &directory, const std::string &stem, const std::string &nodeName,
                  const std::vector<PackagePrimitive> &primitives, BakeResult &out, std::string &error);

// Builds and bakes one prop. The first primitive holds the generated parts,
// imported part meshes follow.
struct PropQuality {
  int textureSize = 0; // 0 = automatic
  int maxTexture = 2048;
  float lod = 1.0f;
};
bool BakePropPrimitives(const std::string &type, const PropSpec &spec, uint32_t seed, float wear, const std::string &projectRoot,
                        const PropQuality &quality, std::vector<PackagePrimitive> &out, std::string &error);

} // namespace ilmeee::envgen::detail
