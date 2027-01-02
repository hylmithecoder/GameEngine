#include "PropInspector.hpp"
#include "../../../include/core_engine/GltfModel.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "EnvironmentCreatorPanel.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <unistd.h>

using namespace ImGui;
using namespace ilmeee::envgen;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

constexpr int kPreviewTexture = 512;
constexpr double kSettleSeconds = 0.35; // typing pauses before the full bake
const ImVec4 kErrorCol(1.0f, 0.45f, 0.40f, 1.0f);
const ImVec4 kOkCol(0.45f, 0.88f, 0.55f, 1.0f);
const ImVec4 kSetCol(1.0f, 0.82f, 0.45f, 1.0f);

int64_t TimeOf(const std::string &path) {
  std::error_code ec;
  const auto t = fs::last_write_time(path, ec);
  return ec ? 0 : (int64_t)t.time_since_epoch().count();
}

void HexToRgb(const std::string &hex, float rgb[3]) {
  unsigned r = 200, g = 200, b = 200;
  if (hex.size() == 7)
    std::sscanf(hex.c_str(), "#%2x%2x%2x", &r, &g, &b);
  rgb[0] = (float)r / 255.0f;
  rgb[1] = (float)g / 255.0f;
  rgb[2] = (float)b / 255.0f;
}

std::string RgbToHex(const float rgb[3]) {
  const auto byte = [](float v) {
    return (int)std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f);
  };
  char buf[8];
  std::snprintf(buf, sizeof(buf), "#%02X%02X%02X", byte(rgb[0]), byte(rgb[1]), byte(rgb[2]));
  return buf;
}

// "#RRGGBB" with a switch, for optional colours.
bool OptionalColor(const char *label, std::string &hex) {
  bool changed = false, on = !hex.empty();
  PushID(label);
  if (Checkbox("##on", &on)) {
    hex = on ? "#C8C8C8" : "";
    changed = true;
  }
  SameLine();
  BeginDisabled(!on);
  float rgb[3];
  HexToRgb(hex, rgb);
  if (ColorEdit3("##rgb", rgb, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
    hex = RgbToHex(rgb);
    changed = true;
  }
  EndDisabled();
  SameLine();
  TextUnformatted(label);
  PopID();
  return changed;
}

bool InputString(const char *id, std::string &value, const char *hint = "") {
  char buf[512];
  std::snprintf(buf, sizeof(buf), "%s", value.c_str());
  if (!InputTextWithHint(id, hint, buf, sizeof(buf)))
    return false;
  value = buf;
  return true;
}

bool IsImage(const std::string &path) {
  std::string ext = fs::path(path).extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg";
}

// Project file: typed, or dropped from the Explorer. Stored relative to the
// project so that it travels with it.
bool FileField(const std::string &project, const char *label, std::string &value, bool model) {
  bool changed = false;
  PushID(label);
  SetNextItemWidth(GetContentRegionAvail().x - 78.0f);
  std::string edit = value;
  InputString("##path", edit, model ? "drop a .gltf / .glb" : "drop a .png / .jpg");
  if (IsItemDeactivatedAfterEdit() || (edit != value && edit.empty())) {
    value = edit;
    changed = true;
  } else if (edit != value && !IsItemActive()) {
    value = edit;
    changed = true;
  }
  if (BeginDragDropTarget()) {
    if (const ImGuiPayload *pl = AcceptDragDropPayload("ASSET_PATH")) {
      const std::string path((const char *)pl->Data);
      if (model ? ilmeee::gltf::IsGltfPath(path) : IsImage(path)) {
        std::error_code ec;
        const fs::path rel = fs::relative(path, project, ec);
        value = !ec && !rel.empty() && *rel.begin() != ".." ? rel.generic_string() : path;
        changed = true;
      }
    }
    EndDragDropTarget();
  }
  SameLine();
  TextUnformatted(label);
  PopID();
  return changed;
}

} // namespace

