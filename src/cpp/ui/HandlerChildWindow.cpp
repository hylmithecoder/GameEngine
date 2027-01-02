#include "../../../include/core_engine/AnsiText.hpp"
#include "../../../include/core_engine/Debugger.hpp"
#include "../../../include/core_engine/IlmeeeScene.hpp"
#include "../../../include/core_engine/MovementScript.hpp"
#include "../../../include/core_engine/InspectMode.hpp"
#include "../../../include/core_engine/Prefab.hpp"
#include "../../../include/core_engine/ProjectIdentity.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/core_engine/core_editor/EditorDockSpace.hpp"
#include "../../../include/core_engine/net/Protocol.hpp"
#include "../../../include/ui/FlowLayout.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/core_engine/CrashReporter.hpp"
#include "../../../include/core_engine/CharacterGenerator.hpp"
#include "../../../include/core_engine/EnvironmentGenerator.hpp"
#include "CharacterCreatorPanel.hpp"
#include "ColliderGizmoPrefs.hpp"
#include "EnvironmentCreatorPanel.hpp"
#include "PropInspector.hpp"
#include <algorithm>
#include <core_engine/ModelFormats.hpp>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <nfd.h>
#include <stb/stb_image.h>

static const char *kSpawnNames[] = {"Cube",   "Sphere",       "Plane",
                                    "Light",  "Camera",       "Audio Source",
                                    "Video Screen", "Text (3D)", "Sprite",
                                    "Particle Emitter", "Canvas"};
// Icons of the create menu, same order as kSpawnNames.
static const char *kSpawnIcons[] = {LC_BOX,      LC_CIRCLE, LC_SQUARE,
                                    LC_LIGHTBULB, LC_CAMERA, LC_VOLUME_2,
                                    LC_VIDEO,    LC_TYPE,   LC_IMAGE,
                                    LC_SPARKLES, LC_APP_WINDOW};
static std::string SpawnLabel(int kind) {
  return std::string(kSpawnIcons[kind]) + " " + kSpawnNames[kind];
}
// Scene objects SpawnSceneObject can create; the entry after them is Canvas.
static constexpr int kSpawnObjectCount = 10;
static constexpr int kSpawnSprite = 8;
static constexpr int kSpawnParticle = 9;
// Create-menu order: 2D projects list the Sprite first.
static int SpawnKindAt(int row, bool is2D) {
  if (!is2D) return row;
  if (row == 0) return kSpawnSprite;
  return row <= kSpawnSprite ? row - 1 : row;
}

namespace {
// Explorer sends absolute file paths. Keep scene references project-relative
// and reject links escaping assets, so built games can copy the same image.
std::string ProjectUiImagePath(const std::string &project,
                               const std::string &source) {
  namespace fs = std::filesystem;
  if (project.empty() || source.empty()) return {};
  std::error_code ec;
  const fs::path root = fs::canonical(project, ec);
  if (ec) return {};
  const fs::path assets = fs::canonical(root / "assets", ec);
  if (ec) return {};
  const fs::path assetsInProject = assets.lexically_relative(root);
  if (assetsInProject != fs::path("assets")) return {};
  const fs::path image = fs::canonical(source, ec);
  if (ec || !fs::is_regular_file(image, ec) || ec) return {};
  const fs::path withinAssets = image.lexically_relative(assets);
  if (withinAssets.empty() || *withinAssets.begin() == "..") return {};
  std::string ext = image.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" &&
      ext != ".bmp" && ext != ".tga" && ext != ".psd") return {};
  int width = 0, height = 0, channels = 0;
  if (!stbi_info(image.string().c_str(), &width, &height, &channels) ||
      width <= 0 || height <= 0) return {};
  return image.lexically_relative(root).generic_string();
}

} // namespace

// Audio/video clip reference as stored in the scene: relative to the project
// when the file is inside it (so built games find it), absolute otherwise
// (the game build then gathers it under assets/external/).
std::string ProjectMediaPath(const std::string &project,
                             const std::string &source) {
  namespace fs = std::filesystem;
  if (source.empty() || ilmeee::IsMediaUrl(source) || project.empty())
    return source;
  std::error_code ec;
  const fs::path root = fs::weakly_canonical(project, ec);
  // A relative path means "inside the project", never the process CWD (which
  // is the app bundle's Resources dir on macOS).
  fs::path input(source);
  if (input.is_relative())
    input = fs::path(project) / input;
  const fs::path file = fs::weakly_canonical(input, ec);
  if (ec)
    return source;
  const fs::path rel = file.lexically_relative(root);
  if (rel.empty() || *rel.begin() == "..")
    return file.string();
  return rel.generic_string();
}

bool MainWindow::BindUiImageAsset(int index, const std::string &sourcePath) {
  if (SceneStructureLocked() || index < 0 ||
      index >= (int)gameUi.elements.size() ||
      (gameUi.elements[index].kind != ilmeee::UiKind::Image &&
       gameUi.elements[index].kind != ilmeee::UiKind::Button)) return false;
  const std::string path = ProjectUiImagePath(projectHandler.projectPath,
                                               sourcePath);
  if (path.empty()) {
    projectHandler.ShowNotification(
        "UI Image rejected", "Drop a supported image from this project's assets",
        ImVec4(1.0f, 0.5f, 0.3f, 1.0f));
    PushMessage("[WARNING] UI Image must be a valid PNG/JPG/BMP/TGA/PSD inside project assets");
    return false;
  }
  gameUi.elements[index].imagePath = path;
  selectedUiElement = index;
  objectName[0] = '\0';
  PushMessage("[INFO] UI Image set to " + path);
  return true;
}

void MainWindow::CreateUiImageAsset(const std::string &sourcePath,
                                     float x, float y) {
  if (SceneStructureLocked() || !hasGameUiCanvas) return;
  ilmeee::UiElement element;
  element.kind = ilmeee::UiKind::Image;
  for (int n = 1;; ++n) {
    element.id = "Image " + std::to_string(n);
    if (std::none_of(gameUi.elements.begin(), gameUi.elements.end(),
                     [&](const ilmeee::UiElement &existing) {
                       return existing.id == element.id;
                     })) break;
  }
  int width = 0, height = 0, channels = 0;
  if (stbi_info(sourcePath.c_str(), &width, &height, &channels) &&
      width > 0 && height > 0) {
    const float fit = std::min({1.0f, 320.0f / width, 320.0f / height});
    element.width = std::max(1.0f, width * fit);
    element.height = std::max(1.0f, height * fit);
  }
  element.x = std::clamp(x, 0.0f,
                         std::max(0.0f, gameUi.referenceWidth - element.width));
  element.y = std::clamp(y, 0.0f,
                         std::max(0.0f, gameUi.referenceHeight - element.height));
  gameUi.elements.push_back(std::move(element));
  if (!BindUiImageAsset((int)gameUi.elements.size() - 1, sourcePath))
    gameUi.elements.pop_back();
}

int MainWindow::SelectedMeshIndex() const {
  if (!sceneRenderer || objectName[0] == '\0')
    return -1;
  for (size_t i = 0; i < sceneRenderer->GetMesh3DCount(); ++i)
    if (sceneRenderer->GetMesh3DName(i) == objectName)
      return (int)i;
  return -1;
}

void MainWindow::SelectMesh(size_t index, int surface) {
  std::snprintf(objectName, sizeof(objectName), "%s",
                sceneRenderer->GetMesh3DName(index).c_str());
  selectedUiElement = -1;
  selectedSurface = surface;
}

std::string MainWindow::UniqueMeshName(const std::string &base,
                                       int except) const {
  const auto taken = [&](const std::string &s) {
    for (size_t i = 0; i < sceneRenderer->GetMesh3DCount(); ++i)
      if ((int)i != except && sceneRenderer->GetMesh3DName(i) == s)
        return true;
    return false;
  };
  std::string name = base;
  for (int n = 1; taken(name); ++n)
    name = base + " " + std::to_string(n);
  return name;
}

bool MainWindow::SceneStructureLocked() const {
  // Also between Stop and the next OnUpdate, which puts the edited scene back:
  // until then the game's objects (maybe another scene) are still loaded.
  return !builder.IsStopped() || !gameWasStopped;
}

namespace {
std::string TrimName(std::string name) {
  const auto first = name.find_first_not_of(" \t");
  if (first == std::string::npos)
    return {};
  name = name.substr(first, name.find_last_not_of(" \t") - first + 1);
  if (name.size() > 63)
    name.resize(63);
  return name;
}
// "Cube" → "Cube 1", "Cube 2"... until unused.
template <class Taken> std::string UniqueName(const std::string &base, Taken taken) {
  std::string name = base;
  for (int n = 1; taken(name); ++n) {
    const auto suffix = " " + std::to_string(n);
    name = base.substr(0, 63 - suffix.size()) + suffix;
  }
  return name;
}
} // namespace

bool MainWindow::RenameMesh(size_t index, std::string name) {
  if (!sceneRenderer || index >= sceneRenderer->meshes3d.size() ||
      SceneStructureLocked())
    return false;
  auto &mesh = sceneRenderer->meshes3d[index];
  name = TrimName(std::move(name));
  if (name.empty() || name == mesh.displayName)
    return false;
  name = UniqueName(name, [&](const std::string &candidate) {
    for (size_t i = 0; i < sceneRenderer->meshes3d.size(); ++i)
      if (i != index && sceneRenderer->meshes3d[i].displayName == candidate)
        return true;
    return false;
  });
  const bool selected = mesh.displayName == objectName;
  mesh.displayName = name;
  if (selected)
    std::snprintf(objectName, sizeof(objectName), "%s", name.c_str());
  RecordEditorHistory();
  return true;
}

bool MainWindow::RenameUiElement(size_t index, std::string name) {
  if (index >= gameUi.elements.size() || SceneStructureLocked())
    return false;
  auto &element = gameUi.elements[index];
  name = TrimName(std::move(name));
  if (name.empty() || name == element.id)
    return false;
  name = UniqueName(name, [&](const std::string &candidate) {
    for (size_t i = 0; i < gameUi.elements.size(); ++i)
      if (i != index && gameUi.elements[i].id == candidate)
        return true;
    return false;
  });
  // Movable objects link joysticks by name; keep those links.
  if (sceneRenderer)
    for (auto &mesh : sceneRenderer->meshes3d) {
      if (mesh.movementRig.moveJoystick == element.id)
        mesh.movementRig.moveJoystick = name;
      if (mesh.movementRig.lookJoystick == element.id)
        mesh.movementRig.lookJoystick = name;
    }
  element.id = name;
  RecordEditorHistory();
  return true;
}

void MainWindow::BeginHierarchyRename(int mesh, int ui) {
  if (SceneStructureLocked())
    return;
  const std::string *current = nullptr;
  renamingMesh = renamingUi = -1;
  if (sceneRenderer && mesh >= 0 &&
      (size_t)mesh < sceneRenderer->meshes3d.size()) {
    current = &sceneRenderer->meshes3d[mesh].displayName;
    renamingMesh = mesh;
  } else if (ui >= 0 && (size_t)ui < gameUi.elements.size()) {
    current = &gameUi.elements[ui].id;
    renamingUi = ui;
  }
  if (!current)
    return;
  std::snprintf(hierarchyRename, sizeof(hierarchyRename), "%s", current->c_str());
  renameFocus = true;
}

// Drawn on the same line as the row's (label-less) tree node.
void MainWindow::DrawHierarchyRenameField() {
  SameLine();
  SetNextItemWidth(-FLT_MIN);
  if (renameFocus) {
    SetKeyboardFocusHere();
    renameFocus = false;
  }
  const bool enter = InputText("##rename", hierarchyRename,
                               sizeof(hierarchyRename),
                               ImGuiInputTextFlags_EnterReturnsTrue |
                                   ImGuiInputTextFlags_AutoSelectAll);
  if (IsItemActive() && IsKeyPressed(ImGuiKey_Escape)) {
    renamingMesh = renamingUi = -1;
    return;
  }
  // Commit on Enter or when focus leaves the field (click elsewhere, Tab).
  if (enter || IsItemDeactivated()) {
    if (renamingMesh >= 0)
      RenameMesh((size_t)renamingMesh, hierarchyRename);
    else if (renamingUi >= 0)
      RenameUiElement((size_t)renamingUi, hierarchyRename);
    renamingMesh = renamingUi = -1;
  }
}

bool MainWindow::DeletingRemovesLastCamera(size_t index) const {
  if (!sceneRenderer)
    return false;
  for (size_t i = 0; i < sceneRenderer->GetMesh3DCount(); ++i)
    if (sceneRenderer->IsMesh3DCamera(i) &&
        !sceneRenderer->IsMesh3DInSubtree(i, index))
      return false; // a camera survives
  return true;
}

int MainWindow::SpawnSceneObject(int kind, int parent,
                                 const glm::vec3 &localPosition) {
  if (!sceneRenderer || kind < 0 || kind >= kSpawnObjectCount ||
      SceneStructureLocked())
    return -1;
  const char *base = kSpawnNames[kind];
  // Auto-number so repeated adds don't collide by name (selection is by name).
  const std::string name = UniqueMeshName(base);
  const bool is2D = sceneRenderer->IsContent2D();

  bool ok = false;
  if (kind == 0)
    ok = sceneRenderer->LoadCube(name);
  else if (kind == 1)
    ok = sceneRenderer->LoadSphere(name);
  else if (kind == 2)
    ok = sceneRenderer->LoadPlane(name);
  else if (kind == 3)
    ok = sceneRenderer->LoadLight(name, 0, glm::vec3(1.0f, 0.96f, 0.88f), 1.0f,
                                  10.0f, 30.0f, 1.05f);
  else if (kind == 4)
    ok = is2D ? sceneRenderer->LoadCamera(name, 1, 60.0f, 5.4f)
              : sceneRenderer->LoadCamera(name);
  else if (kind == 5)
    ok = sceneRenderer->LoadAudioSource(name);
  else if (kind == 6)
    ok = sceneRenderer->LoadScreen(name);
  else if (kind == kSpawnSprite)
    ok = sceneRenderer->LoadSprite(name);
  else if (kind == kSpawnParticle)
    ok = sceneRenderer->LoadParticleEmitter(name, "dust");
  else
    ok = sceneRenderer->LoadWorldText(name);
  if (!ok)
    return -1;

  size_t idx = sceneRenderer->GetMesh3DCount() - 1;
  glm::vec3 spawnPos = localPosition;
  glm::vec3 spawnRot(0.0f);
  const bool flat = kind == 6 || kind == 7 || kind == kSpawnSprite;
  if (is2D && parent < 0) {
    // XY scene: flat things already face the camera, which needs distance.
    if (kind == 4 && spawnPos.z == 0.0f)
      spawnPos.z = 10.0f;
  } else if (flat && parent < 0 && sceneRenderer->camera3d.ortho) {
    spawnRot = ilmeee::ViewPlaneFacing(sceneRenderer->camera3d.plane);
    // Off the plane, so a flat object on the ground does not z-fight with it.
    if (sceneRenderer->camera3d.plane == ilmeee::ViewPlane::Top)
      spawnPos.y += 0.01f;
  } else if (flat && parent < 0) {
    // Stand screens on the ground. Text keeps its requested origin; both
    // face the editor camera initially and remain ordinary rotatable meshes.
    if (kind == 6) spawnPos.y += 0.45f + 0.5f;
    if (kind == kSpawnSprite) spawnPos.y += 0.5f;
    const glm::vec3 toCam = sceneRenderer->camera3d.position - spawnPos;
    spawnRot.y = glm::degrees(std::atan2(toCam.x, toCam.z));
  } else if (kind == 5 && parent < 0) {
    spawnPos.y += 0.5f;
  }
  sceneRenderer->SetMesh3DTransform(idx, spawnPos, spawnRot, glm::vec3(1.0f));
  if (parent >= 0)
    sceneRenderer->SetMesh3DParent(idx, parent, false);
  // Record where this object was spawned so Inspect Mode (F2) can answer
  // "which line created this thing?" on hover.
  sceneRenderer->SetMesh3DDebugSource(idx, __FILE__, __LINE__);
  std::snprintf(objectName, sizeof(objectName), "%s", name.c_str());
  selectedUiElement = -1;
  RecordEditorHistory();
  return (int)idx;
}

void MainWindow::DeleteSceneObject(size_t index) {
  if (!sceneRenderer || index >= sceneRenderer->GetMesh3DCount() ||
      SceneStructureLocked() || DeletingRemovesLastCamera(index))
    return;
  if (const std::string who = CollabSubtreeHeldBy(index); !who.empty()) {
    PushMessage("[WARNING] Can't delete '" + sceneRenderer->GetMesh3DName(index) +
                "': " + who + " is editing it (Realtime Collab)");
    return;
  }
  std::string name = sceneRenderer->GetMesh3DName(index);
  size_t removed = sceneRenderer->RemoveMesh3D(index);
  objectName[0] = '\0';
  selectedSurface = -1;
  PushMessage("Deleted '" + name + "'" +
              (removed > 1 ? " and " + std::to_string(removed - 1) +
                                 " child object(s)"
                           : std::string()));
  RecordEditorHistory();
}

