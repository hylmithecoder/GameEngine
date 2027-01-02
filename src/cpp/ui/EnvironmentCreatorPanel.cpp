#include "EnvironmentCreatorPanel.hpp"
#include "../../../include/core_engine/FogSettings.hpp"
#include "../../../include/core_engine/ParticleSystem.hpp"
#include "../../../include/core_engine/PostProcessSettings.hpp"
#include "../../../include/ui/MainWindow.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

using namespace ImGui;
using namespace ilmeee::envgen;
namespace fs = std::filesystem;

namespace {

constexpr float kLabelW = 132.0f;
const ImVec4 kErrorCol(1.0f, 0.45f, 0.40f, 1.0f);
const ImVec4 kOkCol(0.45f, 0.88f, 0.55f, 1.0f);

void Row(const char *label) {
  AlignTextToFramePadding();
  TextUnformatted(label);
  SameLine(kLabelW);
  SetNextItemWidth(-1.0f);
}

float FitScale(const SceneRenderer::Mesh3D &mesh) {
  const float s = glm::length(glm::vec3(mesh.autoFit[0]));
  return std::isfinite(s) && s > 1e-6f ? s : 1.0f;
}

glm::vec3 ModelOriginLocal(const SceneRenderer::Mesh3D &mesh) {
  return glm::vec3(mesh.ComputeModel() * glm::vec4(0.0f, 0.0f, 0.0f, 1.0f));
}

struct ScopedFileWrite {
  MainWindow &win;
  explicit ScopedFileWrite(MainWindow &w) : win(w) { win.CollabBeginFileWrite(); }
  ~ScopedFileWrite() { win.CollabEndFileWrite(); }
};

void HexToRgb(const std::string &hex, float rgb[3]) {
  unsigned r = 140, g = 140, b = 140;
  if (!hex.empty())
    std::sscanf(hex.c_str(), "#%2x%2x%2x", &r, &g, &b);
  rgb[0] = r / 255.0f;
  rgb[1] = g / 255.0f;
  rgb[2] = b / 255.0f;
}

std::string RgbToHex(const float rgb[3]) {
  auto byte = [](float v) {
    return (int)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
  };
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", byte(rgb[0]), byte(rgb[1]),
                byte(rgb[2]));
  return buf;
}

} // namespace

EnvironmentCreatorPanel &MainWindow::EnvironmentCreator() {
  if (!environmentCreator)
    environmentCreator = std::make_unique<EnvironmentCreatorPanel>();
  return *environmentCreator;
}

void EnvironmentCreatorPanel::ApplyPreset(const std::string &id) {
  if (const auto *p = FindPreset(id)) {
    recipe_ = p->recipe;
    presetChoice_ = p->id;
    std::snprintf(name_, sizeof(name_), "%s", recipe_.name.c_str());
  }
}

void EnvironmentCreatorPanel::OpenForCreate(int parentIndex,
                                            const glm::vec3 *spawnPos) {
  mode_ = Mode::Create;
  open_ = focus_ = true;
  parentIndex_ = parentIndex;
  resolveParent_ = true;
  parentId_ = 0;
  spawnPos_ = spawnPos ? std::optional<glm::vec3>(*spawnPos) : std::nullopt;
  editMeshIndex_ = -1;
  editId_ = 0;
  recipePath_.clear();
  error_.clear();
  status_.clear();
  if (!initialized_) {
    ApplyPreset("horror_corridor");
    initialized_ = true;
  }
}

void EnvironmentCreatorPanel::OpenForEdit(size_t meshIndex,
                                          const std::string &recipePath) {
  mode_ = Mode::Edit;
  open_ = focus_ = true;
  editMeshIndex_ = (int)meshIndex;
  resolveEdit_ = true;
  editId_ = 0;
  recipePath_ = recipePath;
  error_.clear();
  status_.clear();
  EnvironmentRecipe loaded;
  if (LoadEnvironmentRecipe(recipePath, loaded, error_)) {
    recipe_ = std::move(loaded);
    presetChoice_ = recipe_.presetId;
    std::snprintf(name_, sizeof(name_), "%s", recipe_.name.c_str());
    initialized_ = true;
  }
}