PropInspector &MainWindow::PropEditor() {
  if (!propInspector)
    propInspector = std::make_unique<PropInspector>();
  return *propInspector;
}

PropInspector::~PropInspector() {
  if (job_.valid())
    job_.wait(); // it writes into TempDir()
  std::error_code ec;
  fs::remove_all(TempDir(), ec);
}

fs::path PropInspector::TempDir() const {
  std::error_code ec;
  fs::path base = fs::temp_directory_path(ec);
  if (ec)
    base = fs::path(ilmeee::UserDataRoot()) / "cache";
  return base / ("ilmeee_prop_preview_" + std::to_string((long)getpid()));
}

int PropInspector::TargetIndex(MainWindow &win) const {
  if (win.sceneRenderer && targetId_)
    for (size_t i = 0; i < win.sceneRenderer->meshes3d.size(); ++i)
      if (win.sceneRenderer->meshes3d[i].objectId == targetId_)
        return (int)i;
  return -1;
}

void PropInspector::Load(MainWindow &win, size_t meshIndex, const std::string &recipePath) {
  const auto &mesh = win.sceneRenderer->meshes3d[meshIndex];
  const bool same = targetId_ == mesh.objectId && recipePath_ == recipePath;
  targetId_ = mesh.objectId;
  recipePath_ = recipePath;
  gltfPath_ = mesh.path;
  recipeTime_ = TimeOf(recipePath);
  error_.clear();
  EnvironmentRecipe next;
  loaded_ = LoadEnvironmentRecipe(recipePath, next, error_);
  if (same && loaded_)
    undo_.push_back(saved_); // changed elsewhere
  else
    undo_.clear();
  // The files are named after the recipe: keep writing to these.
  std::string stem = fs::path(recipePath).filename().string();
  stem.resize(stem.size() - std::string(kRecipeSuffix).size());
  if (EnvironmentFileStem(next.name) != stem)
    next.name = stem;
  if (loaded_)
    recipe_ = saved_ = std::move(next);
  revision_ = shown_ = written_ = 0;
  partNamesFor_ = -1;
  settle_ = undoing_ = false;
  presetsStale_ = true;
  status_.clear();
  triangles_ = mesh.indexCount / 3;
}

void PropInspector::Changed() {
  ++revision_;
  lastEdit_ = GetTime();
  status_.clear();
  error_.clear();
}

void PropInspector::Restore(const EnvironmentRecipe &recipe) {
  recipe_ = recipe;
  Changed();
}

void PropInspector::Start(MainWindow &win, bool full) {
  Job job;
  job.full = full;
  job.revision = revision_;
  job.recipe = recipe_;
  BakeOptions options;
  options.projectRoot = win.projectHandler.projectPath;
  if (!full)
    options.maxTextureSize = kPreviewTexture;
  const std::string dir = (TempDir() / (full ? "full" : "preview")).string();
  job_ = std::async(std::launch::async, [job = std::move(job), options, dir]() mutable {
    const auto start = std::chrono::steady_clock::now();
    job.ok = BakeEnvironment(job.recipe, dir, job.baked, job.error, options);
    job.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    return std::move(job);
  });
}

