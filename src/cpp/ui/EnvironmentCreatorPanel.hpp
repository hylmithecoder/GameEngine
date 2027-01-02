#pragma once
// "Environment Generator" window & shared scene spawner/rebaker:
// edits an environment/prop recipe, bakes it (core_engine/EnvironmentGenerator)
// and spawns the result with real-meter scale, Triangle Mesh Collider, optional
// child lights/particles and optional scene atmosphere, or re-bakes an existing
// generated environment in place.
#include "../../../include/core_engine/EnvironmentGenerator.hpp"
#include <cstdint>
#include <filesystem>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

class MainWindow;
class SceneRenderer;

class EnvironmentCreatorPanel {
public:
  void OpenForCreate(int parentIndex = -1, const glm::vec3 *spawnPos = nullptr);
  void OpenForEdit(size_t meshIndex, const std::string &recipePath);
  void Render(MainWindow &win);
  bool IsOpen() const { return open_; }
  void Close() { open_ = false; }

  struct SpawnOptions {
    int parentIndex = -1;
    glm::vec3 position{0.0f};
    glm::vec3 rotation{0.0f};
    glm::vec3 scale{1.0f};
    bool autoCollider = true;
    bool spawnLights = true;
    bool spawnParticles = true;
    bool applyAtmosphere = false;
  };

  struct SpawnOutput {
    int rootIndex = -1;
    std::vector<int> lightIndices;
    std::vector<int> particleIndices;
    std::vector<std::pair<std::string, glm::vec3>> worldAnchors;
    glm::vec3 worldPlayerSpawn{0.0f};
    bool atmosphereApplied = false;
  };

  // Bakes into assets/environments/<name>/ (or assets/props/<name>/ for props)
  // and spawns into the scene. Does not record Undo (caller does).
  static bool Spawn(MainWindow &win,
                    const ilmeee::envgen::EnvironmentRecipe &recipe,
                    const SpawnOptions &options,
                    ilmeee::envgen::BakeResult &baked, SpawnOutput &out,
                    std::string &error);

  // Re-bakes over an existing generated environment/prop and reloads every
  // scene object referencing the same glTF in place.
  static bool Rebake(MainWindow &win, size_t meshIndex,
                     ilmeee::envgen::EnvironmentRecipe &recipe,
                     ilmeee::envgen::BakeResult &baked, std::string &error);

  // Reloads every object that shows the model `path`, keeping its place, scale
  // in metres and parent. `from`: read the new mesh and images from this copy
  // (a live preview) while the object goes on belonging to `path`.
  static bool ReloadObjects(SceneRenderer &scene, const std::string &path,
                            const std::string &from, bool refitColliders,
                            std::string &error);

  // Applies the recipe's AtmospherePreset (sky, sun, fog, post-process) to the
  // active scene renderer.
  static void ApplyAtmosphere(MainWindow &win,
                              const ilmeee::envgen::AtmospherePreset &atmo);

private:
  enum class Mode { Create, Edit };

  void ApplyPreset(const std::string &id);
  void ResolveObjects(MainWindow &win);
  void GenerateAndSpawn(MainWindow &win);
  void ApplyEdit(MainWindow &win);
  static std::filesystem::path NewOutputDir(const MainWindow &win,
                                            const std::string &name,
                                            bool isProp);

  bool open_ = false;
  bool focus_ = false;
  Mode mode_ = Mode::Create;

  ilmeee::envgen::EnvironmentRecipe recipe_;
  std::vector<ilmeee::envgen::PropPreset> propPresets_;
  bool initialized_ = false;
  std::string presetChoice_ = "horror_corridor";
  char name_[64] = "HorrorCorridor";

  // Create options
  int parentIndex_ = -1;
  bool resolveParent_ = false;
  uint64_t parentId_ = 0;
  std::optional<glm::vec3> spawnPos_;
  bool autoCollider_ = true;
  bool spawnLights_ = true;
  bool spawnParticles_ = true;
  bool applyAtmosphere_ = true;

  // Edit options
  int editMeshIndex_ = -1;
  bool resolveEdit_ = false;
  uint64_t editId_ = 0;
  std::string recipePath_;

  std::string status_;
  std::string error_;
};
