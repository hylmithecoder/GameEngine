#include "core_engine/CharacterAnimation.hpp"
#include "../../../vendor/nlohmann/json.hpp"
#include "core_engine/GltfModel.hpp"
#include "core_engine/PMXLoader.hpp"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace ilmeee {
namespace fs = std::filesystem;
using json = nlohmann::json;
namespace {
bool Finite(const glm::vec3 &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
float Seconds(float value) {
  return std::isfinite(value) ? std::clamp(value, 0.0f, 3600.0f) : 0.0f;
}
fs::path Utf8(const std::string &path) {
  return fs::path(std::u8string(path.begin(), path.end()));
}
} // namespace

// ---- blend shapes -----------------------------------------------------------

const char *MorphPanelName(MorphPanel panel) {
  switch (panel) {
  case MorphPanel::Eyebrow: return "eyebrow";
  case MorphPanel::Eye: return "eye";
  case MorphPanel::Mouth: return "mouth";
  default: return "other";
  }
}

std::vector<Morph> MorphsFromPmx(const pmx::PMXModel &model) {
  std::vector<Morph> out;
  std::vector<int> index(model.morphs.size(), -1); // file index -> out index
  const auto base = [](const pmx::PMXMorph &source, size_t i) {
    Morph m;
    m.name = !source.nameJP.empty() ? source.nameJP : source.nameEN;
    if (m.name.empty()) m.name = "Morph " + std::to_string(i);
    if (source.nameEN != m.name) m.altName = source.nameEN;
    m.panel = source.panel >= 1 && source.panel <= 3
                  ? static_cast<MorphPanel>(source.panel) : MorphPanel::Other;
    return m;
  };
  // Leaves first: a group may come before the morphs it drives.
  for (size_t i = 0; i < model.morphs.size(); ++i) {
    const auto &source = model.morphs[i];
    Morph m = base(source, i);
    // Left-handed file space -> engine space: negate Z, as for the vertices
    // (and mirror the rotations like the VMD loader does).
    for (const auto &v : source.vertices)
      if (Finite(v.offset))
        m.vertices.push_back({v.vertex, {v.offset.x, v.offset.y, -v.offset.z}, {}, {}});
    for (const auto &v : source.uvs)
      if (std::isfinite(v.offset.x) && std::isfinite(v.offset.y))
        m.vertices.push_back({v.vertex, {}, {}, v.offset});
    for (const auto &b : source.bones) {
      const glm::quat q(b.rotation.w, -b.rotation.x, -b.rotation.y, b.rotation.z);
      const float length = glm::length(q);
      if (!Finite(b.translation) || !std::isfinite(length)) continue;
      m.bones.push_back({b.bone, {b.translation.x, b.translation.y, -b.translation.z},
                         length > 1e-6f ? q / length : glm::quat(1, 0, 0, 0)});
    }
    if (m.vertices.empty() && m.bones.empty()) continue;
    index[i] = static_cast<int>(out.size());
    out.push_back(std::move(m));
  }
  for (size_t i = 0; i < model.morphs.size(); ++i) {
    if (model.morphs[i].groups.empty()) continue;
    Morph m = base(model.morphs[i], i);
    for (const auto &g : model.morphs[i].groups)
      if (g.morph >= 0 && size_t(g.morph) < index.size() && index[g.morph] >= 0 &&
          std::isfinite(g.weight))
        m.parts.push_back({index[g.morph], g.weight});
    if (!m.parts.empty()) out.push_back(std::move(m));
  }
  return out;
}

std::vector<Morph> MorphsFromGltf(const std::vector<gltf::MorphTarget> &targets) {
  std::vector<Morph> out;
  for (const auto &target : targets) {
    Morph m;
    m.name = target.name.empty() ? "Morph " + std::to_string(out.size()) : target.name;
    for (size_t i = 0; i < target.positionDeltas.size(); ++i) {
      const glm::vec3 normal =
          i < target.normalDeltas.size() ? target.normalDeltas[i] : glm::vec3(0.0f);
      const glm::vec3 &position = target.positionDeltas[i];
      if ((position == glm::vec3(0.0f) && normal == glm::vec3(0.0f)) ||
          !Finite(position) || !Finite(normal))
        continue;
      m.vertices.push_back({static_cast<uint32_t>(i), position, normal, {}});
    }
    if (!m.vertices.empty()) out.push_back(std::move(m));
  }
  return out;
}

int FindMorph(const std::vector<Morph> &morphs, const std::string &name) {
  if (name.empty()) return -1;
  for (size_t i = 0; i < morphs.size(); ++i)
    if (morphs[i].name == name) return static_cast<int>(i);
  // English names are often copied between morphs; guessing would move the
  // wrong part of the face.
  int found = -1;
  for (size_t i = 0; i < morphs.size(); ++i)
    if (morphs[i].altName == name) {
      if (found >= 0) return -1;
      found = static_cast<int>(i);
    }
  return found;
}

const char *MorphHint(const std::string &name) {
  static const std::unordered_map<std::string, const char *> hints = {
      {"まばたき", "blink"}, {"笑い", "smiling eyes"}, {"ウィンク", "wink left, smiling"},
      {"ウィンク右", "wink right, smiling"}, {"ウィンク２", "wink left"},
      {"ウィンク２右", "wink right"}, {"びっくり", "surprised, wide eyes"},
      {"びっくり右", "wide right eye"}, {"びっくり左", "wide left eye"},
      {"じと目", "half-closed, unimpressed eyes"}, {"怒り目", "angry eyes"},
      {"怒り目２", "angry eyes 2"}, {"悲しむ", "sad eyes"}, {"喜び", "joyful eyes"},
      {"眼角下", "drooping eye corners"}, {"下眼上", "lower eyelid up"},
      {"真面目", "serious eyebrows"}, {"困る", "troubled eyebrows"},
      {"にこり", "cheerful eyebrows"}, {"怒り", "angry eyebrows"},
      {"上", "eyebrows up"}, {"下", "eyebrows down"}, {"上左", "left eyebrow up"},
      {"上右", "right eyebrow up"}, {"あ", "mouth a"}, {"い", "mouth i"},
      {"う", "mouth u"}, {"え", "mouth e"}, {"お", "mouth o"},
      {"ワ", "open smile"}, {"ワ２", "open smile 2"}, {"□", "square mouth, shout"},
      {"▲", "triangle mouth"}, {"にやり", "smirk"}, {"にやり２", "one-sided smirk"},
      {"口角上げ", "mouth corners up"}, {"口角下げ", "mouth corners down"},
      {"口横広げ", "mouth wider"}, {"口横狭め", "mouth narrower"},
      {"口上", "mouth higher"}, {"口下", "mouth lower"},
      {"口左", "mouth to the left"}, {"口右", "mouth to the right"}};
  const auto it = hints.find(name);
  return it == hints.end() ? "" : it->second;
}

void AccumulateMorphs(const std::vector<Morph> &morphs,
                      const std::vector<float> &weights, size_t vertexCount,
                      size_t boneCount, MorphOffsets &out) {
  for (const uint32_t v : out.touched) {
    if (v >= out.positions.size()) continue;
    out.positions[v] = out.normals[v] = glm::vec3(0.0f);
    out.uvs[v] = glm::vec2(0.0f);
  }
  out.touched.clear();
  out.bones.clear();
  const size_t count = std::min(morphs.size(), weights.size());
  std::vector<float> total(weights.begin(), weights.begin() + count);
  for (size_t i = 0; i < count; ++i)
    if (weights[i] != 0.0f)
      for (const auto &[part, factor] : morphs[i].parts)
        if (part >= 0 && size_t(part) < count) total[part] += weights[i] * factor;
  for (size_t i = 0; i < count; ++i) {
    const float weight = total[i];
    if (std::abs(weight) < 1e-5f) continue;
    if (!morphs[i].vertices.empty() && out.positions.size() != vertexCount) {
      out.positions.assign(vertexCount, glm::vec3(0.0f));
      out.normals.assign(vertexCount, glm::vec3(0.0f));
      out.uvs.assign(vertexCount, glm::vec2(0.0f));
    }
    for (const auto &d : morphs[i].vertices) {
      if (d.vertex >= vertexCount) continue;
      out.positions[d.vertex] += d.position * weight;
      out.normals[d.vertex] += d.normal * weight;
      out.uvs[d.vertex] += d.uv * weight;
      out.touched.push_back(d.vertex); // repeats are harmless
    }
    for (const auto &b : morphs[i].bones) {
      if (b.bone < 0 || size_t(b.bone) >= boneCount) continue;
      if (out.bones.empty()) out.bones.assign(boneCount, {});
      BoneTransform &bone = out.bones[b.bone];
      bone.translation += b.translation * weight;
      bone.rotation = glm::normalize(
          bone.rotation * glm::slerp(glm::quat(1, 0, 0, 0), b.rotation,
                                     std::clamp(weight, 0.0f, 1.0f)));
    }
  }
}

// ---- expression presets -----------------------------------------------------

const ExpressionPreset *ExpressionSet::Find(const std::string &name) const {
  for (const auto &e : expressions)
    if (e.name == name) return &e;
  return nullptr;
}
ExpressionPreset *ExpressionSet::Find(const std::string &name) {
  return const_cast<ExpressionPreset *>(std::as_const(*this).Find(name));
}

bool IsExpressionPath(const std::string &path) {
  return fs::path(path).extension() == kExpressionExtension;
}

bool ValidateExpressions(const ExpressionSet &set, std::string &error) {
  error.clear();
  const auto fail = [&](const std::string &why) { error = why; return false; };
  if (set.expressions.size() > 256) return fail("More than 256 expressions");
  std::unordered_set<std::string> names;
  for (const auto &e : set.expressions) {
    if (e.name.empty() || e.name.size() > 128)
      return fail("An expression needs a name of at most 128 bytes");
    if (!names.insert(e.name).second)
      return fail("Two expressions are called '" + e.name + "'");
    if (e.morphs.size() > 1024) return fail("'" + e.name + "' has too many blend shapes");
    std::unordered_set<std::string> morphs;
    for (const auto &[morph, weight] : e.morphs) {
      if (morph.empty() || morph.size() > 1024 || !morphs.insert(morph).second)
        return fail("'" + e.name + "' lists a blend shape twice or without a name");
      if (!std::isfinite(weight) || weight < 0 || weight > 1)
        return fail("'" + e.name + "': blend shape weights must be 0..1");
    }
  }
  return true;
}

bool LoadExpressions(const std::string &path, ExpressionSet &out, std::string &error) {
  try {
    const fs::path file = Utf8(path);
    std::error_code ec;
    const auto size = fs::file_size(file, ec);
    if (ec) throw std::runtime_error("file not found");
    if (size > 4 * 1024 * 1024) throw std::runtime_error("file is larger than 4 MB");
    std::ifstream in(file, std::ios::binary);
    const json j = json::parse(in);
    if (j.at("format") != "IlmeeeExpressions" || j.at("version") != 1)
      throw std::runtime_error("made by a newer engine or not an expression file");
    ExpressionSet set;
    for (const auto &item : j.at("expressions")) {
      ExpressionPreset preset;
      preset.name = item.at("name").get<std::string>();
      for (const auto &m : item.at("morphs"))
        preset.morphs.push_back({m.at("name").get<std::string>(), m.at("weight").get<float>()});
      set.expressions.push_back(std::move(preset));
    }
    std::string problem;
    if (!ValidateExpressions(set, problem)) throw std::runtime_error(problem);
    out = std::move(set);
    error.clear();
    return true;
  } catch (const std::exception &e) {
    error = "Cannot load expressions " + path + ": " + e.what();
    return false;
  }
}

bool SaveExpressions(const std::string &path, const ExpressionSet &set, std::string &error) {
  if (!ValidateExpressions(set, error)) return false;
  try {
    // A list, not an object: keeps the order the user gave the blend shapes.
    json items = json::array();
    for (const auto &e : set.expressions) {
      json morphs = json::array();
      for (const auto &[name, weight] : e.morphs)
        morphs.push_back({{"name", name}, {"weight", std::round(weight * 10000.0) / 10000.0}});
      items.push_back({{"name", e.name}, {"morphs", std::move(morphs)}});
    }
    const json j = {{"format", "IlmeeeExpressions"}, {"version", 1}, {"expressions", items}};
    const fs::path target = Utf8(path), temp = Utf8(path + ".tmp");
    if (!target.parent_path().empty()) fs::create_directories(target.parent_path());
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << j.dump(2, ' ', false, json::error_handler_t::replace) << '\n';
    out.close();
    if (!out) throw std::runtime_error("cannot write the file");
    fs::rename(temp, target);
    error.clear();
    return true;
  } catch (const std::exception &e) {
    error = "Cannot save expressions " + path + ": " + e.what();
    return false;
  }
}

ExpressionSet StarterExpressions(const std::vector<Morph> &morphs) {
  struct Recipe {
    const char *name;
    // Alternatives for one part of the face; the first the model has is used.
    std::vector<std::vector<std::pair<const char *, float>>> parts;
  };
  const std::vector<Recipe> recipes = {
      {"senang", {{{"にこり", 1.0f}}, {{"笑い", 0.6f}}, {{"口角上げ", 1.0f}, {"にやり", 1.0f}}}},
      {"sedih", {{{"困る", 1.0f}}, {{"悲しむ", 1.0f}}, {{"口角下げ", 1.0f}}}},
      {"marah", {{{"怒り", 1.0f}}, {{"怒り目", 1.0f}}, {{"口角下げ", 0.8f}}, {{"い", 0.25f}}}},
      {"takut", {{{"困る", 1.0f}}, {{"びっくり", 0.9f}}, {{"口角下げ", 0.8f}}, {{"お", 0.45f}, {"あ", 0.35f}}}},
      {"kaget", {{{"上", 1.0f}}, {{"びっくり", 1.0f}}, {{"あ", 0.7f}, {"お", 0.7f}}}},
  };
  ExpressionSet set;
  for (const auto &recipe : recipes) {
    ExpressionPreset preset{recipe.name, {}};
    for (const auto &part : recipe.parts)
      for (const auto &[morph, weight] : part)
        if (FindMorph(morphs, morph) >= 0) {
          preset.morphs.push_back({morph, weight});
          break;
        }
    if (preset.morphs.size() >= 2) set.expressions.push_back(std::move(preset));
  }
  if (!set.expressions.empty())
    set.expressions.insert(set.expressions.begin(), ExpressionPreset{"netral", {}});
  return set;
}

// ---- face layer -------------------------------------------------------------

float ApplyFaceEasing(FaceEasing easing, float t) {
  t = std::isfinite(t) ? std::clamp(t, 0.0f, 1.0f) : 1.0f;
  switch (easing) {
  case FaceEasing::EaseIn: return t * t;
  case FaceEasing::EaseOut: return t * (2 - t);
  case FaceEasing::EaseInOut: return t * t * (3 - 2 * t);
  default: return t;
  }
}

void FaceLayer::Reset(const std::vector<Morph> &morphs, const FaceComponent &face) {
  const std::vector<float> before = weights_;
  channels_.assign(morphs.size(), {});
  weights_.assign(morphs.size(), 0.0f);
  expression_.clear();
  for (const auto &[name, weight] : face.weights)
    if (const int i = FindMorph(morphs, name); i >= 0 && std::isfinite(weight))
      weights_[i] = channels_[i].base = std::clamp(weight, 0.0f, 1.0f);
  for (size_t i = 0; i < weights_.size(); ++i)
    dirty_ |= weights_[i] != (i < before.size() ? before[i] : 0.0f);
}

bool FaceLayer::Blend(int morph, float weight, float duration, FaceEasing easing) {
  if (morph < 0 || size_t(morph) >= channels_.size() || !std::isfinite(weight)) return false;
  weight = std::clamp(weight, 0.0f, 1.0f);
  Channel &c = channels_[morph];
  // Asked again every frame: the running transition goes on.
  if (duration > 0 && c.time < c.duration && c.to == weight) {
    c.expression = false;
    return true;
  }
  c.from = weights_[morph];
  c.to = weight;
  c.time = 0;
  c.duration = Seconds(duration);
  c.easing = easing;
  c.expression = false;
  if (c.duration <= 0 && weights_[morph] != weight) {
    weights_[morph] = weight;
    dirty_ = true;
  }
  return true;
}

int FaceLayer::Express(const std::vector<Morph> &morphs, const ExpressionPreset &preset,
                       float duration, FaceEasing easing) {
  std::vector<float> target(channels_.size(), -1.0f);
  int matched = 0;
  for (const auto &[name, weight] : preset.morphs)
    if (const int i = FindMorph(morphs, name); i >= 0 && size_t(i) < target.size()) {
      target[i] = weight;
      ++matched;
    }
  for (size_t i = 0; i < channels_.size(); ++i) {
    if (target[i] >= 0) {
      Blend(static_cast<int>(i), target[i], duration, easing);
      channels_[i].expression = true;
    } else if (channels_[i].expression) {
      Blend(static_cast<int>(i), channels_[i].base, duration, easing);
    }
  }
  expression_ = preset.name;
  return matched;
}

void FaceLayer::Clear(float duration, FaceEasing easing) {
  for (size_t i = 0; i < channels_.size(); ++i)
    Blend(static_cast<int>(i), channels_[i].base, duration, easing);
  expression_.clear();
}

void FaceLayer::Update(float dt) {
  dt = Seconds(dt);
  for (size_t i = 0; i < channels_.size(); ++i) {
    Channel &c = channels_[i];
    if (c.time >= c.duration) continue;
    c.time = std::min(c.time + dt, c.duration);
    const float t = ApplyFaceEasing(c.easing, c.time / c.duration);
    const float weight = c.time >= c.duration ? c.to : c.from + (c.to - c.from) * t;
    if (weight == weights_[i]) continue;
    weights_[i] = weight;
    dirty_ = true;
  }
}

float FaceLayer::Weight(int morph) const {
  return morph >= 0 && size_t(morph) < weights_.size() ? weights_[morph] : 0.0f;
}
bool FaceLayer::Blending() const {
  return std::any_of(channels_.begin(), channels_.end(),
                     [](const Channel &c) { return c.time < c.duration; });
}

// ---- body layer -------------------------------------------------------------

LocalPose SamplePose(const std::vector<SkeletonBone> &bones, const AnimationClip &clip,
                     float time) {
  std::unordered_map<std::string, const BoneTrack *> tracks;
  for (const auto &track : clip.tracks) tracks[track.bone] = &track;
  LocalPose pose(bones.size());
  if (!tracks.empty())
    for (size_t i = 0; i < bones.size(); ++i)
      if (const auto it = tracks.find(bones[i].name); it != tracks.end())
        pose[i] = SampleBone(*it->second, time);
  return pose;
}

LocalPose BlendPoses(const LocalPose &from, const LocalPose &to, float amount) {
  if (from.size() != to.size() || amount >= 1) return to;
  LocalPose out(to.size());
  for (size_t i = 0; i < to.size(); ++i) {
    out[i].translation = glm::mix(from[i].translation, to[i].translation, amount);
    out[i].rotation = glm::normalize(glm::slerp(from[i].rotation, to[i].rotation, amount));
    out[i].scale = glm::mix(from[i].scale, to[i].scale, amount);
  }
  return out;
}

AnimationClip PoseClip(const std::vector<SkeletonBone> &bones, const LocalPose &pose) {
  AnimationClip clip;
  clip.duration = 1;
  const size_t count = std::min(bones.size(), pose.size());
  clip.tracks.reserve(count);
  for (size_t i = 0; i < count; ++i)
    clip.tracks.push_back({bones[i].name, {{0, pose[i]}}});
  return clip;
}

size_t MatchingTracks(const std::vector<SkeletonBone> &bones, const AnimationClip &clip) {
  std::unordered_set<std::string> names;
  for (const auto &bone : bones) names.insert(bone.name);
  size_t count = 0;
  for (const auto &track : clip.tracks) count += names.count(track.bone);
  return count;
}

float BodyLayer::Eased() const {
  const float t = Blend();
  return t * t * (3 - 2 * t); // zero slope at both ends, like the controller
}

void BodyLayer::Play(std::shared_ptr<const AnimationClip> clip, const std::string &name,
                     bool loop, float fade, LocalPose shown) {
  if (!clip) return;
  if (current_.clip && name_ == name && !finished_) {
    current_.loop = loop;
    return;
  }
  // A clip that was fully visible keeps moving while it fades out; a blend
  // that gets interrupted continues from the pose on screen.
  if (current_.clip && time_ >= fade_) {
    previous_ = current_;
    from_.clear();
  } else {
    previous_ = {};
    from_ = std::move(shown);
  }
  current_ = {std::move(clip), 0.0f, loop};
  name_ = name;
  finished_ = false;
  fade_ = Seconds(fade);
  time_ = 0;
}

void BodyLayer::Stop(float fade, LocalPose shown) {
  if (!current_.clip) return;
  *this = {};
  from_ = std::move(shown);
  fade_ = Seconds(fade);
}

LocalPose BodyLayer::Update(const std::vector<SkeletonBone> &bones, float dt, bool &finished) {
  finished = false;
  if (!current_.clip) return {};
  dt = Seconds(dt);
  const auto advance = [&](Track &track) {
    track.time = AnimationTime(track.time + dt, track.clip->duration, track.loop);
  };
  advance(current_);
  if (!current_.loop && !finished_ && current_.time >= current_.clip->duration)
    finished = finished_ = true;
  pose_ = SamplePose(bones, *current_.clip, current_.time);
  if (time_ < fade_) {
    time_ = std::min(time_ + dt, fade_);
    if (previous_.clip) {
      advance(previous_);
      from_ = SamplePose(bones, *previous_.clip, previous_.time);
    }
    pose_ = BlendPoses(from_, pose_, Eased());
  }
  if (time_ >= fade_) {
    previous_ = {};
    from_.clear();
  }
  return pose_;
}

LocalPose BodyLayer::Return(const LocalPose &target, float dt) {
  time_ = std::min(time_ + Seconds(dt), fade_);
  pose_ = BlendPoses(from_, target, Eased());
  if (time_ >= fade_) {
    const LocalPose last = std::move(pose_);
    *this = {};
    return last;
  }
  return pose_;
}

} // namespace ilmeee
