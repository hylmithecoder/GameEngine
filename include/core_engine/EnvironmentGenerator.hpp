#pragma once
// Procedural 3D Environment & Prop GameObject generator: a compact JSON recipe
// is baked into a multi-material glTF 2.0 asset with tileable procedural PNG
// textures, ready to load into the scene with exact real-meter scale and
// Triangle Mesh Collision.
//
// BakeEnvironment writes, into one folder:
//   <stem>.gltf + <stem>.bin      merged mesh, one primitive per material
//   <stem>_<slot>.png             procedural tileable textures (256x256 RGB)
//   <stem>.ilmeeeenv.json         editable recipe, to modify and rebake in place
//
// Recipes carry a version. Files without one are version 1: plain boxes and
// colour textures, still baked by the original code, so assets made with it
// keep their look. Version 2 builds props from real parts with parameters and
// presets (PropGenerator.hpp) and writes <stem>[_<slot>]_albedo/_normal/_orm.png.
//
// Renderer-independent; no Vulkan or UI dependency.
#include "PropGenerator.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ilmeee::envgen {

inline constexpr const char *kRecipeSuffix = ".ilmeeeenv.json";

struct MaterialSpec {
  // concrete | plaster | brick | wood_plank | tile | metal_rust | asphalt |
  // grass | dirt | rock | bark | foliage | fabric
  std::string type = "concrete";
  std::string color;       // "#RRGGBB" override; empty = material default
  std::string accentColor; // "#RRGGBB" mortar/grain/trim tint; empty = auto
  float tileScale = 2.0f;  // metres per UV repeat
  float wear = 0.25f;      // 0..1 grime, cracks, rust, peeling
};

struct OpeningSpec {
  std::string wall = "north"; // north (-Z) | south (+Z) | east (+X) | west (-X)
  std::string type = "doorway"; // doorway | window | archway
  float offset = 0.0f;          // metres from wall center along wall axis
  float width = 1.25f;
  float height = 2.25f;
  float sillHeight = 0.0f;      // 0 for doorway/archway, ~0.95 for window
};

struct PropPlacement {
  // table | chair | crate | barrel | shelf | door | lamp_post | pillar |
  // stairs | tree | rock | fence | cabinet | bench | tombstone | archway
  std::string type = "crate";
  glm::vec3 position{0.0f};
  float yaw = 0.0f; // degrees around Y
  glm::vec3 scale{1.0f};
  std::string material; // optional material type override
  // Version 2 only. seed 0 and wear < 0 follow the recipe.
  uint32_t seed = 0;
  float wear = -1.0f;
  PropSpec prop{};
};

struct LightAnchor {
  std::string name;
  std::string lightType = "point"; // point | spot
  glm::vec3 position{0.0f};
  glm::vec3 rotation{0.0f};
  glm::vec3 color{1.0f, 0.92f, 0.78f};
  float intensity = 2.0f;
  float range = 10.0f;
  float spotAngle = 48.0f;
};

struct ParticleAnchor {
  std::string name;
  std::string preset = "dust"; // dust | smoke | mist | ash
  glm::vec3 position{0.0f};
  glm::vec3 emitterSize{4.0f, 2.0f, 4.0f};
};

struct AtmospherePreset {
  bool valid = false;
  glm::vec3 background{0.06f, 0.07f, 0.10f};
  glm::vec3 sunDirection{-0.4f, -0.7f, -0.5f};
  glm::vec3 sunColor{0.80f, 0.85f, 1.0f};
  float sunIntensity = 0.55f;
  bool fogEnabled = true;
  std::string fogMode = "exp2"; // linear | exp | exp2
  glm::vec3 fogColor{0.06f, 0.07f, 0.10f};
  float fogDensity = 0.055f;
  float fogStart = 4.0f;
  float fogEnd = 28.0f;
  bool heightFog = false;
  float heightDensity = 0.15f;
  float heightBase = 0.0f;
  float heightFalloff = 0.4f;
  std::string postPreset = "none"; // none | cold_horror | vhs | nightmare | noir
};