void EnvironmentCreatorPanel::ResolveObjects(MainWindow &win) {
  if (!win.sceneRenderer)
    return;
  auto &meshes = win.sceneRenderer->meshes3d;
  if (resolveParent_) {
    resolveParent_ = false;
    parentId_ = (parentIndex_ >= 0 && (size_t)parentIndex_ < meshes.size())
                    ? meshes[(size_t)parentIndex_].objectId
                    : 0;
  }
  if (resolveEdit_) {
    resolveEdit_ = false;
    editId_ = (editMeshIndex_ >= 0 && (size_t)editMeshIndex_ < meshes.size())
                  ? meshes[(size_t)editMeshIndex_].objectId
                  : 0;
  }
  parentIndex_ = -1;
  editMeshIndex_ = -1;
  for (size_t i = 0; i < meshes.size(); ++i) {
    if (parentId_ != 0 && meshes[i].objectId == parentId_)
      parentIndex_ = (int)i;
    if (editId_ != 0 && meshes[i].objectId == editId_)
      editMeshIndex_ = (int)i;
  }
}

fs::path EnvironmentCreatorPanel::NewOutputDir(const MainWindow &win,
                                               const std::string &name,
                                               bool isProp) {
  std::error_code ec;
  const std::string &project = win.projectHandler.projectPath;
  const fs::path base =
      fs::absolute(project.empty() ? fs::current_path(ec) : fs::path(project),
                   ec) /
      "assets" / (isProp ? "props" : "environments");
  const std::string stem = EnvironmentFileStem(name);
  fs::path dir = base / stem;
  for (int n = 2; fs::exists(dir, ec) && !fs::is_empty(dir, ec); ++n)
    dir = base / (stem + "_" + std::to_string(n));
  return dir;
}

void EnvironmentCreatorPanel::ApplyAtmosphere(MainWindow &win,
                                              const AtmospherePreset &a) {
  if (!win.sceneRenderer || !a.valid)
    return;
  auto &sr = *win.sceneRenderer;
  sr.SetBackgroundColor(a.background.r, a.background.g, a.background.b, 1.0f);
  if (glm::length(a.sunDirection) > 1e-4f)
    sr.sunLight.direction = glm::normalize(a.sunDirection);
  sr.sunLight.color = a.sunColor;
  sr.sunLight.intensity = a.sunIntensity;

  ilmeee::FogSettings fog = sr.GetFog();
  fog.enabled = a.fogEnabled;
  if (a.fogMode == "linear")
    fog.mode = ilmeee::FogMode::Linear;
  else if (a.fogMode == "exp" || a.fogMode == "exponential")
    fog.mode = ilmeee::FogMode::Exponential;
  else
    fog.mode = ilmeee::FogMode::ExponentialSquared;
  fog.color = a.fogColor;
  fog.density = a.fogDensity;
  fog.start = a.fogStart;
  fog.end = a.fogEnd;
  fog.heightFog = a.heightFog;
  fog.heightDensity = a.heightDensity;
  fog.heightBase = a.heightBase;
  fog.heightFalloff = a.heightFalloff;
  sr.SetFog(fog);

  if (!a.postPreset.empty()) {
    ilmeee::PostProcessSettings pp = sr.GetPostProcess();
    if (ilmeee::ApplyPostProcessPreset(pp, a.postPreset))
      sr.SetPostProcess(pp);
  }
}

