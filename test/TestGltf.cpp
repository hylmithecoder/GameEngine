// glTF 2.0 import (core_engine/GltfModel): .gltf with a base64 buffer, .glb
// with an embedded texture, node transforms, mirrored winding, triangle
// strips, generated normals, refused Draco files, dependency listing.
//
//   cmake --build build --target TestGltf && ./build/bin/TestGltf

#include "../include/core_engine/GltfModel.hpp"
#include "../include/core_engine/ModelFormats.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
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

static bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

static std::string Base64(const std::vector<unsigned char> &in) {
  static const char *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  size_t i = 0;
  for (; i + 2 < in.size(); i += 3) {
    const uint32_t v = (in[i] << 16) | (in[i + 1] << 8) | in[i + 2];
    out += t[v >> 18 & 63];
    out += t[v >> 12 & 63];
    out += t[v >> 6 & 63];
    out += t[v & 63];
  }
  if (i + 1 == in.size()) {
    const uint32_t v = in[i] << 16;
    out += t[v >> 18 & 63];
    out += t[v >> 12 & 63];
    out += "==";
  } else if (i + 2 == in.size()) {
    const uint32_t v = (in[i] << 16) | (in[i + 1] << 8);
    out += t[v >> 18 & 63];
    out += t[v >> 12 & 63];
    out += t[v >> 6 & 63];
    out += '=';
  }
  return out;
}

template <typename T> static void Put(std::vector<unsigned char> &b, T v) {
  unsigned char raw[sizeof(T)];
  std::memcpy(raw, &v, sizeof(T));
  b.insert(b.end(), raw, raw + sizeof(T));
}

// Quad in the XZ plane, facing +Y: 4 positions (48 B), 4 UVs (32 B),
// 6 u16 indices (12 B) = 92 bytes.
static std::vector<unsigned char> QuadBuffer() {
  std::vector<unsigned char> b;
  const float pos[] = {0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 1};
  const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
  const uint16_t idx[] = {0, 2, 1, 0, 3, 2};
  for (float f : pos)
    Put(b, f);
  for (float f : uv)
    Put(b, f);
  for (uint16_t i : idx)
    Put(b, i);
  return b;
}

// JSON for the quad; `bufferJson` is the "buffers" entry, `nodeJson` the node,
// `images` / `extra` are spliced in as-is.
static std::string QuadJson(const std::string &bufferJson, const std::string &nodeJson,
                            const std::string &images, const std::string &extra = "",
                            int mode = 4, bool indexed = true) {
  return std::string(R"({"asset":{"version":"2.0"},)") + extra +
         R"("scene":0,"scenes":[{"nodes":[0]}],"nodes":[)" + nodeJson + R"(],
  "meshes":[{"name":"Quad","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},)" +
         (indexed ? R"("indices":2,)" : "") + R"("material":0,"mode":)" + std::to_string(mode) +
         R"(}]}],
  "materials":[{"name":"Wood","pbrMetallicRoughness":{"baseColorFactor":[0.5,0.25,1,1],
    "baseColorTexture":{"index":0}}}],
  "textures":[{"source":0}],)" +
         images + R"(,
  "buffers":[)" + bufferJson + R"(],
  "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":48},
                 {"buffer":0,"byteOffset":48,"byteLength":32},
                 {"buffer":0,"byteOffset":80,"byteLength":12}],
  "accessors":[{"bufferView":0,"componentType":5126,"count":4,"type":"VEC3",
                "min":[0,0,0],"max":[1,0,1]},
               {"bufferView":1,"componentType":5126,"count":4,"type":"VEC2"},
               {"bufferView":2,"componentType":5123,"count":6,"type":"SCALAR"}]})";
}

static void WriteFile(const fs::path &p, const std::string &s) {
  std::ofstream f(p, std::ios::binary);
  f << s;
}

static std::string ReadFile(const fs::path &p) {
  std::ifstream f(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(f), {}};
}