void MainWindow::RenderHierarchyWindow() {
  LoadGameUiForProject();
  Begin(ICON_UI_HIERARCHY " Hierarchy###Hierarchy", nullptr,
        ImGuiWindowFlags_NoCollapse);
  DEBUG_TRACE_PANEL("Hierarchy panel");
  ImGuiTreeNodeFlags nodeFlags =
      ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
      ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_DrawLinesToNodes;

  // Base Template: Ensure there is always a camera in the scene renderer!
  if (sceneRenderer && !SceneStructureLocked() &&
      !sceneRenderer->HasPlayerCamera()) {
    if (sceneRenderer->LoadCamera("Main Camera"))
      RecordEditorHistory();
  }

  // Edits are queued and applied after the tree is drawn: they renumber the
  // meshes the recursion below is walking.
  enum class Op {
    None, Spawn, Delete, Reparent,
    SpawnCanvas, DeleteCanvas, SpawnUiText, SpawnUiImage, SpawnUiButton, SpawnUiJoystick,
    DeleteUi, MoveUi, CreatePrefab, SpawnPrefab
  };
  Op op = Op::None;
  int opIndex = -1, opParent = -1, opKind = 0;
  std::string opPath; // SpawnPrefab
  const bool locked = SceneStructureLocked();

  auto createMenu = [&](int parent) {
    for (int row = 0; row < kSpawnObjectCount; ++row) {
      const int k =
          SpawnKindAt(row, sceneRenderer && sceneRenderer->IsContent2D());
      if (MenuItem(SpawnLabel(k).c_str(), nullptr, false, !locked)) {
        op = Op::Spawn;
        opKind = k;
        opParent = parent;
      }
    }
    if (parent < 0 && MenuItem(SpawnLabel(kSpawnObjectCount).c_str(), nullptr, false,
                                !locked && !hasGameUiCanvas))
      op = Op::SpawnCanvas;
    Separator();
    if (MenuItem(LC_PERSON_STANDING " 3D Character...", nullptr, false, !locked))
      CharacterCreator().OpenForCreate(parent);
    if (MenuItem(LC_LAYERS " 3D Environment / Prop...", nullptr, false, !locked))
      EnvironmentCreator().OpenForCreate(parent);
  };

  RenderScenePicker();

  // Unity-style Hierarchy Top Bar: [+ Create] + Search Filter
  static char hierarchySearch[64] = "";
  BeginDisabled(locked);
  if (Button(ICON_UI_PLUS " Create")) {
    OpenPopup("HierarchyCreatePopup");
  }
  EndDisabled();
  if (BeginPopup("HierarchyCreatePopup")) {
    createMenu(-1);
    EndPopup();
  }
  SameLine();
  const bool hasHierQuery = hierarchySearch[0] != '\0';
  SetNextItemWidth(hasHierQuery ? GetContentRegionAvail().x - 24.0f : -1.0f);
  InputTextWithHint("##HierarchySearch", ICON_UI_SEARCH " Search hierarchy...",
                    hierarchySearch, IM_ARRAYSIZE(hierarchySearch));
  if (hasHierQuery) {
    SameLine(0, 3.0f);
    if (Button("×##ClearHierSearch", ImVec2(20, 0))) {
      hierarchySearch[0] = '\0';
    }
  }
  Separator();

  auto matchesHierFilter = [&](const std::string &name) -> bool {
    if (hierarchySearch[0] == '\0')
      return true;
    std::string nl = name, ql = hierarchySearch;
    std::transform(nl.begin(), nl.end(), nl.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    std::transform(ql.begin(), ql.end(), ql.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return nl.find(ql) != std::string::npos;
  };

  if (sceneRenderer) {
    const size_t count = sceneRenderer->GetMesh3DCount();
    std::vector<std::vector<size_t>> children(count);
    std::vector<size_t> roots;
    for (size_t i = 0; i < count; ++i) {
      int p = sceneRenderer->GetMesh3DParent(i);
      if (p >= 0 && (size_t)p < count)
        children[(size_t)p].push_back(i);
      else
        roots.push_back(i);
    }

    std::function<bool(size_t)> subtreeMatches = [&](size_t idx) -> bool {
      if (matchesHierFilter(sceneRenderer->GetMesh3DName(idx)))
        return true;
      for (size_t ch : children[idx]) {
        if (subtreeMatches(ch))
          return true;
      }
      return false;
    };

    // Accept a hierarchy entry dropped on the current item.
    auto dropTarget = [&](int newParent) {
      if (!BeginDragDropTarget())
        return;
      if (const ImGuiPayload *pl = AcceptDragDropPayload("ILMEEE_MESH")) {
        op = Op::Reparent;
        opIndex = *(const int *)pl->Data;
        opParent = newParent;
      }
      // A prefab from the Explorer spawns as a child of this item.
      const ImGuiPayload *peek = GetDragDropPayload();
      if (!locked && peek && peek->IsDataType("ASSET_PATH") &&
          ilmeee::IsPrefabPath((const char *)peek->Data))
        if (const ImGuiPayload *pl = AcceptDragDropPayload("ASSET_PATH")) {
          op = Op::SpawnPrefab;
          opPath = (const char *)pl->Data;
          opParent = newParent;
        }
      EndDragDropTarget();
    };

    std::function<void(size_t)> drawNode = [&](size_t i) {
      if (!subtreeMatches(i))
        return;
      const std::string &meshName = sceneRenderer->GetMesh3DName(i);
      bool isCamera = sceneRenderer->IsMesh3DCamera(i);
      bool isLight = sceneRenderer->IsMesh3DLight(i);

      // Pick crisp entity SVG icon (no redundant [Cam]/[Light] text clutter)
      std::string svgPath = "assets/icons/svg/ui_scene.svg";
      if (isCamera) {
        svgPath = "assets/icons/svg/camera.svg";
      } else if (isLight) {
        svgPath = "assets/icons/svg/ui_lighting.svg";
      } else if (sceneRenderer->meshes3d[i].isAudioEmitter) {
        svgPath = "assets/icons/svg/ext_audio.svg";
      } else if (sceneRenderer->meshes3d[i].video.enabled) {
        svgPath = "assets/icons/svg/ui_video.svg";
      } else if (sceneRenderer->meshes3d[i].isWorldText) {
        svgPath = "assets/icons/svg/ui_text3d.svg";
      } else if (sceneRenderer->meshes3d[i].isSprite) {
        svgPath = "assets/icons/svg/ext_image.svg";
      }

      svgIcons.DrawIcon(svgPath, 15);

      ImGuiTreeNodeFlags flags = nodeFlags;
      if (children[i].empty())
        flags |= ImGuiTreeNodeFlags_Leaf;
      if (meshName == objectName)
        flags |= ImGuiTreeNodeFlags_Selected;

      PushID((int)i);
      const bool itemLocked = locked || CollabLockedByOther(i);
      const std::string &label = meshName;
      const bool renaming = renamingMesh == (int)i;
      SetNextItemOpen(true, ImGuiCond_Once);
      bool open = renaming ? TreeNodeEx("##node", flags, "%s", "")
                           : TreeNodeEx(label.c_str(), flags);
      DEBUG_TRACE_ITEM("Hierarchy: scene mesh entry");
      DrawCollabHierarchyTag(i);
      if (IsItemClicked(ImGuiMouseButton_Left) ||
          IsItemClicked(ImGuiMouseButton_Right)) {
        std::snprintf(objectName, sizeof(objectName), "%s", meshName.c_str());
        selectedUiElement = -1;
      }
      if (!itemLocked && IsItemHovered() &&
          IsMouseDoubleClicked(ImGuiMouseButton_Left))
        BeginHierarchyRename((int)i, -1);

      if (!itemLocked && BeginDragDropSource()) {
        int payload = (int)i;
        SetDragDropPayload("ILMEEE_MESH", &payload, sizeof(payload));
        Text("%s", label.c_str());
        EndDragDropSource();
      }
      dropTarget((int)i);

      if (BeginPopupContextItem("HierarchyItemMenu")) {
        if (MenuItem(LC_PENCIL " Rename", "F2", false, !itemLocked))
          BeginHierarchyRename((int)i, -1);
        if (BeginMenu(LC_PLUS " Create Child", !itemLocked)) {
          createMenu((int)i);
          ImGui::EndMenu();
        }
        if (sceneRenderer->GetMesh3DParent(i) >= 0 &&
            MenuItem(LC_UNLINK " Unparent", nullptr, false, !itemLocked)) {
          op = Op::Reparent;
          opIndex = (int)i;
          opParent = -1;
        }
        if (MenuItem(LC_PACKAGE_PLUS " Create Prefab", nullptr, false, !locked)) {
          op = Op::CreatePrefab;
          opIndex = (int)i;
        }
        if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
          SetTooltip("Save this object and its children to assets/prefabs/\n"
                     "(or drag it onto a folder in the Explorer)");
        Separator();
        bool lastCam = DeletingRemovesLastCamera(i);
        if (MenuItem(LC_TRASH_2 " Delete", "Del", false, !itemLocked && !lastCam)) {
          op = Op::Delete;
          opIndex = (int)i;
        }
        if (lastCam && IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
          SetTooltip("The scene needs at least one camera");
        if (locked)
          TextDisabled("Stop the game to edit the scene");
        else if (itemLocked)
          TextDisabled("Being edited by someone else in the room");
        EndPopup();
      }
      if (renaming)
        DrawHierarchyRenameField();

      if (open) {
        for (size_t c : children[i])
          drawNode(c);
        TreePop();
      }
      PopID();
    };

    std::string sceneRootLabel = projectHandler.currentSceneName.empty()
                                     ? std::string(ICON_UI_SCENE " Scene###SceneRootNode")
                                     : (std::string(ICON_UI_SCENE " ") +
                                        projectHandler.currentSceneName +
                                        "###SceneRootNode");
    const bool sceneOpen =
        TreeNodeEx(sceneRootLabel.c_str(),
                   nodeFlags | ImGuiTreeNodeFlags_DefaultOpen);
    if (BeginPopupContextItem("SceneRootMenu")) {
      if (BeginMenu(LC_PLUS " Create", !locked)) {
        createMenu(-1);
        ImGui::EndMenu();
      }
      if (BeginMenu(LC_LAYERS " Scenes")) {
        RenderSceneMenuItems();
        ImGui::EndMenu();
      }
      EndPopup();
    }
    if (sceneOpen) {
      dropTarget(-1); // dropping on "Scene" moves the object to the root
      for (size_t r : roots)
        drawNode(r);

      // Screen-space UI is a Canvas game object with Text/Image/Button
      // children. Its data is saved in the scene alongside world entities.
      if (hasGameUiCanvas) {
      PushID("GameCanvas");
      svgIcons.DrawIcon("assets/icons/svg/ui_canvas.svg", 15);
      SetNextItemOpen(true, ImGuiCond_Once);
      ImGuiTreeNodeFlags canvasFlags = nodeFlags | ImGuiTreeNodeFlags_DefaultOpen;
      if (selectedUiElement == -2)
        canvasFlags |= ImGuiTreeNodeFlags_Selected;
      bool canvasOpen = TreeNodeEx("Canvas", canvasFlags);
      if (IsItemClicked(ImGuiMouseButton_Left) ||
          IsItemClicked(ImGuiMouseButton_Right)) {
        selectedUiElement = -2;
        objectName[0] = '\0';
      }
      if (!locked && BeginDragDropTarget()) {
        if (const ImGuiPayload *payload = AcceptDragDropPayload("ASSET_PATH"))
          CreateUiImageAsset((const char *)payload->Data, 24.0f, 24.0f);
        // A UI element dropped on the Canvas goes to the top of the list.
        if (const ImGuiPayload *payload = AcceptDragDropPayload("ILMEEE_UI")) {
          op = Op::MoveUi;
          opIndex = *(const int *)payload->Data;
          opParent = 0;
        }
        EndDragDropTarget();
      }
      if (BeginPopupContextItem("CanvasMenu")) {
        if (BeginMenu(LC_PLUS " Create Child", !locked)) {
          if (MenuItem(LC_TYPE " Text")) op = Op::SpawnUiText;
          if (MenuItem(LC_IMAGE " Image")) op = Op::SpawnUiImage;
          if (MenuItem(LC_MOUSE_POINTER_CLICK " Button")) op = Op::SpawnUiButton;
          if (MenuItem(LC_GAMEPAD_2 " Joystick")) op = Op::SpawnUiJoystick;
          ImGui::EndMenu();
        }
        Separator();
        if (MenuItem(LC_TRASH_2 " Delete Canvas", "Del", false, !locked))
          op = Op::DeleteCanvas;
        EndPopup();
      }
      if (canvasOpen) {
        for (int i = 0; i < (int)gameUi.elements.size(); ++i) {
          const auto &element = gameUi.elements[i];
          if (!matchesHierFilter(element.id))
            continue;
          PushID(i);
          const char *uiIconPath =
              element.kind == ilmeee::UiKind::Text
                  ? "assets/icons/svg/ui_text3d.svg"
              : element.kind == ilmeee::UiKind::Image
                  ? "assets/icons/svg/ext_image.svg"
              : element.kind == ilmeee::UiKind::Joystick
                  ? "assets/icons/svg/ui_game.svg"
                  : "assets/icons/svg/ui_canvas.svg";
          svgIcons.DrawIcon(uiIconPath, 15);
          ImGuiTreeNodeFlags uiFlags = nodeFlags | ImGuiTreeNodeFlags_Leaf |
                                     ImGuiTreeNodeFlags_NoTreePushOnOpen;
          if (selectedUiElement == i)
            uiFlags |= ImGuiTreeNodeFlags_Selected;
          const char *kind = element.kind == ilmeee::UiKind::Text ? "Text" :
              element.kind == ilmeee::UiKind::Image ? "Image" :
              element.kind == ilmeee::UiKind::Joystick ? "Joystick" : "Button";
          const bool renamingThis = renamingUi == i;
          if (renamingThis)
            TreeNodeEx("ui", uiFlags, "%s", "");
          else
            TreeNodeEx("ui", uiFlags, "%s (%s)%s", element.id.c_str(), kind,
                       element.visible ? "" : " [hidden]");
          if (IsItemClicked(ImGuiMouseButton_Left) ||
              IsItemClicked(ImGuiMouseButton_Right)) {
            selectedUiElement = i;
            objectName[0] = '\0';
          }
          if (!locked && IsItemHovered() &&
              IsMouseDoubleClicked(ImGuiMouseButton_Left))
            BeginHierarchyRename(-1, i);
          // Drag to reorder. List order is draw order: lower rows are
          // drawn on top (and get clicks first).
          if (!locked && BeginDragDropSource()) {
            SetDragDropPayload("ILMEEE_UI", &i, sizeof(i));
            Text("%s (%s)", element.id.c_str(), kind);
            EndDragDropSource();
          }
          if (!locked && BeginDragDropTarget()) {
            if (element.kind == ilmeee::UiKind::Image ||
                element.kind == ilmeee::UiKind::Button)
              if (const ImGuiPayload *payload = AcceptDragDropPayload("ASSET_PATH"))
                BindUiImageAsset(i, (const char *)payload->Data);
            // Upper half of the row inserts before it, lower half after.
            const ImVec2 rowMin = GetItemRectMin(), rowMax = GetItemRectMax();
            const bool after = GetMousePos().y > (rowMin.y + rowMax.y) * 0.5f;
            if (const ImGuiPayload *payload = AcceptDragDropPayload(
                    "ILMEEE_UI", ImGuiDragDropFlags_AcceptBeforeDelivery |
                                     ImGuiDragDropFlags_AcceptNoDrawDefaultRect)) {
              const float y = after ? rowMax.y : rowMin.y;
              GetWindowDrawList()->AddLine(ImVec2(rowMin.x, y),
                                           ImVec2(rowMax.x, y),
                                           GetColorU32(ImGuiCol_DragDropTarget),
                                           2.0f);
              if (payload->IsDelivery()) {
                op = Op::MoveUi;
                opIndex = *(const int *)payload->Data;
                opParent = after ? i + 1 : i;
              }
            }
            EndDragDropTarget();
          }
          if (BeginPopupContextItem("UiItemMenu")) {
            if (MenuItem(LC_PENCIL " Rename", "F2", false, !locked))
              BeginHierarchyRename(-1, i);
            if (MenuItem(LC_TRASH_2 " Delete", "Del", false, !locked)) {
              op = Op::DeleteUi;
              opIndex = i;
            }
            EndPopup();
          }
          if (renamingThis)
            DrawHierarchyRenameField();
          PopID();
        }
        TreePop();
      }
      PopID();
      }
      TreePop();
    }

    // Right-click on empty space: create at the scene root.
    if (BeginPopupContextWindow("HierarchyEmptyMenu",
                                ImGuiPopupFlags_MouseButtonRight |
                                    ImGuiPopupFlags_NoOpenOverItems)) {
      if (BeginMenu(LC_PLUS " Create", !locked)) {
        createMenu(-1);
        ImGui::EndMenu();
      }
      EndPopup();
    }

    if (!locked && IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !GetIO().WantTextInput && IsKeyPressed(ImGuiKey_F2, false)) {
      if (selectedUiElement >= 0)
        BeginHierarchyRename(-1, selectedUiElement);
      else if (const int m = SelectedMeshIndex();
               m >= 0 && !CollabLockedByOther((size_t)m))
        BeginHierarchyRename(m, -1);
    }
    if (op == Op::None && IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
        !GetIO().WantTextInput && IsKeyPressed(ImGuiKey_Delete, false)) {
      int sel = SelectedMeshIndex();
      if (selectedUiElement == -2 && !locked) {
        op = Op::DeleteCanvas;
      } else if (selectedUiElement >= 0 && !locked) {
        op = Op::DeleteUi;
        opIndex = selectedUiElement;
      } else if (sel >= 0) {
        op = Op::Delete;
        opIndex = sel;
      }
    }
  }

  if (op != Op::None) // indices may shift; drop any rename in progress
    renamingMesh = renamingUi = -1;
  switch (op) {
  case Op::Spawn:
    SpawnSceneObject(opKind, opParent, glm::vec3(0.0f));
    break;
  case Op::Delete:
    DeleteSceneObject((size_t)opIndex);
    break;
  case Op::Reparent:
    // Keep the object where it is on screen; refuses cycles on its own.
    if (sceneRenderer->SetMesh3DParent((size_t)opIndex, opParent, true))
      RecordEditorHistory();
    break;
  case Op::CreatePrefab:
    CreatePrefabFromObject((size_t)opIndex);
    break;
  case Op::SpawnPrefab:
    // Under a parent: at its origin; at the root: where the prefab was made.
    if (opParent >= 0) {
      const glm::vec3 origin(0.0f);
      SpawnPrefabAsset(opPath, opParent, &origin);
    } else {
      SpawnPrefabAsset(opPath, -1);
    }
    break;
  case Op::None:
    break;
  case Op::SpawnCanvas:
    if (!locked && !hasGameUiCanvas) {
      gameUi = ilmeee::GameUI{};
      hasGameUiCanvas = true;
      selectedUiElement = -2;
      objectName[0] = '\0';
      PushMessage("[INFO] Canvas created. Edit it in the Scene tab.");
    }
    break;
  case Op::DeleteCanvas:
    if (!locked && hasGameUiCanvas) {
      gameUi = ilmeee::GameUI{};
      hasGameUiCanvas = false;
      selectedUiElement = -1;
      PushMessage("[INFO] Canvas deleted");
    }
    break;
  case Op::SpawnUiText:
  case Op::SpawnUiImage:
  case Op::SpawnUiButton:
  case Op::SpawnUiJoystick: {
    if (locked) break;
    ilmeee::UiElement element;
    const char *prefix = op == Op::SpawnUiText ? "Text" :
                         op == Op::SpawnUiImage ? "Image" :
                         op == Op::SpawnUiJoystick ? "Joystick" : "Button";
    for (int n = 1;; ++n) {
      element.id = std::string(prefix) + " " + std::to_string(n);
      if (std::none_of(gameUi.elements.begin(), gameUi.elements.end(),
                       [&](const ilmeee::UiElement &existing) {
                         return existing.id == element.id;
                       })) break;
    }
    element.kind = op == Op::SpawnUiText ? ilmeee::UiKind::Text :
                   op == Op::SpawnUiImage ? ilmeee::UiKind::Image :
                   op == Op::SpawnUiJoystick ? ilmeee::UiKind::Joystick :
                                               ilmeee::UiKind::Button;
    element.text = element.kind == ilmeee::UiKind::Button ? "Button" :
                   element.kind == ilmeee::UiKind::Text ? "Text" : "";
    if (element.kind == ilmeee::UiKind::Joystick) {
      // Bottom-left thumb stick; a second one can go bottom-right for look.
      element.anchor = ilmeee::UiAnchor::BottomLeft;
      element.x = element.y = 48.0f;
      element.width = element.height = 180.0f;
      element.color = ImVec4(1.0f, 1.0f, 1.0f, 0.85f);
      element.background = ImVec4(0.10f, 0.12f, 0.16f, 0.45f);
    }
    gameUi.elements.push_back(std::move(element));
    selectedUiElement = (int)gameUi.elements.size() - 1;
    objectName[0] = '\0';
    break;
  }
  case Op::DeleteUi:
    if (!locked && opIndex >= 0 && opIndex < (int)gameUi.elements.size()) {
      gameUi.elements.erase(gameUi.elements.begin() + opIndex);
      selectedUiElement = -2;
    }
    break;
  case Op::MoveUi: {
    // opIndex = dragged element, opParent = insert position before removal.
    auto &elements = gameUi.elements;
    const int n = (int)elements.size();
    if (locked || opIndex < 0 || opIndex >= n || opParent < 0 || opParent > n)
      break;
    const uint64_t selected =
        selectedUiElement >= 0 && selectedUiElement < n
            ? elements[selectedUiElement].objectId : 0;
    const int to = opParent > opIndex ? opParent - 1 : opParent;
    if (to == opIndex) break;
    ilmeee::UiElement moved = std::move(elements[opIndex]);
    elements.erase(elements.begin() + opIndex);
    elements.insert(elements.begin() + to, std::move(moved));
    for (int k = 0; selected && k < n; ++k)
      if (elements[k].objectId == selected) selectedUiElement = k;
    break;
  }
  }
  if (op != Op::None) RecordEditorHistory();
  End();
}

void MainWindow::RenderExplorerWindow(
    const HandlerProject::AssetFile &projectRoot,
    const HandlerProject::AssetFile &assetFolder,
                                      const string &assetPath,
                                      bool firstOpenProject) {
  (void)assetFolder;
  (void)assetPath;
  Begin(ICON_UI_EXPLORER " Explorer###Explorer", nullptr,
        ImGuiWindowFlags_NoCollapse);
  projectHandler.renderCreateDataAssetMenu = [this](const std::string &folder) {
    RenderCreateDataAssetMenu(folder);
  };
  projectHandler.onFileClicked = [this](const HandlerProject::AssetFile &file) {
    if (ilmeee::IsAnimationPath(file.fullPath) ||
        ilmeee::IsAnimationControllerPath(file.fullPath))
      OpenMotionPreview(file.fullPath);
    else if (std::filesystem::path(file.fullPath).extension() == ilmeee::kSceneExtension)
      RequestOpenScene(SceneRelPath(file.fullPath));
    else if (ilmeee::IsCinematicPath(file.fullPath))
      OpenCinematic(SceneRelPath(file.fullPath));
  };
  DEBUG_TRACE_PANEL("Explorer panel");
  ImVec2 pos = GetWindowPos();
  ImVec2 size = GetWindowSize();
  HandleBackground(pos, size);

  if (!firstOpenProject) {
    Spacing();
    TextDisabled("  No project opened yet.");
    SameLine();
    if (SmallButton(ICON_UI_EXPLORER " Open Project...")) {
      projectHandler.isOpenedProject = true;
      projectHandler.OpenFolder();
    }
    End();
    return;
  }

  BeginGroup();

  // Top Unity-style Project Browser Toolbar
  if (Button(ICON_UI_REFRESH " Refresh")) {
    projectHandler.isOpenedProject = true;
  }
  if (IsItemHovered()) {
    SetTooltip("Manually rescan project assets");
  }

  SameLine();

  bool watcherRunning = projectHandler.IsFileWatcherRunning();
  if (watcherRunning) {
    PushStyleColor(ImGuiCol_Button, ImVec4(0.13f, 0.34f, 0.24f, 0.90f));
    PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.16f, 0.44f, 0.31f, 0.95f));
  }
  if (Button(watcherRunning ? ICON_UI_EYE " Watching" : ICON_UI_EYE " Watch Off")) {
    if (watcherRunning) {
      projectHandler.StopFileWatcher();
    } else {
      projectHandler.StartFileWatcher();
    }
  }
  if (watcherRunning) {
    PopStyleColor(2);
  }
  if (IsItemHovered()) {
    SetTooltip(watcherRunning ? "Auto-refresh file watcher is active"
                              : "Enable auto-refresh file watcher");
  }

  SameLine();

  const std::filesystem::path projRootPath =
      std::filesystem::path(projectHandler.projectPath).lexically_normal();
  const std::filesystem::path curDirPath =
      std::filesystem::path(projectHandler.currentDirectory).lexically_normal();
  const bool canGoUp =
      !projectHandler.currentDirectory.empty() &&
      curDirPath != projRootPath && curDirPath.has_parent_path() &&
      curDirPath.parent_path() != curDirPath;

  BeginDisabled(!canGoUp);
  if (Button(ICON_UI_BACK " Up")) {
    projectHandler.currentDirectory = curDirPath.parent_path().string();
    projectHandler.selectedAsset = nullptr;
    projectHandler.fileExplorerSelectedPaths.clear();
  }
  EndDisabled();
  if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
    SetTooltip(canGoUp ? "Navigate to parent folder"
                       : "Already at project root");
  }

  SameLine();
  HandleSearch();

  ImVec2 contentSize = GetContentRegionAvail();

  // Left panel (Two-column Unity Project Tree)
  BeginChild("ProjectRoot", ImVec2(explorerSplitPosition, 0), true);
  RenderMotionLibrary();
  projectHandler.DrawAssetTree(projectRoot);
  EndChild();

  // Crisp draggable vertical splitter
  SameLine(0, 3.0f);
  PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.22f, 0.26f, 0.45f));
  PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.51f, 0.96f, 0.75f));
  PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.23f, 0.51f, 0.96f, 1.0f));
  Button("##Splitter", ImVec2(3.0f, contentSize.y));
  PopStyleColor(3);

  if (IsItemActive()) {
    float delta = GetIO().MouseDelta.x;
    if (explorerSplitPosition + delta >= MIN_PANEL_WIDTH &&
        explorerSplitPosition + delta <= contentSize.x - MIN_PANEL_WIDTH) {
      explorerSplitPosition += delta;
    }
  }
  if (IsItemHovered())
    SetMouseCursor(ImGuiMouseCursor_ResizeEW);

  // Right panel (Breadcrumbs + Asset Card Grid)
  SameLine(0, 3.0f);
  BeginChild("AssetRoot", ImVec2(0, 0), true);
  projectHandler.DrawFolderGridView();
  EndChild();
  // Hierarchy object dropped on the folder view: save it as a prefab there.
  if (!SceneStructureLocked() && BeginDragDropTarget()) {
    if (const ImGuiPayload *pl = AcceptDragDropPayload("ILMEEE_MESH"))
      CreatePrefabFromObject((size_t)*(const int *)pl->Data,
                             projectHandler.currentDirectory);
    EndDragDropTarget();
  }

  EndGroup();

  End();
}

