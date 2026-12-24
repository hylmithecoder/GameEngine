#pragma once
// Anime / stylized 3D character generator: a small JSON recipe + a template
// pack (assets/character_templates/<id>/manifest.json) are baked into a
// regular skinned glTF the engine can import, animate and spring-bone.
//
// BakeCharacter writes, into one folder:
//   <stem>.gltf + <stem>.bin      merged mesh, one primitive per material
//   <stem>_<material>.png         external textures, always the same names, so
//                                 TextureManager::ReloadTexture refreshes them
//   <stem>.ilmeeechar.json        the full recipe, to edit and bake again
//
// Renderer-independent; no Vulkan or UI dependency.
#include "../../vendor/nlohmann/json.hpp"
#include "CharacterSculpt.hpp"
#include <map>
#include <string>
#include <vector>

namespace ilmeee::chargen {

struct CharacterRecipe {
  std::string templateId = "anime_v1";
  std::string presetId = "heroine_school";
  std::string name = "Character";
  // Anything missing from these maps is taken from the preset when baking.
  std::map<std::string, float> bodyMorphs;
  std::map<std::string, float> faceMorphs;
  std::map<std::string, std::string> parts;  // slot -> part id
  std::map<std::string, std::string> colors; // color id -> "#RRGGBB"
  std::string eyeStyle = "starry";           // starry | classic | soft
  float blushIntensity = 0.35f;              // details are 0..1
  float eyeliner = 0.55f;
  float freckles = 0.0f;
  float lipTint = 0.30f;
  std::string topPattern = "solid"; // solid | plaid | stripe | gradient
  std::string bottomPattern = "solid";
  std::vector<SculptStroke> sculpt; // applied after the morphs, in order
};

struct PartOption {
  std::string id, label;
  std::string relPath; // relative to the template folder, "" = nothing to add
};
struct MorphSpec {
  std::string id, label;
  float minVal = -1.0f, maxVal = 1.0f, defaultVal = 0.0f;
};
struct CharacterPreset {
  std::string id, label, description;
  CharacterRecipe recipe;
};
struct CharacterTemplate {
  std::string id, name;
  std::string rootDir;      // folder of manifest.json
  std::string baseMeshPath; // full path
  float defaultHeightMeters = 1.6f;
  std::vector<std::string> bones, expressions, eyeStyles, patterns;
  std::vector<MorphSpec> faceMorphs, bodyMorphs;
  std::map<std::string, std::vector<PartOption>> partsBySlot;
  std::vector<CharacterPreset> presets;

  const CharacterPreset *FindPreset(const std::string &id) const;
  const PartOption *FindPart(const std::string &slot, const std::string &id) const;
};
struct CharacterCatalog {
  std::vector<CharacterTemplate> templates;
  std::vector<std::string> warnings; // manifests that could not be read

  const CharacterTemplate *FindTemplate(const std::string &id) const;
};

// The slots and color ids every recipe uses, in display order.
const std::vector<std::string> &PartSlots();
const std::vector<std::string> &ColorIds();

nlohmann::json RecipeToJson(const CharacterRecipe &recipe);
// Replaces `recipe` (defaults for absent fields); unchanged on failure.
bool RecipeFromJson(const nlohmann::json &json, CharacterRecipe &recipe,
                    std::string *error = nullptr);
bool LoadCharacterRecipe(const std::string &path, CharacterRecipe &recipe, std::string &error);
bool SaveCharacterRecipe(const std::string &path, const CharacterRecipe &recipe,
                         std::string &error);

// Merges only the fields present in `patch`; all or nothing. Accepts the
// RecipeToJson keys and the manifest's short ones ("template", "preset",
// "body", "face"), details either nested in "details" or at the top level.
// With a catalog, a "preset" / "presetId" first resets the look to that preset
// (the name is kept), ids are checked and morphs clamped to their range.
bool ApplyCharacterRecipePatch(CharacterRecipe &recipe, const nlohmann::json &patch,
                               std::string &error);
bool ApplyCharacterRecipePatch(CharacterRecipe &recipe, const nlohmann::json &patch,
                               const CharacterCatalog *catalog, std::string &error);

// Reads templatesRoot/*/manifest.json. Fails if no template is usable.
bool LoadCharacterCatalog(const std::string &templatesRoot, CharacterCatalog &out,
                          std::string &error);
// assets/character_templates next to the working directory or the executable
// (build tree, install, .app bundle); "" if not found.
std::string DefaultTemplatesRoot();
nlohmann::json CatalogToJson(const CharacterCatalog &catalog);

// <stem>.ilmeeechar.json next to a baked model, "" if there is none.
std::string FindCharacterRecipeForAsset(const std::string &modelPath);

// File stem used for a character name: letters, digits, '-' and '_' only.
std::string CharacterFileStem(const std::string &name);

struct BakeResult {
  std::string gltfPath, recipePath;
  size_t vertexCount = 0, triangleCount = 0, boneCount = 0;
  std::vector<std::string> generatedFiles; // everything belonging to the asset
  SculptReport sculpt;                     // what the strokes did
  Landmarks landmarks;                     // as the strokes left them
};

// Files whose content did not change are left alone, so re-baking a color edit
// only touches the textures concerned.
bool BakeCharacter(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                   const std::string &outputDir, BakeResult &outResult, std::string &error);

// Named spots of the character this recipe makes, in the space of the baked
// model, after its sculpt strokes: where new strokes are anchored.
bool CharacterLandmarks(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                        Landmarks &out, std::string &error, SculptReport *report = nullptr);

// What works against the look the strokes from number `first` on are after:
// strokes that reach nothing, smoothing over sharp edges, sliders pushing the
// other way.
std::vector<std::string> SculptWarnings(const CharacterRecipe &recipe, const SculptReport &report,
                                        size_t first = 0);

} // namespace ilmeee::chargen
