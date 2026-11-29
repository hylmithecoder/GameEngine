#include "../../../include/core_engine/AnimationPreview.hpp"
#include "../../../include/core_engine/GifWriter.hpp"
#include "../../../include/core_engine/PMXLoader.hpp"
#include "../../../include/core_engine/SoftwareRaster.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <unordered_map>
#include <unordered_set>

namespace fs = std::filesystem;

namespace ilmeee {
namespace {

bool WriteBytesAtomic(const std::string &path,
                      const std::vector<unsigned char> &bytes,
                      std::string &error) {
  std::error_code ec;
  const fs::path target(path);
  if (!target.parent_path().empty())
    fs::create_directories(target.parent_path(), ec);
  const std::string temp = path + ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!out) {
      error = "Cannot write " + temp;
      return false;
    }
  }
  fs::rename(temp, target, ec);
  if (ec) {
    std::error_code rmEc;
    fs::remove(temp, rmEc);
    error = ec.message();
    return false;
  }
  return true;
}

} // namespace

std::vector<SkeletonBone> SkeletonFromPmx(const pmx::PMXModel &model) {
  std::vector<SkeletonBone> skeleton;
  skeleton.reserve(model.bones.size());
  for (size_t i = 0; i < model.bones.size(); ++i) {
    const auto &bone = model.bones[i];
    std::string name = !bone.nameJP.empty() ? bone.nameJP : bone.nameEN;
    if (name.empty())
      name = "Bone " + std::to_string(i);
    skeleton.push_back(
        {name, bone.parentIndex,
         glm::vec3(bone.position.x, bone.position.y, -bone.position.z),
         bone.nameEN != name ? bone.nameEN : std::string()});
  }
  return skeleton;
}

