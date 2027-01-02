#pragma once
// Part-based procedural props (recipe "version": 2).
//
// A prop is a set of named parts (toilet: bowl, seat, lid, tank, ...) built
// from rounded boxes, lathes/lofts, extrusions, tubes and subdivision cages in
// real metres. All parts share one UV atlas whose albedo, normal and
// occlusion/roughness/metallic maps are baked from the finished geometry, so
// wear gathers in corners (ambient occlusion) and chips at edges (distance to
// the nearest convex edge) instead of covering everything evenly.
//
// Every prop type publishes a parameter schema. A parameter that is not set
// explicitly is varied around its default (or preset value) by the seed: the
// same recipe always gives the same prop. Locked parameters keep their value
// when the prop is randomized.
//
// Renderer-independent; no Vulkan or UI dependency.
#include "../../vendor/nlohmann/json.hpp"
#include <cstdint>
#include <glm/glm.hpp>
#include <map>
#include <string>
#include <vector>

namespace ilmeee::envgen {

inline constexpr const char *kPropPresetSuffix = ".ilmeeeprop.json";
inline constexpr const char *kPropPresetFolder = "assets/prop_presets";

struct PropParamDef {
  std::string key;
  std::string label;
  std::string group; // Size | Shape | Look | Contents
  std::string type;  // float | int | bool | enum | color | text
  nlohmann::json def;
  float min = 0.0f, max = 1.0f;
  // How far the seed moves it: a fraction of the default for numbers, hue/
  // brightness amount for colours, > 0 = random pick for bool/enum, 0 = fixed.
  float vary = 0.0f;
  std::vector<std::string> options; // enum
  std::string help;
};

struct PropTypeInfo {
  std::string type;
  std::string label;
  std::string category; // furniture | bathroom | books | decor | outdoor | structure
  std::string description;
  std::vector<PropParamDef> params;
};

// Replaces or restyles one named part; the rest of the recipe is kept.
struct PropPartOverride {
  bool hidden = false;
  std::string mesh;        // .gltf/.glb, project-relative or absolute
  bool fit = true;         // scale the mesh into the replaced part's bounds
  std::string texture;     // PNG/JPG used as the part's colour
  float textureTile = 0.0f; // metres per repeat, 0 = once per face
  std::string material;    // see PropMaterialTypes()
  std::string color;       // #RRGGBB
  glm::vec3 offset{0.0f};
  glm::vec3 rotation{0.0f}; // euler degrees
  glm::vec3 scale{1.0f};
  bool operator==(const PropPartOverride &) const = default;
};

struct PropDecal {
  std::string type = "stain"; // stain | drip | rust | crack | sticker | label | text | image
  std::string part;           // part name, "" = the largest one
  std::string face = "front"; // front | back | left | right | top | bottom
  float u = 0.5f, v = 0.5f;   // 0..1 on that face, v from the top
  float size = 0.12f;         // metres across
  float rotation = 0.0f;      // degrees
  float opacity = 1.0f;
  std::string color;          // "" = default of the type
  std::string text;           // text, sticker, label
  std::string image;          // image: PNG with alpha
  bool operator==(const PropDecal &) const = default;
};

struct PropSpec {
  std::string preset;                              // where `base` came from
  nlohmann::json base = nlohmann::json::object();  // centre values (preset)
  nlohmann::json params = nlohmann::json::object(); // explicit values
  std::vector<std::string> locks;
  std::map<std::string, PropPartOverride> parts;
  std::vector<PropDecal> decals;
  int textureSize = 0; // 256..2048, 0 = from the surface area
  bool Locked(const std::string &key) const;
  bool operator==(const PropSpec &) const = default;
};

const std::vector<PropTypeInfo> &PropTypes();
const PropTypeInfo *FindPropType(const std::string &type);
const std::vector<std::string> &PropMaterialTypes();
const std::vector<std::string> &PropDecalTypes();

// All parameter values after defaults, preset, seed variation and explicit
// values, in schema order.
nlohmann::json ResolvePropParams(const std::string &type, const PropSpec &spec,
                                 uint32_t seed);
// Names of the parts the prop is built from with these parameters.
std::vector<std::string> PropPartNames(const std::string &type,
                                       const PropSpec &spec, uint32_t seed);

// New seed; explicit values of unlocked, seed-varied parameters are dropped so
// they are rolled again. Values that never vary (style, text) are kept.
void RandomizeProp(const std::string &type, PropSpec &spec, uint32_t &seed,
                   uint32_t newSeed);

nlohmann::json PropSpecToJson(const PropSpec &spec);
// Merges {params, locks, parts, decals, textureSize} into `spec`. A null param
// or part removes the explicit value. Unknown keys and bad values are refused
// and leave `spec` untouched.
bool ApplyPropSpecPatch(const std::string &type, PropSpec &spec,
                        const nlohmann::json &patch, std::string &error);

// ---- Presets ----------------------------------------------------------------

struct PropPreset {
  std::string id; // file name without the suffix
  std::string label;
  std::string description;
  std::string type;
  uint32_t seed = 1;
  float wear = 0.2f;
  PropSpec spec;
  bool builtin = false;
  std::string path;
};

const std::vector<PropPreset> &BuiltinPropPresets();
// Built-in presets plus <projectRoot>/assets/prop_presets/*.ilmeeeprop.json.
// A project preset replaces a built-in one with the same id.
std::vector<PropPreset> ListPropPresets(const std::string &projectRoot,
                                        std::vector<std::string> *warnings = nullptr);
bool FindPropPreset(const std::string &projectRoot, const std::string &id,
                    PropPreset &out);
bool SavePropPreset(const std::string &projectRoot, PropPreset &preset,
                    bool overwrite, std::string &error);
// Makes the prop described by type/spec/seed/wear follow `preset`. Applied to a
// prop of the same type, locked parameters keep their value, and part overrides
// and decals stay unless the preset brings its own.
void ApplyPropPreset(const PropPreset &preset, std::string &type, PropSpec &spec,
                     uint32_t &seed, float &wear);

// JSON description of every type, parameter, preset, material and decal.
nlohmann::json PropCatalogToJson(const std::string &projectRoot,
                                 const std::string &onlyType = {});

} // namespace ilmeee::envgen
