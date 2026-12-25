#include "../../../include/core_engine/Cinematic.hpp"
#include "../../../vendor/nlohmann/json.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <sstream>
#include <stdexcept>

namespace ilmeee {
using json = nlohmann::json;
namespace fs = std::filesystem;
namespace {
constexpr float kMaxTime = 3600.0f;
constexpr size_t kMaxItems = 4096; // per track
constexpr float kLetterboxTime = 0.4f;

float Fix(float v, float lo, float hi, float fallback) {
  return std::isfinite(v) ? std::clamp(v, lo, hi) : fallback;
}
void Fix(glm::vec3 &v, const glm::vec3 &fallback, float limit = 100000.0f) {
  for (int k = 0; k < 3; ++k)
    v[k] = Fix(v[k], -limit, limit, fallback[k]);
}

CinematicPose MixPose(const CinematicPose &a, const CinematicPose &b, float t) {
  return {glm::mix(a.position, b.position, t), glm::mix(a.target, b.target, t),
          glm::mix(a.fov, b.fov, t), glm::mix(a.roll, b.roll, t)};
}

// Pose of one shot in world space, `time` clamped to the shot.
CinematicPose ShotPose(const CinematicShot &s, float time,
                       const CinematicLocator &locate) {
  const float t =
      s.duration > 0.0f ? std::clamp((time - s.start) / s.duration, 0.0f, 1.0f) : 1.0f;
  CinematicPose pose = MixPose(s.from, s.to, ApplyCinematicEase(s.ease, t));
  if (glm::vec3 at; s.track.IsSet() && locate && locate(s.track, at)) {
    pose.target += at;
    if (s.follow)
      pose.position += at;
  }
  if (s.shake > 0.0f) {
    // Sum of unrelated sines: smooth, never repeats visibly, and the same
    // for a given time (scrubbing and playing match).
    const auto noise = [&](float seed) {
      return 0.5f * std::sin(time * 7.3f + seed) +
             0.3f * std::sin(time * 13.1f + seed * 2.7f) +
             0.2f * std::sin(time * 23.9f + seed * 5.1f);
    };
    const glm::vec3 offset =
        s.shake * glm::vec3(noise(0.0f), noise(11.0f), 0.4f * noise(23.0f));
    pose.position += offset;
    pose.target += offset * 0.4f;
  }
  return pose;
}

// ---- JSON ----------------------------------------------------------------

json Vec(const glm::vec3 &v) { return json::array({v.x, v.y, v.z}); }
// Ids are 64-bit: as text they survive tools that read numbers as doubles.
json Ref(const CinematicObjectRef &r) {
  return {{"id", std::to_string(r.id)}, {"name", r.name}};
}

[[noreturn]] void Bad(const std::string &what) { throw std::runtime_error(what); }

float Num(const json &j, const char *key, float fallback) {
  const auto it = j.find(key);
  if (it == j.end()) return fallback;
  if (!it->is_number()) Bad(std::string(key) + " must be a number");
  return it->get<float>();
}
bool Flag(const json &j, const char *key, bool fallback) {
  const auto it = j.find(key);
  if (it == j.end()) return fallback;
  if (!it->is_boolean()) Bad(std::string(key) + " must be true or false");
  return it->get<bool>();
}
std::string Str(const json &j, const char *key) {
  const auto it = j.find(key);
  if (it == j.end()) return {};
  if (!it->is_string()) Bad(std::string(key) + " must be text");
  return it->get<std::string>();
}
glm::vec3 Vec(const json &j, const char *key, const glm::vec3 &fallback) {
  const auto it = j.find(key);
  if (it == j.end()) return fallback;
  if (!it->is_array() || it->size() != 3 || !(*it)[0].is_number() ||
      !(*it)[1].is_number() || !(*it)[2].is_number())
    Bad(std::string(key) + " must be [x, y, z]");
  return {(*it)[0].get<float>(), (*it)[1].get<float>(), (*it)[2].get<float>()};
}
CinematicEase Ease(const json &j) {
  const std::string name = Str(j, "ease");
  if (name.empty()) return CinematicEase::Smooth;
  for (size_t i = 0; i < std::size(kCinematicEaseNames); ++i)
    if (name == kCinematicEaseNames[i]) return static_cast<CinematicEase>(i);
  Bad("ease must be linear, smooth, easeIn, easeOut or step");
}
const char *EaseName(CinematicEase ease) {
  const auto i = static_cast<size_t>(ease);
  return i < std::size(kCinematicEaseNames) ? kCinematicEaseNames[i]
                                            : kCinematicEaseNames[1];
}
CinematicObjectRef Ref(const json &j, const char *key) {
  const auto it = j.find(key);
  CinematicObjectRef out;
  if (it == j.end() || it->is_null()) return out;
  if (it->is_string()) { // shorthand: just the name
    out.name = it->get<std::string>();
    return out;
  }
  if (!it->is_object()) Bad(std::string(key) + " must be a name or {id, name}");
  out.name = Str(*it, "name");
  if (const auto id = it->find("id"); id != it->end()) {
    if (id->is_number_unsigned()) {
      out.id = id->get<uint64_t>();
    } else if (id->is_string()) {
      const std::string text = id->get<std::string>();
      if (text.empty() || text.size() > 20 ||
          text.find_first_not_of("0123456789") != std::string::npos)
        Bad(std::string(key) + ".id must be an object id");
      out.id = std::strtoull(text.c_str(), nullptr, 10);
    } else {
      Bad(std::string(key) + ".id must be an object id");
    }
  }
  return out;
}
CinematicPose Pose(const json &j, const char *key, const CinematicPose &fallback) {
  const auto it = j.find(key);
  if (it == j.end()) return fallback;
  if (!it->is_object()) Bad(std::string(key) + " must be a camera pose");
  return {Vec(*it, "position", fallback.position), Vec(*it, "target", fallback.target),
          Num(*it, "fov", fallback.fov), Num(*it, "roll", fallback.roll)};
}
json Pose(const CinematicPose &p) {
  return {{"position", Vec(p.position)}, {"target", Vec(p.target)},
          {"fov", p.fov}, {"roll", p.roll}};
}
// Runs `fn(item)` for each object of array `key`; errors name the item.
template <class Fn> void Each(const json &j, const char *key, Fn fn) {
  const auto it = j.find(key);
  if (it == j.end()) return;
  if (!it->is_array()) Bad(std::string(key) + " must be a list");
  if (it->size() > kMaxItems) Bad(std::string(key) + " has too many items");
  for (size_t i = 0; i < it->size(); ++i) {
    try {
      if (!(*it)[i].is_object()) Bad("must be an object");
      fn((*it)[i]);
    } catch (const std::exception &e) {
      Bad(std::string(key) + "[" + std::to_string(i) + "]: " + e.what());
    }
  }
}
} // namespace

float ApplyCinematicEase(CinematicEase ease, float t) {
  t = std::clamp(t, 0.0f, 1.0f);
  switch (ease) {
  case CinematicEase::Linear: return t;
  case CinematicEase::Smooth: return t * t * (3.0f - 2.0f * t);
  case CinematicEase::EaseIn: return t * t;
  case CinematicEase::EaseOut: return 1.0f - (1.0f - t) * (1.0f - t);
  case CinematicEase::Step: return t < 1.0f ? 0.0f : 1.0f;
  }
  return t;
}

CinematicView EvaluateCinematicCamera(const Cinematic &c, float time,
                                      const CinematicLocator &locate) {
  CinematicView view;
  // The latest shot that covers this moment (the last one also covers the
  // cinematic's very end).
  const CinematicShot *shot = nullptr, *before = nullptr;
  for (const CinematicShot &s : c.shots) {
    if (s.start > time) break;
    const bool covers =
        time < s.End() || (time >= c.duration && s.End() >= c.duration - 1e-3f);
    if (!covers) {
      if (!shot) before = &s;
    } else {
      before = shot ? shot : before;
      shot = &s;
    }
  }
  if (!shot) return view;
  CinematicPose pose = ShotPose(*shot, time, locate);
  view.active = true;
  if (shot->blend > 0.0f && time < shot->start + shot->blend) {
    const float k = ApplyCinematicEase(CinematicEase::Smooth,
                                       (time - shot->start) / shot->blend);
    // Glide from the shot before when it runs up to (or into) this one;
    // after a gap from the game camera, which only the renderer knows.
    if (before && before->End() >= shot->start - 0.05f)
      pose = MixPose(ShotPose(*before, std::min(time, before->End()), locate), pose, k);
    else
      view.weight = k;
  }
  if (c.returnBlend > 0.0f && time > c.duration - c.returnBlend)
    view.weight = std::min(
        view.weight, ApplyCinematicEase(CinematicEase::Smooth,
                                        (c.duration - time) / c.returnBlend));
  view.position = pose.position;
  view.target = pose.target;
  view.fov = pose.fov;
  view.roll = pose.roll;
  return view;
}

ScreenOverlay EvaluateCinematicOverlay(const Cinematic &c, float time) {
  ScreenOverlay o;
  if (c.letterbox) {
    const float in = time / kLetterboxTime;
    // A cinematic that leaves for another scene keeps its bars to the end.
    const float out = c.nextScene.empty() ? (c.duration - time) / kLetterboxTime : 1.0f;
    o.letterbox = ApplyCinematicEase(CinematicEase::Smooth, std::min(in, out));
  }
  for (const CinematicFade &f : c.fades) {
    if (f.start > time) break;
    const float t = f.duration > 0.0f ? (time - f.start) / f.duration : 1.0f;
    o.fade = glm::mix(f.from, f.to, std::clamp(t, 0.0f, 1.0f));
    o.fadeColor = f.color;
  }
  for (const CinematicSubtitle &s : c.subtitles)
    if (time >= s.start && time < s.start + s.duration) {
      o.speaker = s.speaker;
      o.subtitle = s.text;
    }
  return o;
}

bool SampleCinematicTrack(const CinematicObjectTrack &track, float time,
                          CinematicTransform &out) {
  const auto &keys = track.keys;
  if (keys.empty() || time < keys.front().time) return false;
  size_t i = 0;
  while (i + 1 < keys.size() && keys[i + 1].time <= time) ++i;
  out = keys[i].value;
  if (i + 1 == keys.size()) return true;
  const CinematicKey &a = keys[i], &b = keys[i + 1];
  const float t = ApplyCinematicEase(a.ease, (time - a.time) / (b.time - a.time));
  out.position = glm::mix(a.value.position, b.value.position, t);
  out.rotation = glm::mix(a.value.rotation, b.value.rotation, t);
  out.scale = glm::mix(a.value.scale, b.value.scale, t);
  return true;
}

void NormalizeCinematic(Cinematic &c) {
  c.duration = Fix(c.duration, 0.1f, kMaxTime, 5.0f);
  c.returnBlend = Fix(c.returnBlend, 0.0f, c.duration, 0.0f);
  c.nextFade = Fix(c.nextFade, 0.0f, 10.0f, 0.5f);
  const auto start = [](float &t) { t = Fix(t, 0.0f, kMaxTime, 0.0f); };
  const auto length = [](float &t, float fallback) { t = Fix(t, 0.0f, kMaxTime, fallback); };
  const auto ease = [](CinematicEase &e) {
    if (static_cast<int>(e) < 0 || static_cast<int>(e) > (int)CinematicEase::Step)
      e = CinematicEase::Smooth;
  };
  const auto pose = [](CinematicPose &p) {
    const CinematicPose fallback;
    Fix(p.position, fallback.position);
    Fix(p.target, fallback.target);
    p.fov = Fix(p.fov, 5.0f, 150.0f, fallback.fov);
    p.roll = Fix(p.roll, -3600.0f, 3600.0f, 0.0f);
  };
  for (auto &s : c.shots) {
    start(s.start);
    length(s.duration, 3.0f);
    s.duration = std::max(s.duration, 0.05f);
    pose(s.from);
    pose(s.to);
    ease(s.ease);
    s.blend = Fix(s.blend, 0.0f, s.duration, 0.0f);
    s.shake = Fix(s.shake, 0.0f, 10.0f, 0.0f);
  }
  for (auto &track : c.objects) {
    for (auto &k : track.keys) {
      start(k.time);
      Fix(k.value.position, glm::vec3(0.0f));
      Fix(k.value.rotation, glm::vec3(0.0f));
      Fix(k.value.scale, glm::vec3(1.0f));
      ease(k.ease);
    }
    std::stable_sort(track.keys.begin(), track.keys.end(),
                     [](const auto &a, const auto &b) { return a.time < b.time; });
    // Two keys at one time: the later one wins (no zero-length segment).
    std::vector<CinematicKey> unique;
    for (auto &k : track.keys) {
      if (!unique.empty() && k.time - unique.back().time < 1e-4f) unique.back() = k;
      else unique.push_back(k);
    }
    track.keys = std::move(unique);
  }
  for (auto &a : c.animations) {
    start(a.time);
    a.speed = Fix(a.speed, 0.0f, 100.0f, 1.0f);
  }
  for (auto &a : c.audio) {
    start(a.time);
    a.volume = Fix(a.volume, 0.0f, 4.0f, 1.0f);
  }
  for (auto &s : c.subtitles) {
    start(s.start);
    length(s.duration, 3.0f);
  }
  for (auto &f : c.fades) {
    start(f.start);
    length(f.duration, 1.0f);
    f.from = Fix(f.from, 0.0f, 1.0f, 0.0f);
    f.to = Fix(f.to, 0.0f, 1.0f, 0.0f);
    f.color = glm::clamp(f.color, glm::vec3(0.0f), glm::vec3(1.0f));
  }
  for (auto &e : c.events) start(e.time);
  const auto byStart = [](const auto &a, const auto &b) { return a.start < b.start; };
  const auto byTime = [](const auto &a, const auto &b) { return a.time < b.time; };
  std::stable_sort(c.shots.begin(), c.shots.end(), byStart);
  std::stable_sort(c.subtitles.begin(), c.subtitles.end(), byStart);
  std::stable_sort(c.fades.begin(), c.fades.end(), byStart);
  std::stable_sort(c.animations.begin(), c.animations.end(), byTime);
  std::stable_sort(c.audio.begin(), c.audio.end(), byTime);
  std::stable_sort(c.events.begin(), c.events.end(), byTime);
}

std::string CinematicToJson(const Cinematic &c) {
  json j = {{"format", "ilmeee.cinematic"}, {"version", 1},
            {"duration", c.duration},       {"scene", c.scene},
            {"playOnStart", c.playOnStart}, {"skippable", c.skippable},
            {"lockPlayer", c.lockPlayer},   {"letterbox", c.letterbox},
            {"hideUi", c.hideUi},           {"returnBlend", c.returnBlend},
            {"nextScene", c.nextScene},     {"nextFade", c.nextFade}};
  for (const char *key : {"shots", "objects", "animations", "audio", "subtitles",
                          "fades", "events"})
    j[key] = json::array();
  for (const auto &s : c.shots) {
    json shot = {{"name", s.name},   {"start", s.start}, {"duration", s.duration},
                 {"from", Pose(s.from)}, {"to", Pose(s.to)}, {"ease", EaseName(s.ease)},
                 {"blend", s.blend}, {"shake", s.shake}};
    if (s.track.IsSet()) {
      shot["track"] = Ref(s.track);
      shot["follow"] = s.follow;
    }
    j["shots"].push_back(std::move(shot));
  }
  for (const auto &t : c.objects) {
    json keys = json::array();
    for (const auto &k : t.keys)
      keys.push_back({{"time", k.time},
                      {"position", Vec(k.value.position)},
                      {"rotation", Vec(k.value.rotation)},
                      {"scale", Vec(k.value.scale)},
                      {"ease", EaseName(k.ease)}});
    j["objects"].push_back({{"object", Ref(t.object)}, {"keys", std::move(keys)}});
  }
  for (const auto &a : c.animations)
    j["animations"].push_back({{"time", a.time}, {"object", Ref(a.object)},
                               {"clip", a.clip}, {"loop", a.loop}, {"speed", a.speed}});
  for (const auto &a : c.audio)
    j["audio"].push_back({{"time", a.time}, {"clip", a.clip}, {"volume", a.volume}});
  for (const auto &s : c.subtitles)
    j["subtitles"].push_back({{"start", s.start}, {"duration", s.duration},
                              {"speaker", s.speaker}, {"text", s.text}});
  for (const auto &f : c.fades)
    j["fades"].push_back({{"start", f.start}, {"duration", f.duration}, {"from", f.from},
                          {"to", f.to}, {"color", Vec(f.color)}});
  for (const auto &e : c.events)
    j["events"].push_back({{"time", e.time}, {"message", e.message}, {"argument", e.argument}});
  // Invalid UTF-8 typed into a field must not make saving throw.
  return j.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
}

bool CinematicFromJson(const std::string &text, Cinematic &out, std::string *error) {
  try {
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) Bad("not a JSON object");
    if (const auto it = j.find("format");
        it != j.end() && *it != "ilmeee.cinematic")
      Bad("not an Ilmeee cinematic");
    if (Num(j, "version", 1) > 1)
      Bad("made by a newer engine (version " + j["version"].dump() + ")");
    Cinematic c;
    c.duration = Num(j, "duration", c.duration);
    c.scene = Str(j, "scene");
    c.playOnStart = Flag(j, "playOnStart", c.playOnStart);
    c.skippable = Flag(j, "skippable", c.skippable);
    c.lockPlayer = Flag(j, "lockPlayer", c.lockPlayer);
    c.letterbox = Flag(j, "letterbox", c.letterbox);
    c.hideUi = Flag(j, "hideUi", c.hideUi);
    c.returnBlend = Num(j, "returnBlend", c.returnBlend);
    c.nextScene = Str(j, "nextScene");
    c.nextFade = Num(j, "nextFade", c.nextFade);
    Each(j, "shots", [&](const json &i) {
      CinematicShot s;
      s.name = Str(i, "name");
      s.start = Num(i, "start", s.start);
      s.duration = Num(i, "duration", s.duration);
      s.from = Pose(i, "from", s.from);
      s.to = Pose(i, "to", s.from); // no "to": a still shot
      s.ease = Ease(i);
      s.blend = Num(i, "blend", s.blend);
      s.shake = Num(i, "shake", s.shake);
      s.track = Ref(i, "track");
      s.follow = Flag(i, "follow", s.follow);
      c.shots.push_back(std::move(s));
    });
    Each(j, "objects", [&](const json &i) {
      CinematicObjectTrack t;
      t.object = Ref(i, "object");
      if (!t.object.IsSet()) Bad("object is required");
      Each(i, "keys", [&](const json &k) {
        CinematicKey key;
        key.time = Num(k, "time", 0.0f);
        // Values left out keep those of the key before.
        if (!t.keys.empty()) key.value = t.keys.back().value;
        key.value.position = Vec(k, "position", key.value.position);
        key.value.rotation = Vec(k, "rotation", key.value.rotation);
        key.value.scale = Vec(k, "scale", key.value.scale);
        key.ease = Ease(k);
        t.keys.push_back(key);
      });
      c.objects.push_back(std::move(t));
    });
    Each(j, "animations", [&](const json &i) {
      CinematicAnimation a;
      a.time = Num(i, "time", 0.0f);
      a.object = Ref(i, "object");
      a.clip = Str(i, "clip");
      a.loop = Flag(i, "loop", a.loop);
      a.speed = Num(i, "speed", a.speed);
      c.animations.push_back(std::move(a));
    });
    Each(j, "audio", [&](const json &i) {
      c.audio.push_back({Num(i, "time", 0.0f), Str(i, "clip"), Num(i, "volume", 1.0f)});
    });
    Each(j, "subtitles", [&](const json &i) {
      c.subtitles.push_back({Num(i, "start", 0.0f), Num(i, "duration", 3.0f),
                             Str(i, "speaker"), Str(i, "text")});
    });
    Each(j, "fades", [&](const json &i) {
      const CinematicFade d;
      c.fades.push_back({Num(i, "start", d.start), Num(i, "duration", d.duration),
                         Num(i, "from", d.from), Num(i, "to", d.to),
                         Vec(i, "color", d.color)});
    });
    Each(j, "events", [&](const json &i) {
      c.events.push_back({Num(i, "time", 0.0f), Str(i, "message"), Str(i, "argument")});
    });
    NormalizeCinematic(c);
    out = std::move(c);
    return true;
  } catch (const std::exception &e) {
    if (error) *error = e.what();
    return false;
  }
}

bool LoadCinematic(const fs::path &file, Cinematic &out, std::string *error) {
  std::ifstream in(file, std::ios::binary);
  if (!in) {
    if (error) *error = "cannot open the file";
    return false;
  }
  std::ostringstream text;
  text << in.rdbuf();
  return CinematicFromJson(text.str(), out, error);
}

bool SaveCinematic(const fs::path &file, const Cinematic &c, std::string *error) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << CinematicToJson(c);
    out.flush();
    if (!out) {
      fs::remove(tmp, ec);
      if (error) *error = "cannot write the file";
      return false;
    }
  }
  fs::rename(tmp, file, ec);
  if (ec) {
    if (error) *error = ec.message();
    std::error_code ignored;
    fs::remove(tmp, ignored);
    return false;
  }
  return true;
}

bool IsCinematicPath(const std::string &path) {
  const std::string ext = kCinematicExtension;
  return path.size() > ext.size() &&
         path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
}

} // namespace ilmeee