bool RenderAnimationPreview(const AnimationPreviewRequest &request,
                            AnimationPreviewResult &result,
                            std::string &error) {
  const auto startedAt = std::chrono::steady_clock::now();
  result = {};
  error.clear();

  if (request.modelPath.empty()) {
    error = "Model path is required";
    return false;
  }
  pmx::PMXModel model;
  if (!pmx::LoadPMX(request.modelPath, model)) {
    error = "Failed to load PMX model: " + request.modelPath;
    return false;
  }
  if (model.vertices.empty() || model.indices.empty()) {
    error = "PMX model has no geometry";
    return false;
  }

  const std::vector<SkeletonBone> skeleton = SkeletonFromPmx(model);
  std::unordered_set<std::string> boneNames;
  boneNames.reserve(skeleton.size());
  for (const auto &b : skeleton)
    boneNames.insert(b.name);
  result.totalTracks = static_cast<int>(request.clip.tracks.size());
  for (const auto &t : request.clip.tracks) {
    if (boneNames.count(t.bone))
      ++result.matchedTracks;
    else
      result.unmatchedBones.push_back(t.bone);
  }

  // Extract material ranges and triangle corners (mirrored Z, matching SceneRenderer).
  const fs::path modelDir = fs::path(request.modelPath).parent_path();
  std::vector<raster::Part> parts;
  std::vector<uint32_t> cornerVerts;
  std::vector<glm::vec2> cornerUvs;
  cornerVerts.reserve(model.indices.size());
  cornerUvs.reserve(model.indices.size());

  uint32_t indexOffset = 0;
  size_t matIndex = 0;
  for (const auto &mat : model.materials) {
    if (mat.indexCount <= 0) {
      ++matIndex;
      continue;
    }
    raster::Part part;
    part.first = static_cast<uint32_t>(cornerVerts.size());
    part.color = mat.diffuse;
    if (matIndex < request.textureOverrides.size() &&
        !request.textureOverrides[matIndex].empty()) {
      part.texture = raster::ResolveFile(modelDir, request.textureOverrides[matIndex]);
    } else if (mat.textureIndex >= 0 &&
               mat.textureIndex < static_cast<int>(model.texturePaths.size())) {
      part.texture =
          raster::ResolveFile(modelDir, model.texturePaths[mat.textureIndex]);
    }
    const uint32_t end = std::min<uint32_t>(
        indexOffset + static_cast<uint32_t>(mat.indexCount),
        static_cast<uint32_t>(model.indices.size()));
    for (uint32_t i = indexOffset; i + 2 < end; i += 3) {
      const uint32_t tri[3] = {model.indices[i + 0], model.indices[i + 2],
                               model.indices[i + 1]};
      if (std::max({tri[0], tri[1], tri[2]}) >= model.vertices.size())
        continue;
      for (uint32_t vi : tri) {
        cornerVerts.push_back(vi);
        cornerUvs.push_back(model.vertices[vi].uv);
      }
    }
    indexOffset += static_cast<uint32_t>(mat.indexCount);
    part.count = static_cast<uint32_t>(cornerVerts.size()) - part.first;
    if (part.count > 0)
      parts.push_back(std::move(part));
    ++matIndex;
  }
  if (parts.empty() || cornerVerts.empty()) {
    error = "PMX model has no drawable triangles";
    return false;
  }

  std::vector<glm::vec3> restPositions(model.vertices.size());
  for (size_t i = 0; i < model.vertices.size(); ++i) {
    const auto &p = model.vertices[i].position;
    restPositions[i] = {p.x, p.y, -p.z};
  }

  const float fps = std::clamp(
      std::isfinite(request.fps) ? request.fps : 12.0f, 4.0f, 30.0f);
  const int size = std::clamp(request.size, 64, 512);
  const float clipDuration =
      (std::isfinite(request.clip.duration) && request.clip.duration > 0.0f)
          ? request.clip.duration
          : 1.0f;
  const float start =
      std::max(0.0f, std::isfinite(request.start) ? request.start : 0.0f);
  float duration = request.duration;
  if (!std::isfinite(duration) || duration <= 0.0f)
    duration = (start < clipDuration) ? (clipDuration - start) : clipDuration;
  duration = std::clamp(duration, 0.05f, 12.0f);

  const int frameCount =
      std::clamp(static_cast<int>(std::lround(duration * fps)), 1, 240);
  const float yaw = std::isfinite(request.yaw) ? request.yaw : 0.0f;
  const float pitch =
      std::clamp(std::isfinite(request.pitch) ? request.pitch : 8.0f, -80.0f, 80.0f);
  const raster::View view = raster::MakeView(yaw, pitch);

  // Frame camera stably over the whole clip (bind pose + 5 sampled poses) so
  // the character does not jitter/zoom per frame while swinging arms or moving.
  glm::vec2 lo(std::numeric_limits<float>::infinity());
  glm::vec2 hi(-std::numeric_limits<float>::infinity());
  auto expandBounds = [&](const std::vector<glm::vec3> &verts) {
    for (const auto &p : verts) {
      const glm::vec2 q(glm::dot(p, view.right), glm::dot(p, view.up));
      lo = glm::min(lo, q);
      hi = glm::max(hi, q);
    }
  };
  expandBounds(restPositions);
  if (!request.clip.tracks.empty() && !skeleton.empty()) {
    std::vector<glm::mat4> world, skin;
    std::vector<glm::vec3> bonePos, posed(model.vertices.size());
    for (int s = 0; s < 5; ++s) {
      const float tRaw = start + duration * static_cast<float>(s) / 4.0f;
      const float tClip =
          tRaw <= clipDuration ? tRaw : AnimationTime(tRaw, clipDuration, true);
      if (EvaluateSkeletonPose(skeleton, request.clip, tClip, world)) {
        BuildSkinMatrices(skeleton, world, skin, bonePos);
        for (size_t vi = 0; vi < model.vertices.size(); ++vi) {
          const auto &v = model.vertices[vi];
          const glm::ivec4 joints(v.boneIndices[0], v.boneIndices[1],
                                  v.boneIndices[2], v.boneIndices[3]);
          const glm::vec4 weights(v.boneWeights[0], v.boneWeights[1],
                                  v.boneWeights[2], v.boneWeights[3]);
          posed[vi] = SkinPosition(restPositions[vi], joints, weights, skin);
        }
        expandBounds(posed);
      }
    }
  }
  const float extent = std::max(hi.x - lo.x, hi.y - lo.y);
  if (!(extent > 1e-6f) || !std::isfinite(extent)) {
    error = "Degenerate model bounds";
    return false;
  }
  const glm::vec2 viewCenter = (lo + hi) * 0.5f;
  const float pixelsPerUnit = static_cast<float>(size) * 0.84f / extent;

  const int supersample = (frameCount > 24 || size > 256) ? 1 : 2;
  raster::Canvas canvas(size, supersample);
  std::unordered_map<std::string, raster::Texture> textureCache;

  const bool simulatePhysics =
      request.physics && request.springBones.enabled && !skeleton.empty();
  SpringBoneRuntime springRuntime;

  std::vector<std::vector<unsigned char>> frames;
  frames.reserve(static_cast<size_t>(frameCount));
  std::vector<float> frameTimes;
  frameTimes.reserve(static_cast<size_t>(frameCount));
  std::vector<glm::vec3> skinnedVerts(model.vertices.size());
  std::vector<glm::vec3> cornerWorld(cornerVerts.size());
  std::vector<glm::mat4> world, skin;
  std::vector<glm::vec3> bonePos;
  const glm::vec4 bgColor(0.11f, 0.14f, 0.19f, 1.0f);

  float prevTime = start;
  for (int f = 0; f < frameCount; ++f) {
    const float tRaw =
        frameCount == 1
            ? start
            : start + duration * static_cast<float>(f) /
                          static_cast<float>(frameCount - 1);
    const float tClip =
        tRaw <= clipDuration ? tRaw : AnimationTime(tRaw, clipDuration, true);
    frameTimes.push_back(tClip);

    if (skeleton.empty() ||
        (request.clip.tracks.empty() && !simulatePhysics)) {
      skinnedVerts = restPositions;
    } else {
      if (!EvaluateSkeletonPose(skeleton, request.clip, tClip, world)) {
        error = "Invalid bone hierarchy or animation pose";
        return false;
      }
      if (simulatePhysics) {
        if (f == 0) {
          ApplySpringBones(skeleton, request.springBones, springRuntime,
                           glm::mat4(1.0f), 0.0f, world);
        } else {
          // Step in chunks <= 4 * kSpringBoneStep because ApplySpringBones caps
          // substeps per call at 4.
          float rem = std::max(0.0f, tRaw - prevTime);
          while (rem > 1e-5f) {
            const float step = std::min(rem, 4.0f * kSpringBoneStep);
            ApplySpringBones(skeleton, request.springBones, springRuntime,
                             glm::mat4(1.0f), step, world);
            rem -= step;
          }
        }
      }
      BuildSkinMatrices(skeleton, world, skin, bonePos);
      for (size_t vi = 0; vi < model.vertices.size(); ++vi) {
        const auto &v = model.vertices[vi];
        const glm::ivec4 joints(v.boneIndices[0], v.boneIndices[1],
                                v.boneIndices[2], v.boneIndices[3]);
        const glm::vec4 weights(v.boneWeights[0], v.boneWeights[1],
                                v.boneWeights[2], v.boneWeights[3]);
        skinnedVerts[vi] =
            SkinPosition(restPositions[vi], joints, weights, skin);
      }
    }
    prevTime = tRaw;

    for (size_t c = 0; c < cornerVerts.size(); ++c)
      cornerWorld[c] = skinnedVerts[cornerVerts[c]];

    canvas.Clear();
    canvas.Draw(cornerWorld, cornerUvs, parts, view, viewCenter, pixelsPerUnit,
                textureCache);
    frames.push_back(canvas.Resolve(bgColor));
  }

  // Contact sheet selection (evenly spaced across rendered frames).
  const int sheetCount = std::clamp(request.sheetFrames, 1,
                                    std::min(16, static_cast<int>(frames.size())));
  const int sheetCols = std::clamp(request.sheetColumns, 1, sheetCount);
  std::vector<std::vector<unsigned char>> sheetCells;
  std::vector<std::string> sheetLabels;
  sheetCells.reserve(static_cast<size_t>(sheetCount));
  sheetLabels.reserve(static_cast<size_t>(sheetCount));
  result.sheetTimes.reserve(static_cast<size_t>(sheetCount));

  for (int s = 0; s < sheetCount; ++s) {
    const int idx =
        sheetCount == 1
            ? 0
            : static_cast<int>(std::lround(double(s) * (frameCount - 1) /
                                           (sheetCount - 1)));
    sheetCells.push_back(frames[static_cast<size_t>(idx)]);
    result.sheetTimes.push_back(frameTimes[static_cast<size_t>(idx)]);
    char label[32];
    std::snprintf(label, sizeof(label), "#%d %.2fs", s + 1,
                  frameTimes[static_cast<size_t>(idx)]);
    sheetLabels.emplace_back(label);
  }

  const int labelScale = size >= 192 ? 2 : 1;
  const std::vector<unsigned char> sheetRgba = raster::BuildContactSheet(
      sheetCells, size, size, sheetCols, sheetLabels, result.sheetWidth,
      result.sheetHeight, labelScale);
  result.columns = sheetCols;
  result.rows = (sheetCount + sheetCols - 1) / sheetCols;
  result.sheetPng =
      raster::EncodePng(sheetRgba, result.sheetWidth, result.sheetHeight);
  if (result.sheetPng.empty()) {
    error = "Failed to encode animation contact-sheet PNG";
    return false;
  }
  result.frames = frameCount;
  result.duration = duration;

  if (!request.gifPath.empty() || request.encodeGif) {
    const int delayCentiseconds =
        std::clamp(static_cast<int>(std::lround(100.0f / fps)), 2, 65535);
    std::vector<unsigned char> gifBytes =
        EncodeGif(frames, size, size, delayCentiseconds);
    if (gifBytes.empty()) {
      error = "Failed to encode animation GIF";
      return false;
    }
    if (!request.gifPath.empty()) {
      if (!WriteBytesAtomic(request.gifPath, gifBytes, error))
        return false;
      result.gifPath = request.gifPath;
    }
    result.gifBytes = gifBytes.size();
    result.gifData = std::move(gifBytes);
  }

  const auto finishedAt = std::chrono::steady_clock::now();
  result.seconds =
      std::chrono::duration<double>(finishedAt - startedAt).count();
  return true;
}

} // namespace ilmeee