int main() {
  const fs::path dir = fs::temp_directory_path() / "ilmeee-test-gltf";
  fs::remove_all(dir);
  fs::create_directories(dir / "home");
  // Embedded images are cached under <HOME>/.ilmeeeengine/cache/gltf.
  // (UserDataRoot reads USERPROFILE on Windows, HOME elsewhere.)
  const std::string home = (dir / "home").string();
#ifdef _WIN32
  _putenv_s("USERPROFILE", home.c_str());
  _putenv_s("HOME", home.c_str());
#else
  setenv("HOME", home.c_str(), 1);
#endif

  const auto buf = QuadBuffer();
  const std::string dataUri =
      R"({"byteLength":92,"uri":"data:application/octet-stream;base64,)" + Base64(buf) + "\"}";

  CHECK(IsModelPath("a/b/Chair.GLB") && IsModelPath("x.gltf") && IsModelPath("y.fbx"));
  CHECK(!IsModelPath("tex.png") && gltf::IsGltfPath("m.GlTf") && !gltf::IsGltfPath("m.obj"));

  // 1. .gltf, base64 buffer, external texture with a percent-encoded name,
  //    node translation + scale, no normals (generated).
  {
    WriteFile(dir / "tex one.png", "not really a png");
    const fs::path file = dir / "quad.gltf";
    WriteFile(file, QuadJson(dataUri, R"({"mesh":0,"translation":[5,0,0],"scale":[2,2,2]})",
                             R"("images":[{"uri":"tex%20one.png"}])"));
    gltf::Model m;
    std::string err;
    CHECK(gltf::Load(file.string(), m, err));
    if (!err.empty())
      std::fprintf(stderr, "  error: %s\n", err.c_str());
    CHECK(m.vertices.size() == 4);
    CHECK(m.indices.size() == 6);
    CHECK(m.parts.size() == 1);
    CHECK(Near(m.boundsMin.x, 5) && Near(m.boundsMax.x, 7) && Near(m.boundsMax.z, 2));
    CHECK(!m.vertices.empty() && Near(m.vertices[0].normal.y, 1.0f));
    CHECK(m.indices.size() == 6 && m.indices[1] == 2); // winding kept
    CHECK(!m.vertices.empty() && Near(m.vertices[2].uv.x, 1) && Near(m.vertices[2].uv.y, 1));
    if (!m.parts.empty()) {
      CHECK(m.parts[0].name == "Wood");
      CHECK(Near(m.parts[0].baseColor.g, 0.25f));
      CHECK(fs::path(m.parts[0].texturePath).filename() == "tex one.png");
    }
  }

  // 2. Mirrored node (negative scale): triangle winding flips.
  {
    const fs::path file = dir / "mirror.gltf";
    WriteFile(file, QuadJson(dataUri, R"({"mesh":0,"scale":[-1,1,1]})",
                             R"("images":[{"uri":"tex%20one.png"}])"));
    gltf::Model m;
    std::string err;
    CHECK(gltf::Load(file.string(), m, err));
    CHECK(m.indices.size() == 6 && m.indices[1] == 1 && m.indices[2] == 2);
  }

  // 3. Triangle strip without indices: 4 vertices -> 2 triangles.
  {
    const fs::path file = dir / "strip.gltf";
    WriteFile(file, QuadJson(dataUri, R"({"mesh":0})", R"("images":[{"uri":"tex%20one.png"}])",
                             "", 5, false));
    gltf::Model m;
    std::string err;
    CHECK(gltf::Load(file.string(), m, err));
    CHECK(m.indices.size() == 6);
  }

  // 4. .glb with the texture embedded in the binary chunk: extracted once to
  //    the cache, byte for byte.
  {
    std::vector<unsigned char> bin = buf;
    const std::string png = "\x89PNG\r\n\x1a\n-embedded-bytes";
    const size_t imgOffset = bin.size();
    bin.insert(bin.end(), png.begin(), png.end());
    while (bin.size() % 4)
      bin.push_back(0);
    std::string json = QuadJson(R"({"byteLength":)" + std::to_string(bin.size()) + "}",
                                R"({"mesh":0})",
                                R"("images":[{"bufferView":3,"mimeType":"image/png"}])");
    // Add the image's buffer view.
    const std::string views = R"({"buffer":0,"byteOffset":80,"byteLength":12})";
    json.replace(json.find(views), views.size(),
                 views + R"(,{"buffer":0,"byteOffset":)" + std::to_string(imgOffset) +
                     R"(,"byteLength":)" + std::to_string(png.size()) + "}");
    while (json.size() % 4)
      json += ' ';
    std::vector<unsigned char> glb;
    Put<uint32_t>(glb, 0x46546C67); // "glTF"
    Put<uint32_t>(glb, 2);
    Put<uint32_t>(glb, (uint32_t)(12 + 8 + json.size() + 8 + bin.size()));
    Put<uint32_t>(glb, (uint32_t)json.size());
    Put<uint32_t>(glb, 0x4E4F534A); // JSON
    glb.insert(glb.end(), json.begin(), json.end());
    Put<uint32_t>(glb, (uint32_t)bin.size());
    Put<uint32_t>(glb, 0x004E4942); // BIN
    glb.insert(glb.end(), bin.begin(), bin.end());
    const fs::path file = dir / "Crate.glb";
    WriteFile(file, std::string(glb.begin(), glb.end()));

    gltf::Model m;
    std::string err;
    CHECK(gltf::Load(file.string(), m, err));
    if (!err.empty())
      std::fprintf(stderr, "  error: %s\n", err.c_str());
    CHECK(m.parts.size() == 1);
    if (!m.parts.empty()) {
      const fs::path tex = m.parts[0].texturePath;
      CHECK(tex.extension() == ".png");
      CHECK(tex.string().find((dir / "home" / ".ilmeeeengine" / "cache" / "gltf").string()) == 0);
      CHECK(ReadFile(tex) == png);
    }
    std::vector<gltf::Dependency> deps;
    CHECK(gltf::ListDependencies(file.string(), deps, err) && deps.empty());
  }

  // 5. Compressed geometry is refused with a readable reason.
  {
    const fs::path file = dir / "draco.gltf";
    WriteFile(file, QuadJson(dataUri, R"({"mesh":0})", R"("images":[{"uri":"tex%20one.png"}])",
                             R"("extensionsUsed":["KHR_draco_mesh_compression"],)"
                             R"("extensionsRequired":["KHR_draco_mesh_compression"],)"));
    gltf::Model m;
    std::string err;
    CHECK(!gltf::Load(file.string(), m, err));
    CHECK(err.find("KHR_draco_mesh_compression") != std::string::npos);
  }

  // 6. Dependencies of a .gltf: external .bin + image; paths leaving the
  //    folder are not listed.
  {
    fs::create_directories(dir / "pack" / "textures");
    WriteFile(dir / "pack" / "mesh.bin", std::string(buf.begin(), buf.end()));
    WriteFile(dir / "pack" / "textures" / "wood.png", "png");
    WriteFile(dir / "evil.png", "png");
    const fs::path file = dir / "pack" / "table.gltf";
    WriteFile(file, QuadJson(R"({"byteLength":92,"uri":"mesh.bin"})", R"({"mesh":0})",
                             R"("images":[{"uri":"textures/wood.png"},{"uri":"../evil.png"}])"));
    std::vector<gltf::Dependency> deps;
    std::string err;
    CHECK(gltf::ListDependencies(file.string(), deps, err));
    CHECK(deps.size() == 2);
    bool bin = false, png = false;
    for (const auto &d : deps) {
      bin |= d.relative.generic_string() == "mesh.bin";
      png |= d.relative.generic_string() == "textures/wood.png";
    }
    CHECK(bin && png);
    gltf::Model m;
    CHECK(gltf::Load(file.string(), m, err) && m.indices.size() == 6);
  }

  // 7. Not a glTF at all.
  {
    WriteFile(dir / "junk.glb", "hello");
    gltf::Model m;
    std::string err;
    CHECK(!gltf::Load((dir / "junk.glb").string(), m, err) && !err.empty());
  }

  fs::remove_all(dir);
  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures ? 1 : 0;
}