void MainWindow::RenderInspectorWindow() {
  Begin(ICON_UI_INSPECTOR " Inspector###Inspector", nullptr,
        ImGuiWindowFlags_NoCollapse);
  DEBUG_TRACE_PANEL("Inspector panel");
  ImVec2 pos = GetWindowPos();
  ImVec2 size = GetWindowSize();
  HandleBackground(pos, size);

  if (UpdateInspectedDataAsset()) {
    RenderDataAssetInspector();
    End();
    return;
  }

  if (selectedUiElement == -2 ||
      (selectedUiElement >= 0 &&
       selectedUiElement < (int)gameUi.elements.size())) {
    svgIcons.DrawIcon("assets/icons/svg/ui_canvas.svg", 18);
    TextUnformatted(selectedUiElement == -2 ? "UI Canvas" : "UI Element");
    Separator();
    if (SceneStructureLocked()) BeginDisabled();
    RenderGameUiEditor();
    if (SceneStructureLocked()) EndDisabled();
    End();
    return;
  }

  if (SceneStructureLocked()) BeginDisabled();
  // Realtime collab: someone else holds this object → banner + read-only.
  const bool collabHeld = RenderCollabInspectorBanner(SelectedMeshIndex());
  if (collabHeld) BeginDisabled();

  // Unity-style GameObject Header Card
  int meshIdx = SelectedMeshIndex();
  if (meshIdx >= 0) {
    bool hdrCam = sceneRenderer->IsMesh3DCamera((size_t)meshIdx);
    bool hdrLight = sceneRenderer->IsMesh3DLight((size_t)meshIdx);
    bool hdrText = sceneRenderer->meshes3d[(size_t)meshIdx].isWorldText;
    bool hdrSprite = sceneRenderer->meshes3d[(size_t)meshIdx].isSprite;
    const char *hdrIcon =
        hdrCam     ? "assets/icons/svg/camera.svg"
        : hdrLight ? "assets/icons/svg/ui_lighting.svg"
        : hdrText  ? "assets/icons/svg/ui_text3d.svg"
        : hdrSprite ? "assets/icons/svg/ext_image.svg"
                   : "assets/icons/svg/ui_scene.svg";
    const char *hdrTag =
        hdrCam     ? "Camera"
        : hdrLight ? "Light"
        : hdrText  ? "3D Text"
        : hdrSprite ? "Sprite"
        : (sceneRenderer->GetMesh3DBoneCount((size_t)meshIdx) > 0)
            ? "Skinned Mesh"
            : "GameObject";

    svgIcons.DrawIcon(hdrIcon, 20);
    static char nameEdit[64];
    static bool nameEditing = false;
    if (!nameEditing)
      std::snprintf(nameEdit, sizeof(nameEdit), "%s", objectName);
    BeginDisabled(SceneStructureLocked());
    SetNextItemWidth(GetContentRegionAvail().x - 86.0f);
    InputText("##ObjNameHeader", nameEdit, sizeof(nameEdit));
    nameEditing = IsItemActive();
    if (IsItemDeactivatedAfterEdit())
      RenameMesh((size_t)meshIdx, nameEdit);
    EndDisabled();
    SameLine();
    TextDisabled("%s", hdrTag);
  } else {
    svgIcons.DrawIcon("assets/icons/svg/ui_inspector.svg", 18);
    TextDisabled("No object selected");
    SetNextItemWidth(-1.0f);
    InputTextWithHint("##ObjNameFallback", "Select or type object name...",
                      objectName, IM_ARRAYSIZE(objectName));
    meshIdx = SelectedMeshIndex();
  }
  Separator();
  const bool meshSelected = meshIdx >= 0;

  if (meshSelected) {
    glm::vec3 p = sceneRenderer->GetMesh3DPosition((size_t)meshIdx);
    glm::vec3 r = sceneRenderer->GetMesh3DRotation((size_t)meshIdx);
    glm::vec3 s = sceneRenderer->GetMesh3DScale((size_t)meshIdx);
    position[0] = p.x;
    position[1] = p.y;
    position[2] = p.z;
    rotation[0] = r.x;
    rotation[1] = r.y;
    rotation[2] = r.z;
    scale[0] = s.x;
    scale[1] = s.y;
    scale[2] = s.z;
  }

  auto drawVec3AxisRow = [&](const char *rowLabel, float vals[3], float speed,
                             float resetVal, float minV, float maxV) -> std::pair<bool, bool> {
    bool valChanged = false;
    bool deactivated = false;
    PushID(rowLabel);

    const float labelColW = 68.0f;
    AlignTextToFramePadding();
    TextUnformatted(rowLabel);
    SameLine(labelColW);

    const float totalAvail = std::max(90.0f, GetContentRegionAvail().x);
    const float badgeW = 17.0f;
    const float gap = 3.0f;
    const float dragW =
        std::max(28.0f, (totalAvail - (badgeW * 3.0f + gap * 5.0f)) / 3.0f);

    static const char *kAxisNames[3] = {"X", "Y", "Z"};
    static const ImVec4 kAxisColors[3] = {
        ImVec4(0.78f, 0.20f, 0.22f, 1.0f), // X Red
        ImVec4(0.18f, 0.62f, 0.28f, 1.0f), // Y Green
        ImVec4(0.20f, 0.44f, 0.85f, 1.0f), // Z Blue
    };

    PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 4.0f));
    for (int a = 0; a < 3; ++a) {
      if (a > 0)
        SameLine();
      PushID(a);
      PushStyleColor(ImGuiCol_Button, kAxisColors[a]);
      PushStyleColor(ImGuiCol_ButtonHovered,
                     ImVec4(std::min(1.0f, kAxisColors[a].x + 0.14f),
                            std::min(1.0f, kAxisColors[a].y + 0.14f),
                            std::min(1.0f, kAxisColors[a].z + 0.14f), 1.0f));
      PushStyleColor(ImGuiCol_ButtonActive, kAxisColors[a]);
      PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 4));
      if (Button(kAxisNames[a], ImVec2(badgeW, GetFrameHeight()))) {
        vals[a] = resetVal;
        valChanged = true;
        deactivated = true;
      }
      PopStyleVar();
      PopStyleColor(3);
      if (IsItemHovered())
        SetTooltip("Reset %s.%s to %.2f", rowLabel, kAxisNames[a], resetVal);

      SameLine(0, 1.0f);
      SetNextItemWidth(dragW);
      if (minV < maxV) {
        valChanged |= DragFloat("##v", &vals[a], speed, minV, maxV, "%.3f");
      } else {
        valChanged |= DragFloat("##v", &vals[a], speed, 0.0f, 0.0f, "%.3f");
      }
      deactivated |= IsItemDeactivatedAfterEdit();
      PopID();
    }
    PopStyleVar();
    PopID();
    return {valChanged, deactivated};
  };

  if (CollapsingHeader(ICON_UI_MOVE " Transform###Transform",
                       ImGuiTreeNodeFlags_DefaultOpen)) {
    DEBUG_TRACE_ITEM("Inspector: Transform header");
    bool changed = false;
    bool editFinished = false;
    auto [cp, dp] = drawVec3AxisRow("Position", position, 0.02f, 0.0f, 0.0f, 0.0f);
    changed |= cp;
    editFinished |= dp;
    DEBUG_TRACE_ITEM("Inspector: Position drag");
    auto [cr, dr] = drawVec3AxisRow("Rotation", rotation, 0.5f, 0.0f, 0.0f, 0.0f);
    changed |= cr;
    editFinished |= dr;
    DEBUG_TRACE_ITEM("Inspector: Rotation drag");
    auto [cs, ds] = drawVec3AxisRow("Scale", scale, 0.01f, 1.0f, 0.001f, 100.0f);
    changed |= cs;
    editFinished |= ds;
    DEBUG_TRACE_ITEM("Inspector: Scale drag");
    if (meshSelected && changed) {
      sceneRenderer->SetMesh3DTransform(
          (size_t)meshIdx, glm::vec3(position[0], position[1], position[2]),
          glm::vec3(rotation[0], rotation[1], rotation[2]),
          glm::vec3(scale[0], scale[1], scale[2]));
    }
    if (meshSelected && editFinished)
      RecordEditorHistory();
  }

  const bool isLight =
      meshSelected && sceneRenderer->IsMesh3DLight((size_t)meshIdx);
  const bool isCamera =
      meshSelected && sceneRenderer->IsMesh3DCamera((size_t)meshIdx);
  const bool isWorldText = meshSelected && sceneRenderer->meshes3d[(size_t)meshIdx].isWorldText;
  if (isWorldText && CollapsingHeader(LC_TYPE " Text (3D)", ImGuiTreeNodeFlags_DefaultOpen)) {
    auto &text = sceneRenderer->meshes3d[(size_t)meshIdx].worldText;
    char content[16385];
    std::snprintf(content, sizeof(content), "%s", text.text.c_str());
    bool finished = false;
    TextUnformatted("Content");
    if (InputTextMultiline("##WorldTextContent", content, sizeof(content), ImVec2(-1, 100))) text.text = content;
    finished |= IsItemDeactivatedAfterEdit();
    SetNextItemWidth(105);
    DragFloat("Font size (world units)", &text.size, 0.01f, 0.001f, 100.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    finished |= IsItemDeactivatedAfterEdit();
    ColorEdit4("Text Color", &text.color.x);
    finished |= IsItemDeactivatedAfterEdit();
    finished |= Combo("Alignment", &text.alignment, "Left\0Center\0Right\0");
    finished |= Checkbox("Text Visible", &text.visible);
    TextDisabled("World-space text. Rotate/scale or parent it like a mesh.");
    if (finished) RecordEditorHistory();
  }

  // Mesh section: shown for any plain mesh (not a light/camera) by name.
  if (meshSelected && !isLight && !isCamera && !isWorldText) {
    if (CollapsingHeader(LC_BOX " Mesh", ImGuiTreeNodeFlags_DefaultOpen)) {
      Text("Path: %s", sceneRenderer->GetMesh3DPath((size_t)meshIdx).c_str());
      Text("Vertices: %u",
           sceneRenderer->GetMesh3DVertexCount((size_t)meshIdx));
      Text("Triangles: %u",
           sceneRenderer->GetMesh3DTriangleCount((size_t)meshIdx));
      uint32_t boneCount = sceneRenderer->GetMesh3DBoneCount((size_t)meshIdx);
      if (boneCount > 0) {
        Text("Bones: %u", boneCount);
        RenderAnimationInspector((size_t)meshIdx);
        RenderSpringBoneInspector((size_t)meshIdx);
      }
      if (const std::string recipe = ilmeee::chargen::FindCharacterRecipeForAsset(
              sceneRenderer->GetMesh3DPath((size_t)meshIdx));
          !recipe.empty()) {
        if (Button(LC_USER_ROUND_PEN " Edit 3D Character...", ImVec2(-1.0f, 0.0f)))
          CharacterCreator().OpenForEdit((size_t)meshIdx, recipe);
      }
      if (const std::string envRecipe =
              ilmeee::envgen::FindEnvironmentRecipeForAsset(
                  sceneRenderer->GetMesh3DPath((size_t)meshIdx));
          !envRecipe.empty() &&
          !PropEditor().Render(*this, (size_t)meshIdx, envRecipe)) {
        if (Button(LC_LAYERS " Edit Generated Environment...",
                   ImVec2(-1.0f, 0.0f)))
          EnvironmentCreator().OpenForEdit((size_t)meshIdx, envRecipe);
      }

      // --- Surfaces (materials) → per-surface texture binding ---
      // Surfaces are auto-detected from the model's materials (PMX) or a
      // single whole-mesh surface (OBJ/primitives). Click a surface in the
      // viewport to target it, or pick it from this list, then bind a texture.
      uint32_t surfaceCount =
          sceneRenderer->GetMesh3DSubmeshCount((size_t)meshIdx);
      if (surfaceCount > 0) {
        Separator();
        Text("Surfaces: %u", surfaceCount);
        TextDisabled("Click a surface in the viewport, or select below.");
        if (selectedSurface < 0 || selectedSurface >= (int)surfaceCount)
          selectedSurface = 0;

        float rows = surfaceCount < 6u ? (float)surfaceCount : 6.0f;
        ImVec2 listSize(0.0f, rows * GetTextLineHeightWithSpacing() + 8.0f);
        if (BeginChild("##surfacelist", listSize, true)) {
          for (uint32_t s = 0; s < surfaceCount; ++s) {
            const std::string &sname =
                sceneRenderer->GetMesh3DSubmeshName((size_t)meshIdx, s);
            const std::string &stex =
                sceneRenderer->GetMesh3DSubmeshTexture((size_t)meshIdx, s);
            char label[192];
            std::snprintf(label, sizeof(label), "%u  %s%s", s,
                          sname.empty() ? "(surface)" : sname.c_str(),
                          stex.empty() ? "" : "   [textured]");
            if (Selectable(label, selectedSurface == (int)s))
              selectedSurface = (int)s;
          }
        }
        EndChild();

        const std::string &curTex = sceneRenderer->GetMesh3DSubmeshTexture(
            (size_t)meshIdx, (uint32_t)selectedSurface);
        TextWrapped("Texture: %s",
                    curTex.empty() ? "(none — diffuse color)" : curTex.c_str());
        if (Button(LC_IMAGE_PLUS " Bind Texture...")) {
          NFD_Init();
          nfdchar_t *outPath = nullptr;
          nfdfilteritem_t filters[1] = {
              {"Image", "png,jpg,jpeg,bmp,tga,gif,psd"}};
          if (NFD_OpenDialog(&outPath, filters, 1, nullptr) == NFD_OKAY &&
              outPath) {
            const bool bound = sceneRenderer->BindMesh3DSubmeshTexture(
                (size_t)meshIdx, (uint32_t)selectedSurface, outPath);
            if (bound)
              RecordEditorHistory();
            NFD_FreePath(outPath);
          }
          NFD_Quit();
        }
        SameLine();
        if (Button(LC_ERASER " Clear Texture")) {
          sceneRenderer->ClearMesh3DSubmeshTexture((size_t)meshIdx,
                                                   (uint32_t)selectedSurface);
          RecordEditorHistory();
        }
        Separator();
      }

      {
        // Scene v1.22: hide the mesh (it still collides) / tint its colours.
        auto &m = sceneRenderer->meshes3d[(size_t)meshIdx];
        if (Checkbox("Visible", &m.visible))
          RecordEditorHistory();
        if (!m.isLight && !m.isCamera) {
          float tint[3] = {m.tint.x, m.tint.y, m.tint.z};
          if (ColorEdit3("Tint", tint, ImGuiColorEditFlags_Float |
                                           ImGuiColorEditFlags_HDR))
            m.tint = glm::clamp(glm::vec3(tint[0], tint[1], tint[2]), 0.0f, 8.0f);
          if (IsItemDeactivatedAfterEdit())
            RecordEditorHistory();
          // Built-in collision: one checkbox, shape picked automatically
          // (Mesh = the model's own polygons). Applies to child parts too.
          bool collide = sceneRenderer->HasCollision((size_t)meshIdx, true);
          if (Checkbox("Collision", &collide)) {
            if (sceneRenderer->SetCollisionEnabled((size_t)meshIdx, collide, true) > 0)
              RecordEditorHistory();
          }
          if (IsItemHovered())
            SetTooltip("Solid: players, NPCs (MoveAndSlide) and physics bodies\n"
                       "cannot pass through it. Characters get a capsule around\n"
                       "the body, other models their own polygons (Mesh\n"
                       "collider); also applied to child parts.\n"
                       "Fine-tune in the Collider section.");
        }
      }
      static bool s_gridVisible = true;
      s_gridVisible = sceneRenderer->IsGrid3DVisible();
      if (Checkbox("Show 3D Grid", &s_gridVisible)) {
        sceneRenderer->SetGrid3DVisible(s_gridVisible);
        RecordEditorHistory();
      }
      if (Button(LC_ROTATE_CCW " Reset Transform")) {
        sceneRenderer->SetMesh3DTransform((size_t)meshIdx, glm::vec3(0.0f),
                                          glm::vec3(0.0f), glm::vec3(1.0f));
        RecordEditorHistory();
      }
    }
  }

  const bool hasMovementScript =
      meshSelected && !isLight && !isCamera &&
      (sceneRenderer->meshes3d[(size_t)meshIdx].movable ||
       !sceneRenderer->meshes3d[(size_t)meshIdx].movementScript.empty());
  if (hasMovementScript) {
    auto &mesh = sceneRenderer->meshes3d[(size_t)meshIdx];
    bool keep = true;
    const bool open = CollapsingHeader(LC_FOOTPRINTS " Movement Script", &keep,
                                       ImGuiTreeNodeFlags_DefaultOpen);
    if (SceneStructureLocked())
      BeginDisabled();
    if (open && keep) {
      if (Checkbox("Movable", &mesh.movable)) {
        if (mesh.movable && mesh.movementScript.empty())
          mesh.movementScript = "WASD XZ";
        RecordEditorHistory();
      }
      if (mesh.movable) {
        const auto names = ilmeee::MovementScriptNames();
        const char *selected =
            mesh.movementScript.empty() ? "None" : mesh.movementScript.c_str();
        if (BeginCombo("Script", selected)) {
          for (const auto &name : names) {
            if (Selectable(name.c_str(), mesh.movementScript == name)) {
              mesh.movementScript = name;
              RecordEditorHistory();
            }
          }
          EndCombo();
        }
        DragFloat("Speed", &mesh.movementSpeed, 0.1f, 0.0f, 100.0f,
                  "%.2f units/s");
        if (IsItemDeactivatedAfterEdit())
          RecordEditorHistory();

        SeparatorText(LC_CAMERA " Camera");
        auto &rig = mesh.movementRig;
        const auto cameraLabel = [&](int index) -> std::string {
          if (index < 0)
            return "Game View Camera";
          return sceneRenderer->GetMesh3DName((size_t)index);
        };
        if (BeginCombo("Camera", cameraLabel(rig.camera).c_str())) {
          if (Selectable("Game View Camera", rig.camera < 0)) {
            rig.camera = -1;
            RecordEditorHistory();
          }
          for (size_t c = 0; c < sceneRenderer->GetMesh3DCount(); ++c) {
            if (!sceneRenderer->IsMesh3DCamera(c))
              continue;
            PushID((int)c);
            if (Selectable(cameraLabel((int)c).c_str(), rig.camera == (int)c)) {
              rig.camera = (int)c;
              RecordEditorHistory();
            }
            PopID();
          }
          EndCombo();
        }
        int style = static_cast<int>(rig.style);
        if (Combo("POV Style", &style, ilmeee::kCameraStyleNames)) {
          rig.style = static_cast<ilmeee::CameraStyle>(style);
          // Pair the style with the script that moves the way it looks.
          if (rig.style == ilmeee::CameraStyle::SideScroller)
            mesh.movementScript = "Platformer";
          else if (rig.style != ilmeee::CameraStyle::None &&
                   mesh.movementScript == "WASD XZ")
            mesh.movementScript = "Camera Relative";
          RecordEditorHistory();
        }
        if (rig.style != ilmeee::CameraStyle::None) {
          if (rig.style != ilmeee::CameraStyle::FirstPerson) {
            DragFloat("Distance", &rig.distance, 0.05f, 0.0f, 100.0f, "%.2f");
            if (IsItemDeactivatedAfterEdit())
              RecordEditorHistory();
          }
          DragFloat(rig.style == ilmeee::CameraStyle::FirstPerson ? "Eye Height"
                                                                  : "Height",
                    &rig.height, 0.05f, -10.0f, 50.0f, "%.2f");
          if (IsItemDeactivatedAfterEdit())
            RecordEditorHistory();
        }

        SeparatorText("UI Input");
        const auto joystickCombo = [&](const char *label, std::string &id) {
          if (!BeginCombo(label, id.empty() ? "None" : id.c_str()))
            return;
          if (Selectable("None", id.empty())) {
            id.clear();
            RecordEditorHistory();
          }
          for (const auto &element : gameUi.elements) {
            if (element.kind != ilmeee::UiKind::Joystick)
              continue;
            if (Selectable(element.id.c_str(), id == element.id)) {
              id = element.id;
              RecordEditorHistory();
            }
          }
          EndCombo();
        };
        LoadGameUiForProject();
        joystickCombo("Move Joystick", rig.moveJoystick);
        joystickCombo("Look Joystick", rig.lookJoystick);
        if (std::none_of(gameUi.elements.begin(), gameUi.elements.end(),
                         [](const ilmeee::UiElement &e) {
                           return e.kind == ilmeee::UiKind::Joystick;
                         }))
          TextDisabled("Add one: Canvas > Create Child > Joystick");

        TextDisabled("Game tab: WASD move, Space jump,");
        TextDisabled("right-drag / arrow keys look");
        TextDisabled("Custom C++ functions: UserMovementScripts.cpp");
      }
    }
    if (!keep && !SceneStructureLocked()) {
      mesh.movable = false;
      mesh.movementScript.clear();
      mesh.movementSpeed = 3.0f;
      mesh.movementRig = {};
      RecordEditorHistory();
    }
    if (SceneStructureLocked())
      EndDisabled();
  }

  // Light Source section: only shown if selected object is a light
  if (isLight) {
    if (CollapsingHeader(LC_LIGHTBULB " Light Source", ImGuiTreeNodeFlags_DefaultOpen)) {
      int type = sceneRenderer->GetMesh3DLightType((size_t)meshIdx);
      float gamma = sceneRenderer->GetMesh3DLightGamma((size_t)meshIdx);
      glm::vec3 color = sceneRenderer->GetMesh3DLightColor((size_t)meshIdx);
      float intensity = sceneRenderer->GetMesh3DLightIntensity((size_t)meshIdx);
      float range = sceneRenderer->GetMesh3DLightRange((size_t)meshIdx);
      float spotAngle = sceneRenderer->GetMesh3DLightSpotAngle((size_t)meshIdx);
      bool propertyFinished = false;

      const char *types[] = {"Directional", "Point", "Spotlight (Senter)"};
      if (Combo("Light Type", &type, types, IM_ARRAYSIZE(types))) {
        sceneRenderer->SetMesh3DLightType((size_t)meshIdx, type);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();

      float col[3] = {color.x, color.y, color.z};
      if (ColorEdit3("Color", col)) {
        sceneRenderer->SetMesh3DLightColor((size_t)meshIdx,
                                           glm::vec3(col[0], col[1], col[2]));
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();

      if (DragFloat("Intensity", &intensity, 0.05f, 0.0f, 20.0f, "%.2f")) {
        sceneRenderer->SetMesh3DLightIntensity((size_t)meshIdx, intensity);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();

      if (type > 0) { // Point or Spotlight
        if (DragFloat("Range", &range, 0.1f, 0.1f, 1000.0f, "%.1f")) {
          sceneRenderer->SetMesh3DLightRange((size_t)meshIdx, range);
        }
        propertyFinished |= IsItemDeactivatedAfterEdit();
      }

      if (type == 2) { // Spotlight (Senter)
        if (SliderFloat("Spot Angle", &spotAngle, 1.0f, 179.0f, "%.1f deg")) {
          sceneRenderer->SetMesh3DLightSpotAngle((size_t)meshIdx, spotAngle);
        }
        propertyFinished |= IsItemDeactivatedAfterEdit();
      }

      if (SliderFloat("Lighting Gamma", &gamma, 0.2f, 4.0f, "%.2f")) {
        sceneRenderer->SetMesh3DLightGamma((size_t)meshIdx, gamma);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();
      if (propertyFinished)
        RecordEditorHistory();
    }
  }

  // Camera section: only shown if the selected object is a player camera.
  if (isCamera) {
    if (CollapsingHeader(LC_CAMERA " Camera", ImGuiTreeNodeFlags_DefaultOpen)) {
      int proj = sceneRenderer->GetMesh3DCameraProjection((size_t)meshIdx);
      float fov = sceneRenderer->GetMesh3DCameraFov((size_t)meshIdx);
      float orthoSize =
          sceneRenderer->GetMesh3DCameraOrthoSize((size_t)meshIdx);
      float nearP = sceneRenderer->GetMesh3DCameraNear((size_t)meshIdx);
      float farP = sceneRenderer->GetMesh3DCameraFar((size_t)meshIdx);

      const char *projections[] = {"Perspective", "Orthographic"};
      bool propertyFinished = false;
      if (Combo("Projection", &proj, projections, IM_ARRAYSIZE(projections))) {
        sceneRenderer->SetMesh3DCameraProjection((size_t)meshIdx, proj);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();

      if (proj == 0) { // Perspective
        if (SliderFloat("FOV", &fov, 10.0f, 120.0f, "%.0f deg")) {
          sceneRenderer->SetMesh3DCameraFov((size_t)meshIdx, fov);
        }
        propertyFinished |= IsItemDeactivatedAfterEdit();
      } else { // Orthographic
        if (DragFloat("Ortho Size", &orthoSize, 0.1f, 0.1f, 500.0f, "%.2f")) {
          sceneRenderer->SetMesh3DCameraOrthoSize((size_t)meshIdx, orthoSize);
        }
        propertyFinished |= IsItemDeactivatedAfterEdit();
      }

      if (DragFloat("Near", &nearP, 0.01f, 0.001f, farP - 0.01f, "%.3f")) {
        sceneRenderer->SetMesh3DCameraNear((size_t)meshIdx, nearP);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();
      if (DragFloat("Far", &farP, 0.5f, nearP + 0.01f, 5000.0f, "%.1f")) {
        sceneRenderer->SetMesh3DCameraFar((size_t)meshIdx, farP);
      }
      propertyFinished |= IsItemDeactivatedAfterEdit();
      if (propertyFinished)
        RecordEditorHistory();

      TextDisabled("Aim with the object's Rotation. See the frustum");
      TextDisabled("lines (while selected) + the Game tab.");
    }
  }

  if (!isLight && !isCamera) {
    if (CollapsingHeader(LC_PALETTE " Material")) {
      static float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};
      ColorEdit4("Color", color);

      const char *items[] = {"Standard", "Transparent", "Emission"};
      static int item_current = 0;
      Combo("Shader", &item_current, items, IM_ARRAYSIZE(items));

      static float metallic = 0.0f;
      static float smoothness = 0.5f;
      SliderFloat("Metallic", &metallic, 0.0f, 1.0f);
      SliderFloat("Smoothness", &smoothness, 0.0f, 1.0f);
    }
  }

  // Sizes a collider to the selected mesh as drawn (unit cube without CPU
  // geometry, e.g. markers).
  const auto fitCollider = [&](ilmeee::ColliderComponent &collider) {
    sceneRenderer->FitColliderToMesh((size_t)meshIdx, collider);
  };

  // Physics Body component (if attached)
  if (meshSelected && sceneRenderer->meshes3d[meshIdx].hasPhysics) {
    auto &mesh = sceneRenderer->meshes3d[meshIdx];
    bool keep = true;
    if (CollapsingHeader(LC_WEIGHT " Physics Body", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
      bool record = Checkbox("Use Gravity", &mesh.useGravity);
      record |= Checkbox("Is Kinematic", &mesh.isKinematic);
      DragFloat("Mass", &mesh.mass, 0.05f, 0.001f, 100000.0f, "%.3f kg",
                ImGuiSliderFlags_AlwaysClamp);
      record |= IsItemDeactivatedAfterEdit();
      DragFloat("Drag", &mesh.drag, 0.01f, 0.0f, 1000.0f, "%.2f",
                ImGuiSliderFlags_AlwaysClamp);
      record |= IsItemDeactivatedAfterEdit();
      DragFloat("Gravity Y", &mesh.gravityY, 0.1f, -1000.0f, 1000.0f, "%.2f",
                ImGuiSliderFlags_AlwaysClamp);
      record |= IsItemDeactivatedAfterEdit();
      if (mesh.movable && !mesh.movementScript.empty())
        TextDisabled("Movement Script drives this object: gravity off.");
      else if (mesh.isKinematic)
        TextDisabled("Kinematic: moved by scripts, pushes bodies.");
      else
        TextDisabled("Dynamic: falls, bounces and is pushed.");
      if (!mesh.collider.enabled) {
        TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                    "No Collider: falls through everything.");
        if (Button(LC_PLUS " Add Collider")) {
          mesh.collider.enabled = true;
          fitCollider(mesh.collider);
          record = true;
        }
      }
      if (record)
        RecordEditorHistory();
    }
    if (!keep) {
      mesh.hasPhysics = false;
      mesh.velocity = glm::vec3(0.0f);
      RecordEditorHistory();
    }
  }

  // Collider component (if attached)
  if (meshSelected && !isLight && !isCamera &&
      sceneRenderer->meshes3d[meshIdx].collider.enabled) {
    auto &mesh = sceneRenderer->meshes3d[meshIdx];
    auto &c = mesh.collider;
    bool keep = true;
    if (CollapsingHeader(LC_SQUARE_DASHED " Collider", &keep, ImGuiTreeNodeFlags_DefaultOpen)) {
      bool record = false;
      int shape = static_cast<int>(c.shape);
      if (Combo("Shape", &shape, ilmeee::kColliderShapeNames)) {
        c.shape = static_cast<ilmeee::ColliderShape>(shape);
        fitCollider(c); // a new shape starts sized to the mesh
        record = true;
      }
      DragFloat3("Center", &c.center.x, 0.01f);
      record |= IsItemDeactivatedAfterEdit();
      switch (c.shape) {
      case ilmeee::ColliderShape::Box:
        DragFloat3("Size", &c.size.x, 0.01f, 0.0f, 10000.0f, "%.3f",
                   ImGuiSliderFlags_AlwaysClamp);
        record |= IsItemDeactivatedAfterEdit();
        break;
      case ilmeee::ColliderShape::Sphere:
        DragFloat("Radius", &c.radius, 0.01f, 0.0f, 10000.0f, "%.3f",
                  ImGuiSliderFlags_AlwaysClamp);
        record |= IsItemDeactivatedAfterEdit();
        break;
      case ilmeee::ColliderShape::Capsule:
        DragFloat("Radius", &c.radius, 0.01f, 0.0f, 10000.0f, "%.3f",
                  ImGuiSliderFlags_AlwaysClamp);
        record |= IsItemDeactivatedAfterEdit();
        DragFloat("Height", &c.height, 0.01f, 0.0f, 10000.0f, "%.3f",
                  ImGuiSliderFlags_AlwaysClamp);
        record |= IsItemDeactivatedAfterEdit();
        break;
      case ilmeee::ColliderShape::Mesh:
        if (const auto *tris = sceneRenderer->GetMeshCollider((size_t)meshIdx))
          TextDisabled("Uses the model's %zu triangles.", tris->TriangleCount());
        else
          TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f),
                      "No geometry: acts as the box below.");
        if (mesh.hasPhysics && !mesh.isKinematic)
          TextDisabled("Dynamic body: collides as its bounding box.");
        else if (mesh.movable && !mesh.movementScript.empty())
          TextDisabled("Character: collides as its bounding box.");
        if (sceneRenderer->IsCharacterMesh((size_t)meshIdx) &&
            Button(LC_PERSON_STANDING " Use Character Capsule")) {
          c.shape = ilmeee::ColliderShape::Capsule;
          fitCollider(c);
          record = true;
          break;
        }
        DragFloat3("Box Size", &c.size.x, 0.01f, 0.0f, 10000.0f, "%.3f",
                   ImGuiSliderFlags_AlwaysClamp);
        record |= IsItemDeactivatedAfterEdit();
        break;
      }
      if (Button(LC_SHRINK " Fit to Mesh")) {
        fitCollider(c);
        record = true;
      }
      record |= Checkbox("Is Trigger", &c.isTrigger);
      if (!c.isTrigger) {
        SliderFloat("Friction", &c.friction, 0.0f, 1.0f, "%.2f");
        record |= IsItemDeactivatedAfterEdit();
        SliderFloat("Bounciness", &c.bounciness, 0.0f, 1.0f, "%.2f");
        record |= IsItemDeactivatedAfterEdit();
      }
      c.Clamp();
      if (c.isTrigger)
        TextDisabled("Trigger: reports overlaps, never blocks.");
      else if (mesh.movable && !mesh.movementScript.empty())
        TextDisabled("Character: stopped by colliders, stands on them.");
      else if (!mesh.hasPhysics)
        TextDisabled("Static: others collide with it, it never moves.");
      TextDisabled("Wireframe: Show Colliders (C) in the Scene view.");
      if (record)
        RecordEditorHistory();
    }
    if (!keep) {
      c.enabled = false;
      RecordEditorHistory();
    }
  }

  // Clip picker shared by Audio Source and Video Player: Browse, drop from
  // the Explorer, paste URL/path, Clear. Stores project-relative paths when possible.
  const auto clipField = [&](const char *id, std::string &clip, bool video) {
    bool changed = false;
    PushID(id);
    TextWrapped("Clip: %s", clip.empty() ? "(none - drop file or enter URL)"
                                         : clip.c_str());
    if (BeginDragDropTarget()) {
      if (const ImGuiPayload *pl = AcceptDragDropPayload("ASSET_PATH")) {
        const std::string path((const char *)pl->Data);
        if (video ? ilmeee::IsVideoClipPath(path)
                  : ilmeee::IsAudioClipPath(path)) {
          clip = ProjectMediaPath(projectHandler.projectPath, path);
          changed = true;
        } else {
          PushMessage(std::string("[WARNING] Not a supported ") +
                      (video ? "video" : "audio") + " file: " + path);
        }
      }
      EndDragDropTarget();
    }
    char urlBuf[1024];
    std::snprintf(urlBuf, sizeof(urlBuf), "%s", clip.c_str());
    SetNextItemWidth(-1.0f);
    if (InputTextWithHint("##clipUrl",
                          video ? "https://... or path (.mp4/.mkv/.webm/.mov/.avi)"
                                : "https://... or path (.wav/.ogg/.mp3/.flac/.m4a/.aac/.opus)",
                          urlBuf, sizeof(urlBuf),
                          ImGuiInputTextFlags_EnterReturnsTrue)) {
      std::string entered(urlBuf);
      if (entered.empty()) {
        clip.clear();
        changed = true;
      } else if (video ? ilmeee::IsVideoClipPath(entered)
                       : ilmeee::IsAudioClipPath(entered)) {
        clip = ilmeee::IsMediaUrl(entered)
                   ? entered
                   : ProjectMediaPath(projectHandler.projectPath, entered);
        changed = true;
      } else {
        PushMessage(std::string("[WARNING] Not a supported ") +
                    (video ? "video" : "audio") + " path or URL: " + entered);
      }
    }
    if (Button(LC_FOLDER_OPEN " Browse...")) {
      NFD_Init();
      nfdchar_t *outPath = nullptr;
      nfdfilteritem_t audioFilter[1] = {
          {"Audio", "wav,ogg,mp3,flac,m4a,aac,opus"}};
      nfdfilteritem_t videoFilter[1] = {{"Video", "mp4,mkv,webm,mov,avi"}};
      if (NFD_OpenDialog(&outPath, video ? videoFilter : audioFilter, 1,
                         nullptr) == NFD_OKAY &&
          outPath) {
        clip = ProjectMediaPath(projectHandler.projectPath, outPath);
        changed = true;
        NFD_FreePath(outPath);
      }
      NFD_Quit();
    }
    SameLine();
    if (Button(LC_X " Clear") && !clip.empty()) {
      clip.clear();
      changed = true;
    }
    const std::string err = media.ErrorFor(clip);
    if (!clip.empty() && !err.empty())
      TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f), "%s", err.c_str());
    PopID();
    return changed;
  };

  // Audio Source component (if attached)
  if (meshSelected && sceneRenderer->meshes3d[meshIdx].audio.enabled) {
    auto &mesh = sceneRenderer->meshes3d[meshIdx];
    auto &a = mesh.audio;
    bool keep = true;
    if (CollapsingHeader(LC_VOLUME_2 " Audio Source", mesh.isAudioEmitter ? nullptr : &keep,
                         ImGuiTreeNodeFlags_DefaultOpen)) {
      bool record = clipField("audioClip", a.clip, false);
      if (!SceneStructureLocked() && !a.clip.empty()) {
        SameLine();
        if (media.IsPreviewing()) {
          if (Button(LC_SQUARE " Stop Preview"))
            media.StopPreview();
        } else if (Button(LC_PLAY " Preview")) {
          std::string err;
          if (!media.Preview(a.clip, &err))
            PushMessage("[WARNING] Cannot play " + a.clip + ": " + err);
        }
      }
      SliderFloat("Volume##audio", &a.volume, 0.0f, 2.0f, "%.2f");
      record |= IsItemDeactivatedAfterEdit();
      record |= Checkbox("Loop##audio", &a.loop);
      SameLine();
      record |= Checkbox("Play On Start##audio", &a.playOnStart);
      record |= Checkbox("3D (spatial)", &a.spatial);
      if (a.spatial) {
        DragFloat("Min Distance", &a.minDistance, 0.05f, 0.0f, a.maxDistance,
                  "%.2f");
        record |= IsItemDeactivatedAfterEdit();
        DragFloat("Max Distance", &a.maxDistance, 0.1f, a.minDistance + 0.01f,
                  1000.0f, "%.1f");
        record |= IsItemDeactivatedAfterEdit();
        TextDisabled("Heard from the game camera: full volume inside Min,");
        TextDisabled("fading to silent at Max, panned left/right.");
      }
      TextDisabled("Local, external, or http(s):// stream URL (not converted on Android).");
      int bus = a.bus - 1;
      if (Combo("Bus##audio", &bus, ilmeee::kAudioBusLabels + 1,
                ilmeee::kAudioBusCount - 1)) {
        a.bus = bus + 1;
        record = true;
      }
      SameLine();
      if (SmallButton("Mixer..."))
        showAudioMixer = true;
      if (TreeNodeEx("Effects##audio", a.fx == ilmeee::AudioFx{}
                                           ? 0
                                           : ImGuiTreeNodeFlags_DefaultOpen)) {
        AudioFxEditor(a.fx, record);
        TreePop();
      }
      media.SetPreviewFx(a.fx);
      if (record)
        RecordEditorHistory();
    }
    if (!keep) {
      a.enabled = false;
      RecordEditorHistory();
    }
  }

  // Video Player component (if attached)
  if (meshSelected && sceneRenderer->meshes3d[meshIdx].video.enabled) {
    auto &mesh = sceneRenderer->meshes3d[meshIdx];
    auto &v = mesh.video;
    bool keep = true;
    if (CollapsingHeader(LC_VIDEO " Video Player", &keep,
                         ImGuiTreeNodeFlags_DefaultOpen)) {
      bool record = clipField("videoClip", v.clip, true);
      if (!ilmeee::MediaSystem::VideoSupported())
        TextColored(ImVec4(1.0f, 0.5f, 0.3f, 1.0f),
                    "This build has no FFmpeg: video cannot play.");
      record |= Checkbox("Loop##video", &v.loop);
      SameLine();
      record |= Checkbox("Play On Start##video", &v.playOnStart);
      record |= Checkbox("Unlit (screen glow)", &v.unlit);
      SliderFloat("Volume##video", &v.volume, 0.0f, 2.0f, "%.2f");
      record |= IsItemDeactivatedAfterEdit();
      const uint32_t surfaces =
          sceneRenderer->GetMesh3DSubmeshCount((size_t)meshIdx);
      std::string current =
          v.surface < 0 ? std::string("All surfaces")
                        : std::to_string(v.surface) + " " +
                              sceneRenderer->GetMesh3DSubmeshName(
                                  (size_t)meshIdx, (uint32_t)v.surface);
      if (BeginCombo("Surface", current.c_str())) {
        if (Selectable("All surfaces", v.surface < 0)) {
          v.surface = -1;
          record = true;
        }
        for (uint32_t s = 0; s < surfaces; ++s) {
          const std::string label =
              std::to_string(s) + " " +
              sceneRenderer->GetMesh3DSubmeshName((size_t)meshIdx, s);
          if (Selectable(label.c_str(), v.surface == (int)s)) {
            v.surface = (int)s;
            record = true;
          }
        }
        EndCombo();
      }
      TextDisabled("Stopped: shows the first frame. Play: plays with sound.");
      if (record)
        RecordEditorHistory();
    }
    if (!keep) {
      v.enabled = false;
      RecordEditorHistory();
    }
  }

  if (meshSelected && sceneRenderer->meshes3d[meshIdx].dialog.enabled)
    RenderDialogInspector(static_cast<size_t>(meshIdx));

  // Particle Emitter component (if attached)
  if (meshSelected && sceneRenderer->meshes3d[meshIdx].particle.enabled) {
    auto &mesh = sceneRenderer->meshes3d[meshIdx];
    auto &p = mesh.particle;
    bool keep = true;
    if (CollapsingHeader(LC_SPARKLES " Particle Emitter", &keep,
                         ImGuiTreeNodeFlags_DefaultOpen)) {
      bool record = false;
      const auto track = [&](bool edited) {
        (void)edited;
        record |= IsItemDeactivatedAfterEdit();
      };
      for (size_t k = 0; k < std::size(ilmeee::kParticlePresets); ++k) {
        if (k)
          SameLine();
        const auto &preset = ilmeee::kParticlePresets[k];
        PushID(preset.id);
        if (SmallButton(preset.label)) {
          p = preset.settings;
          mesh.particleRuntime.Reset(mesh.objectId);
          record = true;
        }
        PopID();
        if (IsItemHovered())
          SetTooltip("%s", preset.tooltip);
      }
      SameLine();
      if (SmallButton("Restart##pt"))
        mesh.particleRuntime.Reset(mesh.objectId);

      record |= Checkbox("Playing##pt", &p.playing);
      SameLine();
      record |= Checkbox("Prewarm##pt", &p.prewarm);
      SameLine();
      record |= Checkbox("Additive##pt", &p.additive);

      track(SliderFloat("Rate##pt", &p.rate, 0.0f, 200.0f, "%.1f /s",
                        ImGuiSliderFlags_AlwaysClamp));
      track(SliderInt("Max Particles##pt", &p.maxParticles, 1, 2048));
      track(SliderFloat("Lifetime##pt", &p.lifetime, 0.1f, 20.0f, "%.2f s",
                        ImGuiSliderFlags_AlwaysClamp));
      track(SliderFloat("Variance##pt", &p.lifetimeVariance, 0.0f, 0.9f, "%.2f",
                        ImGuiSliderFlags_AlwaysClamp));
      track(DragFloat3("Spawn Box##pt", &p.boxSize.x, 0.05f, 0.0f, 100.0f,
                       "%.2f"));
      track(DragFloat3("Velocity##pt", &p.velocity.x, 0.02f, -50.0f, 50.0f,
                       "%.2f"));
      track(SliderFloat("Spread##pt", &p.velocitySpread, 0.0f, 5.0f, "%.2f",
                        ImGuiSliderFlags_AlwaysClamp));
      track(SliderFloat("Gravity##pt", &p.gravity, -10.0f, 10.0f, "%.2f"));
      track(SliderFloat("Turbulence##pt", &p.turbulence, 0.0f, 5.0f, "%.2f",
                        ImGuiSliderFlags_AlwaysClamp));
      track(SliderFloat("Size Start##pt", &p.sizeStart, 0.005f, 6.0f, "%.3f",
                        ImGuiSliderFlags_Logarithmic |
                            ImGuiSliderFlags_AlwaysClamp));
      track(SliderFloat("Size End##pt", &p.sizeEnd, 0.005f, 8.0f, "%.3f",
                        ImGuiSliderFlags_Logarithmic |
                            ImGuiSliderFlags_AlwaysClamp));
      track(ColorEdit4("Color Start##pt", &p.colorStart.x,
                       ImGuiColorEditFlags_AlphaBar |
                           ImGuiColorEditFlags_AlphaPreviewHalf));
      track(ColorEdit4("Color End##pt", &p.colorEnd.x,
                       ImGuiColorEditFlags_AlphaBar |
                           ImGuiColorEditFlags_AlphaPreviewHalf));
      track(SliderFloat("Softness##pt", &p.softness, 0.05f, 1.0f, "%.2f",
                        ImGuiSliderFlags_AlwaysClamp));
      track(SliderFloat("Spin##pt", &p.spin, -5.0f, 5.0f, "%.2f"));
      p.Clamp();
      if (record)
        RecordEditorHistory();
    }
    if (!keep) {
      p.enabled = false;
      mesh.particleRuntime.Reset(mesh.objectId);
      RecordEditorHistory();
    }
  }

  if (meshSelected) RenderNativeScriptInspector(static_cast<size_t>(meshIdx));

  Spacing();
  Separator();
  Spacing();
  PushStyleColor(ImGuiCol_Button, ImVec4(0.18f, 0.36f, 0.65f, 0.90f));
  PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.23f, 0.46f, 0.82f, 0.98f));
  PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.26f, 0.54f, 0.98f, 1.00f));
  if (Button(ICON_UI_PLUS " Add Component", ImVec2(-1, 28))) {
    OpenPopup("AddComponentPopup");
  }
  PopStyleColor(3);
  DEBUG_TRACE_ITEM("Inspector: Add Component button");

  if (BeginPopup("AddComponentPopup")) {
    Text("Components");
    BeginDisabled(!meshSelected || isLight || isCamera || hasMovementScript);
    if (Selectable(LC_FOOTPRINTS " Movement Script")) {
      auto &mesh = sceneRenderer->meshes3d[(size_t)meshIdx];
      mesh.movable = true;
      mesh.movementScript = "WASD XZ";
      RecordEditorHistory();
    }
    EndDisabled();
    BeginDisabled(!meshSelected || isLight || isCamera ||
                  sceneRenderer->meshes3d[meshIdx].hasPhysics);
    if (Selectable(LC_WEIGHT " Physics Body")) {
      auto &mesh = sceneRenderer->meshes3d[meshIdx];
      mesh.hasPhysics = true;
      // A body without a collider falls through everything; give it one.
      if (!mesh.collider.enabled) {
        mesh.collider.enabled = true;
        fitCollider(mesh.collider);
      }
      RecordEditorHistory();
    }
    EndDisabled();
    BeginDisabled(!meshSelected || isLight || isCamera ||
                  sceneRenderer->meshes3d[meshIdx].collider.enabled);
    if (Selectable(LC_SQUARE_DASHED " Collider")) {
      auto &collider = sceneRenderer->meshes3d[meshIdx].collider;
      collider.enabled = true;
      fitCollider(collider);
      RecordEditorHistory();
    }
    EndDisabled();
    if (Selectable(LC_VOLUME_2 " Audio Source")) {
      if (meshSelected) {
        sceneRenderer->meshes3d[meshIdx].audio.enabled = true;
        RecordEditorHistory();
      }
    }
    if (Selectable(LC_VIDEO " Video Player")) {
      if (meshSelected) {
        sceneRenderer->meshes3d[meshIdx].video.enabled = true;
        RecordEditorHistory();
      }
    }
    BeginDisabled(meshSelected &&
                  sceneRenderer->meshes3d[meshIdx].dialog.enabled);
    if (Selectable(LC_MESSAGE_SQUARE_TEXT " Dialog")) {
      if (meshSelected) {
        sceneRenderer->meshes3d[meshIdx].dialog.enabled = true;
        RecordEditorHistory();
      }
    }
    EndDisabled();
    BeginDisabled(meshSelected &&
                  sceneRenderer->meshes3d[meshIdx].particle.enabled);
    if (Selectable(LC_SPARKLES " Particle Emitter")) {
      if (meshSelected) {
        auto &m = sceneRenderer->meshes3d[meshIdx];
        if (m.particle == ilmeee::ParticleEmitterComponent{})
          ilmeee::ApplyParticlePreset(m.particle, "dust");
        else
          m.particle.enabled = true;
        m.particleRuntime.Reset(m.objectId);
        RecordEditorHistory();
      }
    }
    EndDisabled();
    if (Selectable(LC_LIGHTBULB " Light")) {
      if (meshSelected) {
        sceneRenderer->meshes3d[meshIdx].isLight = true;
        sceneRenderer->meshes3d[meshIdx].isCamera = false;
        RecordEditorHistory();
      }
    }
    if (Selectable(LC_CAMERA " Camera")) {
      if (meshSelected) {
        sceneRenderer->meshes3d[meshIdx].isCamera = true;
        sceneRenderer->meshes3d[meshIdx].isLight = false;
        RecordEditorHistory();
      }
    }

    Separator();
    if (meshSelected) RenderNativeScriptAddMenu(static_cast<size_t>(meshIdx));
    if (Selectable(nativeScripts.IsCompiling() ? LC_FILE_COG " Compiling Scripts..." : LC_FILE_COG " Compile Project Scripts", false,
                   nativeScripts.IsCompiling() ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None))
      nativeScripts.CompileAll();
    if (Selectable(LC_FILE_CODE " Create C++ Script..."))
      projectHandler.RequestCreateScript();

    EndPopup();
    // }
  }
  if (collabHeld) EndDisabled();
  if (SceneStructureLocked()) EndDisabled();
  End();
}

