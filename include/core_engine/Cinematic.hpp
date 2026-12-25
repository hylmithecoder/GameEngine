#pragma once
// Cinematics (cutscenes): a timeline asset stored as JSON in
// <project>/cinematics/<name>.ilmeeecinematic.
//
//   shots       camera moves; gaps between shots show the game camera
//   objects     transform keys per scene object (parent-local values)
//   animations  start a clip on a rigged object
//   audio       2D sound cues (music, voice, effects)
//   subtitles   speaker + text at the bottom of the screen
//   fades       full-screen colour, held until the next fade
//   events      OnMessage(message, argument) broadcast to every script
//   nextScene   scene opened when the cinematic ends
//
// Everything here is plain data and maths without a renderer; SceneRuntime
// plays it (editor Play and IlmeeePlayer) and the Cinematic window edits it.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <glm/glm.hpp>
#include <string>
#include <vector>

namespace ilmeee {

inline constexpr const char *kCinematicExtension = ".ilmeeecinematic";
inline constexpr const char *kCinematicFolder = "cinematics";

enum class CinematicEase : int { Linear, Smooth, EaseIn, EaseOut, Step };
inline constexpr const char *kCinematicEaseNames[] = {"linear", "smooth", "easeIn",
                                                      "easeOut", "step"};
// Progress 0..1 -> eased progress 0..1. Step holds the start until the end.
float ApplyCinematicEase(CinematicEase ease, float t);

// Reference to a scene object: by objectId, or by name when the id is gone
// (the object was recreated) or 0 (written by hand).
struct CinematicObjectRef {
  uint64_t id = 0;
  std::string name;
  bool IsSet() const { return id != 0 || !name.empty(); }
  bool operator==(const CinematicObjectRef &) const = default;
};

struct CinematicPose {
  glm::vec3 position{0.0f, 1.5f, 5.0f};
  glm::vec3 target{0.0f, 1.0f, 0.0f}; // point looked at
  float fov = 50.0f;                  // degrees; 2D cameras: zoom, 50 = as is
  float roll = 0.0f;                  // degrees
  bool operator==(const CinematicPose &) const = default;
};

struct CinematicShot {
  std::string name;
  float start = 0.0f, duration = 3.0f;
  CinematicPose from, to; // the camera moves from -> to over the shot
  CinematicEase ease = CinematicEase::Smooth;
  // Seconds to glide from the previous view (the shot before, or the game
  // camera after a gap); 0 = hard cut.
  float blend = 0.0f;
  float shake = 0.0f; // handheld shake, world units
  // Set: `target` is an offset from this object, so the camera keeps it in
  // frame; with `follow` the position is relative to it too.
  CinematicObjectRef track;
  bool follow = false;
  float End() const { return start + duration; }
  bool operator==(const CinematicShot &) const = default;
};

struct CinematicTransform {
  glm::vec3 position{0.0f}, rotation{0.0f}, scale{1.0f};
  bool operator==(const CinematicTransform &) const = default;
};
struct CinematicKey {
  float time = 0.0f;
  CinematicTransform value;
  CinematicEase ease = CinematicEase::Smooth; // towards the next key
  bool operator==(const CinematicKey &) const = default;
};
struct CinematicObjectTrack {
  CinematicObjectRef object;
  std::vector<CinematicKey> keys; // sorted by time
  bool operator==(const CinematicObjectTrack &) const = default;
};

struct CinematicAnimation {
  float time = 0.0f;
  CinematicObjectRef object;
  std::string clip; // project-relative .ilmeeeanim / .vmd
  bool loop = true;
  float speed = 1.0f;
  bool operator==(const CinematicAnimation &) const = default;
};
struct CinematicAudio {
  float time = 0.0f;
  std::string clip; // project-relative
  float volume = 1.0f;
  bool operator==(const CinematicAudio &) const = default;
};
struct CinematicSubtitle {
  float start = 0.0f, duration = 3.0f;
  std::string speaker, text;
  bool operator==(const CinematicSubtitle &) const = default;
};
struct CinematicFade {
  float start = 0.0f, duration = 1.0f;
  float from = 1.0f, to = 0.0f; // opacity; `to` holds until the next fade
  glm::vec3 color{0.0f};
  bool operator==(const CinematicFade &) const = default;
};
struct CinematicEvent {
  float time = 0.0f;
  std::string message, argument;
  bool operator==(const CinematicEvent &) const = default;
};

struct Cinematic {
  float duration = 5.0f;
  // Scene it belongs to ("scenes/main.ilmeeescene"); empty = any scene.
  std::string scene;
  bool playOnStart = false; // when that scene starts
  bool skippable = true;
  bool lockPlayer = true; // movement input ignored while it plays
  bool letterbox = true;
  bool hideUi = true; // the game Canvas is hidden while it plays
  float returnBlend = 0.0f; // last seconds: glide back to the game camera
  std::string nextScene;    // opened at the end; empty = stay
  float nextFade = 0.5f;    // seconds of fade out / in around that change

  std::vector<CinematicShot> shots;
  std::vector<CinematicObjectTrack> objects;
  std::vector<CinematicAnimation> animations;
  std::vector<CinematicAudio> audio;
  std::vector<CinematicSubtitle> subtitles;
  std::vector<CinematicFade> fades;
  std::vector<CinematicEvent> events;
  bool operator==(const Cinematic &) const = default;
};

// Camera of one moment. `weight` < 1: mixed with the game camera.
struct CinematicView {
  bool active = false;
  glm::vec3 position{0.0f}, target{0.0f, 0.0f, -1.0f};
  float fov = 50.0f, roll = 0.0f, weight = 1.0f;
};
// What is drawn over the game picture.
struct ScreenOverlay {
  float letterbox = 0.0f; // 0..1
  glm::vec3 fadeColor{0.0f};
  float fade = 0.0f; // 0..1
  std::string speaker, subtitle;
  bool showSkip = false;
  bool Empty() const {
    return letterbox <= 0.0f && fade <= 0.0f && subtitle.empty() && !showSkip;
  }
};

// World position of a referenced object; false when it is not in the scene.
using CinematicLocator =
    std::function<bool(const CinematicObjectRef &, glm::vec3 &)>;

CinematicView EvaluateCinematicCamera(const Cinematic &c, float time,
                                      const CinematicLocator &locate = {});
ScreenOverlay EvaluateCinematicOverlay(const Cinematic &c, float time);
// False before the first key: the object is still where the game left it.
bool SampleCinematicTrack(const CinematicObjectTrack &track, float time,
                          CinematicTransform &out);

// Repairs non-finite / out-of-range values and sorts every track by time.
void NormalizeCinematic(Cinematic &c);

std::string CinematicToJson(const Cinematic &c);
bool CinematicFromJson(const std::string &text, Cinematic &out, std::string *error = nullptr);
bool LoadCinematic(const std::filesystem::path &file, Cinematic &out,
                   std::string *error = nullptr);
// Atomic (temporary file + rename); creates the folder.
bool SaveCinematic(const std::filesystem::path &file, const Cinematic &c,
                   std::string *error = nullptr);
bool IsCinematicPath(const std::string &path);

} // namespace ilmeee
