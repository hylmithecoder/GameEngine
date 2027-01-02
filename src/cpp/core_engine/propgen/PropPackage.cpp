// glTF 2.0 writer for the version 2 recipes: every primitive brings its own
// albedo, normal and occlusion/roughness/metallic maps.
#include "PropPackage.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

namespace fs = std::filesystem;

namespace ilmeee::envgen::detail {
using json = nlohmann::json;

namespace {
std::string SafeName(const std::string &name) {
  std::string out;
  for (const char c : name)
    out += std::isalnum((unsigned char)c) || c == '_' || c == '-' ? c : '_';
  return out.empty() ? "part" : out;
}
} // namespace

bool WritePackage(const std::string &directory, const std::string &stem, const std::string &nodeName,
                  const std::vector<PackagePrimitive> &primitives, BakeResult &out, std::string &error) {
  const fs::path dir(directory);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (ec) {
    error = "Failed to create output directory: " + dir.string();
    return false;
  }

  std::vector<uint8_t> bin;
  json views = json::array(), accessors = json::array(), images = json::array(), textures = json::array(), materials = json::array(), prims = json::array();
  const auto view = [&](const void *data, size_t bytes, int target) {
    while (bin.size() % 4)
      bin.push_back(0);
    const size_t offset = bin.size();
    bin.resize(offset + bytes);
    std::memcpy(bin.data() + offset, data, bytes);
    views.push_back({{"buffer", 0}, {"byteOffset", offset}, {"byteLength", bytes}, {"target", target}});
    return (int)views.size() - 1;
  };
  std::map<std::string, int> textureOf;
  const auto texture = [&](const std::string &file) {
    const auto [it, added] = textureOf.try_emplace(file, (int)textures.size());
    if (added) {
      images.push_back({{"uri", file}});
      textures.push_back({{"sampler", 0}, {"source", (int)images.size() - 1}});
      out.texturePaths.push_back((dir / file).string());
    }
    return it->second;
  };

  struct Job {
    std::string path;
    const Image *image;
  };
  std::vector<Job> jobs;
  vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
  std::map<std::string, std::string> copied; // source image -> file
  for (const PackagePrimitive &p : primitives) {
    if (p.verts.empty() || p.tris.empty())
      continue;
    const std::string base = stem + (p.name.empty() ? "" : "_" + SafeName(p.name));
    json material = {{"name", p.name.empty() ? "prop" : p.name}, {"doubleSided", p.alphaCutoff > 0.0f}};
    json pbr = {{"baseColorFactor", {p.color.r, p.color.g, p.color.b, p.color.a}}, {"metallicFactor", 0.0}, {"roughnessFactor", 0.8}};
    if (p.maps.albedo.width > 0) {
      jobs.push_back({(dir / (base + "_albedo.png")).string(), &p.maps.albedo});
      pbr["baseColorTexture"] = {{"index", texture(base + "_albedo.png")}};
      if (p.maps.normal.width > 0) {
        jobs.push_back({(dir / (base + "_normal.png")).string(), &p.maps.normal});
        material["normalTexture"] = {{"index", texture(base + "_normal.png")}};
      }
      if (p.maps.orm.width > 0) {
        jobs.push_back({(dir / (base + "_orm.png")).string(), &p.maps.orm});
        const int orm = texture(base + "_orm.png");
        pbr["metallicRoughnessTexture"] = {{"index", orm}};
        pbr["metallicFactor"] = 1.0;
        pbr["roughnessFactor"] = 1.0;
        material["occlusionTexture"] = {{"index", orm}};
      }
      // The engine turns its PBR shading on only for materials that say so;
      // other models keep the look they always had.
      material["extras"] = {{"ilmeeeSurface", 1}};
    } else if (!p.sourceTexture.empty()) {
      auto [it, added] = copied.try_emplace(p.sourceTexture);
      if (added) { // the package must not depend on files elsewhere
        const fs::path from(p.sourceTexture);
        it->second = stem + "_import" + std::to_string(copied.size()) + "_" + SafeName(from.stem().string()) + from.extension().string();
        const fs::path to = dir / it->second;
        if (!fs::equivalent(from, to, ec) && !fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec)) {
          error = "Cannot copy " + from.string() + ": " + ec.message();
          return false;
        }
      }
      pbr["baseColorTexture"] = {{"index", texture(it->second)}};
    }
    if (p.alphaCutoff > 0.0f) {
      material["alphaMode"] = "MASK";
      material["alphaCutoff"] = p.alphaCutoff;
    }
    material["pbrMetallicRoughness"] = std::move(pbr);
    materials.push_back(std::move(material));

    std::vector<float> pos, normal, uv;
    vec3 plo(std::numeric_limits<float>::max()), phi(std::numeric_limits<float>::lowest());
    for (const BakedVertex &v : p.verts) {
      pos.insert(pos.end(), {v.pos.x, v.pos.y, v.pos.z});
      normal.insert(normal.end(), {v.normal.x, v.normal.y, v.normal.z});
      uv.insert(uv.end(), {v.uv.x, v.uv.y});
      plo = glm::min(plo, v.pos);
      phi = glm::max(phi, v.pos);
    }
    lo = glm::min(lo, plo);
    hi = glm::max(hi, phi);
    const auto accessor = [&](int bufferView, int component, size_t count, const char *type) {
      accessors.push_back({{"bufferView", bufferView}, {"componentType", component}, {"count", count}, {"type", type}});
      return (int)accessors.size() - 1;
    };
    const int a = accessor(view(pos.data(), pos.size() * 4, 34962), 5126, p.verts.size(), "VEC3");
    accessors[(size_t)a]["min"] = {plo.x, plo.y, plo.z};
    accessors[(size_t)a]["max"] = {phi.x, phi.y, phi.z};
    const int n = accessor(view(normal.data(), normal.size() * 4, 34962), 5126, p.verts.size(), "VEC3");
    const int t = accessor(view(uv.data(), uv.size() * 4, 34962), 5126, p.verts.size(), "VEC2");
    const int i = accessor(view(p.tris.data(), p.tris.size() * 4, 34963), 5125, p.tris.size(), "SCALAR");
    prims.push_back({{"attributes", {{"POSITION", a}, {"NORMAL", n}, {"TEXCOORD_0", t}}}, {"indices", i}, {"material", (int)materials.size() - 1}});
    out.vertexCount += p.verts.size();
    out.triangleCount += p.tris.size() / 3;
  }
  if (prims.empty()) {
    error = "The recipe produced no triangles (are all parts hidden?)";
    return false;
  }