bool EnvironmentCreatorPanel::Spawn(MainWindow &win,
                                    const EnvironmentRecipe &recipe,
                                    const SpawnOptions &options,
                                    BakeResult &baked, SpawnOutput &out,
                                    std::string &error) {
  out = {};
  if (!win.sceneRenderer) {
    error = "No active scene renderer";
    return false;
  }
  SceneRenderer &scene = *win.sceneRenderer;
  const bool isProp = (recipe.kind == "prop");
  const fs::path dir = NewOutputDir(win, recipe.name, isProp);

  {
    ScopedFileWrite writeGuard(win);
    if (!BakeEnvironment(recipe, dir.string(), baked, error,
                         {win.projectHandler.projectPath}))
      return false;
  }

  const size_t rootIdx = scene.GetMesh3DCount();
  if (!scene.LoadModelFile(baked.gltfPath) ||
      scene.GetMesh3DCount() != rootIdx + 1) {
    error = "Baked environment could not be loaded: " + baked.gltfPath;
    return false;
  }

  auto &rootMesh = scene.meshes3d[rootIdx];
  rootMesh.displayName = win.UniqueMeshName(recipe.name, (int)rootIdx);

  // Undo auto-fit so 1 unit == 1 metre and model origin (0,0,0) lands exactly
  // at options.position in parent space.
  const glm::vec3 scaled = options.scale / FitScale(rootMesh);
  scene.SetMesh3DTransform(rootIdx, options.position, options.rotation, scaled);
  const glm::vec3 shift = options.position - ModelOriginLocal(rootMesh);
  scene.SetMesh3DTransform(rootIdx, options.position + shift, options.rotation,
                           scaled);
  if (options.parentIndex >= 0)
    scene.SetMesh3DParent(rootIdx, options.parentIndex, false);
  scene.SetMesh3DDebugSource(rootIdx, __FILE__, __LINE__);

  if (options.autoCollider) {
    rootMesh.collider.enabled = true;
    rootMesh.collider.shape = ilmeee::ColliderShape::Mesh;
    rootMesh.collider.isTrigger = false;
    scene.FitColliderToMesh(rootIdx, rootMesh.collider);
    rootMesh.meshColliderCache.reset();
  }

  const glm::mat4 rootWorldModel = scene.GetMesh3DWorldModel(rootIdx);
  auto toWorld = [&](const glm::vec3 &localPt) {
    return glm::vec3(rootWorldModel * glm::vec4(localPt, 1.0f));
  };

  out.rootIndex = (int)rootIdx;
  out.worldPlayerSpawn = toWorld(baked.playerSpawn);
  for (const auto &[anchorName, pt] : baked.anchors)
    out.worldAnchors.emplace_back(anchorName, toWorld(pt));

  // Auto-spawn child Lights positioned at fixture anchors
  if (options.spawnLights && !baked.lights.empty()) {
    for (const auto &la : baked.lights) {
      const glm::vec3 wp = toWorld(la.position);
      const int idx = win.SpawnSceneObject(3, -1, wp);
      if (idx < 0)
        continue;
      auto &lm = scene.meshes3d[(size_t)idx];
      lm.displayName = win.UniqueMeshName(la.name, idx);
      lm.lightType = (la.lightType == "spot") ? 2 : 1;
      lm.lightColor = la.color;
      lm.lightIntensity = la.intensity;
      lm.lightRange = la.range;
      lm.lightSpotAngle = la.spotAngle;
      scene.SetMesh3DParent((size_t)idx, (int)rootIdx, true);
      out.lightIndices.push_back(idx);
    }
  }

  // Auto-spawn child Particle systems (dust/mist/etc.)
  if (options.spawnParticles && !baked.particles.empty()) {
    for (const auto &pa : baked.particles) {
      const glm::vec3 wp = toWorld(pa.position);
      const int idx = win.SpawnSceneObject(9, -1, wp);
      if (idx < 0)
        continue;
      auto &pm = scene.meshes3d[(size_t)idx];
      pm.displayName = win.UniqueMeshName(pa.name, idx);
      ilmeee::ApplyParticlePreset(pm.particle, pa.preset);
      pm.particle.boxSize = pa.emitterSize;
      pm.particleRuntime.Reset(pm.objectId);
      scene.SetMesh3DParent((size_t)idx, (int)rootIdx, true);
      out.particleIndices.push_back(idx);
    }
  }

  if (options.applyAtmosphere && baked.atmosphere.valid) {
    ApplyAtmosphere(win, baked.atmosphere);
    out.atmosphereApplied = true;
  }

  win.SelectMesh(rootIdx, -1);
  if (!win.projectHandler.projectPath.empty()) {
    win.projectHandler.rootAsset =
        win.projectHandler.BuildAssetTree(win.projectHandler.projectPath);
    win.projectHandler.isOpenedProject = true;
  }
  win.PushMessage("[SUCCESS] Environment generated: " + baked.gltfPath);
  return true;
}

