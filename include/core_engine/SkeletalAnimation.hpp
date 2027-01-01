#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <string>
#include <utility>
#include <vector>
#include <array>

namespace ilmeee {

struct AnimationComponent {
  bool enabled = false;
  std::string clip;
  float speed = 1.0f;
  bool loop = true;
  std::string controller; // optional locomotion asset; takes precedence over clip
};

// Saved face of a character (scene v1.24): its expression presets and the
// blend shapes it starts with. See CharacterAnimation.hpp.
struct FaceComponent {
  std::string expressions; // project-relative .ilmeeeexpressions, "" = none
  std::vector<std::pair<std::string, float>> weights; // blend shape, 0..1
  bool Empty() const { return expressions.empty() && weights.empty(); }
  bool operator==(const FaceComponent &) const = default;
};

struct BoneTransform {
  glm::vec3 translation{0};
  glm::quat rotation{1, 0, 0, 0};
  glm::vec3 scale{1};
};
struct BoneKeyframe {
  float time = 0;
  BoneTransform value;
  // Incoming VMD Bezier curves: X, Y, Z translation, then rotation.
  std::array<glm::vec4, 4> curves{{{0,0,1,1}, {0,0,1,1}, {0,0,1,1}, {0,0,1,1}}};
};
struct BoneTrack {
  std::string bone;
  std::vector<BoneKeyframe> keys;
};
struct AnimationClip {
  std::string name = "New Animation";
  float duration = 3.0f;
  float fps = 30.0f;
  std::vector<BoneTrack> tracks;
};
struct SkeletonBone {
  std::string name;
  int parent = -1;
  glm::vec3 bindPosition{0}; // model-space, right-handed
  // Second name (PMX English) used only for name matching, e.g. spring bone
  // auto setup on rigs whose Japanese names are abbreviations.
  std::string altName;
};

bool ValidateAnimation(const AnimationClip &clip, std::string &error);
bool LoadAnimationClip(const std::string &path, AnimationClip &out,
                       std::string &error);
bool LoadVmdAnimation(const std::string &path, AnimationClip &out,
                      std::string &error);
bool IsAnimationPath(const std::string &path);
bool SaveAnimationClip(const std::string &path, const AnimationClip &clip,
                       std::string &error);
BoneTransform SampleBone(const BoneTrack &track, float time);
void SetBoneKey(AnimationClip &clip, const std::string &bone,
                const BoneKeyframe &key);
bool DeleteBoneKey(AnimationClip &clip, const std::string &bone, float time);
float AnimationTime(float time, float duration, bool loop);
// Model-space bone frames for a clip pose. Bind orientation is identity, so
// a frame's rotation is the accumulated pose rotation. Handles parents
// stored after their children; rejects cycles and bad links.
bool EvaluateSkeletonPose(const std::vector<SkeletonBone> &bones,
                          const AnimationClip &clip, float time,
                          std::vector<glm::mat4> &world,
                          const std::vector<BoneTransform> *extra = nullptr);
// Turns (possibly physics-modified) frames into skinning matrices.
void BuildSkinMatrices(const std::vector<SkeletonBone> &bones,
                       const std::vector<glm::mat4> &world,
                       std::vector<glm::mat4> &skinMatrices,
                       std::vector<glm::vec3> &positions);
// EvaluateSkeletonPose + BuildSkinMatrices.
bool EvaluateSkeleton(const std::vector<SkeletonBone> &bones,
                      const AnimationClip &clip, float time,
                      std::vector<glm::mat4> &skinMatrices,
                      std::vector<glm::vec3> &positions);
glm::vec3 SkinPosition(const glm::vec3 &position, const glm::ivec4 &joints,
                       const glm::vec4 &weights,
                       const std::vector<glm::mat4> &matrices);
glm::vec3 SkinNormal(const glm::vec3 &normal, const glm::ivec4 &joints,
                     const glm::vec4 &weights,
                     const std::vector<glm::mat4> &matrices);
// Shares the weighted matrix between position and normal evaluation.
void SkinVertex(const glm::vec3 &position, const glm::vec3 &normal,
                const glm::ivec4 &joints, const glm::vec4 &weights,
                const std::vector<glm::mat4> &matrices,
                glm::vec3 &outPosition, glm::vec3 &outNormal);
// A small editable loop, using standard PMX/Japanese and common English names.
AnimationClip MakeBreathingClip(const std::vector<SkeletonBone> &bones,
                                float modelHeight);
} // namespace ilmeee
