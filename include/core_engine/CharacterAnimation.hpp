#pragma once
// A character's face and body as two independent layers:
//   FaceLayer  blend shape (morph) weights, their transitions and the current
//              expression. Applied to the vertices before skinning.
//   BodyLayer  a clip played by a script or the Character panel, with
//              crossfades. It covers the object's Animation component
//              (clip / controller) until it is stopped.
// CPU only and free of the renderer: unit-tested in TestCharacterAnimation.
#include "SkeletalAnimation.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace pmx {
struct PMXModel;
}
namespace ilmeee::gltf {
struct MorphTarget;
}

namespace ilmeee {

// ---- blend shapes -----------------------------------------------------------

enum class MorphPanel : int { Other = 0, Eyebrow = 1, Eye = 2, Mouth = 3 };
const char *MorphPanelName(MorphPanel panel);

// One blend shape. Offsets are in engine space (right-handed).
struct Morph {
  std::string name;
  std::string altName; // PMX English name
  MorphPanel panel = MorphPanel::Other;
  struct VertexDelta {
    uint32_t vertex = 0;
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f};
    glm::vec2 uv{0.0f};
  };
  struct BoneDelta {
    int bone = -1;
    glm::vec3 translation{0.0f};
    glm::quat rotation{1, 0, 0, 0};
  };
  std::vector<VertexDelta> vertices;
  std::vector<BoneDelta> bones;
  // Group morphs: other morphs driven along, {index, factor}. Never a group.
  std::vector<std::pair<int, float>> parts;
};
// Morphs that change nothing the engine draws (material, physics impulse) are
// left out.
std::vector<Morph> MorphsFromPmx(const pmx::PMXModel &model);
std::vector<Morph> MorphsFromGltf(const std::vector<gltf::MorphTarget> &targets);
// By name; else by English name when exactly one morph has it. -1: none.
int FindMorph(const std::vector<Morph> &morphs, const std::string &name);
// English gloss of the usual MMD names ("びっくり" -> "surprised eyes"), ""
// for others. For people (and agents) who do not read Japanese.
const char *MorphHint(const std::string &name);

// What the current weights add to the model, per vertex / per bone.
struct MorphOffsets {
  std::vector<glm::vec3> positions, normals;
  std::vector<glm::vec2> uvs;
  std::vector<uint32_t> touched; // vertices that are not zero
  std::vector<BoneTransform> bones; // empty: no bone morph is active
  bool Active() const { return !touched.empty() || !bones.empty(); }
};
void AccumulateMorphs(const std::vector<Morph> &morphs,
                      const std::vector<float> &weights, size_t vertexCount,
                      size_t boneCount, MorphOffsets &out);

// ---- expression presets -----------------------------------------------------

inline constexpr const char *kExpressionExtension = ".ilmeeeexpressions";
inline constexpr const char *kExpressionFolder = "assets/expressions";
inline constexpr const char *kAnimationFolder = "assets/animations";

struct ExpressionPreset {
  std::string name;
  std::vector<std::pair<std::string, float>> morphs; // blend shape, 0..1
  bool operator==(const ExpressionPreset &) const = default;
};
struct ExpressionSet {
  std::vector<ExpressionPreset> expressions;
  const ExpressionPreset *Find(const std::string &name) const;
  ExpressionPreset *Find(const std::string &name);
};
bool IsExpressionPath(const std::string &path);
bool ValidateExpressions(const ExpressionSet &set, std::string &error);
bool LoadExpressions(const std::string &path, ExpressionSet &out, std::string &error);
bool SaveExpressions(const std::string &path, const ExpressionSet &set, std::string &error);
// netral, senang, sedih, marah, takut, kaget from the usual MMD morph names;
// only the ones this model has something for.
ExpressionSet StarterExpressions(const std::vector<Morph> &morphs);

// ---- face layer -------------------------------------------------------------

// Values are part of the script ABI (CharacterGameObject::Easing).
enum class FaceEasing : int { Linear = 0, EaseIn = 1, EaseOut = 2, EaseInOut = 3 };
inline constexpr const char *kFaceEasingNames[] = {"linear", "easeIn", "easeOut",
                                                   "easeInOut"};
