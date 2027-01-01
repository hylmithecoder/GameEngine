#include "core_engine/SceneFlow.hpp"
#include "core_engine/SceneRenderer.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>

bool SceneRenderer::SetMesh3DAnimationPose(size_t index,
                                         const ilmeee::AnimationClip &clip,
                                         float time, float physicsDelta) {
  if (index >= meshes3d.size() || device == VK_NULL_HANDLE) return false;
  auto &mesh = meshes3d[index];
  if (mesh.skinVertices.empty() || mesh.vertexMemory == VK_NULL_HANDLE) return false;
  std::vector<glm::mat4> world, matrices;
  std::vector<glm::vec3> positions;
  // The face layer: applied under whatever pose the body has.
  if (mesh.face.Dirty()) {
    ilmeee::AccumulateMorphs(mesh.morphs, mesh.face.Weights(), mesh.skinVertices.size(),
                             mesh.skeleton.size(), mesh.morphOffsets);
    mesh.face.Applied();
  }
  const auto &morph = mesh.morphOffsets;
  const bool morphVertices = !morph.touched.empty();
  if (!ilmeee::EvaluateSkeletonPose(mesh.skeleton, clip, time, world,
                                    morph.bones.empty() ? nullptr : &morph.bones)) {
    mesh.animationError = "Invalid bone hierarchy or pose";
    return false;
  }
  const bool physics = physicsDelta >= 0 &&
      ilmeee::ApplySpringBones(mesh.skeleton, mesh.springBones, mesh.springRuntime,
                               GetMesh3DWorldModel(index), physicsDelta, world);
  ilmeee::BuildSkinMatrices(mesh.skeleton, world, matrices, positions);
  auto &vertices = mesh.skinnedVertices;
  vertices.resize(mesh.skinVertices.size());
  glm::vec3 minimum(std::numeric_limits<float>::max());
  glm::vec3 maximum(-std::numeric_limits<float>::max());
  const bool rigid = mesh.skeleton.empty(); // blend shapes on a model without bones
  for (size_t i = 0; i < vertices.size(); ++i) {
    const auto &v = mesh.skinVertices[i];
    glm::vec3 position(v.position.x, v.position.y, -v.position.z);
    glm::vec3 normal(v.normal.x, v.normal.y, -v.normal.z);
    const glm::ivec4 joints(v.boneIndices[0], v.boneIndices[1],
                            v.boneIndices[2], v.boneIndices[3]);
    const glm::vec4 weights(v.boneWeights[0], v.boneWeights[1],
                            v.boneWeights[2], v.boneWeights[3]);
    auto &out = vertices[i];
    out.uv = v.uv;
    if (morphVertices) {
      position += morph.positions[i];
      normal += morph.normals[i];
      out.uv += morph.uvs[i];
    }
    if (rigid) {
      const float length = glm::length(normal);
      out.pos = position;
      out.normal = length > 1e-6f ? normal / length : glm::vec3(0, 1, 0);
    } else {
      ilmeee::SkinVertex(position, normal, joints, weights, matrices, out.pos, out.normal);
    }
    minimum = glm::min(minimum, out.pos);
    maximum = glm::max(maximum, out.pos);
  }
  // These buffers are host-visible/coherent (UploadMeshBuffers). Wait for
  // the previous scene pass before writing; this also covers async players.
  WaitOffscreenWork();
  void *mapped = nullptr;
  const VkDeviceSize bytes = vertices.size() * sizeof(MeshVertex);
  if (vkMapMemory(device, mesh.vertexMemory, 0, bytes, 0, &mapped) != VK_SUCCESS)
    return false;
  std::memcpy(mapped, vertices.data(), static_cast<size_t>(bytes));
  vkUnmapMemory(device, mesh.vertexMemory);
  mesh.cpuPositions.resize(vertices.size());
  for (size_t i = 0; i < vertices.size(); ++i) mesh.cpuPositions[i] = vertices[i].pos;
  mesh.aabbMin = minimum;
  mesh.aabbMax = maximum;
  mesh.posedBones = std::move(positions);
  mesh.poseActive = !clip.tracks.empty() || physics;
  mesh.facePosed = morph.Active();
  return true;
}

void SceneRenderer::ResetMesh3DAnimationPose(size_t index) {
  if (index < meshes3d.size() &&
      (meshes3d[index].poseActive || meshes3d[index].face.Dirty()))
    SetMesh3DAnimationPose(index, ilmeee::AnimationClip{}, 0);
}