void MainWindow::SetColliderGizmos(const ilmeee::ColliderGizmoSettings &settings) {
  sceneRenderer->SetColliderGizmos(settings);
  std::string error;
  if (!ilmeee::SaveColliderGizmo(ilmeee::UserDataRoot() / "editor-preferences.json",
                                 settings, error))
    PushMessage("[WARNING] Collider display not remembered: " + error);
}

// Toolbar toggle with a small options menu beside it (right-click works too).
void MainWindow::RenderColliderGizmoControls(const ImVec4 &onBg,
                                             const ImVec4 &onIcon) {
  ilmeee::ColliderGizmoSettings s = sceneRenderer->GetColliderGizmos();
  if (s.show) {
    PushStyleColor(ImGuiCol_Button, onBg);
    PushStyleColor(ImGuiCol_Text, onIcon);
  }
  const bool toggled = Button(LC_SQUARE_DASHED "##ToggleColliders");
  if (s.show)
    PopStyleColor(2);
  if (IsItemHovered())
    SetTooltip("Show Colliders (%s)  C\nDisplay only: collisions work either way",
               s.show ? "On" : "Off");
  bool open = IsItemClicked(ImGuiMouseButton_Right);
  if (toggled) {
    s.show = !s.show;
    SetColliderGizmos(s);
  }
  SameLine(0, 1);
  open |= ArrowButton("##ColliderOptions", ImGuiDir_Down);
  if (IsItemHovered())
    SetTooltip("Collider display options");
  if (open)
    OpenPopup("ColliderGizmoPopup");
  if (!BeginPopup("ColliderGizmoPopup"))
    return;

  bool save = Checkbox("Show Colliders", &s.show);
  SameLine();
  TextDisabled("C");
  save |= Checkbox("Selected object only", &s.selectedOnly);
  // Dragging shows at once and is written when the drag ends.
  bool live = false;
  SetNextItemWidth(130);
  live |= SliderFloat("Opacity", &s.opacity, 0.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp);
  save |= IsItemDeactivatedAfterEdit();
  live |= ColorEdit3("Collider", &s.color.x, ImGuiColorEditFlags_NoInputs);
  save |= IsItemDeactivatedAfterEdit();
  SameLine();
  live |= ColorEdit3("Trigger", &s.triggerColor.x, ImGuiColorEditFlags_NoInputs);
  save |= IsItemDeactivatedAfterEdit();
  if (save)
    SetColliderGizmos(s);
  else if (live)
    sceneRenderer->SetColliderGizmos(s);
  EndPopup();
}

void MainWindow::RenderSceneToolbarView(ImVec2 parentPos, ImVec2 parentSize) {
  (void)parentSize;
  ImVec2 toolbarPos = ImVec2(parentPos.x + 10.0f, parentPos.y + 34.0f);

  SetNextWindowPos(toolbarPos, ImGuiCond_Always);
  SetNextWindowBgAlpha(0.88f);

  ImGuiWindowFlags toolbar_flags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_AlwaysAutoResize |
      ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoDocking;

  PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6, 4));
  PushStyleVar(ImGuiStyleVar_WindowRounding, 6.0f);
  PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 4));
  if (Begin("Scene Toolbar", nullptr, toolbar_flags)) {
    DEBUG_TRACE_PANEL("Scene Toolbar (Compact Unity Overlay Pill)");

    // Transform gizmo tools (keys 1-4)
    static const char *kToolNames[4] = {"Select", "Move", "Rotate", "Scale"};
    static const char *kToolIcons[4] = {
        "assets/icons/svg/ui_select.svg",
        "assets/icons/svg/ui_move.svg",
        "assets/icons/svg/ui_rotate.svg",
        "assets/icons/svg/ui_scale.svg",
    };
    const ImVec4 btnIdle = GetStyleColorVec4(ImGuiCol_Button);
    const ImVec4 iconIdle = GetStyleColorVec4(ImGuiCol_Text);
    const ImVec4 accentBg = ImVec4(0.227f, 0.447f, 0.690f, 0.95f);
    const ImVec4 iconActive = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);

    const int cur = (int)sceneRenderer->GetEditMode();
    for (int k = 0; k < 4; ++k) {
      if (k > 0)
        SameLine(0, 2);
      const bool on = (cur == k);
      ImVec4 bg = on ? accentBg : btnIdle;
      ImVec4 tint = on ? iconActive : iconIdle;
      char btnId[24];
      std::snprintf(btnId, sizeof(btnId), "##VpTool%d", k);
      if (svgIcons.DrawIconButton(btnId, kToolIcons[k], 15, bg, tint)) {
        sceneRenderer->SetEditMode((SceneRenderer::EditMode)k);
      }
      if (IsItemHovered())
        SetTooltip("%s (%d)%s", kToolNames[k], k + 1,
                   k == 0   ? " - drag any object to move it"
                   : k == 1 ? " - use the arrows, or drag any object"
                            : " - Ctrl to snap");
    }

    SameLine(0, 6);
    TextDisabled("|");
    SameLine(0, 6);

    // Grid visibility toggle
    bool gridVis = sceneRenderer->IsGrid3DVisible();
    if (gridVis) {
      PushStyleColor(ImGuiCol_Button, accentBg);
      PushStyleColor(ImGuiCol_Text, iconActive);
    }
    if (Button(ICON_UI_GRID "##ToggleGrid")) {
      sceneRenderer->SetGrid3DVisible(!gridVis);
      RecordEditorHistory();
    }
    if (gridVis)
      PopStyleColor(2);
    if (IsItemHovered())
      SetTooltip("Toggle Grid (%s)", gridVis ? "Visible" : "Hidden");

    // Snap toggle
    SameLine(0, 3);
    bool snapOn = sceneRenderer->IsSnapToGrid();
    if (snapOn) {
      PushStyleColor(ImGuiCol_Button, accentBg);
      PushStyleColor(ImGuiCol_Text, iconActive);
    }
    if (Button(ICON_UI_SNAP "##ToggleSnap")) {
      sceneRenderer->SetSnapToGrid(!snapOn);
      RecordEditorHistory();
    }
    if (snapOn)
      PopStyleColor(2);
    if (IsItemHovered())
      SetTooltip("Snap to Grid (%s)\nMoves in 0.25 steps; hold Ctrl for the "
                 "opposite",
                 snapOn ? "On" : "Off");

    // View mode selector
    SameLine(0, 4);
    auto &cam = sceneRenderer->camera3d;
    const auto segment = [&](const char *label, bool on, const char *tip) {
      PushStyleColor(ImGuiCol_Button, on ? accentBg : btnIdle);
      if (on)
        PushStyleColor(ImGuiCol_Text, iconActive);
      const bool clicked = Button(label, ImVec2(32, 0));
      PopStyleColor(on ? 2 : 1);
      if (IsItemHovered())
        SetTooltip("%s", tip);
      return clicked && !on;
    };
    if (segment("2D", cam.ortho,
                "2D view: flat, no perspective\n"
                "Drag with the right / middle button to pan, wheel to zoom")) {
      sceneRenderer->SetView2D(cam.plane);
      RecordEditorHistory();
    }
    SameLine(0, 1);
    if (segment("3D", !cam.ortho,
                "3D view: hold the right button to look, WASD / QE to fly")) {
      sceneRenderer->SetView3D();
      RecordEditorHistory();
    }
    if (cam.ortho) {
      static const char *kPlanes[] = {"Front (XY)", "Top (XZ)", "Side (ZY)"};
      SameLine(0, 4);
      SetNextItemWidth(104);
      int plane = (int)cam.plane;
      if (Combo("##ViewPlane", &plane, kPlanes, IM_ARRAYSIZE(kPlanes))) {
        sceneRenderer->SetView2D((ilmeee::ViewPlane)plane);
        RecordEditorHistory();
      }
      if (IsItemHovered())
        SetTooltip("Side the 2D view looks from");
    }

    SameLine(0, 4);
    RenderColliderGizmoControls(accentBg, iconActive);

    // Reset camera
    SameLine(0, 4);
    if (Button(ICON_UI_REFRESH "##ResetCam")) {
      sceneRenderer->ResetCamera();
      sceneRenderer->FrameMeshes();
      RecordEditorHistory();
    }
    if (IsItemHovered())
      SetTooltip("Fit the whole scene in view\nF: fit the selected object");

    // Compact Viewport Settings Popover (Zoom, Grid Size, Grid/BG Color)
    SameLine(0, 3);
    if (Button(ICON_UI_INSPECTOR "##SceneOverlayPrefs")) {
      OpenPopup("SceneViewportSettingsPopup");
    }
    if (IsItemHovered())
      SetTooltip("Scene Viewport Settings (Zoom, Grid, Background)");

    if (BeginPopup("SceneViewportSettingsPopup")) {
      TextDisabled("Scene Viewport Settings");
      Separator();

      SetNextItemWidth(130);
      if (cam.ortho) {
        float visible = cam.orthoSize * 2.0f;
        if (SliderFloat("Visible Height", &visible, 1.0f, 200.0f, "%.1f units",
                        ImGuiSliderFlags_Logarithmic |
                            ImGuiSliderFlags_AlwaysClamp))
          cam.orthoSize = visible * 0.5f;
      } else {
        SliderFloat("Field of View", &cam.fovDeg, 20.0f, 100.0f, "%.0f deg",
                    ImGuiSliderFlags_AlwaysClamp);
      }
      if (IsItemDeactivatedAfterEdit())
        RecordEditorHistory();

      BeginDisabled(!sceneRenderer->WireframeAvailable());
      bool wire = sceneRenderer->IsWireframe();
      if (Checkbox("Wireframe", &wire))
        sceneRenderer->SetWireframe(wire);
      EndDisabled();

      if (!projectHandler.projectPath.empty()) {
        int type = sceneRenderer->IsContent2D() ? 0 : 1;
        SetNextItemWidth(130);
        if (Combo("Project Type", &type, "2D\0003D\0")) {
          if (ilmeee::WriteProjectIs2D(projectHandler.projectPath, type == 0))
            ApplyProjectDimension(type == 0, true);
          else
            PushMessage("[WARNING] Could not save the project type");
        }
        if (IsItemHovered())
          SetTooltip("What the project opens as, the plane objects are placed\n"
                     "and dragged on, and what new cameras look like.\n"
                     "Existing objects are not changed.");
      }

      float gridSize = sceneRenderer->GetGridSize();
      SetNextItemWidth(130);
      if (DragFloat("Grid Size", &gridSize, 1.0f, 10.0f, 200.0f, "%.0f")) {
        sceneRenderer->SetGridSize(gridSize);
      }
      if (IsItemDeactivatedAfterEdit())
        RecordEditorHistory();

      const glm::vec4 currentGridColor = sceneRenderer->GetGridColor();
      float gridColor[3] = {currentGridColor.x, currentGridColor.y,
                            currentGridColor.z};
      if (ColorEdit3("Grid Color", gridColor, ImGuiColorEditFlags_NoInputs)) {
        sceneRenderer->SetGridColor(gridColor[0], gridColor[1], gridColor[2],
                                    1.0f);
      }
      if (IsItemDeactivatedAfterEdit())
        RecordEditorHistory();

      const glm::vec4 currentBackgroundColor =
          sceneRenderer->GetBackgroundColor();
      float bgColor[3] = {currentBackgroundColor.x, currentBackgroundColor.y,
                          currentBackgroundColor.z};
      if (ColorEdit3("Sky / Clear Color", bgColor,
                     ImGuiColorEditFlags_NoInputs)) {
        sceneRenderer->SetBackgroundColor(bgColor[0], bgColor[1], bgColor[2],
                                          1.0f);
      }
      if (IsItemDeactivatedAfterEdit())
        RecordEditorHistory();

      EndPopup();
    }
  }
  End();

  PopStyleVar(3);
}