void PropInspector::Finish(MainWindow &win, Job job) {
  SceneRenderer &scene = *win.sceneRenderer;
  if (!job.ok) {
    error_ = job.error;
    shown_ = std::max(shown_, job.revision); // the same bake would fail again
    written_ = std::max(written_, job.revision);
    return;
  }
  std::string error;
  if (!job.full) {
    shown_ = job.revision;
    if (!EnvironmentCreatorPanel::ReloadObjects(scene, gltfPath_, job.baked.gltfPath, false, error))
      error_ = error;
    triangles_ = job.baked.triangleCount;
    return;
  }

  // Copied in one go, so nobody reads a half-written asset.
  win.CollabBeginFileWrite();
  const fs::path dir = fs::path(recipePath_).parent_path();
  std::vector<std::string> files = job.baked.texturePaths;
  files.insert(files.end(), {job.baked.binPath, job.baked.gltfPath, job.baked.recipePath});
  std::error_code ec;
  for (const std::string &f : files) {
    if (f.empty())
      continue;
    fs::copy_file(f, dir / fs::path(f).filename(), fs::copy_options::overwrite_existing, ec);
    if (ec) {
      error = "Cannot write " + (dir / fs::path(f).filename()).string() + ": " + ec.message();
      break;
    }
  }
  win.CollabEndFileWrite();
  shown_ = std::max(shown_, job.revision);
  written_ = job.revision;
  if (!error.empty()) {
    error_ = error;
    return;
  }
  if (!undoing_)
    undo_.push_back(saved_);
  undoing_ = false;
  if (undo_.size() > 64)
    undo_.erase(undo_.begin());
  saved_ = job.recipe;
  recipeTime_ = TimeOf(recipePath_);
  if (!EnvironmentCreatorPanel::ReloadObjects(scene, gltfPath_, {}, true, error))
    error_ = error;
  triangles_ = job.baked.triangleCount;
  win.RecordEditorHistory();
  char text[96];
  std::snprintf(text, sizeof(text), "Saved (%zu triangles, %.1f s)", job.baked.triangleCount, job.seconds);
  status_ = text;
}

void PropInspector::Tick(MainWindow &win) {
  if (job_.valid() && job_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    Job job = job_.get();
    // The object may be gone, or Play may have started, since.
    if (TargetIndex(win) < 0)
      targetId_ = 0;
    else if (!win.builder.IsStopped())
      shown_ = std::min(shown_, job.revision - 1);
    else
      Finish(win, std::move(job));
  }
  const bool held = interacting_;
  interacting_ = false; // Render sets it again while the section is visible
  if (job_.valid() || !targetId_ || !loaded_ || written_ == revision_ || !win.builder.IsStopped())
    return;
  if (TargetIndex(win) < 0) {
    targetId_ = 0;
    return;
  }
  if (settle_ || (!held && GetTime() - lastEdit_ > kSettleSeconds))
    Start(win, true);
  else if (shown_ != revision_)
    Start(win, false);
}

// Where the controls start: beside the labels, yet still visible in a narrow
// Inspector.
static float FieldColumn() {
  return std::clamp(GetWindowWidth() * 0.42f, 90.0f, 160.0f);
}