bool EnvironmentCreatorPanel::Rebake(MainWindow &win, size_t meshIndex,
                                     EnvironmentRecipe &recipe,
                                     BakeResult &baked, std::string &error) {
  if (!win.sceneRenderer || meshIndex >= win.sceneRenderer->GetMesh3DCount()) {
    error = "Invalid mesh index";
    return false;
  }
  SceneRenderer &scene = *win.sceneRenderer;
  const std::string path = scene.GetMesh3DPath(meshIndex);
  const fs::path recipeFile(FindEnvironmentRecipeForAsset(path));
  if (recipeFile.empty()) {
    error = "Selected object is not a generated environment or prop";
    return false;
  }

  std::string stem = recipeFile.filename().string();
  const size_t suffixLen = std::string(kRecipeSuffix).size();
  if (stem.size() > suffixLen)
    stem.resize(stem.size() - suffixLen);
  if (EnvironmentFileStem(recipe.name) != stem)
    recipe.name = stem;

  {
    ScopedFileWrite writeGuard(win);
    if (!BakeEnvironment(recipe, recipeFile.parent_path().string(), baked,
                         error, {win.projectHandler.projectPath}))
      return false;
  }
  if (!ReloadObjects(scene, path, {}, true, error))
    return false;
  win.PushMessage("[SUCCESS] Environment rebaked: " + baked.gltfPath);
  return true;
}

bool EnvironmentCreatorPanel::ReloadObjects(SceneRenderer &scene,
                                            const std::string &path,
                                            const std::string &from,
                                            bool refitColliders,
                                            std::string &error) {
  bool ok = true;
  for (size_t i = 0; i < scene.GetMesh3DCount(); ++i) {
    if (scene.GetMesh3DPath(i) != path)
      continue;
    const float oldFit = FitScale(scene.meshes3d[i]);
    const glm::vec3 oldOrigin = ModelOriginLocal(scene.meshes3d[i]);
    if (!scene.ReloadMeshFileInPlace(i, from)) {
      error = "Baked, but could not reload mesh: " + path;
      ok = false;
      continue;
    }
    auto &m = scene.meshes3d[i];
    const float newFit = FitScale(m);
    if (std::abs(newFit - oldFit) > 1e-6f) {
      scene.SetMesh3DTransform(i, m.userPosition, m.userRotation,
                               m.userScale * (oldFit / newFit));
    }
    const glm::vec3 moved = oldOrigin - ModelOriginLocal(m);
    if (glm::length(moved) > 1e-5f) {
      scene.SetMesh3DTransform(i, m.userPosition + moved, m.userRotation,
                               m.userScale);
    }
    if (m.collider.enabled && refitColliders) {
      scene.FitColliderToMesh(i, m.collider);
      m.meshColliderCache.reset();
    }
  }
  return ok;
}

void EnvironmentCreatorPanel::GenerateAndSpawn(MainWindow &win) {
  error_.clear();
  status_.clear();
  recipe_.name = name_[0] ? std::string(name_) : std::string("Environment");
  SpawnOptions opts;
  opts.parentIndex = parentIndex_;
  opts.position = spawnPos_.value_or(glm::vec3(0.0f));
  opts.autoCollider = autoCollider_;
  opts.spawnLights = spawnLights_;
  opts.spawnParticles = spawnParticles_;
  opts.applyAtmosphere = applyAtmosphere_;

  BakeResult baked;
  SpawnOutput out;
  if (!Spawn(win, recipe_, opts, baked, out, error_))
    return;
  win.RecordEditorHistory();
  status_ = "Generated " + std::to_string(baked.triangleCount) + " tris, " +
            std::to_string(out.lightIndices.size()) + " lights.";
}

void EnvironmentCreatorPanel::ApplyEdit(MainWindow &win) {
  error_.clear();
  status_.clear();
  if (editMeshIndex_ < 0) {
    error_ = "Target environment object no longer exists in the scene";
    return;
  }
  BakeResult baked;
  if (!Rebake(win, (size_t)editMeshIndex_, recipe_, baked, error_))
    return;
  if (applyAtmosphere_ && baked.atmosphere.valid)
    ApplyAtmosphere(win, baked.atmosphere);
  win.RecordEditorHistory();
  status_ = "Rebaked (" + std::to_string(baked.triangleCount) + " tris).";
}