void MainWindow::ApplyProjectDimension(bool is2D, bool resetView) {
  auto &cam = sceneRenderer->camera3d;
  sceneRenderer->SetContent2D(is2D);
  if (!resetView)
    return;
  orientationGizmo.animating = false;
  cam.Enter3D();
  cam.plane = is2D ? ilmeee::ViewPlane::Front : ilmeee::ViewPlane::Top;
  if (!is2D)
    return;
  // The first switch to 3D shows the layers from an angle instead of the same
  // flat picture.
  cam.Set3DPose(glm::vec3(0.0f, 0.0f, 10.0f), -90.0f, 0.0f);
  sceneRenderer->SetView2D(cam.plane);
  cam.yaw3D = -118.0f;
  cam.pitch3D = -14.0f;
  cam.orthoSize = 6.5f; // the default camera's frame with some margin
}

void MainWindow::EnsureSceneLoaded() {
  if (!sceneRenderer) return;
  const std::string activeProject = projectHandler.projectPath;
  const std::string desired = activeProject.empty()
      ? (debug2D ? "<standalone-2d>" : "<standalone-3d>") : activeProject;
  if (loadedSceneProject == desired) return;

  // Another project: the room would take the old scene's objects for deleted.
  if (collab && collab->State() != ilmeee::net::CollabState::Offline) {
    PushMessage("[WARNING] Realtime collab: left room '" + std::string(collabRoom) +
                "', another project was opened");
    StopCollab();
  }
  sceneRenderer->ClearMeshes3D();
  projectHandler.currentScene.objects.clear();
  const bool is2D =
      !activeProject.empty() && ilmeee::ReadProjectIs2D(activeProject);
  ApplyProjectDimension(is2D, true);
  if (activeProject.empty()) {
    projectHandler.currentScenePath.clear();
    projectHandler.currentSceneName.clear();
    if (debug2D) {
      GameObject sprite;
      sprite.name = "TestSprite";
      sprite.spritePath = "assets/testimage.png";
      sprite.width = 300.0f;
      sprite.height = 300.0f;
      projectHandler.currentScene.objects.push_back(sprite);
      sceneRenderer->SetGrid3DVisible(false);
      loadedSceneProject = desired;
    } else {
      bool loaded = sceneRenderer->LoadPMXMesh(
          "assets/3dmodels/wise/wise.pmx");
      if (!loaded)
        loaded = sceneRenderer->LoadObjMesh("assets/3dmodels/belle.obj");
      if (loaded) {
        sceneRenderer->SetMesh3DDebugSource(
            sceneRenderer->GetMesh3DCount() - 1, __FILE__, __LINE__);
        loadedSceneProject = desired;
      }
    }
  } else {
    namespace fs = std::filesystem;
    const fs::path scenesDir = fs::path(activeProject) / "scenes";
    std::error_code ec;
    fs::create_directories(scenesDir, ec);
    const fs::path mainScene =
        SceneFilePath(ilmeee::ReadProjectStartScene(activeProject));
    ilmeee::IlmeeeScene scene;
    if (!ilmeee::LoadScene(mainScene.string(), scene)) {
      scene = is2D ? ilmeee::DefaultScene2D() : ilmeee::DefaultScene();
      ilmeee::SaveScene(mainScene.string(), scene);
      ::Log("Created default scene at " + mainScene.string(),
            Debug::LogLevel::SUCCESS);
    } else {
      ::Log("Loaded scene " + mainScene.string(), Debug::LogLevel::SUCCESS);
    }
    const ilmeee::SceneLoadReport report =
        ilmeee::InstantiateScene(*sceneRenderer, scene, activeProject);
    if (report.failed > 0)
      ::Log(std::to_string(report.failed) +
                " scene object(s) could not be loaded",
            Debug::LogLevel::WARNING);
    projectHandler.currentScenePath = mainScene.string();
    projectHandler.currentSceneName = mainScene.stem().string();
    loadedSceneProject = desired;
  }
  if (loadedSceneProject == desired) {
    pendingScene.clear();
    pendingSceneAsk = pendingSceneGo = false;
    StartEditorSession();
    MarkSceneSaved();
  }
}