float ApplyFaceEasing(FaceEasing easing, float t);

class FaceLayer {
public:
  // Back to the saved face, transitions and expression forgotten.
  void Reset(const std::vector<Morph> &morphs, const FaceComponent &face);
  // `duration` seconds from the weight shown now; 0 = at once. False for an
  // unknown index or a weight that is not a number; weights are clamped 0..1.
  bool Blend(int morph, float weight, float duration, FaceEasing easing);
  // Blends to `preset`. Morphs of the previous expression that it does not
  // use return to the saved face; morphs only driven by Blend (lip sync, a
  // blink) are left alone. Returns how many of its morphs the model has.
  int Express(const std::vector<Morph> &morphs, const ExpressionPreset &preset,
              float duration, FaceEasing easing);
  // Every morph back to the saved face.
  void Clear(float duration, FaceEasing easing);
  // Advances the transitions.
  void Update(float deltaSeconds);

  float Weight(int morph) const;
  const std::vector<float> &Weights() const { return weights_; }
  const std::string &Expression() const { return expression_; }
  bool Blending() const;
  // Weights differ from what was last applied to the mesh.
  bool Dirty() const { return dirty_; }
  void Applied() { dirty_ = false; }

private:
  struct Channel {
    float base = 0, from = 0, to = 0, time = 0, duration = 0;
    FaceEasing easing = FaceEasing::Linear;
    bool expression = false; // last set by Express
  };
  std::vector<Channel> channels_;
  std::vector<float> weights_;
  std::string expression_;
  bool dirty_ = false;
};

// ---- body layer -------------------------------------------------------------

using LocalPose = std::vector<BoneTransform>; // one per bone
LocalPose SamplePose(const std::vector<SkeletonBone> &bones,
                     const AnimationClip &clip, float time);
LocalPose BlendPoses(const LocalPose &from, const LocalPose &to, float amount);
// A one-key clip that shows `pose`.
AnimationClip PoseClip(const std::vector<SkeletonBone> &bones, const LocalPose &pose);
// Bones of the skeleton that `clip` moves.
size_t MatchingTracks(const std::vector<SkeletonBone> &bones, const AnimationClip &clip);

class BodyLayer {
public:
  // Plays `clip`, blending over `fade` seconds from `shown` (the pose on
  // screen). `name` is what Clip() reports. When that clip already plays it
  // just goes on (so calling it every frame is fine), with the new loop flag.
  void Play(std::shared_ptr<const AnimationClip> clip, const std::string &name,
            bool loop, float fade, LocalPose shown);
  // Gives the body back to the Animation component over `fade` seconds.
  void Stop(float fade, LocalPose shown);
  void Reset() { *this = {}; }

  // A clip owns the body (also when it is over and holds its last frame).
  bool Active() const { return current_.clip != nullptr; }
  bool Finished() const { return finished_; }
  // Blending back to the Animation component after Stop.
  bool Returning() const { return !current_.clip && time_ < fade_; }
  const std::string &Clip() const { return name_; }
  float Time() const { return current_.time; }
  float Length() const { return current_.clip ? current_.clip->duration : 0.0f; }
  bool Loops() const { return current_.loop; }
  // 0..1, 1 = no crossfade is running.
  float Blend() const { return time_ < fade_ ? time_ / fade_ : 1.0f; }

  // Active(): the pose to show. `finished` is set on the frame a clip that
  // does not loop reaches its end.
  LocalPose Update(const std::vector<SkeletonBone> &bones, float deltaSeconds,
                   bool &finished);
  // Returning(): `target` is what the Animation component shows.
  LocalPose Return(const LocalPose &target, float deltaSeconds);
  // The last pose Update gave.
  const LocalPose &Pose() const { return pose_; }

private:
  struct Track {
    std::shared_ptr<const AnimationClip> clip;
    float time = 0;
    bool loop = false;
  };
  float Eased() const;
  Track current_, previous_; // previous_ keeps moving while it fades out
  std::string name_;
  LocalPose from_; // used when there is no previous_ clip
  LocalPose pose_;
  float fade_ = 0, time_ = 0;
  bool finished_ = false;
};

} // namespace ilmeee
