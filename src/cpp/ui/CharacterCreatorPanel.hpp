#pragma once
// "3D Character Creator" window: edits a character recipe, bakes it
// (core_engine/CharacterGenerator) and spawns the result, or re-bakes a
// character that is already in the scene and reloads it in place.
#include "../../../include/core_engine/CharacterGenerator.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <string>

class MainWindow;

class CharacterCreatorPanel {
public:
  // `spawnPos` is where the feet go, local to the parent (default: origin).
  void OpenForCreate(int parentIndex = -1, const glm::vec3 *spawnPos = nullptr);
  void OpenForEdit(size_t meshIndex, const std::string &recipePath);
  void Render(MainWindow &win);
  bool IsOpen() const { return open_; }
  void Close() { open_ = false; }

  // Shared with the MCP character tools (McpTools.cpp). Neither records an Undo
  // step: the caller does, once it has finished changing the object.
  struct SpawnOptions {
    int parentIndex = -1;
    glm::vec3 feet{0.0f}, rotation{0.0f}; // local to the parent
    glm::vec3 scale{1.0f};                // 1 = real size, in metres
    bool idleAnimation = true, springBones = true;
  };
  // Bakes into a new folder under assets/characters and adds the model to the
  // scene. Returns its index, or -1 with `error`; `warning` is not fatal.
  static int Spawn(MainWindow &win, const ilmeee::chargen::CharacterRecipe &recipe,
                   const ilmeee::chargen::CharacterCatalog &catalog, const SpawnOptions &options,
                   ilmeee::chargen::BakeResult &baked, std::string &warning, std::string &error);
  // Bakes over the files of an existing character and reloads every object that
  // shows them. The file names are kept, so recipe.name may be adjusted.
  static bool Rebake(MainWindow &win, size_t meshIndex, ilmeee::chargen::CharacterRecipe &recipe,
                     const ilmeee::chargen::CharacterCatalog &catalog,
                     ilmeee::chargen::BakeResult &baked, std::string &error);

private:
  enum class Mode { Create, Edit };

  bool EnsureCatalog();
  const ilmeee::chargen::CharacterTemplate *Template() const;
  void ApplyPreset(const std::string &id);
  void Randomize();
  void Touch(); // the recipe changed
  // Mesh indices shift when objects are added or removed, so the panel only
  // keeps object ids between frames.
  void ResolveObjects(MainWindow &win);

  void RenderHeader(MainWindow &win);
  void RenderStyleTab();
  void RenderFaceTab();
  void RenderBodyTab();
  void RenderColorsTab();
  void RenderFooter(MainWindow &win);
  void RenderStatus();

  void GenerateAndSpawn(MainWindow &win);
  void ApplyEdit(MainWindow &win);
  static std::filesystem::path NewOutputDir(const MainWindow &win, const std::string &name);

  bool open_ = false, focus_ = false;
  Mode mode_ = Mode::Create;

  ilmeee::chargen::CharacterCatalog catalog_;
  bool catalogTried_ = false, catalogOk_ = false;

  ilmeee::chargen::CharacterRecipe recipe_;
  bool recipeReady_ = false; // recipe_ holds a preset or a loaded file
  std::string presetChoice_; // selected in the combo, not applied yet
  std::string styleChoice_;  // same for the face style
  char name_[48] = "Character";
  bool nameEditing_ = false;

  // Create
  int parentIndex_ = -1; // as given; turned into parentId_ on the next frame
  bool resolveParent_ = false;
  uint64_t parentId_ = 0;
  std::optional<glm::vec3> spawnPos_;
  bool autoIdleAnim_ = true, autoSpringBones_ = true;

  // Edit
  int editMeshIndex_ = -1; // refreshed every frame, -1 = no longer there
  bool resolveEdit_ = false;
  uint64_t editId_ = 0;
  std::string recipePath_;
  bool livePreview_ = false;
  bool unsaved_ = false;    // recipe_ differs from what was baked
  bool liveQueued_ = false; // unsaved change Live Preview has not tried yet

  std::string status_, error_;
};