void MainWindow::RenderSceneWindow() {
  EnsureSceneLoaded();
  ImGuiID sceneDockId = 0;
  if (showScene) {

  // Window flags untuk menghilangkan padding dan scrollbar
  ImGuiWindowFlags window_flags =
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoScrollWithMouse; // Tambahkan flag ini

  // Set window properties
  SetNextWindowSize(ImVec2(800, 600), ImGuiCond_FirstUseEver);
  SetNextWindowPos(ImVec2(0, 0), ImGuiCond_FirstUseEver);
  SetNextWindowBgAlpha(0.0f);

  // Push style untuk menghilangkan padding window
  PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
  // PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 0));
  // PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(0, 0));
  // PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));

  if (focusSceneTab) {
    SetNextWindowFocus();
    focusSceneTab = false;
  }
  const bool sceneVisible =
      Begin(ICON_UI_SCENE " Scene###Scene", &showScene, window_flags);
  sceneDockId = GetWindowDockID();
  if (sceneVisible) {
    DEBUG_TRACE_PANEL("Scene viewport panel");
    ImVec2 windowPos = GetWindowPos();
    ImVec2 windowSize = GetWindowSize();
    ImVec2 contentSize = GetContentRegionAvail();

    // Resize the offscreen target to match the panel so the 3D viewport
    // fills the entire window without letterboxing.
    if (contentSize.x > 0 && contentSize.y > 0) {
      sceneRenderer->SetViewportSize((int)contentSize.x, (int)contentSize.y);
    }
    LoadGameUiForProject();
    const bool uiEditing = hasGameUiCanvas && selectedUiElement != -1 &&
                           builder.IsStopped();
    const bool gamePlaying = !builder.IsStopped();
    const bool gameCameraView = uiEditing;

    // Gather one-frame input for the 3D camera. Only feed it when the
    // panel is hovered so editor shortcuts elsewhere keep working.
    SceneRenderer::ViewportInput vpIn;
    vpIn.hovered = !gameCameraView &&
                   IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
    ImGuiIO &io = GetIO();
    vpIn.deltaTime = io.DeltaTime > 0.0f ? io.DeltaTime : 1.0f / 60.0f;
    vpIn.rmbDown = IsMouseDown(ImGuiMouseButton_Right);
    ImVec2 dragDelta = io.MouseDelta;
    vpIn.mouseDeltaX = dragDelta.x;
    vpIn.mouseDeltaY = dragDelta.y;
    vpIn.scroll = io.MouseWheel;
    vpIn.mmbDown = IsMouseDown(ImGuiMouseButton_Middle);
    {
      const ImVec2 origin = GetCursorScreenPos(); // the image goes here
      vpIn.mouseX = io.MousePos.x - origin.x;
      vpIn.mouseY = io.MousePos.y - origin.y;
    }
    if (sceneFocusMode && !gameCameraView) {
      // Captured mouse: motion looks around without the right button (the
      // renderer's mouselook keys off rmbDown), keys fly from anywhere, and
      // the hidden cursor can neither pick nor open the Add menu.
      vpIn.hovered = true;
      vpIn.rmbDown = true;
      vpIn.mouseDeltaX = sceneFocusDX;
      vpIn.mouseDeltaY = sceneFocusDY;
      vpIn.scroll = sceneFocusWheel;
    }
    // Carrying at a distance: the wheel pushes / pulls the object instead of
    // flying the camera.
    float carryScroll = 0.0f;
    if (objectCarry.mesh >= 0 && !objectCarry.onPlane) {
      carryScroll = vpIn.scroll;
      vpIn.scroll = 0.0f;
    }
    const bool focusLmbPressed = sceneFocusLmbPressed;
    sceneFocusDX = sceneFocusDY = sceneFocusWheel = 0.0f;
    sceneFocusLmbPressed = false;
    // Not with Ctrl: Ctrl+S / Ctrl+D would nudge the camera.
    if (vpIn.hovered && !io.WantTextInput && !io.KeyCtrl) {
      vpIn.wDown = IsKeyDown(ImGuiKey_W);
      vpIn.aDown = IsKeyDown(ImGuiKey_A);
      vpIn.sDown = IsKeyDown(ImGuiKey_S);
      vpIn.dDown = IsKeyDown(ImGuiKey_D);
      vpIn.qDown = IsKeyDown(ImGuiKey_Q);
      vpIn.eDown = IsKeyDown(ImGuiKey_E);
      vpIn.shiftDown =
          IsKeyDown(ImGuiKey_LeftShift) || IsKeyDown(ImGuiKey_RightShift);
    }
    // Route input depending on what's loaded. With 3D meshes present we
    // drive the FPS camera; without them (the 2D sprite fallback or any
    // empty scene) we treat the viewport as a 2D editor: RMB drag pans
    // cameraPosition, wheel zooms.
    const bool sceneIs2D = !sceneRenderer->HasMesh3D();
    if (gameCameraView) {
      // UI editing and Play use the player camera, not the editor orbit camera.
    } else if (sceneIs2D) {
      if (vpIn.hovered && vpIn.rmbDown &&
          (vpIn.mouseDeltaX != 0.0f || vpIn.mouseDeltaY != 0.0f)) {
        sceneRenderer->HandleDrag(vpIn.mouseDeltaX, vpIn.mouseDeltaY);
        viewportCameraHistoryActive = true;
      }
      if (vpIn.hovered && vpIn.scroll != 0.0f) {
        sceneRenderer->HandleZoom(vpIn.scroll);
        if (!viewportCameraHistoryActive)
          RecordEditorHistory();
      }
      if (!vpIn.rmbDown && viewportCameraHistoryActive) {
        viewportCameraHistoryActive = false;
        RecordEditorHistory();
      }
    } else {
      sceneRenderer->UpdateCamera3D(vpIn);
      const bool cameraContinuousInput =
          vpIn.hovered &&
          (vpIn.rmbDown || (vpIn.mmbDown && sceneRenderer->camera3d.ortho) ||
           vpIn.wDown || vpIn.aDown || vpIn.sDown ||
           vpIn.dDown || vpIn.qDown || vpIn.eDown);
      if (cameraContinuousInput)
        viewportCameraHistoryActive = true;
      else if (viewportCameraHistoryActive) {
        viewportCameraHistoryActive = false;
        RecordEditorHistory();
      } else if (vpIn.hovered && vpIn.scroll != 0.0f) {
        RecordEditorHistory();
      }
    }

    // Scene focus: the left button picks up the object under the crosshair
    // (see ObjectCarry). Done after the camera moved and before rendering so
    // the carried object never trails the view.
    std::string focusHoverName;
    if (sceneFocusMode && !gameCameraView && sceneRenderer->HasMesh3D()) {
      const float cx = sceneRenderer->GetWidth() * 0.5f;
      const float cy = sceneRenderer->GetHeight() * 0.5f;
      if (objectCarry.mesh < 0) {
        int hitMesh = -1, hitSurface = -1;
        glm::vec3 hitPoint(0.0f);
        if (sceneRenderer->PickMesh3DSurface(cx, cy, hitMesh, hitSurface,
                                             &hitPoint) &&
            hitMesh >= 0) {
          focusHoverName = sceneRenderer->GetMesh3DName((size_t)hitMesh);
          if (focusLmbPressed) {
            const int sel = SelectedMeshIndex();
            int target = hitMesh;
            if (sel >= 0 && sel != hitMesh && selectedUiElement == -1 &&
                sceneRenderer->IsMesh3DInSubtree((size_t)hitMesh, (size_t)sel))
              target = sel; // part of the selected group: carry the group
            else
              SelectMesh((size_t)hitMesh, hitSurface);
            if (SceneStructureLocked())
              ::Log("Scene focus: stop Play to move objects",
                    Debug::LogLevel::WARNING);
            else if (CollabLockedByOther((size_t)target))
              ::Log("Scene focus: '" +
                        sceneRenderer->GetMesh3DName((size_t)target) +
                        "' is being edited by someone else",
                    Debug::LogLevel::WARNING);
            else
              ilmeee::BeginObjectCarry(*sceneRenderer, (size_t)target,
                                       hitPoint, objectCarry);
          }
        }
      }
      if (objectCarry.mesh >= 0) {
        // Play started, or another editor got the object's lock first.
        if (SceneStructureLocked() ||
            ((size_t)objectCarry.mesh < sceneRenderer->GetMesh3DCount() &&
             CollabLockedByOther((size_t)objectCarry.mesh))) {
          objectCarry = {};
        } else if (ilmeee::UpdateObjectCarry(
                       *sceneRenderer, sceneFocusLmbDown,
                       !io.WantTextInput && IsKeyPressed(ImGuiKey_Escape, false),
                       carryScroll, objectCarry)
                       .editFinished) {
          RecordEditorHistory();
        }
      }
    } else if (objectCarry.mesh >= 0) {
      DropObjectCarry();
    }

    // Render scene dengan ukuran penuh
    const int gizmoMesh = SelectedMeshIndex();
    sceneRenderer->SetGizmoSelection(
        gizmoMesh >= 0 ? sceneRenderer->meshes3d[(size_t)gizmoMesh].objectId : 0);
    sceneRenderer->RenderSceneToTexture(projectHandler.currentScene);
    if (gameCameraView && sceneRenderer->HasPlayerCamera())
      sceneRenderer->RenderPlayerCameraPreview();

    // Tampilkan offscreen image di panel. Y dibalik (ImVec2(0,1)→(1,0))
    // karena framebuffer Vulkan top-left origin sedangkan ImGui sample
    // bottom-up; tanpa flip, segitiga terbalik vertikal.
    VkDescriptorSet sceneDesc = gameCameraView && sceneRenderer->HasPlayerCamera()
        ? sceneRenderer->GetPlayerCameraPreviewDescriptor()
        : sceneRenderer->GetViewportDescriptorSet();
    if (sceneDesc != VK_NULL_HANDLE && contentSize.x > 0 && contentSize.y > 0) {
      ImVec2 imageSize = contentSize;
      if (gameCameraView && sceneRenderer->HasPlayerCamera()) {
        const float aspect = (float)sceneRenderer->GetPreviewWidth() /
                             (float)sceneRenderer->GetPreviewHeight();
        imageSize.x = std::min(contentSize.x, contentSize.y * aspect);
        imageSize.y = imageSize.x / aspect;
        SetCursorPosX(GetCursorPosX() + (contentSize.x - imageSize.x) * 0.5f);
        SetCursorPosY(GetCursorPosY() + (contentSize.y - imageSize.y) * 0.5f);
      }
      Image((ImTextureID)sceneDesc, imageSize, ImVec2(0, 1), ImVec2(1, 0));
      if (sceneFocusMode && !gameCameraView) {
        const char *hint =
            objectCarry.mesh >= 0
                ? (objectCarry.onPlane
                       ? "CARRYING   Release LMB drop  Mouse / WASD move it  "
                         "Ctrl snap  Esc cancel"
                       : "CARRYING   Release LMB drop  Mouse / WASD move it  "
                         "Wheel nearer/farther  Ctrl snap  Esc cancel")
            : sceneRenderer->camera3d.ortho
                ? "SCENE FOCUS   Hold LMB grab object  WASD / mouse pan  "
                  "Shift faster  Wheel zoom   Esc / Ctrl+Shift+F exit"
                : "SCENE FOCUS   Hold LMB grab object  WASD move  Q/E down/up  "
                  "Mouse look  Shift faster  Wheel forward   "
                  "Esc / Ctrl+Shift+F exit";
        const ImVec2 r0 = GetItemRectMin();
        const ImVec2 r1 = GetItemRectMax();
        ilmeee::DrawSceneCrosshair(*sceneRenderer, r0,
                                   ImVec2(r1.x - r0.x, r1.y - r0.y),
                                   objectCarry, focusHoverName.c_str());
        const ImVec2 ts = CalcTextSize(hint);
        const ImVec2 p(r0.x + (r1.x - r0.x - ts.x) * 0.5f, r1.y - ts.y - 14.0f);
        ImDrawList *dl = GetWindowDrawList();
        dl->AddRectFilled(ImVec2(p.x - 10.0f, p.y - 5.0f),
                          ImVec2(p.x + ts.x + 10.0f, p.y + ts.y + 5.0f),
                          IM_COL32(15, 18, 24, 190), 6.0f);
        dl->AddText(p, IM_COL32(235, 240, 250, 255), hint);
        dl->AddRect(r0, r1, IM_COL32(90, 160, 255, 200), 0.0f, 0, 2.0f);
      }
      if (gameCameraView) {
        const ImVec2 imagePos = GetItemRectMin();
        const bool overImage = IsItemHovered();
        if (uiEditing && BeginDragDropTarget()) {
          if (const ImGuiPayload *payload = AcceptDragDropPayload("ASSET_PATH")) {
            const ImVec2 mouse = GetMousePos();
            int target = -1;
            for (int i = (int)gameUi.elements.size() - 1; i >= 0; --i) {
              const auto rect = ilmeee::GameUIElementRect(
                  gameUi, gameUi.elements[i], imagePos, imageSize);
              if (mouse.x >= rect.min.x && mouse.x <= rect.max.x &&
                  mouse.y >= rect.min.y && mouse.y <= rect.max.y) {
                if (gameUi.elements[i].kind == ilmeee::UiKind::Image ||
                    gameUi.elements[i].kind == ilmeee::UiKind::Button)
                  target = i;
                break;
              }
            }
            if (target >= 0) {
              BindUiImageAsset(target, (const char *)payload->Data);
            } else {
              const float scale = std::min(imageSize.x / gameUi.referenceWidth,
                                           imageSize.y / gameUi.referenceHeight);
              if (scale > 0.0f)
                CreateUiImageAsset((const char *)payload->Data,
                                   (mouse.x - imagePos.x) / scale,
                                   (mouse.y - imagePos.y) / scale);
            }
          }
          EndDragDropTarget();
        }
        const std::filesystem::path projectRoot(projectHandler.projectPath);
        const auto texture = [&](const std::string &asset) -> ImTextureID {
          if (asset.empty()) return ImTextureID{};
          const auto path = projectRoot.empty() ? std::filesystem::path(asset)
              : projectRoot / asset;
          return (ImTextureID)sceneRenderer->GetUiTextureDescriptor(path.string());
        };
        if (hasGameUiCanvas) {
          if (uiEditing && overImage && IsMouseClicked(ImGuiMouseButton_Left)) {
            selectedUiElement = -2;
            const ImVec2 mouse = GetMousePos();
            for (int i = (int)gameUi.elements.size() - 1; i >= 0; --i) {
              const auto rect = ilmeee::GameUIElementRect(
                  gameUi, gameUi.elements[i], imagePos, imageSize);
              if (mouse.x >= rect.min.x && mouse.x <= rect.max.x &&
                  mouse.y >= rect.min.y && mouse.y <= rect.max.y) {
                selectedUiElement = i;
                break;
              }
            }
          }
          const std::string action = ilmeee::DrawGameUI(
              gameUi, imagePos, imageSize, texture, gamePlaying,
              builder.IsPaused(), nullptr, nullptr,
              &gameMovementInput.uiPressed);
          if (gamePlaying && !RunGameUiAction(action) && !action.empty())
            PushMessage("[INFO] UI action: " + action);
          if (uiEditing && selectedUiElement >= 0 &&
              selectedUiElement < (int)gameUi.elements.size()) {
            auto &element = gameUi.elements[selectedUiElement];
            const auto rect = ilmeee::GameUIElementRect(
                gameUi, element, imagePos, imageSize);
            GetWindowDrawList()->AddRect(rect.min, rect.max,
                                         IM_COL32(80, 190, 255, 255), 0, 0, 2.0f);
            if (overImage && IsMouseDragging(ImGuiMouseButton_Left) &&
                !SceneStructureLocked()) {
              const float scale = std::min(imageSize.x / gameUi.referenceWidth,
                                           imageSize.y / gameUi.referenceHeight);
              if (scale > 0.0f) {
                const ImVec2 delta = GetIO().MouseDelta;
                const bool right = element.anchor == ilmeee::UiAnchor::TopRight ||
                                   element.anchor == ilmeee::UiAnchor::BottomRight ||
                                   element.anchor == ilmeee::UiAnchor::CenterRight;
                const bool bottom = element.anchor == ilmeee::UiAnchor::BottomLeft ||
                                    element.anchor == ilmeee::UiAnchor::BottomRight ||
                                    element.anchor == ilmeee::UiAnchor::BottomCenter ||
                                    element.anchor == ilmeee::UiAnchor::StretchBottom;
                element.x += (right ? -delta.x : delta.x) / scale;
                element.y += (bottom ? -delta.y : delta.y) / scale;
              }
            }
          }
        }
        if (!sceneRenderer->HasPlayerCamera())
          GetWindowDrawList()->AddText(
              ImVec2(imagePos.x + 12, imagePos.y + 12),
              IM_COL32(255, 200, 100, 255),
              "Add a Camera to preview the game UI");
      } else {

      // Transform gizmo on the selection + orientation gizmo in the top-right
      // corner. Run first so a press on a handle never reaches the pick /
      // free-drag code below.
      bool gizmoOwnsMouse = false;
      if (sceneRenderer->HasMesh3D()) {
        const ImVec2 vpMin = GetItemRectMin();
        const ImVec2 vpSize = GetItemRectSize();
        const bool vpFree = IsItemHovered() && !vpIn.rmbDown;
        // Tool shortcuts (WASD/QE fly the camera, so Unity's QWER can't be
        // used): 1 Select, 2 Move, 3 Rotate, 4 Scale.
        if (vpIn.hovered && !io.WantTextInput && transformGizmo.active < 0) {
          const ImGuiKey toolKeys[4] = {ImGuiKey_1, ImGuiKey_2, ImGuiKey_3,
                                        ImGuiKey_4};
          for (int k = 0; k < 4; ++k)
            if (IsKeyPressed(toolKeys[k], false))
              sceneRenderer->SetEditMode((SceneRenderer::EditMode)k);
        }
        const int sel = SelectedMeshIndex();
        // F fits the selection (or everything) in the view.
        if (vpIn.hovered && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt &&
            !io.KeyShift && !sceneFocusMode && IsKeyPressed(ImGuiKey_F, false)) {
          orientationGizmo.animating = false;
          sceneRenderer->FrameMeshes(sel);
          RecordEditorHistory();
        }
        // C shows or hides collider wireframes.
        if (vpIn.hovered && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt &&
            !io.KeyShift && !io.KeySuper && IsKeyPressed(ImGuiKey_C, false)) {
          ilmeee::ColliderGizmoSettings s = sceneRenderer->GetColliderGizmos();
          s.show = !s.show;
          SetColliderGizmos(s);
        }
        // Sprites have no shading to tell them apart: outline the selected one.
        if (sel >= 0 && sceneRenderer->meshes3d[(size_t)sel].isSprite &&
            !objectDrag.active)
          ilmeee::DrawObjectBounds(*sceneRenderer, (size_t)sel, vpMin, vpSize,
                                   IM_COL32(90, 170, 255, 230));
        if (sel >= 0 && objectDrag.mesh < 0 && objectCarry.mesh < 0 &&
            !SceneStructureLocked() &&
            !CollabLockedByOther((size_t)sel)) {
          const ilmeee::GizmoResult g = ilmeee::TransformGizmo(
              *sceneRenderer, (size_t)sel, sceneRenderer->GetEditMode(), vpMin,
              vpSize, vpFree, transformGizmo);
          gizmoOwnsMouse |= g.usingMouse;
          if (g.centerPressed) {
            clickSelectMesh = -1;
            ilmeee::BeginObjectDrag(
                *sceneRenderer, (size_t)sel,
                sceneRenderer->GetMesh3DWorldPosition((size_t)sel), objectDrag);
          }
          if (g.editFinished)
            RecordEditorHistory();
        } else {
          transformGizmo.active = -1;
        }
        const bool flying = vpIn.rmbDown || vpIn.wDown || vpIn.aDown ||
                            vpIn.sDown || vpIn.dDown || vpIn.qDown ||
                            vpIn.eDown || (vpIn.hovered && vpIn.scroll != 0.0f);
        const ilmeee::GizmoResult o = ilmeee::OrientationGizmo(
            *sceneRenderer, sel, vpMin, vpSize,
            vpFree && transformGizmo.active < 0 && objectDrag.mesh < 0, flying, vpIn.deltaTime,
            orientationGizmo);
        gizmoOwnsMouse |= o.usingMouse;
        if (o.editFinished)
          RecordEditorHistory();
        // Realtime collab: other editors' cameras, cursors and selections.
        DrawCollabViewportOverlay(vpMin, vpSize, vpIn.hovered);
      }

      // Inspect Mode: raycast the cursor against the loaded meshes and
      // register the hit object as a trace region. The hover overlay
      // (rendered at the end of OnRender) will outline the viewport and
      // print "<mesh-name>\n<spawn-file>:<line>" on top.
      if (Debug::g_InspectModeActive && IsItemHovered()) {
        const ImVec2 imgMin = GetItemRectMin();
        const ImVec2 imgMax = GetItemRectMax();
        const ImVec2 mp = GetMousePos();
        const float lx = mp.x - imgMin.x;
        const float ly = mp.y - imgMin.y;
        int hitMesh = -1, hitSub = -1;
        if (sceneRenderer->PickMesh3DSurface(lx, ly, hitMesh, hitSub) &&
            hitMesh >= 0) {
          const std::string &srcFile =
              sceneRenderer->GetMesh3DDebugSrcFile((size_t)hitMesh);
          const int srcLine =
              sceneRenderer->GetMesh3DDebugSrcLine((size_t)hitMesh);
          const std::string &mname =
              sceneRenderer->GetMesh3DName((size_t)hitMesh);
          char label[256];
          std::snprintf(label, sizeof(label), "Scene object: %s",
                        mname.empty() ? "(unnamed)" : mname.c_str());
          if (!srcFile.empty() && srcLine > 0) {
            DEBUG_TRACE_RECT(label, imgMin, imgMax);
            // Patch the just-pushed region with the mesh's actual source.
            auto &regs = Debug::Inspect::GetTraceRegions();
            if (!regs.empty()) {
              regs.back().file = srcFile;
              regs.back().line = srcLine;
            }
          } else {
            // No recorded spawn site — still outline so users know we picked
            // something, and point them at the loader.
            DEBUG_TRACE_RECT(label, imgMin, imgMax);
          }
        }
      }

      // Drop target: drag a file from the Explorer onto the viewport. Models
      // (.obj/.pmx/.fbx) spawn at the drop point projected onto the ground;
      // images bind as the texture of the model surface under the cursor, or
      // become a Sprite anywhere else (always, in a 2D project).
      if (!SceneStructureLocked() && BeginDragDropTarget()) {
        if (const ImGuiPayload *pl = AcceptDragDropPayload("ASSET_PATH")) {
          std::string assetPath((const char *)pl->Data);
          const ImVec2 dmin = GetItemRectMin();
          const ImVec2 mp = GetMousePos();
          const float lx = mp.x - dmin.x, ly = mp.y - dmin.y;

          std::string ext =
              std::filesystem::path(assetPath).extension().string();
          std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
          const std::string fname =
              std::filesystem::path(assetPath).filename().string();

          const bool isModel = ilmeee::IsModelPath(assetPath);
          const bool isImage =
              (ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
               ext == ".bmp" || ext == ".tga" || ext == ".gif" ||
               ext == ".psd");
          const bool isVideo = ilmeee::IsVideoClipPath(assetPath);
          const bool isAudio = ilmeee::IsAudioClipPath(assetPath);
          const bool isPrefab = ilmeee::IsPrefabPath(assetPath);
          // Ground point under the drop (or a few units ahead of the camera).
          const auto dropPoint = [&]() {
            glm::vec3 world(0.0f);
            if (!sceneRenderer->ScreenToGround(lx, ly, world)) {
              const glm::vec3 f = sceneRenderer->GetCameraForward();
              world = sceneRenderer->camera3d.position + f * 6.0f;
              world.y = 0.0f;
            }
            return world;
          };

          if (isPrefab) {
            const glm::vec3 at = dropPoint();
            if (SpawnPrefabAsset(assetPath, -1, &at) >= 0)
              projectHandler.ShowNotification("Prefab added", fname,
                                              ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
          } else if (isModel) {
            bool ok = sceneRenderer->LoadModelFile(assetPath);
            if (ok && sceneRenderer->GetMesh3DCount() > 0) {
              size_t idx = sceneRenderer->GetMesh3DCount() - 1;
              glm::vec3 world(0.0f);
              if (sceneRenderer->ScreenToGround(lx, ly, world))
                sceneRenderer->SetMesh3DTransform(idx, world, glm::vec3(0.0f),
                                                  glm::vec3(1.0f));
              // Two copies of a file must not share a name: selection is by
              // name, so only the first could ever be selected.
              sceneRenderer->meshes3d[idx].displayName = UniqueMeshName(
                  sceneRenderer->GetMesh3DName(idx), (int)idx);
              SelectMesh(idx, -1);
              projectHandler.ShowNotification("Model added", fname,
                                              ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
              RecordEditorHistory();
            } else {
              projectHandler.ShowNotification("Load failed", fname,
                                              ImVec4(1.0f, 0.4f, 0.2f, 1.0f));
            }
          } else if (isImage) {
            int hm = -1, hs = -1;
            if (!sceneRenderer->IsContent2D() &&
                sceneRenderer->PickMesh3DSurface(lx, ly, hm, hs) && hm >= 0 &&
                !sceneRenderer->meshes3d[(size_t)hm].isSprite &&
                !sceneRenderer->IsMesh3DCamera((size_t)hm) &&
                !sceneRenderer->IsMesh3DLight((size_t)hm)) {
              const bool bound = sceneRenderer->BindMesh3DSubmeshTexture(
                  (size_t)hm, (uint32_t)hs, assetPath);
              if (bound) {
                std::snprintf(objectName, sizeof(objectName), "%s",
                              sceneRenderer->GetMesh3DName((size_t)hm).c_str());
                selectedUiElement = -1;
                selectedSurface = hs;
                projectHandler.ShowNotification(
                    "Texture bound", fname + " → surface " + std::to_string(hs),
                    ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
                RecordEditorHistory();
              } else {
                projectHandler.ShowNotification("Texture failed", fname,
                                                ImVec4(1.0f, 0.4f, 0.2f, 1.0f));
              }
            } else {
              const int created =
                  SpawnSceneObject(kSpawnSprite, -1, dropPoint());
              if (created >= 0 && sceneRenderer->BindMesh3DSubmeshTexture(
                                      (size_t)created, 0, assetPath)) {
                auto &mesh = sceneRenderer->meshes3d[(size_t)created];
                const std::string stem =
                    std::filesystem::path(assetPath).stem().string();
                if (!stem.empty())
                  mesh.displayName = UniqueMeshName(stem, created);
                if (!sceneRenderer->IsContent2D()) {
                  // 100 px = 1 unit makes photos house-sized next to models.
                  const float size = std::max(mesh.autoFit[0][0],
                                              mesh.autoFit[1][1]);
                  if (size > 3.0f)
                    mesh.userScale = glm::vec3(3.0f / size);
                  if (!sceneRenderer->camera3d.ortho) // stand on the ground
                    mesh.userPosition.y =
                        0.5f * mesh.autoFit[1][1] * mesh.userScale.y;
                }
                SelectMesh((size_t)created, 0);
                RecordEditorHistory();
                projectHandler.ShowNotification("Sprite added", fname,
                                                ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
              } else {
                projectHandler.ShowNotification("Sprite failed", fname,
                                                ImVec4(1.0f, 0.4f, 0.2f, 1.0f));
              }
            }
          } else if (isVideo) {
            // On a model surface: that surface becomes the screen. On empty
            // ground: a new Video Screen.
            const std::string clip =
                ProjectMediaPath(projectHandler.projectPath, assetPath);
            int hm = -1, hs = -1;
            const bool onSurface =
                sceneRenderer->PickMesh3DSurface(lx, ly, hm, hs) && hm >= 0 &&
                !sceneRenderer->IsMesh3DLight((size_t)hm) &&
                !sceneRenderer->IsMesh3DCamera((size_t)hm) &&
                !sceneRenderer->meshes3d[(size_t)hm].isAudioEmitter;
            int target = -1;
            if (onSurface) {
              target = hm;
              auto &video = sceneRenderer->meshes3d[(size_t)hm].video;
              const bool isScreen = sceneRenderer->GetMesh3DPath((size_t)hm) ==
                                    "<primitive:screen>";
              video.surface = isScreen ? -1 : hs;
            } else {
              target = SpawnSceneObject(6, -1, dropPoint());
            }
            if (target >= 0) {
              auto &video = sceneRenderer->meshes3d[(size_t)target].video;
              video.enabled = true;
              video.clip = clip;
              std::snprintf(objectName, sizeof(objectName), "%s",
                            sceneRenderer->GetMesh3DName((size_t)target).c_str());
              selectedUiElement = -1;
              RecordEditorHistory();
              projectHandler.ShowNotification(
                  "Video assigned",
                  fname + " → " + sceneRenderer->GetMesh3DName((size_t)target),
                  ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
            }
          } else if (isAudio) {
            const int idx = SpawnSceneObject(5, -1, dropPoint());
            if (idx >= 0) {
              sceneRenderer->meshes3d[(size_t)idx].audio.clip =
                  ProjectMediaPath(projectHandler.projectPath, assetPath);
              RecordEditorHistory();
              projectHandler.ShowNotification("Audio Source added", fname,
                                              ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
            }
          } else {
            projectHandler.ShowNotification("Unsupported",
                                            "Can't drop " + ext + " here",
                                            ImVec4(1.0f, 0.6f, 0.2f, 1.0f));
          }
        }
        EndDragDropTarget();
      }

      // Dynamic 2D grid overlay. Drawn via ImDrawList on top of the
      // viewport image so it instantly tracks pan/zoom without needing
      // its own Vulkan pipeline. World→screen mapping uses the same
      // ortho/center convention as the renderer (Y is inverted because
      // ImGui is Y-down while the displayed image is Y-up post UV
      // flip). Step adapts to zoom so lines stay 16–128 px apart.
      if (sceneIs2D && sceneRenderer->IsGridVisible()) {
        ImDrawList *dl = GetWindowDrawList();
        const ImVec2 imgMin = GetItemRectMin();
        const ImVec2 imgMax = GetItemRectMax();
        const ImVec2 imgSize = ImVec2(imgMax.x - imgMin.x, imgMax.y - imgMin.y);
        const ImVec2 center =
            ImVec2(imgMin.x + imgSize.x * 0.5f, imgMin.y + imgSize.y * 0.5f);
        const glm::vec2 cam = sceneRenderer->cameraPosition;
        const float zoom =
            sceneRenderer->cameraZoom > 0.0f ? sceneRenderer->cameraZoom : 1.0f;
        float step = sceneRenderer->GetGridSize();
        if (step <= 0.0f)
          step = 50.0f;
        float pxStep = step * zoom;
        // Keep lines in a comfortable density: rescale step by powers of 2.
        while (pxStep > 0.0f && pxStep < 16.0f) {
          step *= 2.0f;
          pxStep = step * zoom;
        }
        while (pxStep > 128.0f) {
          step *= 0.5f;
          pxStep = step * zoom;
        }

        const float worldL = cam.x - imgSize.x * 0.5f / zoom;
        const float worldR = cam.x + imgSize.x * 0.5f / zoom;
        const float worldB = cam.y - imgSize.y * 0.5f / zoom;
        const float worldT = cam.y + imgSize.y * 0.5f / zoom;

        const ImU32 minorCol = IM_COL32(90, 90, 100, 160);
        const ImU32 majorCol = IM_COL32(140, 140, 160, 200);
        const ImU32 axisXCol = IM_COL32(220, 70, 70, 230);  // red — X
        const ImU32 axisYCol = IM_COL32(70, 130, 230, 230); // blue — Y

        dl->PushClipRect(imgMin, imgMax, true);

        // Vertical lines (constant world X)
        const float startX = std::floor(worldL / step) * step;
        for (float wx = startX; wx <= worldR + step * 0.5f; wx += step) {
          const float sx = center.x + (wx - cam.x) * zoom;
          const bool major =
              std::fabs(std::fmod(wx, step * 5.0f)) < step * 0.5f;
          dl->AddLine(ImVec2(sx, imgMin.y), ImVec2(sx, imgMax.y),
                      major ? majorCol : minorCol, major ? 1.2f : 1.0f);
        }
        // Horizontal lines (constant world Y) — Y inverted for screen.
        const float startY = std::floor(worldB / step) * step;
        for (float wy = startY; wy <= worldT + step * 0.5f; wy += step) {
          const float sy = center.y - (wy - cam.y) * zoom;
          const bool major =
              std::fabs(std::fmod(wy, step * 5.0f)) < step * 0.5f;
          dl->AddLine(ImVec2(imgMin.x, sy), ImVec2(imgMax.x, sy),
                      major ? majorCol : minorCol, major ? 1.2f : 1.0f);
        }
        // Axes through world origin.
        const float ay0 = center.y - (0.0f - cam.y) * zoom;
        const float ax0 = center.x + (0.0f - cam.x) * zoom;
        dl->AddLine(ImVec2(imgMin.x, ay0), ImVec2(imgMax.x, ay0), axisXCol,
                    1.6f);
        dl->AddLine(ImVec2(ax0, imgMin.y), ImVec2(ax0, imgMax.y), axisYCol,
                    1.6f);

        dl->PopClipRect();
      }

      // LMB on an object selects it (Inspector + Hierarchy follow the name,
      // the surface is what the Inspector textures) and, with the Select or
      // Move tool, dragging carries it along: see ObjectDrag.
      {
        const ImVec2 vpMin = GetItemRectMin();
        const ImVec2 vpSize = GetItemRectSize();
        if (!gizmoOwnsMouse && IsItemClicked(ImGuiMouseButton_Left) &&
            sceneRenderer->HasMesh3D()) {
          const ImVec2 mp = GetMousePos();
          int hitMesh = -1, hitSurface = -1;
          glm::vec3 hitPoint(0.0f);
          if (sceneRenderer->PickMesh3DSurface(mp.x - vpMin.x, mp.y - vpMin.y,
                                               hitMesh, hitSurface,
                                               &hitPoint)) {
            const int sel = SelectedMeshIndex();
            int target = hitMesh;
            clickSelectMesh = -1;
            if (sel >= 0 && sel != hitMesh && selectedUiElement == -1 &&
                sceneRenderer->IsMesh3DInSubtree((size_t)hitMesh, (size_t)sel)) {
              target = sel; // part of the selected group: move the group
              clickSelectMesh = hitMesh;
              clickSelectSurface = hitSurface;
            } else {
              SelectMesh((size_t)hitMesh, hitSurface);
            }
            const auto mode = sceneRenderer->GetEditMode();
            if ((mode == SceneRenderer::EditMode::SELECT ||
                 mode == SceneRenderer::EditMode::MOVE) &&
                !SceneStructureLocked() && !CollabLockedByOther((size_t)target))
              ilmeee::BeginObjectDrag(*sceneRenderer, (size_t)target, hitPoint,
                                      objectDrag);
          }
        }
        if (objectDrag.mesh >= 0) {
          // Play started, or another editor got the object's lock first.
          if (SceneStructureLocked() ||
              ((size_t)objectDrag.mesh < sceneRenderer->GetMesh3DCount() &&
               CollabLockedByOther((size_t)objectDrag.mesh))) {
            objectDrag = {};
          } else if (ilmeee::UpdateObjectDrag(*sceneRenderer, vpMin, vpSize,
                                              objectDrag)
                         .editFinished) {
            RecordEditorHistory();
          }
          if (objectDrag.active)
            clickSelectMesh = -1;
        }
        if (clickSelectMesh >= 0 && !IsMouseDown(ImGuiMouseButton_Left)) {
          if ((size_t)clickSelectMesh < sceneRenderer->GetMesh3DCount())
            SelectMesh((size_t)clickSelectMesh, clickSelectSurface);
          clickSelectMesh = -1;
        }
      }

      // Right-click WITHOUT drag opens an "Add" menu and instances a
      // default object on the ground where the cursor was. RMB-drag is
      // camera mouselook, so the menu must not open when the button comes
      // up after a drag: BeginPopupContextItem cannot tell the two apart (it
      // opens on any release over the item), so open it by hand, only when
      // the press started here and the mouse barely moved while held.
      const ImVec2 imgMin = GetItemRectMin();
      static ImVec2 s_rmbAnchor(0.0f, 0.0f);
      static bool s_rmbPressedHere = false;
      if (IsItemHovered() && IsMouseClicked(ImGuiMouseButton_Right)) {
        ImVec2 m = GetMousePos();
        s_rmbAnchor = ImVec2(m.x - imgMin.x, m.y - imgMin.y);
        s_rmbPressedHere = true;
      }
      if (s_rmbPressedHere && IsMouseReleased(ImGuiMouseButton_Right)) {
        s_rmbPressedHere = false;
        const float t = GetIO().MouseDragThreshold;
        if (IsItemHovered() &&
            GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Right] < t * t)
          OpenPopup("SceneAddMenu");
      }
      PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 10.0f));
      PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(8.0f, 5.0f));
      PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 5.0f));
      if (BeginPopup("SceneAddMenu")) {
        const bool locked = SceneStructureLocked();
        if (BeginMenu("Add", !locked)) {
          const auto groundPoint = [&] {
            glm::vec3 world(0.0f);
            if (!sceneRenderer->ScreenToGround(s_rmbAnchor.x, s_rmbAnchor.y,
                                               world)) {
              // Ground not under cursor (looking up/at horizon): drop it
              // on the ground a few units ahead of the camera.
              glm::vec3 f = sceneRenderer->GetCameraForward();
              glm::vec3 cp = sceneRenderer->camera3d.position;
              glm::vec2 fh = glm::vec2(f.x, f.z);
              if (glm::length(fh) > 1e-4f)
                fh = glm::normalize(fh);
              world = glm::vec3(cp.x + fh.x * 6.0f, 0.0f, cp.z + fh.y * 6.0f);
            }
            if (sceneRenderer->IsSnapToGrid()) {
              world = glm::round(world); // 0 across the work plane
            }
            return world;
          };
          for (int row = 0; row < kSpawnObjectCount; ++row) {
            const int k = SpawnKindAt(row, sceneRenderer->IsContent2D());
            if (MenuItem(SpawnLabel(k).c_str()))
              SpawnSceneObject(k, -1, groundPoint());
          }
          Separator();
          if (MenuItem(LC_PERSON_STANDING " 3D Character...")) {
            const glm::vec3 world = groundPoint();
            CharacterCreator().OpenForCreate(-1, &world);
          }
          ImGui::EndMenu();
        }
        int sel = SelectedMeshIndex();
        if (sel >= 0) {
          Separator();
          bool lastCam = DeletingRemovesLastCamera((size_t)sel);
          std::string del = LC_TRASH_2 " Delete '" + std::string(objectName) + "'";
          if (MenuItem(del.c_str(), "Del", false, !locked && !lastCam))
            DeleteSceneObject((size_t)sel);
        }
        EndPopup();
      }
      PopStyleVar(3);

      // Delete key while the viewport has focus removes the selection.
      if (IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
          !GetIO().WantTextInput && IsKeyPressed(ImGuiKey_Delete, false)) {
        int sel = SelectedMeshIndex();
        if (sel >= 0)
          DeleteSceneObject((size_t)sel);
      }
      }
    }

    // Render toolbar di atas viewport
    if (!gameCameraView)
      RenderSceneToolbarView(windowPos, windowSize);
    else {
      SetCursorPos(ImVec2(12, 12));
      TextDisabled(gamePlaying ? "Play Mode  |  Stop to edit" :
                                 "UI Edit Mode  |  Drag elements, edit in Inspector");
    }

    // Sleek semi-transparent bottom viewport status bar
    SetCursorPos(ImVec2(0, windowSize.y - 24));
    PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.08f, 0.09f, 0.11f, 0.72f));
    BeginChild("StatusBar", ImVec2(windowSize.x, 24), false);
    SetCursorPosY(3.0f);
    {
      static const char *kViews[] = {"2D Front (XY)", "2D Top (XZ)",
                                     "2D Side (ZY)"};
      const auto &cam = sceneRenderer->camera3d;
      TextColored(ImVec4(0.76f, 0.80f, 0.86f, 1.0f),
                  "  %s  |  %.1f FPS  |  Objects: %zu  |  %s",
                  cam.ortho ? kViews[(int)cam.plane] : "3D", GetIO().Framerate,
                  sceneRenderer->GetMesh3DCount(),
                  objectDrag.active
                      ? (cam.ortho || sceneRenderer->IsContent2D()
                             ? "Shift: one axis   Ctrl: snap on/off   Esc: cancel"
                             : "Shift: up / down   Ctrl: snap on/off   Esc: cancel")
                      : "Drag an object to move it");
    }
    EndChild();
    PopStyleColor();
  }
  End();

  // Pop semua style yang di-push
  PopStyleVar(1);
  }

  // The Game tab is the player-camera view; Scene remains the editor view.
  if (sceneRenderer) {
    LoadGameUiForProject();
    if (sceneDockId != 0)
      SetNextWindowDockID(sceneDockId, ImGuiCond_FirstUseEver);
    if (focusGameTab) {
      SetNextWindowFocus();
      focusGameTab = false;
    }
    if (Begin(ICON_UI_GAME " Game###Game", nullptr,
              ImGuiWindowFlags_NoScrollbar)) {
      const bool inputFocused = IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)
                                && !GetIO().WantTextInput;
      if (builder.IsPlaying() && (inputFocused || appliedGameCursor == 2)) {
        gameMovementInput = ilmeee::ReadKeyboardMouseInput();
        if (appliedGameCursor == 2) { // locked: every move looks around
          gameMovementInput.lookDelta = {gameLockDX, gameLockDY};
          gameLockDX = gameLockDY = 0.0f;
        }
      }
      // On-screen sticks mirror WASD/arrows; a held stick overrides below.
      ilmeee::EchoKeyboardOnJoysticks(*sceneRenderer, gameMovementInput);
      if (!sceneRenderer->HasPlayerCamera()) {
        TextDisabled("Add a Camera game object to preview the game.");
      } else {
        sceneRenderer->RenderPlayerCameraPreview();
        VkDescriptorSet d = sceneRenderer->GetPlayerCameraPreviewDescriptor();
        if (d != VK_NULL_HANDLE) {
          ImVec2 avail = GetContentRegionAvail();
          float aspect = (float)sceneRenderer->GetPreviewWidth() /
                         (float)sceneRenderer->GetPreviewHeight();
          float w = avail.x;
          float h = w / aspect;
          if (h > avail.y && avail.y > 0.0f) {
            h = avail.y;
            w = h * aspect;
          }
          // Flip V like the main viewport (framebuffer is top-left origin).
          Image((ImTextureID)d, ImVec2(w, h), ImVec2(0, 1), ImVec2(1, 0));
          gameViewHovered = IsItemHovered();
          const ImVec2 imagePos = GetItemRectMin();
          const std::filesystem::path projectRoot(projectHandler.projectPath);
          const auto texture = [&](const std::string &asset) -> ImTextureID {
            if (asset.empty()) return ImTextureID{};
            const auto path = projectRoot.empty() ? std::filesystem::path(asset)
                : projectRoot / asset;
            return (ImTextureID)sceneRenderer->GetUiTextureDescriptor(path.string());
          };
          const bool gamePaused = builder.IsPaused();
          const std::string action = hasGameUiCanvas && !cinematicPlayer.HidesUi()
              ? ilmeee::DrawGameUI(gameUi, imagePos, ImVec2(w, h), texture,
                                   !builder.IsStopped(), gamePaused,
                                   &gameMovementInput.axes, nullptr,
                                   &gameMovementInput.uiPressed)
              : std::string();
          RunGameUiAction(action);
          DrawGameOverlay(imagePos, ImVec2(w, h));
          if (builder.IsPaused())
            GetWindowDrawList()->AddText(
                ImVec2(imagePos.x + w * 0.5f - 35, imagePos.y + h * 0.5f),
                IM_COL32(255, 255, 255, 255), "PAUSED");
        }
      }
    }
    End();
  }
}

