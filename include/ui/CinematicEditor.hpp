#pragma once
// Windows > Cinematic: edits cinematics/<name>.ilmeeecinematic on a timeline.
// The picture shows the open scene through the cinematic's camera without
// touching the scene: poses are applied only while that picture is rendered.
#include "../core_engine/Cinematic.hpp"
#include "../core_engine/SceneRenderer.hpp"
#include "../core_engine/SkeletalAnimation.hpp"
#include "imgui.h"
#include <filesystem>
#include <map>
#include <string>
#include <vector>

class MainWindow;
class CinematicEditor {
public:
  void Render(MainWindow &app);
  // Project-relative path. Unsaved edits of the open one are asked about.
  void Open(const std::string &path);
  // Ctrl+Z / Ctrl+Y / Ctrl+S belong to this window while it has the focus.
  bool Focused() const { return focused_; }
  void Undo();
  void Redo();
  bool Save(MainWindow &app);

private:
  enum class Track { None, Shot, Object, Animation, Audio, Subtitle, Fade, Event };
  struct Selection {
    Track track = Track::None;
    int item = -1;
    int key = -1; // Object: which key, -1 = the whole track
    bool operator==(const Selection &) const = default;
  };
  enum class Drag { None, Playhead, Move, Start, End };
  // One block or key on the timeline.
  struct Block {
    Selection at;
    float start = 0.0f, length = 0.0f; // length 0: a point in time
    std::string label;
  };
  struct Row {
    std::string label;
    Selection header; // what a click on the label selects
    ImU32 color = 0;
    std::vector<Block> blocks;
  };

  void Load(MainWindow &app, const std::string &path);
  void CloseFile();
  bool Dirty() const { return !path_.empty() && !(asset_ == saved_); }
  void Toolbar(MainWindow &app);
  void AddMenu(MainWindow &app);
  void Picture(MainWindow &app, ImVec2 size);
  VkDescriptorSet RenderPicture(MainWindow &app, const ilmeee::Cinematic &view);
  void Inspector(MainWindow &app);
  void SettingsPanel(MainWindow &app);
  void ShotPanel(MainWindow &app, ilmeee::CinematicShot &shot);
  void ObjectPanel(MainWindow &app, ilmeee::CinematicObjectTrack &track);
  void Timeline(MainWindow &app);
  void Dialogs(MainWindow &app);
  std::vector<Row> Rows() const;
  // The start / duration a block is drawn from; null when it has none.
  float *StartOf(const Selection &at);
  float *LengthOf(const Selection &at);
  void DeleteSelection();
  void DuplicateSelection();

  ilmeee::CinematicPose ViewPose(MainWindow &app) const;
  void ShowPose(MainWindow &app, const ilmeee::CinematicPose &pose) const;
  void AddShot(MainWindow &app);
  void AddKey(MainWindow &app, int mesh);
  void AddClip(MainWindow &app, const std::string &file, float time);
  int FindMesh(MainWindow &app, const ilmeee::CinematicObjectRef &ref) const;
  bool ObjectCombo(MainWindow &app, const char *label, ilmeee::CinematicObjectRef &ref,
                   bool rigged);
  bool FileCombo(MainWindow &app, const char *label, std::string &path, bool audio);
  void Contain(float end); // the cinematic lasts at least until `end`

  std::string project_, path_, message_;
  ilmeee::Cinematic asset_, saved_;
  // Undo steps are taken by comparison when no widget is being used, so every
  // edit is covered without each widget recording it.
  ilmeee::Cinematic committed_;
  std::vector<ilmeee::Cinematic> undo_, redo_;
  Selection sel_;
  Drag drag_ = Drag::None;
  float dragGrab_ = 0.0f; // pointer time minus block start
  float time_ = 0.0f, zoom_ = 1.0f;
  bool playing_ = false, focus_ = false, focused_ = false;
  std::filesystem::file_time_type fileTime_{};
  float fileCheck_ = 0.0f;
  bool changedOnDisk_ = false;

  std::string pending_; // file to open once unsaved edits are dealt with
  bool ask_ = false, newDialog_ = false;
  char newName_[65] = "";
  std::string newError_;
  std::vector<std::string> files_; // of the combo that is open
  struct Clip {
    ilmeee::AnimationClip clip;
    std::filesystem::file_time_type time{};
    bool ok = false;
  };
  std::map<std::string, Clip> clips_; // motions shown in the picture
};
