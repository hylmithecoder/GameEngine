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
#include "CharacterFaceFit.hpp"
#include "CharacterPaint.hpp"
#include "CharacterSculpt.hpp"
#include <map>
#include <string>
#include <vector>

namespace ilmeee::chargen {

// What new characters are made from.
inline constexpr const char *kDefaultTemplateId = "anime_v2";

struct CharacterRecipe {
  std::string templateId = kDefaultTemplateId;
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
  std::string pupil = "round";               // round | slit
  std::string topPattern = "solid"; // solid | plaid | stripe | gradient
  std::string bottomPattern = "solid";
  FaceFit faceFit;                  // match to a reference, before the strokes
  std::vector<SculptStroke> sculpt; // applied after the morphs, in order
  std::vector<PaintStroke> paint;   // on top of the textures, in order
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
  std::string faceStyle; // whose face it has, "" = none
  CharacterRecipe recipe;
};
// A proportioned face to start from or to learn from: faces/styles.json.
struct FaceStyle {
  std::string id, label, description;
  FaceShape shape;                   // size does not matter
  std::map<std::string, float> face; // sliders that belong to the look
  std::map<std::string, std::string> parts, colors; // of the example picture
  // Pictures next to styles.json: <id>_face.png and <id>_face_side.png are the
  // bare head, <id>.png is the example with its proportions drawn in.
  std::string folder;
};
struct CharacterTemplate {
  std::string id, name;
  std::string rootDir;      // folder of manifest.json
  std::string baseMeshPath; // full path
  float defaultHeightMeters = 1.6f;
  std::vector<std::string> bones, expressions, eyeStyles, patterns;
  HeadCurves head; // if the head was built from curves
  std::vector<MorphSpec> faceMorphs, bodyMorphs;
  std::map<std::string, std::vector<PartOption>> partsBySlot;
  std::vector<CharacterPreset> presets;
  std::vector<FaceStyle> faceStyles;
  std::vector<std::string> facePrinciples; // how a well-proportioned face is built

  const CharacterPreset *FindPreset(const std::string &id) const;
  const FaceStyle *FindFaceStyle(const std::string &id) const;
  const PartOption *FindPart(const std::string &slot, const std::string &id) const;
};
struct CharacterCatalog {
  std::vector<CharacterTemplate> templates;
  std::vector<std::string> warnings; // manifests that could not be read

  const CharacterTemplate *FindTemplate(const std::string &id) const;
  // kDefaultTemplateId, or the first one if that is missing; null when empty.
  const CharacterTemplate *DefaultTemplate() const;
};

// The slots and color ids every recipe uses, in display order.
const std::vector<std::string> &PartSlots();
const std::vector<std::string> &ColorIds();
// Colors that follow from the others unless a recipe sets them.
const std::vector<std::string> &OptionalColorIds();

nlohmann::json RecipeToJson(const CharacterRecipe &recipe);
// Replaces `recipe` (defaults for absent fields); unchanged on failure. A recipe
// that names no template is an anime_v1 one: it must keep the head it was made with.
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
  std::vector<size_t> painted;             // pixels colored per paint stroke
};

// Files whose content did not change are left alone, so re-baking a color edit
// only touches the textures concerned.
bool BakeCharacter(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                   const std::string &outputDir, BakeResult &outResult, std::string &error);

// Named spots of the character this recipe makes, in the space of the baked
// model, after its sculpt strokes: where new strokes are anchored.
bool CharacterLandmarks(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                        Landmarks &out, std::string &error, SculptReport *report = nullptr);

// Shapes the face like the measured one: outline, profile and distance of the
// eyes, by `strength` (0 removes it). Sliders and strokes are taken into account
// as they are now; other changes to them later add up.
bool FitFaceToReference(CharacterRecipe &recipe, const CharacterCatalog &catalog, const FaceShape &reference,
                        float strength, std::string &error);

// Gives the recipe the face of a built-in style: its sliders and, by `strength`,
// its shape. "" goes back to the plain face with the sliders as they are.
bool ApplyFaceStyle(CharacterRecipe &recipe, const CharacterCatalog &catalog, const std::string &style,
                    float strength, std::string &error);

// What works against the look the strokes from number `first` on are after:
// strokes that reach nothing, smoothing over sharp edges, sliders pushing the
// other way.
std::vector<std::string> SculptWarnings(const CharacterRecipe &recipe, const SculptReport &report,
                                        size_t first = 0);

} // namespace ilmeee::chargen