// Lock toggle + label + "set by hand" mark; the control follows.
void PropInspector::RenderParams(MainWindow &) {
  const PropTypeInfo *info = FindPropType(recipe_.propType);
  if (!info)
    return;
  PropSpec &spec = recipe_.prop;
  const json now = ResolvePropParams(recipe_.propType, spec, recipe_.seed);
  // A group is shown once, with all of its parameters, wherever they are
  // declared.
  std::vector<std::string> groups;
  for (const PropParamDef &p : info->params)
    if (std::find(groups.begin(), groups.end(), p.group) == groups.end())
      groups.push_back(p.group);
  std::vector<const PropParamDef *> rows;
  for (const std::string &g : groups)
    for (const PropParamDef &p : info->params)
      if (p.group == g)
        rows.push_back(&p);
  std::string group;
  bool open = true;
  for (const PropParamDef *row : rows) {
    const PropParamDef &p = *row;
    if (row == rows.front() || p.group != group) {
      group = p.group;
      open = TreeNodeEx(group.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth |
                                           ImGuiTreeNodeFlags_NoTreePushOnOpen);
    }
    if (!open)
      continue;
    PushID(p.key.c_str());
    const bool locked = spec.Locked(p.key), explicitly = spec.params.contains(p.key);
    bool lock = locked;
    if (p.vary > 0.0f) {
      if (Checkbox("##lock", &lock)) {
        if (lock) {
          spec.locks.push_back(p.key);
          spec.params[p.key] = now[p.key]; // keeps what is on screen
        } else {
          std::erase(spec.locks, p.key);
        }
        Changed();
      }
      if (IsItemHovered())
        SetTooltip("Locked: Randomize and a new seed leave this value alone");
    } else {
      Dummy(ImVec2(GetFrameHeight(), GetFrameHeight()));
    }
    SameLine();
    AlignTextToFramePadding();
    if (explicitly)
      TextColored(kSetCol, "%s", p.label.c_str());
    else
      TextUnformatted(p.label.c_str());
    if (IsItemHovered())
      SetTooltip("%s%s%s", p.key.c_str(), p.help.empty() ? "" : "\n", p.help.c_str());
    SameLine(FieldColumn());
    SetNextItemWidth(GetContentRegionAvail().x - (explicitly ? 30.0f : 0.0f));

    json value = now[p.key];
    bool changed = false;
    if (p.type == "float") {
      float v = value.get<float>();
      if (SliderFloat("##v", &v, p.min, p.max, p.max - p.min < 3.0f ? "%.3f" : "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        value = v;
        changed = true;
      }
    } else if (p.type == "int") {
      int v = value.get<int>();
      if (SliderInt("##v", &v, (int)p.min, (int)p.max, "%d", ImGuiSliderFlags_AlwaysClamp)) {
        value = v;
        changed = true;
      }
    } else if (p.type == "bool") {
      bool v = value.get<bool>();
      if (Checkbox("##v", &v)) {
        value = v;
        changed = true;
      }
    } else if (p.type == "enum") {
      const std::string current = value.get<std::string>();
      if (BeginCombo("##v", current.c_str())) {
        interacting_ = true;
        for (const std::string &o : p.options)
          if (Selectable(o.c_str(), o == current)) {
            value = o;
            changed = true;
          }
        EndCombo();
      }
    } else if (p.type == "color") {
      float rgb[3];
      HexToRgb(value.get<std::string>(), rgb);
      if (ColorEdit3("##v", rgb)) {
        value = RgbToHex(rgb);
        changed = true;
      }
    } else {
      std::string text = value.get<std::string>();
      if (InputString("##v", text)) {
        value = text;
        changed = true;
      }
    }
    if (changed) {
      json patch = {{"params", {{p.key, value}}}};
      std::string error;
      if (ApplyPropSpecPatch(recipe_.propType, spec, patch, error))
        Changed();
      else
        error_ = error;
    }
    if (explicitly) {
      SameLine();
      if (SmallButton(LC_X)) {
        spec.params.erase(p.key);
        std::erase(spec.locks, p.key);
        Changed();
      }
      if (IsItemHovered())
        SetTooltip("Back to the preset's value, varied by the seed");
    }
    PopID();
  }
}

void PropInspector::RenderPresets(MainWindow &win) {
  const std::string &project = win.projectHandler.projectPath;
  if (presetsStale_) {
    presets_ = ListPropPresets(project);
    presetsStale_ = false;
  }
  const char *current = "(none)";
  for (const PropPreset &p : presets_)
    if (p.id == recipe_.prop.preset)
      current = p.label.c_str();
  AlignTextToFramePadding();
  TextUnformatted("Preset");
  SameLine(FieldColumn());
  SetNextItemWidth(-1.0f);
  if (BeginCombo("##preset", current)) {
    interacting_ = true;
    for (const PropPreset &p : presets_) {
      if (p.type != recipe_.propType)
        continue;
      PushID(p.id.c_str());
      if (Selectable(p.label.c_str(), p.id == recipe_.prop.preset)) {
        ApplyPropPreset(p, recipe_.propType, recipe_.prop, recipe_.seed, recipe_.wear);
        Changed();
      }
      if (IsItemHovered())
        SetTooltip("%s%s", p.description.empty() ? p.id.c_str() : p.description.c_str(),
                   p.builtin ? "" : "\n(this project)");
      PopID();
    }
    EndCombo();
  }
}

void PropInspector::RenderParts(MainWindow &win) {
  if (!TreeNodeEx("Parts (own mesh, texture, colour)", ImGuiTreeNodeFlags_SpanAvailWidth))
    return;
  if (partNamesFor_ != revision_) {
    partNames_ = PropPartNames(recipe_.propType, recipe_.prop, recipe_.seed);
    partNamesFor_ = revision_;
  }
  const std::string &project = win.projectHandler.projectPath;
  for (const std::string &name : partNames_) {
    const auto it = recipe_.prop.parts.find(name);
    const bool has = it != recipe_.prop.parts.end();
    if (has)
      PushStyleColor(ImGuiCol_Text, kSetCol);
    const bool open = TreeNodeEx(name.c_str(), ImGuiTreeNodeFlags_SpanAvailWidth);
    if (has)
      PopStyleColor();
    if (!open)
      continue;
    PropPartOverride o = has ? it->second : PropPartOverride{};
    bool changed = Checkbox("Hidden", &o.hidden);
    changed |= FileField(project, "Mesh", o.mesh, true);
    if (!o.mesh.empty())
      changed |= Checkbox("Fit into the original part", &o.fit);
    changed |= FileField(project, "Texture", o.texture, false);
    if (!o.texture.empty())
      changed |= DragFloat("Metres per repeat", &o.textureTile, 0.01f, 0.0f, 10.0f, o.textureTile > 0 ? "%.2f" : "once",
                           ImGuiSliderFlags_AlwaysClamp);
    if (BeginCombo("Material", o.material.empty() ? "(from the prop)" : o.material.c_str())) {
      interacting_ = true;
      if (Selectable("(from the prop)", o.material.empty())) {
        o.material.clear();
        changed = true;
      }
      for (const std::string &m : PropMaterialTypes())
        if (Selectable(m.c_str(), m == o.material)) {
          o.material = m;
          changed = true;
        }
      EndCombo();
    }
    changed |= OptionalColor("Colour", o.color);
    changed |= DragFloat3("Offset (m)", &o.offset.x, 0.002f, -5.0f, 5.0f, "%.3f");
    changed |= DragFloat3("Rotation", &o.rotation.x, 0.5f, -360.0f, 360.0f, "%.1f");
    changed |= DragFloat3("Scale", &o.scale.x, 0.01f, 0.01f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
    if (has && Button("Reset part")) {
      o = {};
      changed = true;
    }
    if (changed) {
      if (o == PropPartOverride{})
        recipe_.prop.parts.erase(name);
      else
        recipe_.prop.parts[name] = o;
      Changed();
    }
    TreePop();
  }
  TreePop();
}

void PropInspector::RenderDecals(MainWindow &win) {
  auto &decals = recipe_.prop.decals;
  if (!TreeNodeEx("##decals", ImGuiTreeNodeFlags_SpanAvailWidth, "Decals (%zu)", decals.size()))
    return;
  static constexpr const char *kFaces[] = {"front", "back", "left", "right", "top", "bottom"};
  int remove = -1;
  bool changed = false;
  for (size_t i = 0; i < decals.size(); ++i) {
    PropDecal &d = decals[i];
    PushID((int)i);
    if (TreeNodeEx("##d", ImGuiTreeNodeFlags_SpanAvailWidth, "%zu  %s %s", i + 1, d.type.c_str(), d.text.c_str())) {
      if (BeginCombo("Type", d.type.c_str())) {
        interacting_ = true;
        for (const std::string &t : PropDecalTypes())
          if (Selectable(t.c_str(), t == d.type)) {
            d.type = t;
            changed = true;
          }
        EndCombo();
      }
      if (BeginCombo("Part", d.part.empty() ? "(largest)" : d.part.c_str())) {
        interacting_ = true;
        if (Selectable("(largest)", d.part.empty())) {
          d.part.clear();
          changed = true;
        }
        if (partNames_.empty())
          partNames_ = PropPartNames(recipe_.propType, recipe_.prop, recipe_.seed);
        for (const std::string &n : partNames_)
          if (Selectable(n.c_str(), n == d.part)) {
            d.part = n;
            changed = true;
          }
        EndCombo();
      }
      if (BeginCombo("Face", d.face.c_str())) {
        interacting_ = true;
        for (const char *f : kFaces)
          if (Selectable(f, d.face == f)) {
            d.face = f;
            changed = true;
          }
        EndCombo();
      }
      float uv[2] = {d.u, d.v};
      if (SliderFloat2("Place", uv, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp)) {
        d.u = uv[0];
        d.v = uv[1];
        changed = true;
      }
      changed |= SliderFloat("Size (m)", &d.size, 0.01f, 2.0f, "%.2f", ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
      changed |= SliderFloat("Turn", &d.rotation, -180.0f, 180.0f, "%.0f");
      changed |= SliderFloat("Opacity", &d.opacity, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
      changed |= OptionalColor("Colour", d.color);
      if (d.type == "text" || d.type == "sticker" || d.type == "label")
        changed |= InputString("Text", d.text);
      if (d.type == "image")
        changed |= FileField(win.projectHandler.projectPath, "Image", d.image, false);
      if (Button(LC_TRASH_2 " Remove"))
        remove = (int)i;
      TreePop();
    }
    PopID();
  }
  if (remove >= 0) {
    decals.erase(decals.begin() + remove);
    changed = true;
  }
  if (decals.size() < 32 && Button(LC_PLUS " Add decal")) {
    decals.push_back({});
    changed = true;
  }
  if (changed)
    Changed();
  TreePop();
}

bool PropInspector::Render(MainWindow &win, size_t meshIndex, const std::string &recipePath) {
  const uint64_t id = win.sceneRenderer->meshes3d[meshIndex].objectId;
  const bool busy = job_.valid() || (targetId_ && loaded_ && written_ != revision_);
  if (id != targetId_ || recipePath != recipePath_) {
    if (busy && TargetIndex(win) >= 0) {
      settle_ = true;
      TextDisabled("Saving the previous prop...");
      return true;
    }
    if (job_.valid())
      return true;
    Load(win, meshIndex, recipePath);
  } else if (!busy && GetTime() > nextTimeCheck_) {
    nextTimeCheck_ = GetTime() + 0.5;
    if (TimeOf(recipePath) != recipeTime_)
      Load(win, meshIndex, recipePath);
  }
  if (!loaded_) {
    TextColored(kErrorCol, "%s", error_.c_str());
    return true;
  }
  if (recipe_.kind != "prop")
    return false;

  const PropTypeInfo *info = FindPropType(recipe_.propType);
  PushID("PropInspector");
  const std::string title = std::string(LC_BLOCKS " Prop: ") + (info ? info->label : recipe_.propType) + "###prop";
  SetNextItemOpen(true, ImGuiCond_FirstUseEver);
  const bool handled = recipe_.version >= 2;
  if (!CollapsingHeader(title.c_str())) {
    PopID();
    return handled;
  }

  const bool playing = !win.builder.IsStopped(), held = win.CollabLockedByOther(meshIndex);
  if (playing)
    TextDisabled("Stop Play mode to change the prop.");
  else if (held)
    TextDisabled("Someone else in the room is editing this object.");
  BeginDisabled(playing || held);

  if (recipe_.version < 2) {
    TextWrapped("Made by the first generator (plain boxes). Upgrading rebuilds it from detailed parts; "
                "it keeps its colour, material, wear and seed, and looks different. Nothing changes until you do.");
    if (Button(LC_SPARKLES " Upgrade to detailed parts", ImVec2(-1.0f, 0.0f))) {
      UpgradeEnvironmentRecipe(recipe_);
      Changed();
    }
  } else {
    RenderPresets(win);
    AlignTextToFramePadding();
    TextUnformatted("Seed");
    SameLine(FieldColumn());
    const bool beside = GetContentRegionAvail().x > 230.0f; // room for the button
    SetNextItemWidth(beside ? GetContentRegionAvail().x - 118.0f : -1.0f);
    int seed = (int)std::min<uint32_t>(recipe_.seed, 0x7FFFFFFFu);
    if (InputInt("##seed", &seed, 1, 100)) {
      recipe_.seed = (uint32_t)std::max(0, seed);
      Changed();
    }
    if (beside)
      SameLine();
    if (Button(LC_DICES " Randomize", ImVec2(-1.0f, 0.0f))) {
      std::random_device rd;
      RandomizeProp(recipe_.propType, recipe_.prop, recipe_.seed, (uint32_t)(rd() & 0x7FFFFFFFu));
      Changed();
    }
    if (IsItemHovered())
      SetTooltip("New seed. Ticked (locked) parameters and wear stay.");
    AlignTextToFramePadding();
    TextUnformatted("Wear");
    SameLine(FieldColumn());
    SetNextItemWidth(-1.0f);
    if (SliderFloat("##wear", &recipe_.wear, 0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp))
      Changed();

    Separator();
    TextDisabled("Tick = locked. Yellow = set by hand.");
    RenderParams(win);
    RenderParts(win);
    RenderDecals(win);

    static constexpr int kSizes[] = {0, 256, 512, 1024, 2048};
    const std::string size = recipe_.prop.textureSize ? std::to_string(recipe_.prop.textureSize) : "automatic";
    if (BeginCombo("Texture size", size.c_str())) {
      interacting_ = true;
      for (const int s : kSizes)
        if (Selectable(s ? std::to_string(s).c_str() : "automatic", s == recipe_.prop.textureSize)) {
          recipe_.prop.textureSize = s;
          Changed();
        }
      EndCombo();
    }
  }

  Separator();
  BeginDisabled(undo_.empty() && written_ == revision_);
  if (Button(LC_UNDO_2 " Undo change")) {
    if (written_ != revision_) {
      Restore(saved_);
    } else {
      const EnvironmentRecipe back = undo_.back();
      undo_.pop_back();
      undoing_ = true;
      Restore(back);
    }
  }
  EndDisabled();
  SameLine();
  BeginDisabled(recipe_.version < 2);
  if (Button(LC_SAVE " Save as preset...")) {
    std::snprintf(presetName_, sizeof(presetName_), "%s", recipe_.name.c_str());
    presetOverwrite_ = false;
    error_.clear();
    OpenPopup("SavePropPreset");
  }
  EndDisabled();
  if (BeginPopup("SavePropPreset")) {
    TextUnformatted("Preset name");
    SetNextItemWidth(260.0f);
    if (IsWindowAppearing())
      SetKeyboardFocusHere();
    const bool enter = InputText("##name", presetName_, sizeof(presetName_), ImGuiInputTextFlags_EnterReturnsTrue);
    Checkbox("Replace if it exists", &presetOverwrite_);
    if (Button("Save") || enter) {
      PropPreset preset;
      preset.label = presetName_;
      preset.type = recipe_.propType;
      preset.seed = recipe_.seed;
      preset.wear = recipe_.wear;
      preset.spec = recipe_.prop;
      if (SavePropPreset(win.projectHandler.projectPath, preset, presetOverwrite_, error_)) {
        recipe_.prop.preset = preset.id;
        status_ = "Saved preset " + preset.id;
        presetsStale_ = true;
        win.PushMessage("[SUCCESS] Prop preset saved: " + preset.path);
        if (!win.projectHandler.projectPath.empty())
          win.projectHandler.rootAsset = win.projectHandler.BuildAssetTree(win.projectHandler.projectPath);
        CloseCurrentPopup();
      }
    }
    if (!error_.empty())
      TextColored(kErrorCol, "%s", error_.c_str());
    EndPopup();
  }

  EndDisabled();
  interacting_ |= IsAnyItemActive();

  if (!error_.empty())
    TextColored(kErrorCol, "%s", error_.c_str());
  else if (written_ != revision_)
    TextDisabled("%s", job_.valid() ? "Baking..." : "Preview, not saved yet");
  else if (!status_.empty())
    TextColored(kOkCol, "%s", status_.c_str());
  else
    TextDisabled("%zu triangles", triangles_);
  PopID();
  return handled;
}