void SceneRenderer::ResetMeshAnimation(size_t i, bool keepFace) {
  if (i >= meshes3d.size()) return;
  auto &mesh = meshes3d[i];
  mesh.body.Reset();
  mesh.bodySpeed = 1.0f;
  if (!keepFace) mesh.face.Reset(mesh.morphs, mesh.faceSettings);
  ResetMesh3DAnimationPose(i);
  mesh.animationTime = 0;
  mesh.springRuntime.Reset();
  mesh.loadedAnimationPath.clear();
  mesh.animationError.clear();
  mesh.locomotion = {};
  mesh.locomotion.previousPosition = glm::vec3(GetMesh3DWorldTRS(i)[3]);
  mesh.locomotion.hasPosition = true;
}

void SceneRenderer::ResetAnimations() {
  ForgetCharacterAssets(); // files may have changed since the last Play
  finishedAnimations.clear();
  for (size_t i = 0; i < meshes3d.size(); ++i) ResetMeshAnimation(i);
}

void SceneRenderer::UpdateAnimations(float deltaSeconds) {
  for (size_t i = 0; i < meshes3d.size(); ++i) UpdateMeshAnimation(i, deltaSeconds);
}

void SceneRenderer::UpdateMeshAnimation(size_t i, float deltaSeconds) {
  if (i >= meshes3d.size() || !std::isfinite(deltaSeconds) || deltaSeconds < 0) return;
  auto &mesh = meshes3d[i];
  if (mesh.skeleton.empty() && mesh.morphs.empty()) return;
  mesh.face.Update(deltaSeconds);
  if (mesh.skeleton.empty()) {
    ResetMesh3DAnimationPose(i); // only when the face changed
    return;
  }
  const float speedFactor = mesh.bodySpeed;
  if (mesh.body.Active()) {
    bool finished = false;
    const auto pose = mesh.body.Update(mesh.skeleton, deltaSeconds * speedFactor, finished);
    if (finished) finishedAnimations.push_back({mesh.objectId, mesh.body.Clip()});
    mesh.locomotion.hasPosition = false; // the controller measures speed anew later
    SetMesh3DAnimationPose(i, ilmeee::PoseClip(mesh.skeleton, pose), 0, deltaSeconds);
    return;
  }
  // The Animation component, reached through a blend after StopBodyClip.
  const auto show = [&](const ilmeee::AnimationClip &clip, float time) {
    if (!mesh.body.Returning()) {
      SetMesh3DAnimationPose(i, clip, time, deltaSeconds);
      return;
    }
    const auto pose = mesh.body.Return(ilmeee::SamplePose(mesh.skeleton, clip, time),
                                       deltaSeconds);
    SetMesh3DAnimationPose(i, ilmeee::PoseClip(mesh.skeleton, pose), 0, deltaSeconds);
  };
  if (!mesh.animation.enabled || (mesh.animation.clip.empty() && mesh.animation.controller.empty())) {
    mesh.locomotion = {};
    mesh.loadedAnimationPath.clear(); mesh.animationError.clear();
    // Spring bones still swing on the rest pose (a static character that
    // walks or turns).
    if (mesh.springBones.enabled || mesh.body.Returning()) show({}, 0);
    else ResetMesh3DAnimationPose(i);
    return;
  }
  if (!mesh.animation.controller.empty()) {
    auto &runtime = mesh.locomotion;
    const glm::vec3 position(GetMesh3DWorldTRS(i)[3]);
    if (runtime.loadedPath != mesh.animation.controller) {
      runtime = {};
      runtime.loadedPath = mesh.animation.controller;
      mesh.loadedAnimationPath.clear();
      mesh.animationError.clear();
      std::filesystem::path path(runtime.loadedPath);
      if (path.is_relative()) path = std::filesystem::path(animationProjectRoot) / path;
      if (!ilmeee::LoadAnimationController(path.string(), runtime.config, mesh.animationError) ||
          !ilmeee::LoadControllerClips(path.string(), runtime.config, runtime.clips, mesh.animationError)) {
        ResetMesh3DAnimationPose(i); return;
      }
      // Report rigs that cannot use even the Idle clip, rather than a static rest pose.
      bool matched = false;
      for (const auto &track : runtime.clips[0].tracks)
        for (const auto &bone : mesh.skeleton) if (bone.name == track.bone) matched = true;
      if (!matched && !runtime.clips[0].tracks.empty()) { mesh.animationError = "Idle clip has no matching PMX bone tracks"; ResetMesh3DAnimationPose(i); return; }
    }
    if (!mesh.animationError.empty()) {
      if (mesh.face.Dirty()) ResetMesh3DAnimationPose(i);
      return;
    }
    if (runtime.hasPosition && deltaSeconds > 0) {
      const glm::vec2 displacement(position.x - runtime.previousPosition.x, position.z - runtime.previousPosition.z);
      const float distance = glm::length(displacement);
      if (std::isfinite(distance) && distance < std::max(10.0f, runtime.config.runSpeed * deltaSeconds * 8)) {
        runtime.sampleDistance += distance; runtime.sampleTime += deltaSeconds;
        // Average fixed movement steps over a short window to avoid idle flicker at high render FPS.
        if (runtime.sampleTime >= 0.05f) {
          runtime.measuredSpeed = runtime.sampleDistance / runtime.sampleTime;
          runtime.sampleDistance = runtime.sampleTime = 0;
        }
      } else { runtime.sampleDistance = runtime.sampleTime = runtime.measuredSpeed = 0; }
    }
    runtime.previousPosition = position; runtime.hasPosition = true;
    const auto pose = runtime.player.Update(mesh.skeleton, runtime.config, runtime.clips,
        runtime.measuredSpeed, deltaSeconds, mesh.animation.speed * speedFactor);
    show(pose, 0);
    return;
  }
  mesh.locomotion = {};
  if (mesh.loadedAnimationPath != mesh.animation.clip) {
    mesh.loadedAnimationPath = mesh.animation.clip;
    mesh.animationTime = 0;
    mesh.animationError.clear();
    std::filesystem::path path(mesh.animation.clip);
    if (path.is_relative()) path = std::filesystem::path(animationProjectRoot) / path;
    if (!ilmeee::LoadAnimationClip(path.string(), mesh.animationClip,
                                  mesh.animationError)) {
      ResetMesh3DAnimationPose(i);
      return;
    }
  }
  if (!mesh.animationError.empty()) {
    if (mesh.face.Dirty()) ResetMesh3DAnimationPose(i);
    return;
  }
  const float speed = std::isfinite(mesh.animation.speed)
      ? std::clamp(mesh.animation.speed, 0.0f, 100.0f) : 1.0f;
  const float before = mesh.animationTime;
  mesh.animationTime = ilmeee::AnimationTime(before + deltaSeconds * speed * speedFactor,
                                            mesh.animationClip.duration, mesh.animation.loop);
  if (!mesh.animation.loop && before < mesh.animationClip.duration &&
      mesh.animationTime >= mesh.animationClip.duration)
    finishedAnimations.push_back({mesh.objectId, mesh.animation.clip});
  show(mesh.animationClip, mesh.animationTime);
}