  std::vector<char> failed(jobs.size(), 0);
  Parallel((int)jobs.size(), 1, [&](int b, int e) {
    for (int k = b; k < e; ++k)
      failed[(size_t)k] = !WritePng(jobs[(size_t)k].path, *jobs[(size_t)k].image);
  });
  for (size_t k = 0; k < jobs.size(); ++k)
    if (failed[k]) {
      error = "Failed to write texture: " + jobs[k].path;
      return false;
    }

  const fs::path binPath = dir / (stem + ".bin"), gltfPath = dir / (stem + ".gltf");
  {
    std::ofstream file(binPath, std::ios::binary | std::ios::trunc);
    file.write(reinterpret_cast<const char *>(bin.data()), (std::streamsize)bin.size());
    if (!file.flush()) {
      error = "Failed to write binary buffer: " + binPath.string();
      return false;
    }
  }
  json gltf = {{"asset", {{"version", "2.0"}, {"generator", "IlmeeeEngine PropGenerator"}}},
               {"scene", 0},
               {"scenes", json::array({{{"nodes", {0}}}})},
               {"nodes", json::array({{{"mesh", 0}, {"name", nodeName}}})},
               {"meshes", json::array({{{"name", nodeName}, {"primitives", prims}}})},
               {"materials", materials},
               {"buffers", json::array({{{"uri", stem + ".bin"}, {"byteLength", bin.size()}}})},
               {"bufferViews", views},
               {"accessors", accessors}};
  if (!textures.empty()) {
    gltf["samplers"] = json::array({{{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}}});
    gltf["images"] = images;
    gltf["textures"] = textures;
  }
  {
    std::ofstream file(gltfPath, std::ios::trunc);
    file << gltf.dump(1) << '\n';
    if (!file.flush()) {
      error = "Failed to write glTF file: " + gltfPath.string();
      return false;
    }
  }
  out.gltfPath = gltfPath.string();
  out.binPath = binPath.string();
  out.boundsMin = lo;
  out.boundsMax = hi;
  out.materialCount = materials.size();
  return true;
}

bool BakePropPrimitives(const std::string &type, const PropSpec &spec, uint32_t seed, float wear, const std::string &projectRoot,
                        const PropQuality &quality, std::vector<PackagePrimitive> &out, std::string &error) {
  Assembly a;
  a.lod = quality.lod;
  if (!AssembleProp(type, spec, seed, wear, projectRoot, a, error))
    return false;
  BakedProp baked;
  if (!BakeAssembly(a, Saturate(wear), quality.textureSize, baked, error, quality.maxTexture))
    return false;
  if (!baked.tris.empty()) {
    PackagePrimitive p;
    p.verts = std::move(baked.verts);
    p.tris = std::move(baked.tris);
    p.maps = std::move(baked.maps);
    out.push_back(std::move(p));
  }
  for (ImportedPart &part : a.imported)
    for (auto &piece : part.pieces) {
      PackagePrimitive p;
      p.name = part.name;
      p.color = piece.color;
      p.alphaCutoff = piece.alphaCutoff;
      p.sourceTexture = piece.texture;
      for (const Vertex &v : piece.verts)
        p.verts.push_back({v.pos, v.normal, v.st});
      p.tris = std::move(piece.tris);
      out.push_back(std::move(p));
    }
  return true;
}

} // namespace ilmeee::envgen::detail