void MainWindow::LoadGameUiForProject() {
  const std::string scene =
      projectHandler.projectPath + '\n' + projectHandler.currentScenePath;
  if (gameUiScene == scene)
    return;
  gameUiScene = scene;
  gameUi = ilmeee::DefaultGameUI();
  hasGameUiCanvas = false;
  selectedUiElement = -1;
  if (!projectHandler.projectPath.empty()) {
    const auto root = std::filesystem::path(projectHandler.projectPath);
    const auto mainPath = root / "scenes/main.ilmeeescene";
    const auto scenePath = projectHandler.currentScenePath.empty()
                               ? mainPath
                               : std::filesystem::path(projectHandler.currentScenePath);
    ilmeee::IlmeeeScene scene;
    if (ilmeee::LoadScene(scenePath.string(), scene) &&
        ilmeee::GameUIFromScene(scene, gameUi)) {
      hasGameUiCanvas = true;
      return;
    }
    // Import the earlier standalone Game UI asset when the main scene has no
    // Canvas (that format only knew one scene).
    if (scenePath != mainPath)
      return;
    const auto path = root / "assets/ui/main.json";
    std::error_code ec;
    if (std::filesystem::exists(path, ec)) {
      std::string error;
      if (!ilmeee::LoadGameUI(path.string(), gameUi, &error))
        ::Log("Game UI: " + error, Debug::LogLevel::WARNING);
      else
        hasGameUiCanvas = true;
    }
  }
}

void MainWindow::RenderGameUiEditor() {
  if (selectedUiElement == -2) {
    Text("Canvas");
    TextDisabled("Screen-space root for the game UI");
    DragFloat2("Reference size", &gameUi.referenceWidth, 1.0f, 1.0f, 8192.0f);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    TextWrapped("Design in reference pixels. Elements scale uniformly; anchors "
                "attach to the viewport edges. Use Stretch for panels that "
                "should grow on wider or taller screens.");
  }
  if (selectedUiElement >= 0 &&
      selectedUiElement < (int)gameUi.elements.size()) {
    auto &e = gameUi.elements[selectedUiElement];
    char buffer[512];
    auto editString = [&](const char *label, std::string &value) {
      std::snprintf(buffer, sizeof(buffer), "%s", value.c_str());
      if (InputText(label, buffer, sizeof(buffer))) value = buffer;
      if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    };
    const std::string oldId = e.id;
    editString("Name", e.id);
    // Movable objects link joysticks by name; keep those links on rename.
    if (e.id != oldId && sceneRenderer) {
      for (auto &mesh : sceneRenderer->meshes3d) {
        if (mesh.movementRig.moveJoystick == oldId)
          mesh.movementRig.moveJoystick = e.id;
        if (mesh.movementRig.lookJoystick == oldId)
          mesh.movementRig.lookJoystick = e.id;
      }
    }
    int kind = (int)e.kind;
    if (Combo("Type", &kind, "Text\0Image\0Button\0Joystick\0")) {
      e.kind = (ilmeee::UiKind)kind;
      RecordEditorHistory();
    }
    int anchor = (int)e.anchor;
    if (Combo("Anchor", &anchor,
              "Top Left\0Top Right\0Bottom Left\0Bottom Right\0Center\0"
              "Top Center\0Bottom Center\0Center Left\0Center Right\0"
              "Stretch Top\0Stretch Bottom\0Stretch Center\0Stretch Full\0")) {
      ilmeee::SetUiElementAnchor(gameUi, e, (ilmeee::UiAnchor)anchor);
      RecordEditorHistory();
    }
    if (IsItemHovered())
      SetTooltip("Keeps the reference position when changed. Stretch adds the "
                 "screen's extra space to Width (and Height for Stretch Full).");
    if (e.anchor >= ilmeee::UiAnchor::StretchTop)
      TextWrapped("Width/Height are the size at the Canvas reference resolution. "
                  "Extra screen space is added automatically.");
    if (Checkbox("Visible", &e.visible)) RecordEditorHistory();
    if (IsItemHovered())
      SetTooltip("Hidden elements are skipped in Play; scripts and dialogs "
                 "can show them");
    DragFloat("X", &e.x, 1.0f);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    DragFloat("Y", &e.y, 1.0f);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    DragFloat("Width", &e.width, 1.0f, 1.0f, 8192.0f);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    DragFloat("Height", &e.height, 1.0f, 1.0f, 8192.0f);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    if (e.kind == ilmeee::UiKind::Joystick) {
      TextDisabled("Analog stick: link it from a movable object's");
      TextDisabled("Movement Script > Move/Look Joystick");
    } else if (e.kind != ilmeee::UiKind::Image) {
      editString("Text", e.text);
      DragFloat("Font size", &e.fontSize, 1.0f, 1.0f, 200.0f);
      if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    }
    if (e.kind == ilmeee::UiKind::Image || e.kind == ilmeee::UiKind::Button) {
      editString(e.kind == ilmeee::UiKind::Button ? "Sprite" : "Image path",
                 e.imagePath);
      if (!SceneStructureLocked() && BeginDragDropTarget()) {
        if (const ImGuiPayload *payload = AcceptDragDropPayload("ASSET_PATH"))
          BindUiImageAsset(selectedUiElement, (const char *)payload->Data);
        EndDragDropTarget();
      }
      TextDisabled("Path relative to project, e.g. assets/logo.png");
      TextDisabled("Drop an image here or onto the Scene canvas");
      if (e.kind == ilmeee::UiKind::Button) {
        TextDisabled("Empty: plain Background colour. Held: darker.");
        if (!e.imagePath.empty() && SmallButton(LC_ERASER " Clear sprite"))
          e.imagePath.clear();
      }
    }
    if (e.kind == ilmeee::UiKind::Button) {
      editString("Action", e.action);
      // Built-in actions; anything else is just logged (and scripts can read
      // clicks with UiGameObject::WasClicked).
      if (BeginCombo("##actionPreset", "Built-in actions",
                     ImGuiComboFlags_NoPreview)) {
        if (Selectable("Interact  (talk to the nearest Dialog / E key)"))
          e.action = "Interact";
        if (Selectable("TogglePause  (pause / resume the game)"))
          e.action = "TogglePause";
        if (Selectable("QuitGame  (leave the game)"))
          e.action = "QuitGame";
        if (Selectable("ReloadScene  (start this scene over)"))
          e.action = "ReloadScene";
        SeparatorText("Open a scene");
        for (const auto &path : ilmeee::ListScenes(projectHandler.projectPath)) {
          const std::string preset = "LoadScene:" + ilmeee::SceneName(path);
          if (Selectable(preset.c_str(), e.action == preset))
            e.action = preset;
        }
        const auto cinematics = ilmeee::ListProjectFiles(
            projectHandler.projectPath, ilmeee::kCinematicFolder,
            ilmeee::kCinematicExtension);
        if (!cinematics.empty())
          SeparatorText("Play a cinematic");
        for (const auto &path : cinematics) {
          const std::string preset =
              "PlayCinematic:" +
              ilmeee::ProjectFileName(path, ilmeee::kCinematicFolder,
                                      ilmeee::kCinematicExtension);
          if (Selectable(preset.c_str(), e.action == preset))
            e.action = preset;
        }
        EndCombo();
      }
      SameLine();
      TextDisabled("Built-in actions");
    }
    ColorEdit4("Color", &e.color.x);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    ColorEdit4("Background", &e.background.x);
    if (IsItemDeactivatedAfterEdit()) RecordEditorHistory();
    Separator();
    RenderNativeScriptBindings(e.scripts);
    if (Button(LC_PLUS " Add Component", ImVec2(-1, 0))) OpenPopup("UiAddScript");
    if (BeginPopup("UiAddScript")) {
      RenderNativeScriptChoices(e.scripts);
      if (Selectable(LC_FILE_COG " Compile Project Scripts", false,
                     nativeScripts.IsCompiling() ? ImGuiSelectableFlags_Disabled : ImGuiSelectableFlags_None))
        nativeScripts.CompileAll();
      if (Selectable(LC_FILE_CODE " Create C++ Script...")) projectHandler.RequestCreateScript();
      if (nativeScripts.Sources().empty()) TextDisabled("Create a C++ script in Explorer first");
      EndPopup();
    }
    if (Button(LC_TRASH_2 " Delete element") && !SceneStructureLocked()) {
      gameUi.elements.erase(gameUi.elements.begin() + selectedUiElement);
      selectedUiElement = -2;
      RecordEditorHistory();
    }
  }
  Separator();
  TextDisabled("Preview in Game. Save with Ctrl+S.");
  if (Button(LC_SAVE " Save Scene")) Save3DScene();
}

void MainWindow::RenderViewportToolbar() {
  // Style untuk toolbar
  float toolbarHeight = 28.0f;

  // Mode dropdown
  Text("Mode:");
  SameLine();
  const char *modes[] = {"Select", "Move", "Rotate", "Scale"};
  static int currentMode = 0;
  SetNextItemWidth(100);
  if (Combo("##viewportMode", &currentMode, modes, IM_ARRAYSIZE(modes))) {
    // Handle mode change
    sceneRenderer->SetEditMode((SceneRenderer::EditMode)currentMode);
  }

  // Tombol grid
  SameLine(0, 15);
  static bool showGrid = true;
  if (Checkbox("Show Grid", &showGrid)) {
    sceneRenderer->SetGridVisible(showGrid);
  }

  // Grid size slider
  SameLine(0, 15);
  Text("Grid Size:");
  SameLine();
  static float gridSize = 32.0f;
  SetNextItemWidth(80);
  if (SliderFloat("##gridSize", &gridSize, 8.0f, 64.0f, "%.0f")) {
    sceneRenderer->SetGridSize(gridSize);
  }

  // Snap to grid
  SameLine(0, 15);
  static bool snapToGrid = true;
  if (Checkbox("Snap to Grid", &snapToGrid)) {
    sceneRenderer->SetSnapToGrid(snapToGrid);
  }

  // Camera controls
  SameLine(0, 20);
  if (Button(LC_ROTATE_CCW " Reset Camera")) {
    sceneRenderer->ResetCamera();
  }

  SameLine();
  Text("Zoom:");
  SameLine();
  static float zoom = 1.0f;
  SetNextItemWidth(80);
  if (SliderFloat("##zoom", &zoom, 0.1f, 5.0f, "%.1fx")) {
    sceneRenderer->SetCameraZoom(zoom);
  }

  Separator();
}

void MainWindow::HandleViewportInteraction(ImVec2 viewportPos,
                                           ImVec2 viewportSize) {
  // Cek apakah mouse berada di dalam viewport
  ImVec2 mousePos = GetMousePos();
  bool isHovered = IsItemHovered();

  // Jika viewport dihover, tampilkan overlay informasi di pojok kanan bawah
  if (isHovered) {
    // Text("Now Hovered View Port");
    // SameLine();
    // Hitung posisi mouse relatif terhadap viewport (dalam piksel viewport)
    float viewportX = mousePos.x - viewportPos.x;
    float viewportY = mousePos.y - viewportPos.y;

    // Konversi koordinat viewport ke koordinat world (dengan memperhitungkan
    // zoom/pan)
    glm::vec2 worldPos =
        sceneRenderer->ViewportToWorldPosition(viewportX, viewportY);

    // Tampilkan informasi koordinat di pojok kanan bawah viewport
    char coordText[64];
    snprintf(coordText, sizeof(coordText), "X: %.1f, Y: %.1f", worldPos.x,
             worldPos.y);

    ImVec2 textSize = CalcTextSize(coordText);
    ImVec2 textPos = ImVec2(viewportPos.x + viewportSize.x - textSize.x - 10,
                            viewportPos.y + viewportSize.y - textSize.y - 5);

    GetWindowDrawList()->AddText(textPos, IM_COL32(0, 0, 0, 220), coordText);

    // Handling click untuk seleksi objek
    if (IsMouseClicked(ImGuiMouseButton_Left)) {
      // Text("Select Object");
      // SameLine();
      cout << "Click" << endl;
      // projectHandler.sceneRenderer->HandleClick(worldPos.x, worldPos.y);
    }

    // Handling drag untuk move objek atau pan kamera
    if (IsMouseDragging(ImGuiMouseButton_Left)) {
      // Text("Drag Object");
      // SameLine();
      cout << "Dragging" << endl;
      ImVec2 delta = GetMouseDragDelta(ImGuiMouseButton_Left);
      sceneRenderer->HandleDrag(delta.x, delta.y);
      ResetMouseDragDelta(ImGuiMouseButton_Left);
    }

    // Handling zoom dengan mouse wheel
    float wheel = GetIO().MouseWheel;
    if (wheel != 0) {
      cout << "Handle Zoom" << endl;
      sceneRenderer->HandleZoom(wheel);
    }

    // Handling key input untuk precision movement
    ImGuiIO &io = GetIO();
    if (sceneRenderer->HasSelectedObject()) {
      // cout << "Receive Input" << endl;
      float moveAmount = io.KeyShift ? 10.0f : 1.0f;

      if (IsKeyPressed(ImGuiKey_LeftArrow)) {
        cout << "Left Arrow" << endl;
        sceneRenderer->MoveSelected(-moveAmount, 0);
      }
      if (IsKeyPressed(ImGuiKey_RightArrow)) {
        cout << "Right Arrow" << endl;
        sceneRenderer->MoveSelected(moveAmount, 0);
      }
      if (IsKeyPressed(ImGuiKey_UpArrow)) {
        cout << "Up Arrow" << endl;
        sceneRenderer->MoveSelected(0, -moveAmount);
      }
      if (IsKeyPressed(ImGuiKey_DownArrow)) {
        cout << "Down Arrow" << endl;
        sceneRenderer->MoveSelected(0, moveAmount);
      }

      // Delete key untuk menghapus objek
      if (IsKeyPressed(ImGuiKey_Delete)) {
        sceneRenderer->DeleteSelected();
      }
    }
  }
}

void MainWindow::RenderConsoleWindow() {
  if (!showConsole)
    return;
  Begin(ICON_UI_CONSOLE " Console###Console", &showConsole,
        ImGuiWindowFlags_NoCollapse);
  DEBUG_TRACE_PANEL("Console panel (output/build tabs)");
  ImVec2 pos = GetWindowPos();
  ImVec2 size = GetWindowSize();
  HandleBackground(pos, size);

  BeginTabBar("ConsoleTabs");

  const ImGuiTabItemFlags outputTabFlags =
      focusOutputTab ? ImGuiTabItemFlags_SetSelected : 0;
  focusOutputTab = false;
  if (BeginTabItem(ICON_UI_CONSOLE " Output###Output", nullptr,
                   outputTabFlags)) {
    std::vector<std::string> logLines;
    {
      std::lock_guard<std::mutex> lock(messagesMutex);
      logLines = messages;
    }

    int infoCount = 0, warnCount = 0, errCount = 0;
    auto classifyLine = [](const std::string &l) -> int {
      if (l.find("[ERROR]") != string::npos || l.find("[CRASH]") != string::npos ||
          l.find("error:") != string::npos || l.find("Invalid ") != string::npos)
        return 3;
      if (l.find("[WARNING]") != string::npos || l.find("warning:") != string::npos)
        return 2;
      return 1;
    };
    for (const auto &l : logLines) {
      int cls = classifyLine(l);
      if (cls == 3)
        ++errCount;
      else if (cls == 2)
        ++warnCount;
      else
        ++infoCount;
    }

    static int currentFilter = 0; // 0 All, 1 Info, 2 Warn, 3 Error
    static char consoleSearch[128] = "";

    PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6, 4));
    if (Button(ICON_UI_TRASH " Clear")) {
      ClearMessages();
    }

    // Unity-style clickable severity badge counters
    auto drawSeverityPill = [&](int filterVal, const char *iconGlyph, int cnt,
                                const ImVec4 &activeCol, const char *tip) {
      bool active = (currentFilter == filterVal);
      if (active)
        PushStyleColor(ImGuiCol_Button, activeCol);
      char buf[48];
      std::snprintf(buf, sizeof(buf), "%s %d##sev%d", iconGlyph, cnt, filterVal);
      ilmeee::ui::FlowNext(ilmeee::ui::ButtonWidth(buf));
      if (Button(buf)) {
        currentFilter = active ? 0 : filterVal;
      }
      if (active)
        PopStyleColor();
      if (IsItemHovered())
        SetTooltip("%s (click to toggle filter)", tip);
    };

    drawSeverityPill(1, ICON_UI_INFO, infoCount,
                     ImVec4(0.18f, 0.36f, 0.62f, 0.90f), "Info messages");
    drawSeverityPill(2, ICON_UI_WARN, warnCount,
                     ImVec4(0.55f, 0.38f, 0.10f, 0.92f), "Warnings");
    drawSeverityPill(3, ICON_UI_ERROR, errCount,
                     ImVec4(0.58f, 0.16f, 0.18f, 0.92f), "Errors");

    // Fills the rest of the row, or its own row when little is left.
    ilmeee::ui::FlowNext(160);
    SetNextItemWidth(-1);
    InputTextWithHint("##consoleSearch", ICON_UI_SEARCH " Search console...",
                      consoleSearch, IM_ARRAYSIZE(consoleSearch));

    PopStyleVar();

    BeginChild("ConsoleOutput",
               ImVec2(0, std::max(GetContentRegionAvail().y - 4.0f,
                                  GetTextLineHeightWithSpacing() * 4)),
               true);
    PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 2));
    PushTextWrapPos(0.0f);

    std::string queryLower = consoleSearch;
    std::transform(queryLower.begin(), queryLower.end(), queryLower.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });

    int number = 1;
    const bool wasAtBottom = GetScrollY() >= GetScrollMaxY() - 4.0f;
    for (const auto &line : logLines) {
      int cls = classifyLine(line);
      if (currentFilter != 0 && cls != currentFilter)
        continue;

      if (!queryLower.empty()) {
        std::string lineLower = line;
        std::transform(lineLower.begin(), lineLower.end(), lineLower.begin(),
                       [](unsigned char c) { return (char)std::tolower(c); });
        if (lineLower.find(queryLower) == string::npos)
          continue;
      }

      ImVec4 col = ImVec4(0.84f, 0.87f, 0.91f, 1.0f);
      if (cls == 3)
        col = ImVec4(0.98f, 0.42f, 0.42f, 1.0f);
      else if (cls == 2)
        col = ImVec4(0.98f, 0.78f, 0.32f, 1.0f);
      else if (line.find("compiled") != string::npos ||
               line.find("[SUCCESS]") != string::npos)
        col = ImVec4(0.45f, 0.88f, 0.60f, 1.0f);

      TextColored(col, "[%d] %s", number++, line.c_str());
    }
    PopTextWrapPos();

    if (wasAtBottom)
      SetScrollHereY(1.0f);

    PopStyleVar();
    EndChild();

    EndTabItem();
  }

  const ImGuiTabItemFlags buildTabFlags =
      focusBuildTab ? ImGuiTabItemFlags_SetSelected : 0;
  focusBuildTab = false;
  if (BeginTabItem(ICON_UI_BUILD " Build###Build", nullptr, buildTabFlags)) {
    RenderBuildTab();
    EndTabItem();
  }

  EndTabBar();

  End();
}