// ---- characters -------------------------------------------------------------

bool SceneRenderer::IsCharacter(size_t i) const {
  return i < meshes3d.size() &&
         (!meshes3d[i].skeleton.empty() || !meshes3d[i].morphs.empty());
}

void SceneRenderer::SetMesh3DFace(size_t i, const ilmeee::FaceComponent &face) {
  if (i >= meshes3d.size()) return;
  auto &mesh = meshes3d[i];
  mesh.faceSettings = face;
  mesh.face.Reset(mesh.morphs, face);
  RefreshMesh3DFace(i);
}

void SceneRenderer::RefreshMesh3DFace(size_t i) {
  if (i >= meshes3d.size() || !meshes3d[i].face.Dirty()) return;
  auto &mesh = meshes3d[i];
  if (!mesh.poseActive) {
    SetMesh3DAnimationPose(i, {}, 0);
    return;
  }
  SetMesh3DAnimationPose(i, ilmeee::PoseClip(mesh.skeleton, ShownBodyPose(mesh)), 0,
                         mesh.springBones.enabled ? 0.0f : -1.0f);
}

ilmeee::LocalPose SceneRenderer::ShownBodyPose(const Mesh3D &mesh) const {
  if (mesh.body.Active() || mesh.body.Returning())
    if (mesh.body.Pose().size() == mesh.skeleton.size()) return mesh.body.Pose();
  if (mesh.poseActive && mesh.animation.enabled) {
    if (!mesh.animation.controller.empty()) {
      if (mesh.locomotion.player.Pose().size() == mesh.skeleton.size())
        return mesh.locomotion.player.Pose();
    } else if (!mesh.loadedAnimationPath.empty() && mesh.animationError.empty()) {
      return ilmeee::SamplePose(mesh.skeleton, mesh.animationClip, mesh.animationTime);
    }
  }
  return ilmeee::LocalPose(mesh.skeleton.size());
}

