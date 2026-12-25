#include "CharacterCreatorPanel.hpp"
#include "../../../include/core_engine/AnimationAuthoring.hpp"
#include "../../../include/core_engine/SpringBone.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

using namespace ImGui;
using namespace ilmeee::chargen;
namespace fs = std::filesystem;

namespace {
constexpr std::string_view kRecipeSuffix = ".ilmeeechar.json";
constexpr float kLabelWidth = 130.0f;
const ImVec4 kErrorColor(1.0f, 0.45f, 0.40f, 1.0f);

struct IdLabel {
  const char *id, *label;
};
constexpr IdLabel kSlotLabels[] = {
    {"hairFront", "Front Hair"}, {"hairBack", "Back Hair"}, {"hairAccent", "Hair Accent"},
    {"top", "Top"},              {"bottom", "Bottom"},      {"shoes", "Shoes"},
    {"accessory", "Accessory"}};
constexpr IdLabel kColorLabels[] = {
    {"skin", "Skin"},          {"blush", "Blush"},
    {"eyePrimary", "Eyes"},    {"eyeSecondary", "Eye Highlight"},
    {"hairRoot", "Hair Root"}, {"hairTip", "Hair Tip"},
    {"topPrimary", "Top"},     {"topSecondary", "Top Secondary"},
    {"bottomPrimary", "Bottom"}, {"shoes", "Shoes"},
    {"accessory", "Accessory"}};

template <size_t N>
const char *LabelOf(const IdLabel (&labels)[N], const std::string &id) {
  for (const IdLabel &l : labels)
    if (id == l.id)
      return l.label;
  return id.c_str();
}

// Label on the left, full-width widget (named "##v" inside its own ID) after.
void Row(const char *label) {
  AlignTextToFramePadding();
  TextUnformatted(label);
  SameLine(kLabelWidth);
  SetNextItemWidth(-1.0f);
}

std::string Capitalized(std::string s) {
  if (!s.empty())
    s[0] = (char)std::toupper((unsigned char)s[0]);
  return s;
}

bool ChoiceRow(const char *label, const std::vector<std::string> &options, std::string &value) {
  bool changed = false;
  PushID(label);
  Row(label);
  if (BeginCombo("##v", Capitalized(value).c_str())) {
    for (const std::string &o : options)
      if (Selectable(Capitalized(o).c_str(), o == value) && o != value) {
        value = o;
        changed = true;
      }
    EndCombo();
  }
  PopID();
  return changed;
}

bool UnitRow(const char *label, float &value) {
  PushID(label);
  Row(label);
  const bool changed = SliderFloat("##v", &value, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  PopID();
  return changed;
}

bool MorphRow(const MorphSpec &spec, std::map<std::string, float> &values) {
  const auto it = values.find(spec.id);
  float v = it == values.end() ? spec.defaultVal : it->second;
  PushID(spec.id.c_str());
  Row(spec.label.c_str());
  const bool changed =
      SliderFloat("##v", &v, spec.minVal, spec.maxVal, "%.2f", ImGuiSliderFlags_AlwaysClamp);
  PopID();
  if (changed)
    values[spec.id] = v;
  return changed;
}

void HexToRgb(const std::string &hex, float rgb[3]) {
  unsigned r = 255, g = 255, b = 255;
  std::sscanf(hex.c_str(), "#%2x%2x%2x", &r, &g, &b);
  rgb[0] = r / 255.0f, rgb[1] = g / 255.0f, rgb[2] = b / 255.0f;
}

std::string RgbToHex(const float rgb[3]) {
  const auto byte = [](float v) { return (int)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f); };
  char out[8];
  std::snprintf(out, sizeof(out), "#%02X%02X%02X", byte(rgb[0]), byte(rgb[1]), byte(rgb[2]));
  return out;
}

std::string HsvToHex(float h, float s, float v) {
  float rgb[3];
  ColorConvertHSVtoRGB(h - std::floor(h), std::clamp(s, 0.0f, 1.0f), std::clamp(v, 0.0f, 1.0f),
                       rgb[0], rgb[1], rgb[2]);
  return RgbToHex(rgb);
}

// Every model is auto-fitted (centred, longest side = 1.5 units). Baked
// characters are in metres with the origin between the feet, so the panel
// works with that origin and undoes the fit through the object's scale, like
// add_object's normalize=false: the fit is recomputed on load, the scale is
// what the scene saves.
float FitScale(const SceneRenderer::Mesh3D &mesh) {
  const float s = glm::length(glm::vec3(mesh.autoFit[0]));
  return std::isfinite(s) && s > 1e-6f ? s : 1.0f;
}
glm::vec3 FeetPosition(const SceneRenderer::Mesh3D &mesh) { // in the parent's space
  return glm::vec3(mesh.ComputeModel() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

bool SameFile(const std::string &a, const std::string &b) {
  std::error_code ec;
  return a == b || (fs::equivalent(a, b, ec) && !ec);
}
} // namespace

CharacterCreatorPanel &MainWindow::CharacterCreator() {
  if (!characterCreator)
    characterCreator = std::make_unique<CharacterCreatorPanel>();
  return *characterCreator;
}

// ------------------------------------------------------------------- opening
void CharacterCreatorPanel::OpenForCreate(int parentIndex, const glm::vec3 *spawnPos) {
  // An unfinished new character is kept when the window is opened again.
  if (mode_ == Mode::Edit) {
    recipeReady_ = false;
    std::snprintf(name_, sizeof(name_), "Character");
  }
  mode_ = Mode::Create;
  open_ = focus_ = true;
  nameEditing_ = false;
  parentIndex_ = parentIndex;
  resolveParent_ = true;
  spawnPos_ = spawnPos ? std::optional<glm::vec3>(*spawnPos) : std::nullopt;
  editId_ = 0;
  editMeshIndex_ = -1;
  resolveEdit_ = false;
  unsaved_ = liveQueued_ = false;
  status_.clear();
  error_.clear();
}

void CharacterCreatorPanel::OpenForEdit(size_t meshIndex, const std::string &recipePath) {
  mode_ = Mode::Edit;
  open_ = focus_ = true;
  nameEditing_ = false;
  editMeshIndex_ = (int)meshIndex;
  resolveEdit_ = true;
  recipePath_ = recipePath;
  unsaved_ = liveQueued_ = false;
  status_.clear();
  error_.clear();
  recipeReady_ = LoadCharacterRecipe(recipePath, recipe_, error_);
  presetChoice_ = recipe_.presetId;
}

bool CharacterCreatorPanel::EnsureCatalog() {
  if (catalogTried_)
    return catalogOk_;
  catalogTried_ = true;
  const std::string root = DefaultTemplatesRoot();
  if (root.empty()) {
    error_ = "assets/character_templates was not found next to the editor.";
    return catalogOk_ = false;
  }
  return catalogOk_ = LoadCharacterCatalog(root, catalog_, error_);
}

const CharacterTemplate *CharacterCreatorPanel::Template() const {
  return catalog_.FindTemplate(recipe_.templateId);
}

void CharacterCreatorPanel::ResolveObjects(MainWindow &win) {
  const auto &meshes = win.sceneRenderer->meshes3d;
  if (resolveParent_) {
    resolveParent_ = false;
    parentId_ = parentIndex_ >= 0 && (size_t)parentIndex_ < meshes.size()
                    ? meshes[(size_t)parentIndex_].objectId
                    : 0;
  }
  if (resolveEdit_) {
    resolveEdit_ = false;
    editId_ = editMeshIndex_ >= 0 && (size_t)editMeshIndex_ < meshes.size()
                  ? meshes[(size_t)editMeshIndex_].objectId
                  : 0;
  }
  parentIndex_ = editMeshIndex_ = -1;
  for (size_t i = 0; i < meshes.size(); ++i) {
    if (parentId_ && meshes[i].objectId == parentId_)
      parentIndex_ = (int)i;
    if (editId_ && meshes[i].objectId == editId_)
      editMeshIndex_ = (int)i;
  }
}

// -------------------------------------------------------------------- recipe
void CharacterCreatorPanel::Touch() { unsaved_ = liveQueued_ = true; }

void CharacterCreatorPanel::ApplyPreset(const std::string &id) {
  const CharacterTemplate *tpl = Template();
  const CharacterPreset *preset = tpl ? tpl->FindPreset(id) : nullptr;
  if (!preset)
    return;
  const std::string name = recipe_.name, templateId = tpl->id;
  recipe_ = preset->recipe;
  recipe_.name = name;
  recipe_.templateId = templateId;
  recipe_.presetId = presetChoice_ = id;
  recipeReady_ = true;
  Touch();
}

void CharacterCreatorPanel::Randomize() {
  const CharacterTemplate *tpl = Template();
  if (!tpl)
    return;
  static std::mt19937 rng{std::random_device{}()};
  const auto range = [&](float a, float b) {
    return std::uniform_real_distribution<float>(a, b)(rng);
  };
  const auto chance = [&](float p) { return range(0.0f, 1.0f) < p; };
  const auto index = [&](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng); };

  for (const auto &[slot, options] : tpl->partsBySlot)
    if (!options.empty())
      recipe_.parts[slot] = options[index(options.size())].id;

  // Mostly near the default, never beyond 40% of the way to a limit.
  const auto morphs = [&](const std::vector<MorphSpec> &specs, std::map<std::string, float> &out) {
    for (const MorphSpec &s : specs) {
      const float t = 0.4f * (range(-1.0f, 1.0f) + range(-1.0f, 1.0f)) * 0.5f;
      out[s.id] = s.defaultVal + t * (t < 0 ? s.defaultVal - s.minVal : s.maxVal - s.defaultVal);
    }
  };
  morphs(tpl->faceMorphs, recipe_.faceMorphs);
  morphs(tpl->bodyMorphs, recipe_.bodyMorphs);
  // Elf ears are a feature, not a variation: clearly there or not at all.
  if (const auto it = recipe_.faceMorphs.find("ear_elf"); it != recipe_.faceMorphs.end())
    it->second = chance(0.15f) ? range(0.6f, 1.0f) : 0.0f;

  if (!tpl->eyeStyles.empty())
    recipe_.eyeStyle = tpl->eyeStyles[index(tpl->eyeStyles.size())];
  const auto pattern = [&]() -> std::string {
    return tpl->patterns.empty() || chance(0.55f) ? "solid" : tpl->patterns[index(tpl->patterns.size())];
  };
  recipe_.topPattern = pattern();
  recipe_.bottomPattern = pattern();
  recipe_.blushIntensity = range(0.1f, 0.5f);
  recipe_.eyeliner = range(0.3f, 0.7f);
  recipe_.freckles = chance(0.2f) ? range(0.2f, 0.6f) : 0.0f;
  recipe_.lipTint = range(0.1f, 0.45f);

  // One hue for the hair; eyes and clothes follow from it by a harmony rule.
  static constexpr const char *kSkin[] = {"#FFF0E6", "#FCE1D0", "#F5D2BA", "#E8B996", "#C68E68", "#8F5E44"};
  static constexpr float kEyeOffset[] = {0.0f, 1.0f / 12, 5.0f / 12, 0.5f, 7.0f / 12};
  static constexpr float kClothOffset[] = {1.0f / 12, 1.0f / 3, 0.5f, 2.0f / 3};
  auto &c = recipe_.colors;
  const float hair = range(0.0f, 1.0f);
  const float eye = hair + kEyeOffset[index(std::size(kEyeOffset))];
  const float cloth = hair + kClothOffset[index(std::size(kClothOffset))];
  const bool natural = chance(0.35f); // brown to black instead of coloured
  const float hairHue = natural ? range(0.04f, 0.09f) : hair;
  const float hairSat = natural ? range(0.25f, 0.55f) : range(0.25f, 0.60f);
  const float hairVal = natural ? range(0.15f, 0.55f) : range(0.40f, 0.85f);
  c["skin"] = kSkin[index(std::size(kSkin))];
  c["blush"] = HsvToHex(range(0.97f, 1.01f), range(0.38f, 0.48f), 0.94f);
  c["eyePrimary"] = HsvToHex(eye, range(0.60f, 0.80f), range(0.65f, 0.85f));
  c["eyeSecondary"] = HsvToHex(eye - 0.04f, range(0.30f, 0.50f), 1.0f);
  c["hairRoot"] = HsvToHex(hairHue, hairSat, hairVal);
  c["hairTip"] = HsvToHex(hairHue + range(-0.05f, 0.05f), hairSat * 0.8f, hairVal + 0.15f);
  c["topPrimary"] = HsvToHex(cloth, range(0.35f, 0.65f), range(0.35f, 0.85f));
  c["topSecondary"] = HsvToHex(cloth, range(0.02f, 0.10f), range(0.92f, 0.98f));
  c["bottomPrimary"] = HsvToHex(cloth + (chance(0.5f) ? 0.0f : 1.0f / 12), range(0.25f, 0.50f),
                                range(0.20f, 0.45f));
  c["shoes"] = chance(0.4f) ? HsvToHex(cloth, 0.04f, 0.94f)
                            : HsvToHex(range(0.04f, 0.08f), range(0.3f, 0.5f), range(0.18f, 0.35f));
  c["accessory"] = HsvToHex(eye, range(0.60f, 0.80f), range(0.70f, 0.90f));
  recipeReady_ = true;
  Touch();
}

// ------------------------------------------------------------------------ UI
void CharacterCreatorPanel::Render(MainWindow &win) {
  if (!open_)
    return;
  SetNextWindowSize(ImVec2(440, 680), ImGuiCond_FirstUseEver);
  if (focus_) {
    SetNextWindowFocus();
    focus_ = false;
  }
  if (!Begin(LC_PERSON_STANDING " 3D Character Creator###CharacterCreator", &open_)) {
    End();
    return;
  }
  if (!win.sceneRenderer) {
    TextDisabled("Open a scene first.");
    End();
    return;
  }
  ResolveObjects(win);
  if (!EnsureCatalog()) {
    TextWrapped("Character templates are not available.");
    PushStyleColor(ImGuiCol_Text, kErrorColor);
    TextWrapped("%s", error_.c_str());
    PopStyleColor();
    if (Button(LC_REFRESH_CW " Retry")) {
      catalogTried_ = false;
      error_.clear();
    }
    End();
    return;
  }
  if (!recipeReady_ && mode_ == Mode::Create) {
    if (!Template())
      recipe_.templateId = catalog_.DefaultTemplate()->id;
    const CharacterTemplate &tpl = *Template();
    if (tpl.FindPreset(recipe_.presetId))
      ApplyPreset(recipe_.presetId);
    else if (!tpl.presets.empty())
      ApplyPreset(tpl.presets.front().id);
    recipeReady_ = true;
    unsaved_ = liveQueued_ = false;
  }

  RenderHeader(win);
  if (recipeReady_ && Template()) {
    const float footer = GetFrameHeightWithSpacing() * 2 + GetTextLineHeightWithSpacing() * 3 +
                         GetStyle().ItemSpacing.y * 2;
    if (BeginTabBar("##tabs")) {
      const auto tab = [&](const char *label, void (CharacterCreatorPanel::*body)()) {
        if (!BeginTabItem(label))
          return;
        if (BeginChild("##body", ImVec2(0, -footer)))
          (this->*body)();
        EndChild();
        EndTabItem();
      };
      tab("Style & Parts", &CharacterCreatorPanel::RenderStyleTab);
      tab("Face", &CharacterCreatorPanel::RenderFaceTab);
      tab("Body", &CharacterCreatorPanel::RenderBodyTab);
      tab("Colors", &CharacterCreatorPanel::RenderColorsTab);
      EndTabBar();
    }
  }
  Separator();
  RenderFooter(win);
  RenderStatus();
  End();
}

void CharacterCreatorPanel::RenderHeader(MainWindow &win) {
  const bool create = mode_ == Mode::Create;
  const auto &meshes = win.sceneRenderer->meshes3d;
  if (create) {
    TextColored(ImVec4(0.45f, 0.85f, 0.55f, 1.0f), "Create New Character");
    if (parentIndex_ >= 0) {
      SameLine();
      TextDisabled("under '%s'", meshes[(size_t)parentIndex_].displayName.c_str());
    }
  } else if (editMeshIndex_ >= 0) {
    TextColored(ImVec4(0.45f, 0.75f, 1.0f, 1.0f), "Editing '%s' in-place%s",
                meshes[(size_t)editMeshIndex_].displayName.c_str(), unsaved_ ? " *" : "");
  } else {
    TextColored(kErrorColor, "The edited character is no longer in the scene");
  }
  Separator();

  // While editing, this is the object's name; the files keep theirs.
  if (!create && !nameEditing_ && editMeshIndex_ >= 0)
    std::snprintf(name_, sizeof(name_), "%s", meshes[(size_t)editMeshIndex_].displayName.c_str());
  BeginDisabled(!create && (editMeshIndex_ < 0 || win.SceneStructureLocked() ||
                            win.CollabLockedByOther((size_t)editMeshIndex_)));
  Row("Character Name");
  InputText("##name", name_, sizeof(name_));
  nameEditing_ = IsItemActive();
  if (!create && IsItemDeactivatedAfterEdit() && editMeshIndex_ >= 0)
    win.RenameMesh((size_t)editMeshIndex_, name_);
  EndDisabled();
  if (!recipeReady_)
    return;

  const CharacterTemplate *tpl = Template();
  Row("Template");
  if (BeginCombo("##template", tpl ? tpl->name.c_str() : recipe_.templateId.c_str())) {
    for (const CharacterTemplate &t : catalog_.templates) {
      PushID(t.id.c_str());
      if (Selectable(t.name.c_str(), &t == tpl) && &t != tpl) {
        // Parts and morphs belong to a template: start from its first preset.
        recipe_.templateId = t.id;
        if (!t.presets.empty())
          ApplyPreset(t.presets.front().id);
        tpl = &t;
      }
      PopID();
    }
    EndCombo();
  }
  if (!tpl)
    return;
  const CharacterPreset *preset = tpl->FindPreset(presetChoice_);
  Row("Preset");
  if (BeginCombo("##preset", preset ? preset->label.c_str() : "Choose...")) {
    for (const CharacterPreset &p : tpl->presets) {
      PushID(p.id.c_str());
      if (Selectable(p.label.c_str(), p.id == presetChoice_))
        presetChoice_ = p.id;
      if (!p.description.empty() && IsItemHovered())
        SetTooltip("%s", p.description.c_str());
      PopID();
    }
    EndCombo();
  }
  SetCursorPosX(kLabelWidth);
  BeginDisabled(!preset);
  if (Button(LC_CHECK " Apply Preset"))
    ApplyPreset(presetChoice_);
  EndDisabled();
  SameLine();
  if (Button(LC_DICES " Randomize"))
    Randomize();
  if (IsItemHovered())
    SetTooltip("Random parts, gentle face and body changes, matching colors");
}

void CharacterCreatorPanel::RenderStyleTab() {
  const CharacterTemplate &tpl = *Template();
  bool changed = false;
  SeparatorText(LC_SHIRT " Parts");
  for (const std::string &slot : PartSlots()) {
    const auto options = tpl.partsBySlot.find(slot);
    if (options == tpl.partsBySlot.end())
      continue;
    std::string &value = recipe_.parts[slot];
    const PartOption *current = tpl.FindPart(slot, value);
    PushID(slot.c_str());
    Row(LabelOf(kSlotLabels, slot));
    if (BeginCombo("##v", current ? current->label.c_str() : value.c_str())) {
      for (const PartOption &p : options->second) {
        PushID(p.id.c_str());
        if (Selectable(p.label.c_str(), p.id == value) && p.id != value) {
          value = p.id;
          changed = true;
        }
        PopID();
      }
      EndCombo();
    }
    PopID();
  }
  SeparatorText(LC_PALETTE " Style");
  changed |= ChoiceRow("Eye Style", tpl.eyeStyles, recipe_.eyeStyle);
  static const std::vector<std::string> kPupils = {"round", "slit"};
  changed |= ChoiceRow("Pupil", kPupils, recipe_.pupil);
  changed |= ChoiceRow("Top Pattern", tpl.patterns, recipe_.topPattern);
  changed |= ChoiceRow("Bottom Pattern", tpl.patterns, recipe_.bottomPattern);
  SeparatorText(LC_BRUSH " Makeup");
  changed |= UnitRow("Blush", recipe_.blushIntensity);
  changed |= UnitRow("Eyeliner", recipe_.eyeliner);
  changed |= UnitRow("Freckles", recipe_.freckles);
  changed |= UnitRow("Lip Tint", recipe_.lipTint);
  if (changed)
    Touch();
}

void CharacterCreatorPanel::RenderFaceTab() {
  // Grouped by id prefix, so morphs added to a manifest show up too.
  static constexpr const char *kGroups[] = {"Eyes", "Nose", "Mouth", "Brows & Ears", "Face Shape"};
  const auto groupOf = [](const std::string &id) {
    const auto starts = [&](const char *prefix) { return id.rfind(prefix, 0) == 0; };
    if (starts("eye_")) return 0;
    if (starts("nose_")) return 1;
    if (starts("mouth_") || starts("lip_")) return 2;
    if (starts("brow_") || starts("ear_")) return 3;
    return 4;
  };
  const CharacterTemplate &tpl = *Template();
  bool changed = false;
  if (!tpl.faceStyles.empty()) {
    SeparatorText(LC_SMILE " Face Style");
    const FaceStyle *style = tpl.FindFaceStyle(styleChoice_);
    if (BeginCombo("##facestyle", style ? style->label.c_str() : "Choose...")) {
      for (const FaceStyle &s : tpl.faceStyles) {
        if (Selectable(s.label.c_str(), s.id == styleChoice_))
          styleChoice_ = s.id;
        if (IsItemHovered())
          SetTooltip("%s", s.description.c_str());
      }
      EndCombo();
    }
    SameLine();
    BeginDisabled(!style);
    if (Button(LC_CHECK " Apply##facestyle")) { // takes a moment: the face is measured and fitted
      error_.clear();
      changed |= ApplyFaceStyle(recipe_, catalog_, styleChoice_, 1.0f, error_);
    }
    EndDisabled();
  }
  for (const int group : {4, 0, 1, 2, 3}) {
    SeparatorText(kGroups[group]);
    for (const MorphSpec &spec : tpl.faceMorphs)
      if (groupOf(spec.id) == group)
        changed |= MorphRow(spec, recipe_.faceMorphs);
  }
  Spacing();
  if (Button(LC_ROTATE_CCW " Reset Face")) {
    for (const MorphSpec &spec : tpl.faceMorphs)
      recipe_.faceMorphs[spec.id] = spec.defaultVal;
    recipe_.faceFit = {};
    changed = true;
  }
  if (changed)
    Touch();
}

void CharacterCreatorPanel::RenderBodyTab() {
  const CharacterTemplate &tpl = *Template();
  bool changed = false;
  for (const MorphSpec &spec : tpl.bodyMorphs)
    changed |= MorphRow(spec, recipe_.bodyMorphs);
  Spacing();
  if (Button(LC_ROTATE_CCW " Reset Body")) {
    for (const MorphSpec &spec : tpl.bodyMorphs)
      recipe_.bodyMorphs[spec.id] = spec.defaultVal;
    changed = true;
  }
  if (!recipe_.sculpt.empty()) {
    // Made through the MCP sculpt_character tool; kept when editing here.
    Separator();
    Text("Sculpt strokes: %zu", recipe_.sculpt.size());
    if (Button(LC_UNDO_2 " Undo Last Stroke")) {
      recipe_.sculpt.pop_back();
      changed = true;
    }
    SameLine();
    if (Button(LC_ERASER " Clear Sculpt")) {
      recipe_.sculpt.clear();
      changed = true;
    }
  }
  if (changed)
    Touch();
}

void CharacterCreatorPanel::RenderColorsTab() {
  bool changed = false;
  for (const std::string &id : ColorIds()) {
    float rgb[3];
    HexToRgb(recipe_.colors[id], rgb);
    PushID(id.c_str());
    Row(LabelOf(kColorLabels, id));
    if (ColorEdit3("##v", rgb, ImGuiColorEditFlags_DisplayHex)) {
      recipe_.colors[id] = RgbToHex(rgb);
      changed = true;
    }
    PopID();
  }
  if (changed)
    Touch();
}

void CharacterCreatorPanel::RenderFooter(MainWindow &win) {
  const bool locked = win.SceneStructureLocked();
  const bool usable = recipeReady_ && Template() && !locked;
  if (mode_ == Mode::Create) {
    Checkbox("Auto Idle Animation", &autoIdleAnim_);
    SameLine();
    Checkbox("Auto SpringBones (Hair & Skirt)", &autoSpringBones_);
    const bool named = std::string_view(name_).find_first_not_of(" \t") != std::string_view::npos;
    BeginDisabled(!usable || !named);
    if (Button(LC_WAND_SPARKLES " Generate & Spawn", ImVec2(-1.0f, 0.0f)))
      GenerateAndSpawn(win);
    EndDisabled();
  } else {
    const bool held = editMeshIndex_ >= 0 && win.CollabLockedByOther((size_t)editMeshIndex_);
    const bool canApply = usable && editMeshIndex_ >= 0 && !held;
    if (Checkbox("Live Preview", &livePreview_))
      liveQueued_ = unsaved_;
    if (IsItemHovered())
      SetTooltip("Applies every change as soon as the slider or picker is released");
    if (held) {
      SameLine();
      TextDisabled("Being edited by someone else in the room");
    }
    const float half = (GetContentRegionAvail().x - GetStyle().ItemSpacing.x) * 0.5f;
    BeginDisabled(!canApply);
    bool apply = Button(LC_CHECK " Apply Changes", ImVec2(half, 0.0f));
    EndDisabled();
    SameLine();
    if (Button(LC_PLUS " Switch to Create New", ImVec2(-1.0f, 0.0f))) {
      // Next to this one instead of inside it.
      std::optional<glm::vec3> at;
      if (editMeshIndex_ >= 0)
        at = glm::vec3(win.sceneRenderer->GetMesh3DWorldModel((size_t)editMeshIndex_) *
                       glm::vec4(0.0f, 0.0f, 0.0f, 1.0f)) +
             glm::vec3(1.0f, 0.0f, 0.0f);
      OpenForCreate(-1, at ? &*at : nullptr);
      return;
    }
    apply |= livePreview_ && liveQueued_ && !IsAnyItemActive();
    if (apply && canApply)
      ApplyEdit(win);
  }
  if (locked)
    TextDisabled("Stop the game to edit the scene");
}

void CharacterCreatorPanel::RenderStatus() {
  if (!error_.empty()) {
    PushStyleColor(ImGuiCol_Text, kErrorColor);
    TextWrapped("%s", error_.c_str());
    PopStyleColor();
  } else if (!status_.empty()) {
    TextDisabled("%s", status_.c_str());
  } else {
    TextDisabled("Not generated yet");
  }
}

// ------------------------------------------------------------------- actions
namespace {
std::string Stats(const BakeResult &r) {
  char text[128];
  std::snprintf(text, sizeof(text), "%zu vertices  |  %zu triangles  |  %zu bones", r.vertexCount,
                r.triangleCount, r.boneCount);
  return text;
}

// Pause collab file scanning while multi-file character bakes write to disk,
// then kick upload immediately so peers receive the whole bundle in one batch.
struct ScopedFileWrite {
  MainWindow &win;
  explicit ScopedFileWrite(MainWindow &w) : win(w) { win.CollabBeginFileWrite(); }
  ~ScopedFileWrite() { win.CollabEndFileWrite(); }
};
} // namespace

fs::path CharacterCreatorPanel::NewOutputDir(const MainWindow &win, const std::string &name) {
  std::error_code ec;
  const std::string &project = win.projectHandler.projectPath;
  const fs::path root =
      fs::absolute(project.empty() ? fs::current_path(ec) : fs::path(project), ec) / "assets" / "characters";
  // Never into a folder that already holds something.
  const std::string stem = CharacterFileStem(name);
  fs::path dir = root / stem;
  for (int n = 2; fs::exists(dir, ec) && !fs::is_empty(dir, ec); ++n)
    dir = root / (stem + "_" + std::to_string(n));
  return dir;
}

int CharacterCreatorPanel::Spawn(MainWindow &win, const CharacterRecipe &recipe,
                                 const CharacterCatalog &catalog, const SpawnOptions &options,
                                 BakeResult &baked, std::string &warning, std::string &error) {
  SceneRenderer &scene = *win.sceneRenderer;
  const fs::path dir = NewOutputDir(win, recipe.name);
  ScopedFileWrite writeGuard(win);
  if (!BakeCharacter(recipe, catalog, dir.string(), baked, error))
    return -1;
  const size_t index = scene.GetMesh3DCount();
  if (!scene.LoadModelFile(baked.gltfPath) || scene.GetMesh3DCount() != index + 1) {
    error = "Generated, but could not be loaded: " + baked.gltfPath;
    return -1;
  }
  auto &mesh = scene.meshes3d[index];
  mesh.displayName = win.UniqueMeshName(recipe.name, (int)index);

  // Real size, feet on the requested point.
  const glm::vec3 &feet = options.feet;
  const glm::vec3 scale = options.scale / FitScale(mesh);
  scene.SetMesh3DTransform(index, feet, options.rotation, scale);
  scene.SetMesh3DTransform(index, feet + (feet - FeetPosition(mesh)), options.rotation, scale);
  if (options.parentIndex >= 0)
    scene.SetMesh3DParent(index, options.parentIndex, false);
  scene.SetMesh3DDebugSource(index, __FILE__, __LINE__);

  if (options.springBones)
    mesh.springBones = ilmeee::AutoSetupSpringBones(mesh.skeleton);
  if (options.idleAnimation) {
    ilmeee::AnimationClip clip;
    std::string why;
    const fs::path file = dir / (fs::path(baked.gltfPath).stem().string() + "_idle.ilmeeeanim");
    if (ilmeee::GenerateAnimation("idle", mesh.skeleton, 0.0f, 1.0f, clip, why) &&
        ilmeee::SaveAnimationClip(file.string(), clip, why)) {
      mesh.animation = {};
      mesh.animation.enabled = true;
      mesh.animation.clip = ProjectMediaPath(win.projectHandler.projectPath, file.string());
    } else {
      warning = "Idle animation was not created: " + why;
      win.PushMessage("[WARNING] Character: " + warning);
    }
  }

  win.SelectMesh(index, -1);
  if (!win.projectHandler.projectPath.empty()) {
    win.projectHandler.rootAsset =
        win.projectHandler.BuildAssetTree(win.projectHandler.projectPath);
    win.projectHandler.isOpenedProject = true; // refresh the Explorer
  }
  win.PushMessage("[SUCCESS] Character created: " + baked.gltfPath);
  return (int)index;
}

bool CharacterCreatorPanel::Rebake(MainWindow &win, size_t meshIndex, CharacterRecipe &recipe,
                                   const CharacterCatalog &catalog, BakeResult &baked,
                                   std::string &error) {
  SceneRenderer &scene = *win.sceneRenderer;
  const std::string path = scene.GetMesh3DPath(meshIndex);
  const fs::path recipeFile(FindCharacterRecipeForAsset(path));
  if (recipeFile.empty()) {
    error = "This object is not a generated character.";
    return false;
  }
  // The recipe's name decides the file names, which must not change here.
  std::string stem = recipeFile.filename().string();
  stem.resize(stem.size() - kRecipeSuffix.size());
  if (CharacterFileStem(recipe.name) != stem)
    recipe.name = stem;
  if (CharacterFileStem(recipe.name) != stem) {
    error = "Rename the character files to letters, digits, '-' and '_' to edit them.";
    return false;
  }
  {
    ScopedFileWrite writeGuard(win);
    if (!BakeCharacter(recipe, catalog, recipeFile.parent_path().string(), baked, error))
      return false;
  }

  // Copies of the object show the same files, so they are reloaded as well.
  bool ok = true;
  for (size_t i = 0; i < scene.GetMesh3DCount(); ++i) {
    if (scene.GetMesh3DPath(i) != path)
      continue;
    const float oldFit = FitScale(scene.meshes3d[i]);
    const glm::vec3 oldFeet = FeetPosition(scene.meshes3d[i]);
    if (!scene.ReloadMeshFileInPlace(i)) {
      error = "Generated, but could not be reloaded: " + path;
      ok = false;
      continue;
    }
    // A new height changes the auto-fit; without this the character would
    // keep its old height and its feet would leave the ground.
    auto &mesh = scene.meshes3d[i];
    const float newFit = FitScale(mesh);
    if (newFit != oldFit)
      scene.SetMesh3DTransform(i, mesh.userPosition, mesh.userRotation,
                               mesh.userScale * (oldFit / newFit));
    const glm::vec3 moved = oldFeet - FeetPosition(mesh);
    if (glm::length(moved) > 1e-5f)
      scene.SetMesh3DTransform(i, mesh.userPosition + moved, mesh.userRotation, mesh.userScale);
  }
  return ok;
}

void CharacterCreatorPanel::GenerateAndSpawn(MainWindow &win) {
  error_.clear();
  status_.clear();
  recipe_.name = name_;
  SpawnOptions options;
  options.parentIndex = parentIndex_;
  options.feet = spawnPos_.value_or(glm::vec3(0.0f));
  options.idleAnimation = autoIdleAnim_;
  options.springBones = autoSpringBones_;
  BakeResult baked;
  std::string warning;
  const int index = Spawn(win, recipe_, catalog_, options, baked, warning, error_);
  if (index < 0) {
    win.PushMessage("[ERROR] Character: " + error_);
    return;
  }
  win.RecordEditorHistory();
  OpenForEdit((size_t)index, baked.recipePath);
  status_ = Stats(baked);
  if (error_.empty())
    error_ = warning;
}

void CharacterCreatorPanel::ApplyEdit(MainWindow &win) {
  liveQueued_ = false; // a failing change is not retried every frame
  error_.clear();
  const size_t index = (size_t)editMeshIndex_;
  if (!SameFile(FindCharacterRecipeForAsset(win.sceneRenderer->GetMesh3DPath(index)), recipePath_)) {
    error_ = "This object no longer uses the character being edited.";
    return;
  }
  // A renamed object renames the recipe too when the file names allow it.
  std::string stem = fs::path(recipePath_).filename().string();
  stem.resize(stem.size() - kRecipeSuffix.size());
  const std::string &shown = win.sceneRenderer->GetMesh3DName(index);
  if (CharacterFileStem(shown) == stem)
    recipe_.name = shown;
  BakeResult baked;
  if (!Rebake(win, index, recipe_, catalog_, baked, error_)) {
    win.PushMessage("[ERROR] Character: " + error_);
    return;
  }
  win.RecordEditorHistory();
  unsaved_ = false;
  status_ = Stats(baked);
}