void EnvironmentCreatorPanel::Render(MainWindow &win) {
  if (!open_)
    return;
  ResolveObjects(win);
  if (focus_) {
    SetNextWindowFocus();
    focus_ = false;
  }
  SetNextWindowSize(ImVec2(430, 620), ImGuiCond_FirstUseEver);
  const char *title = (mode_ == Mode::Edit)
                          ? LC_LAYERS " Edit Environment###EnvironmentCreator"
                          : LC_LAYERS " Environment Generator###EnvironmentCreator";
  if (!Begin(title, &open_)) {
    End();
    return;
  }

  const bool locked = !win.builder.IsStopped();
  if (locked)
    TextColored(kErrorCol, "Stop Play mode to generate or edit environments.");

  BeginDisabled(locked);

  // Preset picker
  Row("Preset");
  const auto &presets = BuiltinPresets();
  const char *curPresetLabel = "(Custom)";
  for (const auto &p : presets)
    if (p.id == presetChoice_)
      curPresetLabel = p.label.c_str();
  if (BeginCombo("##EnvPreset", curPresetLabel)) {
    for (const auto &p : presets) {
      const bool sel = (p.id == presetChoice_);
      if (Selectable(p.label.c_str(), sel))
        ApplyPreset(p.id);
      if (IsItemHovered())
        SetTooltip("%s", p.description.c_str());
    }
    EndCombo();
  }

  Row("Name");
  InputText("##EnvName", name_, sizeof(name_));

  Row("Kind");
  if (BeginCombo("##EnvKind", recipe_.kind.c_str())) {
    for (const auto &k : SupportedKinds()) {
      if (Selectable(k.c_str(), k == recipe_.kind)) {
        recipe_.kind = k;
        presetChoice_.clear();
      }
    }
    EndCombo();
  }

  if (recipe_.kind == "prop") {
    Row("Prop Type");
    if (BeginCombo("##EnvPropType", recipe_.propType.c_str())) {
      for (const auto &pt : SupportedPropTypes()) {
        if (Selectable(pt.c_str(), pt == recipe_.propType) &&
            pt != recipe_.propType) {
          recipe_.propType = pt;
          recipe_.prop = {};
        }
      }
      EndCombo();
    }
    if (recipe_.version >= 2) {
      Row("Prop Preset");
      if (BeginCombo("##EnvPropPreset", recipe_.prop.preset.empty()
                                            ? "(defaults)"
                                            : recipe_.prop.preset.c_str())) {
        if (IsWindowAppearing())
          propPresets_ = ListPropPresets(win.projectHandler.projectPath);
        if (Selectable("(defaults)", recipe_.prop.preset.empty()))
          recipe_.prop = {};
        for (const auto &p : propPresets_) {
          if (p.type != recipe_.propType)
            continue;
          PushID(p.id.c_str());
          if (Selectable(p.label.c_str(), p.id == recipe_.prop.preset))
            ApplyPropPreset(p, recipe_.propType, recipe_.prop, recipe_.seed,
                            recipe_.wear);
          if (IsItemHovered())
            SetTooltip("%s", p.description.c_str());
          PopID();
        }
        EndCombo();
      }
    }
  }
  if (recipe_.version < 2) {
    TextWrapped("Made by the first generator. It stays that way unless you "
                "upgrade it; Rebake then uses detailed props and surfaces.");
    if (Button("Upgrade recipe"))
      UpgradeEnvironmentRecipe(recipe_);
  }

  // Seed + Randomize
  Row("Seed");
  int seedInt = (int)recipe_.seed;
  SetNextItemWidth(GetContentRegionAvail().x - 78.0f);
  if (InputInt("##EnvSeed", &seedInt, 1, 100))
    recipe_.seed = (uint32_t)std::max(0, seedInt);
  SameLine();
  if (Button("Random", ImVec2(-1.0f, 0.0f))) {
    std::random_device rd;
    recipe_.seed = (uint32_t)(rd() & 0x7FFFFFFFu);
  }

  Separator();

  if (recipe_.kind != "prop") {
    if (CollapsingHeader("Dimensions & Layout", ImGuiTreeNodeFlags_DefaultOpen)) {
      Row("Width (m)");
      SliderFloat("##EnvW", &recipe_.width, 2.5f, 80.0f, "%.1f m");
      Row("Length (m)");
      SliderFloat("##EnvL", &recipe_.length, 2.5f, 80.0f, "%.1f m");
      const bool isOutdoor =
          (recipe_.kind == "terrain" || recipe_.kind == "forest" ||
           recipe_.kind == "alley" || recipe_.kind == "courtyard");
      if (!isOutdoor || recipe_.kind == "alley" || recipe_.kind == "courtyard") {
        Row("Height (m)");
        SliderFloat("##EnvH", &recipe_.height, 2.2f, 14.0f, "%.1f m");
      }
      if (recipe_.kind == "terrain" || recipe_.kind == "forest") {
        Row("Hill Height");
        SliderFloat("##EnvHill", &recipe_.hillHeight, 0.0f, 10.0f, "%.1f m");
        Row("Path Width");
        SliderFloat("##EnvPathW", &recipe_.pathWidth, 1.0f, 10.0f, "%.1f m");
        Row("Grid Detail");
        SliderInt("##EnvGrid", &recipe_.terrainResolution, 12, 64);
      } else if (!isOutdoor) {
        Checkbox("Ceiling", &recipe_.ceiling);
        SameLine();
        Checkbox("Beams", &recipe_.beams);
        SameLine();
        Checkbox("Baseboards", &recipe_.baseboards);
        SameLine();
        Checkbox("Pillars", &recipe_.pillars);
      }
      Row("Lights");
      SliderInt("##EnvLights", &recipe_.lightCount, 0, 8);
      Row("Prop Density");
      SliderFloat("##EnvPropDens", &recipe_.propDensity, 0.0f, 1.0f, "%.2f");
    }
  }

  if (CollapsingHeader("Materials & Weathering", ImGuiTreeNodeFlags_DefaultOpen)) {
    Row("Global Wear");
    if (SliderFloat("##EnvWear", &recipe_.wear, 0.0f, 1.0f, "%.2f")) {
      for (auto &[_, ms] : recipe_.materials)
        ms.wear = recipe_.wear;
    }

    const std::vector<std::string> slots =
        (recipe_.kind == "prop" && recipe_.version >= 2)
            ? std::vector<std::string>{}
        : (recipe_.kind == "prop")
            ? std::vector<std::string>{"primary", "secondary"}
        : (recipe_.kind == "terrain" || recipe_.kind == "forest")
            ? std::vector<std::string>{"ground", "path", "bark", "foliage"}
            : std::vector<std::string>{"floor", "wall", "ceiling", "trim"};

    if (slots.empty())
      TextDisabled("Colours, sizes and parts: in the Inspector, once it is in "
                   "the scene.");
    for (const auto &slot : slots) {
      PushID(slot.c_str());
      MaterialSpec &ms = recipe_.materials[slot];
      if (ms.type.empty())
        ms.type = (slot == "floor")     ? "wood_plank"
                  : (slot == "ground")  ? "grass"
                  : (slot == "path")    ? "dirt"
                  : (slot == "bark")    ? "bark"
                  : (slot == "foliage") ? "foliage"
                                        : "concrete";
      Row(slot.c_str());
      SetNextItemWidth(GetContentRegionAvail().x - 36.0f);
      if (BeginCombo("##MatType", ms.type.c_str())) {
        for (const auto &mt : SupportedMaterialTypes()) {
          if (Selectable(mt.c_str(), mt == ms.type))
            ms.type = mt;
        }
        EndCombo();
      }
      SameLine();
      float rgb[3];
      HexToRgb(ms.color, rgb);
      if (ColorEdit3("##MatCol", rgb,
                     ImGuiColorEditFlags_NoInputs |
                         ImGuiColorEditFlags_NoLabel)) {
        ms.color = RgbToHex(rgb);
      }
      PopID();
    }
  }

  Separator();
  if (mode_ == Mode::Create) {
    Checkbox("Auto Mesh Collider", &autoCollider_);
    SameLine();
    Checkbox("Spawn Lights", &spawnLights_);
    Checkbox("Spawn Particles", &spawnParticles_);
    SameLine();
    Checkbox("Apply Atmosphere", &applyAtmosphere_);
    Spacing();
    if (Button(LC_SPARKLES " Generate & Spawn", ImVec2(-1.0f, 34.0f)))
      GenerateAndSpawn(win);
  } else {
    Checkbox("Also apply Atmosphere preset", &applyAtmosphere_);
    Spacing();
    if (Button(LC_REFRESH_CW " Rebake Environment", ImVec2(-1.0f, 34.0f)))
      ApplyEdit(win);
  }

  EndDisabled();

  if (!error_.empty())
    TextColored(kErrorCol, "%s", error_.c_str());
  else if (!status_.empty())
    TextColored(kOkCol, "%s", status_.c_str());

  End();
}
