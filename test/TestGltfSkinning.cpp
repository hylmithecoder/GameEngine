// glTF skins and morph targets (core_engine/GltfModel) together with the
// engine's skeleton evaluation. Builds small .glb files in memory.
//
//   cmake --build build --target TestGltfSkinning && ./build/bin/TestGltfSkinning

#include "../include/core_engine/AnimationAuthoring.hpp"
#include "../include/core_engine/GltfModel.hpp"
#include "../include/core_engine/SkeletalAnimation.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ilmeee;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

static bool Near(const glm::vec3 &a, const glm::vec3 &b) {
  return glm::length(a - b) < 1e-4f;
}
static bool Near(const glm::vec4 &a, const glm::vec4 &b) {
  return glm::length(a - b) < 1e-4f;
}

// Binary chunk + the bufferViews / accessors describing it.
struct GlbBuilder {
  std::vector<unsigned char> bin;
  std::string views, accessors;
  int viewCount = 0, accessorCount = 0;

  template <typename T> int View(const std::vector<T> &data) {
    const size_t offset = bin.size(), bytes = data.size() * sizeof(T);
    bin.resize(offset + bytes);
    std::memcpy(bin.data() + offset, data.data(), bytes);
    while (bin.size() % 4)
      bin.push_back(0);
    views += (viewCount ? "," : "") + std::string(R"({"buffer":0,"byteOffset":)") +
             std::to_string(offset) + R"(,"byteLength":)" + std::to_string(bytes) + "}";
    return viewCount++;
  }
  int Raw(const std::string &json) {
    accessors += (accessorCount ? "," : "") + json;
    return accessorCount++;
  }
  template <typename T>
  int Accessor(const std::vector<T> &data, int component, const char *type, size_t perElement,
               const std::string &extra = "") {
    return Raw(R"({"bufferView":)" + std::to_string(View(data)) + R"(,"componentType":)" +
               std::to_string(component) + R"(,"count":)" +
               std::to_string(data.size() / perElement) + R"(,"type":")" + type + "\"" + extra +
               "}");
  }
  int Vec3(const std::vector<float> &d, const std::string &extra = "") {
    return Accessor(d, 5126, "VEC3", 3, extra);
  }
  int Weights(const std::vector<float> &d) { return Accessor(d, 5126, "VEC4", 4); }
  int Joints(const std::vector<uint8_t> &d) { return Accessor(d, 5121, "VEC4", 4); }
  int Mat4(const std::vector<float> &d) { return Accessor(d, 5126, "MAT4", 16); }
  int Indices(const std::vector<uint16_t> &d) { return Accessor(d, 5123, "SCALAR", 1); }

  // `body`: every top-level property except asset and the buffer arrays.
  void Write(const fs::path &path, const std::string &body) const {
    std::string json = R"({"asset":{"version":"2.0"},)" + body + R"(,"buffers":[{"byteLength":)" +
                       std::to_string(bin.size()) + R"(}],"bufferViews":[)" + views +
                       R"(],"accessors":[)" + accessors + "]}";
    while (json.size() % 4)
      json += ' ';
    std::ofstream f(path, std::ios::binary);
    auto u32 = [&](uint32_t v) { f.write((const char *)&v, 4); };
    u32(0x46546C67); // "glTF"
    u32(2);
    u32((uint32_t)(12 + 8 + json.size() + 8 + bin.size()));
    u32((uint32_t)json.size());
    u32(0x4E4F534A); // JSON
    f << json;
    u32((uint32_t)bin.size());
    u32(0x004E4942); // BIN
    f.write((const char *)bin.data(), (std::streamsize)bin.size());
  }
};

static std::string S(int i) { return std::to_string(i); }

// Column-major translation matrix.
static std::vector<float> Translation(float x, float y, float z) {
  return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1};
}
static std::vector<float> operator+(std::vector<float> a, const std::vector<float> &b) {
  a.insert(a.end(), b.begin(), b.end());
  return a;
}