void MainWindow::RenderMenuBar() {
  if (BeginMainMenuBar()) {
    DEBUG_TRACE_PANEL("Main menu bar");
    if (BeginMenu("File")) {
      if (MenuItem(LC_FILE_PLUS " New Scene...", "Ctrl+N", false,
                   !projectHandler.projectPath.empty() && !SceneStructureLocked()))
        newSceneDialog = true;
      if (BeginMenu(LC_LAYERS " Open Scene", !projectHandler.projectPath.empty())) {
        RenderSceneMenuItems();
        ImGui::EndMenu();
      }
      if (MenuItem(LC_FOLDER_OPEN " Open Project...", "Ctrl+O")) {
        projectHandler.isOpenedProject = true;
        projectHandler.OpenFolder();
      }
      if (MenuItem(LC_FOLDER_INPUT " Load Scene in Engine Process...", nullptr, false,
                   ipcBus && ipcBus->PeerByRole(ilmeee::net::proto::kRoleEngine) !=
                                 ilmeee::net::kInvalidConnection))
        RequestEngineSceneLoad();
      Separator();
      if (MenuItem(ICON_UI_SAVE " Save", "Ctrl+S")) {
        Save3DScene();
      }
      if (MenuItem(LC_SAVE_ALL " Save As...", "Ctrl+Shift+S")) {
        SaveAs3DScene();
      }
      Separator();
      if (MenuItem(LC_LOG_OUT " Exit", "Alt+F4"))
        isRunning = false;
      ImGui::EndMenu();
    }

    if (BeginMenu("Edit")) {
      if (MenuItem(LC_UNDO_2 " Undo", "Ctrl+Z")) {
        UndoEditor();
      }
      if (MenuItem(LC_REDO_2 " Redo", "Ctrl+Y")) {
        RedoEditor();
      }
      Separator();
      if (MenuItem(LC_SCISSORS " Cut", "Ctrl+X")) {
      }
      if (MenuItem(LC_COPY " Copy", "Ctrl+C")) {
      }
      if (MenuItem(LC_CLIPBOARD_PASTE " Paste", "Ctrl+V")) {
      }
      Separator();
      if (MenuItem(LC_CODE_XML " Code Editor..."))
        projectHandler.RequestCodeEditorSettings();
      ImGui::EndMenu();
    }

    if (BeginMenu("View")) {
      if (MenuItem(LC_SUN_MOON " Toggle Dark/Light Theme", "Ctrl+T")) {
        darkTheme = !darkTheme;
        setTheme(darkTheme);
      }
      if (MenuItem(LC_MAXIMIZE " Toggle Fullscreen", "F")) {
        fullscreen = !fullscreen;
        SDL_SetWindowFullscreen(window, fullscreen);
      }
      if (MenuItem(LC_FOCUS " Scene Focus (fly camera)", "Ctrl+Shift+F", sceneFocusMode,
                   builder.IsStopped()))
        SetSceneFocusMode(!sceneFocusMode);
      ImGui::EndMenu();
    }

    RenderBuildMenu();
    if (BeginMenu("Tools")) {
      if (MenuItem(LC_FILE_COG " Compile Project Scripts", nullptr, false,
                   !SceneStructureLocked() && !nativeScripts.IsCompiling()))
        nativeScripts.CompileAll();
      Separator();
      if (MenuItem(LC_APP_WINDOW " Secondary Window", nullptr, &showSecondary)) {
      }
      ImGui::EndMenu();
    }

    if (BeginMenu("Help")) {
      if (MenuItem(LC_BOOK_OPEN " Documentation")) {
      }
      if (MenuItem(LC_BUG " Report a Bug...")) {
        std::string error;
        if (!ilmeee::crash::OpenInBrowser(
                ilmeee::crash::BugIssueUrl("GameEngineSDL"), error))
          projectHandler.ShowNotification("Report a Bug", error,
                                          ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
      }
      if (IsItemHovered())
        SetTooltip("Opens a new GitHub issue in your browser");
      Separator();
      if (MenuItem(LC_INFO " About")) {
      }
      ImGui::EndMenu();
    }

    if (BeginMenu("Background")) {
      Checkbox("Use Background", &isBackgroundActived);
      if (Combo(" ", &currentBgInt, backgroundOptions, Background_Count)) {
        currentBg = static_cast<CurrentBackground>(currentBgInt);
        cout << currentBg << endl;
        isBackgroundChanged = true;
        isBackgroundActived = true;
      }

      SliderFloat("Opacity", &volume, 0.1f, 1.0f);
      ImGui::EndMenu();
    }

    if (BeginMenu("Windows")) {
      MenuItem(ICON_UI_HIERARCHY " Hierarchy", nullptr, &showHierarchy);
      MenuItem(ICON_UI_SCENE " Scene", "Ctrl+1", &showScene);
      MenuItem(ICON_UI_INSPECTOR " Inspector", nullptr, &showInspector);
      MenuItem(ICON_UI_EXPLORER " Explorer", nullptr, &showExplorer);
      MenuItem(ICON_UI_CONSOLE " Console", "Ctrl+2", &showConsole);
      MenuItem(ICON_UI_ANIMATION " Animation", nullptr, &showAnimation);
      MenuItem(LC_SMILE " Character", nullptr, &showCharacter);
      MenuItem(LC_VIDEO " Cinematic", nullptr, &showCinematic);
      MenuItem(ICON_UI_LIGHTING " Lighting", nullptr, &showLighting);
      MenuItem(LC_VOLUME_2 " Audio Mixer", nullptr, &showAudioMixer);
      MenuItem(ICON_UI_DEVICE " Device Monitor", nullptr, &showDeviceMonitor);
      MenuItem(LC_EYE " VR Preview", nullptr, &showXrPanel);
      MenuItem(LC_USERS " Realtime Collab", nullptr, &showCollab);
      MenuItem(LC_MESSAGES_SQUARE " Collab Chat & Voice", nullptr, &showCollabChat);
      MenuItem(LC_BOT " AI Agent (ACP)", nullptr, &showAcpAgent);
      {
        const bool open = characterCreator && characterCreator->IsOpen();
        if (MenuItem(LC_PERSON_STANDING " 3D Character Creator", nullptr, open)) {
          if (open)
            characterCreator->Close();
          else
            CharacterCreator().OpenForCreate();
        }
      }
      {
        const bool open = environmentCreator && environmentCreator->IsOpen();
        if (MenuItem(LC_LAYERS " Environment Generator", nullptr, open)) {
          if (open)
            environmentCreator->Close();
          else
            EnvironmentCreator().OpenForCreate();
        }
      }
      panelManager.RenderWindowMenuItems();
      Separator();
      if (MenuItem(LC_LAYOUT_TEMPLATE " Reset Default Layout")) {
        Ilmeee::EditorDockSpace::ResetLayout();
      }
      ImGui::EndMenu();
    }

    RenderLightingMenu();

    // Right-side live status telemetry in menu bar
    if (deviceMonitor.Live(GetTime())) {
      SetCursorPosX(GetWindowWidth() - 360);
      const double fps = deviceMonitor.Samples().back().fps;
      TextColored(fps >= 55   ? ImVec4(0.3f, 0.9f, 0.4f, 1.0f)
                  : fps >= 30 ? ImVec4(0.95f, 0.8f, 0.3f, 1.0f)
                              : ImVec4(1.0f, 0.4f, 0.3f, 1.0f),
                  ICON_UI_DEVICE " %s: %.1f FPS",
                  deviceMonitor.Target().c_str(), fps);
      if (IsItemClicked())
        showDeviceMonitor = true;
      if (IsItemHovered())
        SetTooltip("Running game telemetry (click to open Device Monitor)");
    }
    SetCursorPosX(GetWindowWidth() - 125);
    TextDisabled("FPS: %.1f", GetIO().Framerate);

    EndMainMenuBar();
  }
}

void MainWindow::HandleBackground(const ImVec2 &windowPos,
                                  const ImVec2 &windowSize) {
  if (!isBackgroundActived || backgroundTexture.TextureID == 0)
    return;

  if (isBackgroundChanged) {
    HandleUpdateBackground(currentBg);
    isBackgroundChanged = false;
  }

  ImDrawList *drawList = GetWindowDrawList();

  float imageAspect = (float)backgroundTexture.Width / backgroundTexture.Height;
  float windowAspect = windowSize.x / windowSize.y;

  float imageWidth, imageHeight;
  if (windowAspect > imageAspect) {
    imageHeight = windowSize.y;
    imageWidth = imageHeight * imageAspect;
  } else {
    imageWidth = windowSize.x;
    imageHeight = imageWidth / imageAspect;
  }

  float imageX = windowPos.x + (windowSize.x - imageWidth) * 0.5f;
  float imageY = windowPos.y + (windowSize.y - imageHeight) * 0.5f;

  float r = assets.r;
  float g = assets.g;
  float b = assets.b;
  ImU32 fillColor = ColorConvertFloat4ToU32(ImVec4(r, g, b, volume));
  drawList->AddRectFilled(
      windowPos, ImVec2(windowPos.x + windowSize.x, windowPos.y + windowSize.y),
      fillColor);

  drawList->AddImage((ImTextureID)(intptr_t)backgroundTexture.TextureID,
                     ImVec2(imageX, imageY),
                     ImVec2(imageX + imageWidth, imageY + imageHeight),
                     ImVec2(0, 0), ImVec2(1, 1),
                     ColorConvertFloat4ToU32(ImVec4(1, 1, 1, volume)));
}

void MainWindow::HandleSearch() {
  static char searchBuffer[128] = "";
  static vector<HandlerProject::AssetFile> searchResults;

  // Keep searchBuffer synced if user cleared filter chip in grid header
  if (projectHandler.currentFilter.empty() && searchBuffer[0] != '\0') {
    searchBuffer[0] = '\0';
    searchResults.clear();
  }

  const bool hasSearchText = searchBuffer[0] != '\0';
  const float filterBtnWidth = 84.0f;
  const float clearBtnWidth = hasSearchText ? 24.0f : 0.0f;
  float searchWidth =
      std::max(100.0f, GetContentRegionAvail().x - filterBtnWidth - clearBtnWidth - 8.0f);

  SetNextItemWidth(searchWidth);
  if (InputTextWithHint("##search", ICON_UI_SEARCH " Search assets...",
                        searchBuffer, IM_ARRAYSIZE(searchBuffer))) {
    projectHandler.currentFilter = searchBuffer;
    searchResults.clear();
    if (searchBuffer[0] != '\0' && searchBuffer[0] != '.') {
      projectHandler.SearchFileOrFolder(explorerTree, searchBuffer,
                                        searchResults);
    }
  }

  if (hasSearchText) {
    SameLine(0, 3.0f);
    if (Button("×##ClearAssetSearch", ImVec2(20, 0))) {
      searchBuffer[0] = '\0';
      projectHandler.currentFilter.clear();
      searchResults.clear();
    }
    if (IsItemHovered())
      SetTooltip("Clear search / filter");
  }

  SameLine(0, 4.0f);
  if (Button(ICON_UI_FILTER " Filter")) {
    OpenPopup("FilterOptions");
  }

  if (BeginPopup("FilterOptions")) {
    auto applyPreset = [&](const char *label, const char *exts) {
      bool active = (projectHandler.currentFilter == exts);
      if (MenuItem(label, nullptr, active)) {
        projectHandler.currentFilter = exts;
        std::snprintf(searchBuffer, sizeof(searchBuffer), "%s", exts);
        searchResults.clear();
      }
    };
    applyPreset("All Assets", "");
    Separator();
    applyPreset("3D Models (.pmx, .fbx, .obj, .gltf, .glb, .vrm)",
                ".pmx .pmd .fbx .obj .gltf .glb .vrm .dae .stl");
    applyPreset("Blender Files (.blend, .blend1)", ".blend .blend1 .blend2");
    applyPreset("C++ & Scripts (.cpp, .hpp, .h, .c, .lua, .py)",
                ".cpp .cc .cxx .c .hpp .h .lua .py .sh");
    applyPreset("Shaders (.glsl, .vert, .frag, .spv)",
                ".glsl .vert .frag .comp .spv .shader .hlsl");
    applyPreset("Textures & Images (.png, .jpg, .webp, .tga)",
                ".png .jpg .jpeg .webp .bmp .tga .hdr .psd .svg");
    applyPreset("Audio (.wav, .mp3, .ogg, .flac)",
                ".wav .mp3 .ogg .flac .m4a .opus");
    applyPreset("Video (.mp4, .webm, .mkv, .avi)",
                ".mp4 .webm .mkv .avi .mov");
    applyPreset("Animations & Controllers (.vmd, .ilmeeeanim)",
                ".vmd .ilmeeeanim .anim .bvh .ilmeeectrl");
    applyPreset("Scenes & Prefabs (.ilmeeescene, .prefab)",
                ".ilmeeescene .scene .unity .prefab");
    applyPreset("Archives & Packages (.zip, .7z, .tar, .apk)",
                ".zip .7z .rar .tar .gz .tgz .xz .apk .aab");
    applyPreset("Configs & Docs (.json, .yaml, .txt, .md)",
                ".json .toml .yaml .yml .ini .xml .txt .md");
    EndPopup();
  }

  // Compact jump-to-asset results bar when searching across folders by name
  if (!searchResults.empty()) {
    BeginChild("##GlobalSearchMatches", ImVec2(0, 96), true);
    TextDisabled("Project-wide matches (%zu) — click to locate:",
                 searchResults.size());
    for (const auto &result : searchResults) {
      AssetIconInfo meta = SvgIconManager::ResolveAssetIcon(
          result.fullPath, result.isDirectory, false);
      svgIcons.DrawIcon(meta.svgPath == result.fullPath
                            ? "assets/icons/svg/ext_image.svg"
                            : meta.svgPath,
                        14);
      std::string rowLabel = result.name + "##sr_" + result.fullPath;
      if (Selectable(rowLabel.c_str())) {
        if (result.isDirectory) {
          projectHandler.currentDirectory = result.fullPath;
          projectHandler.fileExplorerSelectedPaths.clear();
        } else {
          projectHandler.currentDirectory =
              std::filesystem::path(result.fullPath).parent_path().string();
          projectHandler.fileExplorerSelectedPaths.clear();
          projectHandler.fileExplorerSelectedPaths.insert(result.fullPath);
        }
      }
      if (IsItemHovered()) {
        SetTooltip("%s", result.fullPath.c_str());
      }
    }
    EndChild();
  }
}

void MainWindow::RenderPlayMenu() {
  ImVec2 viewportSize = GetMainViewport()->Size;
  const float toolbarHeight = 32.0f;
  const float menuBarHeight = GetFrameHeight();

  SetNextWindowPos(ImVec2(0, menuBarHeight));
  SetNextWindowSize(ImVec2(viewportSize.x, toolbarHeight));

  ImGuiWindowFlags toolbar_flags =
      ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
      ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
      ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking |
      ImGuiWindowFlags_NoNavFocus;

  const ImVec4 toolbarBg = GetStyleColorVec4(ImGuiCol_MenuBarBg);
  const ImVec4 btnIdle = GetStyleColorVec4(ImGuiCol_Button);
  const ImVec4 iconIdle = GetStyleColorVec4(ImGuiCol_Text);
  const ImVec4 iconDim = GetStyleColorVec4(ImGuiCol_TextDisabled);
  const ImVec4 accentBg = ImVec4(0.227f, 0.447f, 0.690f, 0.95f);
  const ImVec4 accentHover = ImVec4(0.275f, 0.515f, 0.770f, 1.00f);
  const ImVec4 iconActive = ImVec4(1.0f, 1.0f, 1.0f, 1.0f);

  PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8, 4));
  PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4, 0));
  PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1.0f);
  PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
  PushStyleColor(ImGuiCol_WindowBg, toolbarBg);

  if (Begin("PlayControlsToolbar", nullptr, toolbar_flags)) {
    const int iconSize = 15;
    const float spacing = 3.0f;

    // ---- LEFT CLUSTER: Unity Transform Tools + Save + Grid/Snap ----
    if (sceneRenderer) {
      static const char *kToolNames[4] = {"Select", "Move", "Rotate", "Scale"};
      static const char *kToolIcons[4] = {
          "assets/icons/svg/ui_select.svg",
          "assets/icons/svg/ui_move.svg",
          "assets/icons/svg/ui_rotate.svg",
          "assets/icons/svg/ui_scale.svg",
      };
      const int curMode = (int)sceneRenderer->GetEditMode();
      for (int k = 0; k < 4; ++k) {
        if (k > 0)
          SameLine(0, 2.0f);
        bool active = (curMode == k);
        ImVec4 bg = active ? accentBg : btnIdle;
        ImVec4 tint = active ? iconActive : iconIdle;
        char tid[24];
        std::snprintf(tid, sizeof(tid), "##MainTool%d", k);
        if (svgIcons.DrawIconButton(tid, kToolIcons[k], iconSize, bg, tint)) {
          sceneRenderer->SetEditMode((SceneRenderer::EditMode)k);
        }
        if (IsItemHovered())
          SetTooltip("%s Tool (%d)", kToolNames[k], k + 1);
      }

      SameLine(0, 8.0f);
      if (svgIcons.DrawIconButton("##MainSave", "assets/icons/svg/ui_save.svg",
                                  iconSize, btnIdle, iconIdle)) {
        Save3DScene();
      }
      if (IsItemHovered())
        SetTooltip("Save Scene (Ctrl+S)");

      SameLine(0, 4.0f);
      bool gVis = sceneRenderer->IsGrid3DVisible();
      if (svgIcons.DrawIconButton(
              "##MainGrid", "assets/icons/svg/ui_grid.svg", iconSize,
              gVis ? accentBg : btnIdle, gVis ? iconActive : iconIdle)) {
        sceneRenderer->SetGrid3DVisible(!gVis);
        RecordEditorHistory();
      }
      if (IsItemHovered())
        SetTooltip("Toggle 3D Grid");

      SameLine(0, 3.0f);
      bool sOn = sceneRenderer->IsSnapToGrid();
      if (svgIcons.DrawIconButton(
              "##MainSnap", "assets/icons/svg/ui_snap.svg", iconSize,
              sOn ? accentBg : btnIdle, sOn ? iconActive : iconIdle)) {
        sceneRenderer->SetSnapToGrid(!sOn);
        RecordEditorHistory();
      }
      if (IsItemHovered())
        SetTooltip("Snap to Grid");
    }

    // ---- CENTER CLUSTER: Play / Pause / Stop Transport ----
    const float transportWidth = (iconSize + 14.0f) * 3.0f + spacing * 2.0f;
    const float centerX = (viewportSize.x - transportWidth) * 0.5f;
    if (centerX > GetCursorPosX() + 12.0f) {
      SameLine(centerX);
    } else {
      SameLine(0, 12.0f);
    }

    bool isPlaying = builder.IsPlaying();
    bool isPaused = builder.IsPaused();

    ImVec4 playBg = isPlaying ? ImVec4(0.18f, 0.48f, 0.27f, 0.96f) : btnIdle;
    ImVec4 playTint = isPlaying ? ImVec4(0.65f, 1.0f, 0.72f, 1.0f) : iconIdle;

    BeginDisabled(builder.IsStopped() && nativeScripts.IsCompiling());
    if (svgIcons.DrawIconButton("##Play", "assets/icons/svg/play.svg", iconSize,
                                playBg, playTint)) {
      if (builder.IsStopped()) {
        builder.Play();
        focusGameTab = true;
        showConsole = true;
        focusOutputTab = true;
        PushMessage("[INFO] Game started in Game tab");
      } else if (isPaused) {
        builder.Resume();
        focusGameTab = true;
        PushMessage("[INFO] Game resumed");
      }
    }
    EndDisabled();
    if (IsItemHovered())
      SetTooltip(nativeScripts.IsCompiling() ? "Waiting for script compilation"
                                             : "Play (Ctrl+P)");

    SameLine(0, spacing);
    ImVec4 pauseBg = isPaused ? ImVec4(0.54f, 0.40f, 0.14f, 0.96f) : btnIdle;
    ImVec4 pauseTint = isPaused ? ImVec4(1.0f, 0.90f, 0.40f, 1.0f) : iconIdle;

    if (svgIcons.DrawIconButton("##Pause", "assets/icons/svg/pause.svg",
                                iconSize, pauseBg, pauseTint)) {
      if (isPlaying) {
        builder.Pause();
        PushMessage("[INFO] Game paused");
      }
    }
    if (IsItemHovered())
      SetTooltip("Pause (Ctrl+Shift+P)");

    SameLine(0, spacing);
    bool isStopped = builder.IsStopped();
    ImVec4 stopBg = btnIdle;
    ImVec4 stopTint = isStopped ? iconDim : ImVec4(0.92f, 0.34f, 0.34f, 1.0f);

    if (svgIcons.DrawIconButton("##Stop", "assets/icons/svg/stop.svg", iconSize,
                                stopBg, stopTint)) {
      if (!builder.IsStopped())
        PushMessage("[INFO] Game stopped");
      nativeScripts.Stop();
      builder.Stop();
      focusSceneTab = true;
    }
    if (IsItemHovered())
      SetTooltip("Stop (Ctrl+Q)");

    // ---- RIGHT CLUSTER: Build Target + Build & Run + Lighting ----
    const float rightClusterW = 240.0f;
    const float rightX = viewportSize.x - rightClusterW;
    if (rightX > GetCursorPosX() + 12.0f) {
      SameLine(rightX);
    } else {
      SameLine(0, 12.0f);
    }

    const bool isAndroidTarget =
        (gameBuildTarget == ilmeee::BuildTarget::Android);
    const std::string desktopLabel =
        std::string(ICON_UI_GAME " ") +
        ilmeee::BuildTargetName(ilmeee::kDesktopTarget);
    if (Button(isAndroidTarget ? ICON_UI_DEVICE " Android"
                               : desktopLabel.c_str())) {
      gameBuildTarget = isAndroidTarget ? ilmeee::kDesktopTarget
                                        : ilmeee::BuildTarget::Android;
    }
    if (IsItemHovered())
      SetTooltip("Active Build Target (click to switch %s / Android)",
                 ilmeee::BuildTargetName(ilmeee::kDesktopTarget));

    SameLine(0, 4.0f);
    const bool building = gameBuildRunning.load();
    BeginDisabled(building || projectHandler.projectPath.empty());
    PushStyleColor(ImGuiCol_Button, accentBg);
    PushStyleColor(ImGuiCol_ButtonHovered, accentHover);
    PushStyleColor(ImGuiCol_Text, iconActive);
    if (Button(building ? ICON_UI_BUILD " Building..."
                        : ICON_UI_BUILD " Build & Run")) {
      StartGameBuild(true);
    }
    PopStyleColor(3);
    EndDisabled();
    if (IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
      SetTooltip(projectHandler.projectPath.empty()
                     ? "Open a project first to Build & Run"
                     : "Save scene, build target binary/APK, and launch");

    SameLine(0, 4.0f);
    if (Button(ICON_UI_LIGHTING "##ToolbarLighting")) {
      showLighting = !showLighting;
    }
    if (IsItemHovered())
      SetTooltip("Toggle Lighting Panel");

    // Keyboard shortcuts
    if (GetIO().KeyCtrl && !GetIO().KeyShift &&
        IsKeyPressed(ImGuiKey_P, false)) {
      if (builder.IsStopped() && !nativeScripts.IsCompiling()) {
        builder.Play();
        focusGameTab = true;
        showConsole = true;
        focusOutputTab = true;
        PushMessage("[INFO] Game started in Game tab");
      } else if (isPaused) {
        builder.Resume();
        focusGameTab = true;
        PushMessage("[INFO] Game resumed");
      }
    }
    if (GetIO().KeyCtrl && GetIO().KeyShift &&
        IsKeyPressed(ImGuiKey_P, false)) {
      if (isPlaying) {
        builder.Pause();
        PushMessage("[INFO] Game paused");
      }
    }
    if (GetIO().KeyCtrl && IsKeyPressed(ImGuiKey_Q, false) &&
        !builder.IsStopped()) {
      nativeScripts.Stop();
      builder.Stop();
      focusSceneTab = true;
      PushMessage("[INFO] Game stopped");
    }
  }
  End();
  PopStyleColor(1);
  PopStyleVar(4);
}

void MainWindow::RequestEngineSceneLoad() {
  using namespace ilmeee::net;
  ConnectionId engine =
      ipcBus ? ipcBus->PeerByRole(proto::kRoleEngine) : kInvalidConnection;
  if (engine == kInvalidConnection) {
    PushMessage("[IPC] Load Scene: engine is not connected");
    return;
  }
  // The engine shows a file dialog, so the answer can take as long as the
  // user does.
  ipcBus->Request(
      engine, proto::kSceneLoad, nlohmann::json::object(),
      [this](const Response &r) {
        if (r.ok)
          PushMessage("[IPC] Engine loaded scene '" +
                      r.payload.value("sceneName", std::string()) + "' (" +
                      std::to_string(r.payload.value("objects", 0)) +
                      " objects) from " +
                      r.payload.value("path", std::string()));
        else if (r.error != "cancelled")
          PushMessage("[IPC] Load Scene failed: " + r.error);
      },
      std::chrono::minutes(30));
}

void MainWindow::PushMessage(const string &message) {
  lock_guard<mutex> lock(messagesMutex);
  messages.push_back(ilmeee::StripAnsi(message));

  // Limit buffer size
  if (messages.size() > MAX_MESSAGES) {
    messages.erase(messages.begin());
  }
}

void MainWindow::ClearMessages() {
  lock_guard<mutex> lock(messagesMutex);
  messages.clear();
}

bool MainWindow::Save3DSceneToPath(const std::string &targetPath) {
  if (!sceneRenderer)
    return false;
  if (SceneStructureLocked()) {
    PushMessage("[WARNING] Stop the game before saving the scene");
    return false;
  }
  if (targetPath.empty())
    return false;

  LoadGameUiForProject();
  const std::string activeProject = projectHandler.projectPath;
  namespace fs = std::filesystem;

  ilmeee::IlmeeeScene scene = ilmeee::CaptureScene(*sceneRenderer, activeProject);

  if (hasGameUiCanvas)
    ilmeee::AppendGameUIToScene(scene, gameUi);

  const fs::path dstPath(targetPath);
  if (dstPath.has_parent_path()) {
    std::error_code ecDir;
    fs::create_directories(dstPath.parent_path(), ecDir);
  }
  const std::string filename = dstPath.filename().string();

  CollabBeginFileWrite(); // no file sync between the write and the note
  const bool saved = ilmeee::SaveScene(targetPath, scene);
  if (saved)
    CollabNoteSharedSave(targetPath);
  CollabEndFileWrite();
  if (saved) {
    ::Log("Saved 3D scene to " + targetPath, Debug::LogLevel::SUCCESS);
    if (std::error_code ec; targetPath == projectHandler.currentScenePath ||
                            fs::equivalent(targetPath, projectHandler.currentScenePath, ec))
      savedSceneBytes = ilmeee::SaveSceneToBytes(scene);
    CollabOnSceneSaved(targetPath); // workspace base + file sync
    projectHandler.ShowNotification("Scene Saved",
                                    "Successfully saved " + filename,
                                    ImVec4(0.3f, 1.0f, 0.3f, 1.0f));
    return true;
  } else {
    ::Log("Failed to save 3D scene to " + targetPath,
          Debug::LogLevel::ERROR);
    projectHandler.ShowNotification("Save Error",
                                    "Failed to save " + filename,
                                    ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
    return false;
  }
}

bool MainWindow::Save3DScene() {
  if (!sceneRenderer)
    return false;
  if (SceneStructureLocked()) {
    PushMessage("[WARNING] Stop the game before saving the scene");
    return false;
  }
  if (!projectHandler.currentScenePath.empty()) {
    return Save3DSceneToPath(projectHandler.currentScenePath);
  }
  const std::string activeProject = projectHandler.projectPath;
  if (activeProject.empty()) {
    ::Log("Cannot save scene: No active project opened.",
          Debug::LogLevel::WARNING);
    projectHandler.ShowNotification("Save Warning",
                                    "No active project is opened",
                                    ImVec4(1.0f, 0.6f, 0.0f, 1.0f));
    return false;
  }
  namespace fs = std::filesystem;
  const fs::path mainScene =
      fs::path(activeProject) / "scenes" / "main.ilmeeescene";
  if (Save3DSceneToPath(mainScene.string())) {
    projectHandler.currentScenePath = mainScene.string();
    projectHandler.currentSceneName = "main";
    return true;
  }
  return false;
}

bool MainWindow::SaveAs3DScene() {
  if (!sceneRenderer)
    return false;
  if (SceneStructureLocked()) {
    PushMessage("[WARNING] Stop the game before saving the scene");
    return false;
  }

  namespace fs = std::filesystem;
  std::string defaultDir;
  if (!projectHandler.currentScenePath.empty()) {
    defaultDir = fs::path(projectHandler.currentScenePath).parent_path().string();
  } else if (!projectHandler.projectPath.empty()) {
    const fs::path scenesDir = fs::path(projectHandler.projectPath) / "scenes";
    std::error_code ec;
    fs::create_directories(scenesDir, ec);
    defaultDir = scenesDir.string();
  }

  const std::string baseName = projectHandler.currentSceneName.empty()
                                   ? "main"
                                   : projectHandler.currentSceneName;
  const std::string defaultFile = baseName + ".ilmeeescene";

  NFD::Guard nfdGuard;
  NFD::UniquePath savePath;
  nfdfilteritem_t filterItem[1] = {{"Scene", "ilmeeescene"}};
  const nfdresult_t result = NFD::SaveDialog(
      savePath, filterItem, 1,
      defaultDir.empty() ? nullptr : defaultDir.c_str(), defaultFile.c_str());

  if (result == NFD_OKAY && savePath.get() != nullptr) {
    fs::path chosen(savePath.get());
    if (chosen.extension() != ".ilmeeescene")
      chosen.replace_extension(".ilmeeescene");

    if (!Save3DSceneToPath(chosen.string()))
      return false;

    // The room keeps the old scene as it is and gets the new one as well.
    const bool newRoomScene =
        CollabJoined() && chosen != fs::path(projectHandler.currentScenePath);
    if (newRoomScene && !collabMergePending && !collabResetPending)
      CollabSync(true);
    projectHandler.currentScenePath = chosen.string();
    projectHandler.currentSceneName = chosen.stem().string();
    // Same Canvas, new file: don't read it back (that drops the selection).
    gameUiScene = projectHandler.projectPath + '\n' + projectHandler.currentScenePath;
    MarkSceneSaved();
    if (newRoomScene) {
      collabTakeRoom = false;
      CollabEnterScene();
    }
    if (!projectHandler.projectPath.empty()) {
      projectHandler.rootAsset =
          projectHandler.BuildAssetTree(projectHandler.projectPath);
    }
    return true;
  }
  if (result == NFD_ERROR) {
    const char *err = NFD::GetError();
    const std::string errMsg = err ? err : "Failed to open Save As dialog";
    ::Log("Save As dialog failed: " + errMsg, Debug::LogLevel::ERROR);
    projectHandler.ShowNotification("Save Error", errMsg,
                                    ImVec4(1.0f, 0.3f, 0.3f, 1.0f));
  }
  return false;
}