void SceneRenderer::ForgetCharacterAssets() {
  bodyClips_.clear();
  expressionSets_.clear();
}

const ilmeee::ExpressionSet *SceneRenderer::GetExpressions(size_t i, std::string &error) {
  error.clear();
  if (i >= meshes3d.size() || meshes3d[i].faceSettings.expressions.empty()) {
    error = "no expression presets are assigned (Character panel)";
    return nullptr;
  }
  const std::string &path = meshes3d[i].faceSettings.expressions;
  if (const auto it = expressionSets_.find(path); it != expressionSets_.end()) return &it->second;
  std::filesystem::path file(std::u8string(path.begin(), path.end()));
  if (file.is_relative()) file = std::filesystem::path(animationProjectRoot) / file;
  ilmeee::ExpressionSet set;
  if (!ilmeee::LoadExpressions(file.string(), set, error)) return nullptr;
  return &expressionSets_.emplace(path, std::move(set)).first->second;
}

bool SceneRenderer::SetExpression(size_t i, const std::string &name, float duration,
                                  ilmeee::FaceEasing easing, std::string &error) {
  const auto *set = GetExpressions(i, error);
  if (!set) return false;
  const auto *preset = set->Find(name);
  if (!preset) {
    error = "no expression '" + name + "' in " + meshes3d[i].faceSettings.expressions;
    return false;
  }
  auto &mesh = meshes3d[i];
  if (!mesh.face.Express(mesh.morphs, *preset, duration, easing) && !preset->morphs.empty()) {
    error = "the model has none of the blend shapes of '" + name + "'";
    return false;
  }
  return true;
}

std::shared_ptr<const ilmeee::AnimationClip>
SceneRenderer::LoadBodyClip(const std::string &clip, std::string &error) {
  const std::filesystem::path root(animationProjectRoot);
  std::string path;
  for (const char *extension : {".ilmeeeanim", ".vmd"})
    if (path.empty())
      path = ilmeee::FindProjectFile(root, clip, ilmeee::kAnimationFolder, extension, &error);
  if (path.empty()) return nullptr;
  error.clear();
  if (const auto it = bodyClips_.find(path); it != bodyClips_.end()) return it->second;
  auto loaded = std::make_shared<ilmeee::AnimationClip>();
  const auto file = root / std::filesystem::path(std::u8string(path.begin(), path.end()));
  if (!ilmeee::LoadAnimationClip(file.string(), *loaded, error)) return nullptr;
  return bodyClips_.emplace(path, std::move(loaded)).first->second;
}

bool SceneRenderer::PlayBodyClip(size_t i, const std::string &clip, bool loop, float fade,
                                 std::string &error) {
  if (i >= meshes3d.size() || meshes3d[i].skeleton.empty()) {
    error = "the object has no bones to animate";
    return false;
  }
  const auto loaded = LoadBodyClip(clip, error);
  if (!loaded) return false;
  auto &mesh = meshes3d[i];
  if (!loaded->tracks.empty() && !ilmeee::MatchingTracks(mesh.skeleton, *loaded)) {
    error = "'" + clip + "' moves no bone this model has";
    return false;
  }
  mesh.body.Play(loaded, clip, loop, fade, ShownBodyPose(mesh));
  return true;
}

void SceneRenderer::StopBodyClip(size_t i, float fade) {
  if (i < meshes3d.size()) meshes3d[i].body.Stop(fade, ShownBodyPose(meshes3d[i]));
}

SceneRenderer::BodyStatus SceneRenderer::GetBodyStatus(size_t i) const {
  BodyStatus status;
  if (i >= meshes3d.size()) return status;
  const auto &mesh = meshes3d[i];
  if (mesh.body.Active()) {
    status = {mesh.body.Clip(), !mesh.body.Finished(), true, mesh.body.Time(), mesh.body.Length()};
  } else if (mesh.animation.enabled && mesh.animationError.empty()) {
    if (!mesh.animation.controller.empty()) {
      status.clip = mesh.animation.controller;
      status.playing = true;
    } else if (!mesh.animation.clip.empty()) {
      const bool loaded = mesh.loadedAnimationPath == mesh.animation.clip;
      status.clip = mesh.animation.clip;
      status.time = loaded ? mesh.animationTime : 0.0f;
      status.length = loaded ? mesh.animationClip.duration : 0.0f;
      status.playing = mesh.animation.loop || !loaded || status.time < status.length;
    }
  }
  return status;
}