static const char *kBounds = R"(,"min":[0,0,0],"max":[1,2,0])";

static bool LoadModel(const fs::path &path, gltf::Model &m) {
  std::string error;
  const bool ok = gltf::Load(path.string(), m, error);
  if (!ok)
    std::fprintf(stderr, "  error: %s\n", error.c_str());
  return ok;
}

static bool Mentions(const std::vector<std::string> &warnings, const char *word) {
  for (const auto &w : warnings)
    if (w.find(word) != std::string::npos)
      return true;
  return false;
}

// Hips + Head, one triangle whose tip follows Head, one named morph target.
static void TestTwoBones(const fs::path &dir) {
  GlbBuilder b;
  const int pos = b.Vec3({0, 0, 0, 1, 0, 0, 0, 2, 0}, kBounds);
  const int nrm = b.Vec3({0, 0, 1, 0, 0, 1, 1, 0, 0});
  const int joints = b.Joints({0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0});
  const int weights = b.Weights({1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});
  const int idx = b.Indices({0, 1, 2});
  const int ibm = b.Mat4(Translation(0, 0, 0) + Translation(0, -1, 0));
  const int growPos = b.Vec3({0, 0, 0, 0.25f, 0, 0, 0, 0.5f, -0.125f});
  const int growNrm = b.Vec3({0, 0, 0, 0, 0, 0, 0, 0.5f, 0});
  const fs::path file = dir / "two_bones.glb";
  b.Write(file, R"("scene":0,"scenes":[{"nodes":[0,2]}],"nodes":[
      {"name":"Hips","children":[1]},{"name":"Head","translation":[0,1,0]},
      {"name":"Body","mesh":0,"skin":0}],
    "skins":[{"joints":[0,1],"inverseBindMatrices":)" + S(ibm) + R"(}],
    "meshes":[{"name":"Body","extras":{"targetNames":["grow"]},"primitives":[{
      "attributes":{"POSITION":)" + S(pos) + R"(,"NORMAL":)" + S(nrm) + R"(,"JOINTS_0":)" +
                    S(joints) + R"(,"WEIGHTS_0":)" + S(weights) + R"(},"indices":)" + S(idx) +
                    R"(,"targets":[{"POSITION":)" + S(growPos) + R"(,"NORMAL":)" + S(growNrm) +
                    "}]}]}]");

  gltf::Model m;
  CHECK(LoadModel(file, m));
  CHECK(m.hasSkin);
  CHECK(m.skeleton.size() == 2);
  CHECK(m.vertices.size() == 3);
  CHECK(m.warnings.empty());
  if (m.skeleton.size() != 2 || m.vertices.size() != 3)
    return;
  CHECK(m.skeleton[0].name == "Hips" && m.skeleton[0].parent == -1);
  CHECK(m.skeleton[1].name == "Head" && m.skeleton[1].parent == 0);
  CHECK(Near(m.skeleton[0].bindPosition, glm::vec3(0, 0, 0)));
  CHECK(Near(m.skeleton[1].bindPosition, glm::vec3(0, 1, 0)));
  CHECK(Near(m.vertices[2].pos, glm::vec3(0, 2, 0)));
  CHECK(m.vertices[2].joints.x == 1 && Near(m.vertices[2].weights, glm::vec4(1, 0, 0, 0)));

  const auto roles = HumanoidRoles(m.skeleton);
  CHECK(roles.count("center") && roles.at("center") == 0);
  CHECK(roles.count("head") && roles.at("head") == 1);

  CHECK(m.morphTargets.size() == 1);
  if (m.morphTargets.size() == 1) {
    const auto &grow = m.morphTargets[0];
    CHECK(grow.name == "grow");
    CHECK(grow.positionDeltas == (std::vector<glm::vec3>{{0, 0, 0}, {0.25f, 0, 0}, {0, 0.5f, -0.125f}}));
    CHECK(grow.normalDeltas == (std::vector<glm::vec3>{{0, 0, 0}, {0, 0, 0}, {0, 0.5f, 0}}));
  }

  // Head +90 degrees around Z: the tip, 1 above the joint, ends up at its -X.
  AnimationClip clip;
  BoneTransform turn;
  turn.rotation = glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 0, 1));
  SetBoneKey(clip, "Head", {0.0f, turn});
  std::vector<glm::mat4> matrices;
  std::vector<glm::vec3> bones;
  CHECK(EvaluateSkeleton(m.skeleton, clip, 0.0f, matrices, bones));
  CHECK(matrices.size() == 2 && bones.size() == 2);
  if (matrices.size() != 2 || bones.size() != 2)
    return;
  CHECK(Near(bones[1], glm::vec3(0, 1, 0)));
  glm::vec3 p, n;
  const auto skin = [&](const gltf::Vertex &v) {
    SkinVertex(v.pos, v.normal, v.joints, v.weights, matrices, p, n);
  };
  skin(m.vertices[2]);
  CHECK(Near(p, glm::vec3(-1, 1, 0)));
  CHECK(Near(n, glm::vec3(0, 1, 0)));
  skin(m.vertices[1]); // on Hips: not moved
  CHECK(Near(p, glm::vec3(1, 0, 0)));
}

// Scaled armature, a non-joint node between the bones, two skins listing the
// joints in a different order, a stray mesh node transform, sparse unnamed
// morph target, bad weights, a rigid mesh parented to a joint, an animation.
static void TestComplexRig(const fs::path &dir) {
  GlbBuilder b;
  const int pos = b.Vec3({0, 0, 0, 1, 0, 0, 0, 2, 0}, kBounds);
  const int idx = b.Indices({0, 1, 2});
  // Vertex 0: no weight at all; 1: sums to 4; 2: joint 1 only.
  const int joints = b.Joints({1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0});
  const int weights = b.Weights({0, 0, 0, 0, 2, 2, 0, 0, 1, 0, 0, 0});
  const int ibmA = b.Mat4(Translation(0, 0, 0) + Translation(0, -1, 0));
  const int ibmB = b.Mat4(Translation(0, -1, 0) + Translation(0, 0, 0));
  const int sparseIdx = b.View(std::vector<uint16_t>{2});
  const int sparseVal = b.View(std::vector<float>{0, 0, 1});
  const int delta = b.Raw(R"({"componentType":5126,"count":3,"type":"VEC3","min":[0,0,0],"max":[0,0,1],
      "sparse":{"count":1,"indices":{"bufferView":)" + S(sparseIdx) +
                          R"(,"componentType":5123},"values":{"bufferView":)" + S(sparseVal) + "}}}");
  const int times = b.Accessor(std::vector<float>{0}, 5126, "SCALAR", 1, R"(,"min":[0],"max":[0])");
  const int moves = b.Vec3({0, 0, 0});
  const std::string geometry = R"("indices":)" + S(idx) + R"(,"attributes":{"POSITION":)" + S(pos);
  const std::string skinned = "{" + geometry + R"(,"JOINTS_0":)" + S(joints) +
                              R"(,"WEIGHTS_0":)" + S(weights) + R"(},"targets":[{"POSITION":)" +
                              S(delta) + "}]}";
  const fs::path file = dir / "complex.glb";
  b.Write(file, R"("scene":0,"scenes":[{"nodes":[0,4,5]}],"nodes":[
      {"name":"Armature","translation":[10,0,0],"scale":[2,2,2],"children":[1]},
      {"name":"Hips","children":[2]},
      {"name":"Spacer","translation":[0,0.5,0],"children":[3]},
      {"name":"Head","translation":[0,0.5,0],"children":[6]},
      {"name":"BodyA","mesh":0,"skin":0,"translation":[99,0,0]},
      {"name":"BodyB","mesh":0,"skin":1},
      {"name":"Hat","mesh":1}],
    "skins":[{"joints":[1,3],"inverseBindMatrices":)" + S(ibmA) +
                    R"(},{"joints":[3,1],"inverseBindMatrices":)" + S(ibmB) + R"(}],
    "meshes":[{"primitives":[)" + skinned + R"(]},{"primitives":[{)" + geometry + R"(}}]}],
    "animations":[{"samplers":[{"input":)" + S(times) + R"(,"output":)" + S(moves) +
                    R"(}],"channels":[{"sampler":0,"target":{"node":1,"path":"translation"}}]}])");

  gltf::Model m;
  CHECK(LoadModel(file, m));
  CHECK(m.hasSkin && m.skeleton.size() == 2 && m.vertices.size() == 9);
  if (m.skeleton.size() != 2 || m.vertices.size() != 9)
    return;
  CHECK(m.warnings.size() == 1 && Mentions(m.warnings, "animation"));
  CHECK(m.skeleton[1].name == "Head" && m.skeleton[1].parent == 0); // past Spacer
  CHECK(Near(m.skeleton[0].bindPosition, glm::vec3(10, 0, 0)));
  CHECK(Near(m.skeleton[1].bindPosition, glm::vec3(10, 2, 0)));

  // The scene visits the Hat first (inside the armature), then the bodies.
  const auto *hat = &m.vertices[0], *bodyA = &m.vertices[3], *bodyB = &m.vertices[6];
  CHECK(Near(hat[2].pos, glm::vec3(10, 6, 0)));
  CHECK(hat[2].joints.x == 1 && Near(hat[2].weights, glm::vec4(1, 0, 0, 0)));
  // Joint transforms only: the node's own [99,0,0] does not count.
  CHECK(Near(bodyA[2].pos, glm::vec3(10, 4, 0)));
  CHECK(bodyA[2].joints.x == 1);
  CHECK(bodyB[2].joints.x == 0); // joint 1 of the second skin is Hips
  CHECK(Near(bodyB[2].pos, glm::vec3(10, 4, 0)));
  CHECK(bodyA[0].joints.x == 0 && Near(bodyA[0].weights, glm::vec4(1, 0, 0, 0)));
  CHECK(Near(bodyA[1].weights, glm::vec4(0.5f, 0.5f, 0, 0)));
  CHECK(bodyA[1].joints.x == 0 && bodyA[1].joints.y == 1);

  CHECK(m.morphTargets.size() == 1); // both bodies share it
  if (m.morphTargets.size() == 1) {
    const auto &t = m.morphTargets[0];
    CHECK(t.name == "target_0");
    CHECK(t.positionDeltas.size() == 9 && t.normalDeltas.size() == 9);
    if (t.positionDeltas.size() == 9) {
      CHECK(Near(t.positionDeltas[2], glm::vec3(0))); // hat has no targets
      CHECK(Near(t.positionDeltas[4], glm::vec3(0)));
      CHECK(Near(t.positionDeltas[5], glm::vec3(0, 0, 2))); // armature scale
      CHECK(Near(t.positionDeltas[8], glm::vec3(0, 0, 2)));
    }
  }

  // Rest pose leaves every vertex where it was imported.
  std::vector<glm::mat4> matrices;
  std::vector<glm::vec3> bones;
  CHECK(EvaluateSkeleton(m.skeleton, AnimationClip{}, 0.0f, matrices, bones));
  for (const auto &v : m.vertices)
    CHECK(Near(SkinPosition(v.pos, v.joints, v.weights, matrices), v.pos));
}

int main() {
  const fs::path dir = fs::temp_directory_path() / "ilmeee-test-gltf-skinning";
  fs::remove_all(dir);
  fs::create_directories(dir);
  TestTwoBones(dir);
  TestComplexRig(dir);
  fs::remove_all(dir);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures ? 1 : 0;
}
