#pragma once
// Inspector section for a generated prop: every parameter of its type, seed and
// Randomize, locks, per-part overrides (own mesh, texture, colour), decals and
// presets, changed in real time.
//
// While something is being dragged, a worker thread bakes a small version into
// a temp folder and the object shows that. When the change is finished the full
// version is baked, copied over the asset and recorded as one Undo step.
#include "../../../include/core_engine/EnvironmentGenerator.hpp"
#include <cstdint>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

class MainWindow;

class PropInspector {
public:
  ~PropInspector();
  // Draws the section for a mesh whose recipe is `recipePath`. Returns false
  // if the old recipe window is still of use: for an environment (nothing is
  // drawn) and for a prop of the first generator (an Upgrade button is).
  bool Render(MainWindow &win, size_t meshIndex, const std::string &recipePath);
  // Once per frame, whatever is selected: shows finished bakes, starts the next.
  void Tick(MainWindow &win);

private:
  struct Job {
    bool full = false;
    int revision = 0;
    bool ok = false;
    std::string error;
    ilmeee::envgen::EnvironmentRecipe recipe;
    ilmeee::envgen::BakeResult baked;
    double seconds = 0.0;
  };

  void Load(MainWindow &win, size_t meshIndex, const std::string &recipePath);
  void Start(MainWindow &win, bool full);
  void Finish(MainWindow &win, Job job);
  void Changed(); // recipe_ was edited
  void Restore(const ilmeee::envgen::EnvironmentRecipe &recipe);
  int TargetIndex(MainWindow &win) const;
  std::filesystem::path TempDir() const;

  void RenderPresets(MainWindow &win);
  void RenderParams(MainWindow &win);
  void RenderParts(MainWindow &win);
  void RenderDecals(MainWindow &win);

  uint64_t targetId_ = 0;
  std::string recipePath_, gltfPath_;
  int64_t recipeTime_ = 0; // to notice edits made elsewhere (MCP, a teammate)
  double nextTimeCheck_ = 0.0;
  ilmeee::envgen::EnvironmentRecipe recipe_;
  ilmeee::envgen::EnvironmentRecipe saved_; // what is on disk
  std::vector<ilmeee::envgen::EnvironmentRecipe> undo_; // versions before saved_
  bool loaded_ = false;

  int revision_ = 0;  // edits so far
  int shown_ = 0;     // newest revision the object shows
  int written_ = 0;   // newest revision in the asset
  double lastEdit_ = 0.0;
  bool interacting_ = false; // a control is held, set while drawing
  bool settle_ = false;      // write without waiting: another object is next
  bool undoing_ = false;     // the next write goes back, it adds no undo step
  std::future<Job> job_;

  std::vector<ilmeee::envgen::PropPreset> presets_;
  bool presetsStale_ = true;
  char presetName_[64] = "";
  bool presetOverwrite_ = false;

  std::vector<std::string> partNames_;
  int partNamesFor_ = -1;
  std::string status_, error_;
  size_t triangles_ = 0;
};