struct EnvironmentRecipe {
  int version = 2; // 1 = original generator, see the top of this file
  std::string presetId;          // optional preset id; empty = custom
  std::string name = "Environment";
  // room | corridor | hall | stairwell | l_corridor | terrain | forest |
  // alley | courtyard | prop
  std::string kind = "room";
  std::string propType = "crate"; // used when kind == "prop"
  uint32_t seed = 1337;

  // Dimensions in metres
  float width = 8.0f;
  float length = 10.0f;
  float height = 3.4f;
  float wallThickness = 0.28f;

  // Outdoor terrain controls
  float hillHeight = 2.4f;
  float pathWidth = 2.8f;
  int terrainResolution = 32; // clamped 8..96

  // Architectural toggles & density
  bool ceiling = true;
  bool beams = true;
  bool baseboards = true;
  bool pillars = false;
  int lightCount = 3;
  float propDensity = 0.5f; // 0..1 automatic props/scatter
  float wear = 0.30f;       // 0..1 global wear baseline

  // Material slots: floor, wall, ceiling, trim, accent, ground, path,
  // bark, foliage, rock, prop_wood, prop_metal, prop_stone
  std::map<std::string, MaterialSpec> materials;
  bool useDefaultOpenings = true;
  std::vector<OpeningSpec> openings;
  std::vector<PropPlacement> props;
  AtmospherePreset atmosphere;
  PropSpec prop; // version 2, kind == "prop": parameters, parts, decals
};

struct EnvironmentPreset {
  std::string id;
  std::string label;
  std::string category; // "interior" | "outdoor"
  std::string description;
  EnvironmentRecipe recipe;
};

struct BakeResult {
  std::string gltfPath;
  std::string binPath;
  std::string recipePath;
  std::vector<std::string> texturePaths;
  glm::vec3 boundsMin{0.0f};
  glm::vec3 boundsMax{0.0f};
  glm::vec3 playerSpawn{0.0f};
  std::vector<LightAnchor> lights;
  std::vector<ParticleAnchor> particles;
  std::vector<std::pair<std::string, glm::vec3>> anchors;
  AtmospherePreset atmosphere;
  size_t vertexCount = 0;
  size_t triangleCount = 0;
  size_t materialCount = 0;
};

// Catalog queries (static built-in sets, no external template files needed).
const std::vector<EnvironmentPreset> &BuiltinPresets();
const EnvironmentPreset *FindPreset(const std::string &id);
const std::vector<std::string> &SupportedKinds();
const std::vector<std::string> &SupportedMaterialTypes();
const std::vector<std::string> &SupportedPropTypes(); // version 2

// Safe filesystem stem derived from a display name.
std::string EnvironmentFileStem(const std::string &name);
// Find the sibling `.ilmeeeenv.json` recipe for a baked glTF path, or "".
std::string FindEnvironmentRecipeForAsset(const std::string &modelPath);

// Serialization & patching.
nlohmann::json RecipeToJson(const EnvironmentRecipe &recipe);
bool RecipeFromJson(const nlohmann::json &j, EnvironmentRecipe &recipe,
                    std::string *error = nullptr);
bool LoadEnvironmentRecipe(const std::string &path, EnvironmentRecipe &recipe,
                           std::string &error);
bool SaveEnvironmentRecipe(const std::string &path,
                           const EnvironmentRecipe &recipe, std::string &error);

// Applies partial JSON overrides onto `recipe`. If `patch` contains "preset" or
// "presetId", resets to that preset first (keeping recipe.name unless patched).
bool ApplyEnvironmentRecipePatch(EnvironmentRecipe &recipe,
                                 const nlohmann::json &patch,
                                 std::string &error);

// Moves a version 1 recipe to version 2, carrying material, colour, wear and
// seed over. Returns false if it already was version 2.
bool UpgradeEnvironmentRecipe(EnvironmentRecipe &recipe);

// Full JSON catalog description for MCP (`list_environment_catalog`).
nlohmann::json CatalogToJson();

struct BakeOptions {
  std::string projectRoot; // where relative part meshes and images are looked up
  int maxTextureSize = 0;  // smaller atlas for live previews, 0 = full quality
};

// Bake the environment or prop recipe into `outputDir`.
bool BakeEnvironment(const EnvironmentRecipe &recipe,
                     const std::string &outputDir, BakeResult &outResult,
                     std::string &error, const BakeOptions &options = {});

} // namespace ilmeee::envgen
