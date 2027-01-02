#include <core_engine/GltfModel.hpp>

#include <core_engine/UserDataDir.hpp>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>
#include <glm/gtc/type_ptr.hpp>

namespace ilmeee::gltf {

namespace fs = std::filesystem;

namespace {

std::string Lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return s;
}

const char *ResultText(cgltf_result r) {
  switch (r) {
  case cgltf_result_data_too_short: return "file is truncated";
  case cgltf_result_unknown_format: return "not a glTF file";
  case cgltf_result_invalid_json: return "invalid JSON";
  case cgltf_result_invalid_gltf: return "invalid glTF";
  case cgltf_result_invalid_options: return "invalid options";
  case cgltf_result_file_not_found: return "a referenced file was not found";
  case cgltf_result_io_error: return "read error";
  case cgltf_result_out_of_memory: return "out of memory";
  case cgltf_result_legacy_gltf: return "glTF 1.0 is not supported (glTF 2.0 only)";
  default: return "unknown error";
  }
}

// RAII for cgltf_data.
struct Data {
  cgltf_data *p = nullptr;
  ~Data() {
    if (p)
      cgltf_free(p);
  }
};

bool IsDataUri(const char *uri) { return uri && std::strncmp(uri, "data:", 5) == 0; }

// A relative URI from the file, percent-decoded, '/' separated.
std::string DecodedUri(const char *uri) {
  std::string s = uri ? uri : "";
  if (s.empty())
    return s;
  std::vector<char> buf(s.begin(), s.end());
  buf.push_back('\0');
  cgltf_decode_uri(buf.data());
  std::string out = buf.data();
  std::replace(out.begin(), out.end(), '\\', '/');
  return out;
}

// Keeps a URI inside the model's folder tree (no absolute paths, no "..").
bool SafeRelative(const std::string &rel) {
  if (rel.empty() || rel[0] == '/' || rel.find(':') != std::string::npos)
    return false;
  const fs::path p = fs::path(rel).lexically_normal();
  return !p.empty() && p.begin()->string() != "..";
}

std::string ExtForMime(const char *mime, const std::string &fallbackName) {
  const std::string m = mime ? Lower(mime) : "";
  if (m == "image/png") return ".png";
  if (m == "image/jpeg" || m == "image/jpg") return ".jpg";
  if (m == "image/webp") return ".webp";
  if (m == "image/ktx2") return ".ktx2";
  const std::string e = Lower(fs::path(fallbackName).extension().string());
  return e.empty() ? ".png" : e;
}

// Folder for images embedded in this file: changes when the file changes.
fs::path EmbeddedCacheDir(const std::string &path) {
  std::error_code ec;
  const fs::path abs = fs::absolute(path, ec);
  std::uint64_t h = 1469598103934665603ull; // FNV-1a
  auto mix = [&](const std::string &s) {
    for (unsigned char c : s) {
      h ^= c;
      h *= 1099511628211ull;
    }
  };
  mix(abs.generic_string());
  mix(std::to_string(static_cast<unsigned long long>(fs::file_size(abs, ec))));
  mix(std::to_string(static_cast<long long>(
      fs::last_write_time(abs, ec).time_since_epoch().count())));
  char hex[17];
  std::snprintf(hex, sizeof hex, "%016llx", (unsigned long long)h);
  return ilmeee::UserDataRoot() / "cache" / "gltf" / hex;
}

// All elements of a float accessor as T (missing components are 0). Unlike
// cgltf_accessor_read_float this also reads sparse accessors, which exporters
// commonly use for morph targets.
template <typename T> std::vector<T> ReadVectors(const cgltf_accessor *acc) {
  std::vector<T> out;
  if (!acc)
    return out;
  const cgltf_size n = cgltf_num_components(acc->type);
  std::vector<float> raw(acc->count * n);
  if (raw.empty() || !cgltf_accessor_unpack_floats(acc, raw.data(), raw.size()))
    return out;
  out.assign(acc->count, T(0.0f));
  for (cgltf_size i = 0; i < acc->count; ++i)
    for (cgltf_size c = 0; c < std::min(n, (cgltf_size)T::length()); ++c)
      out[i][(int)c] = raw[i * n + c];
  return out;
}

glm::mat4 NodeWorld(const cgltf_node *node) {
  float m[16];
  cgltf_node_transform_world(node, m);
  return glm::make_mat4(m);
}

glm::mat3 NormalMatrix(const glm::mat4 &m) {
  const glm::mat3 linear(m);
  // A flattening transform has no inverse; keep the plain matrix.
  return glm::determinant(linear) != 0.0f ? glm::transpose(glm::inverse(linear)) : linear;
}

class Importer {
public:
  Importer(const std::string &path, cgltf_data *data, Model &out)
      : path_(path), dir_(fs::path(path).parent_path()), data_(data), out_(out) {}

  void Run() {
    out_.boundsMin = glm::vec3(std::numeric_limits<float>::max());
    out_.boundsMax = glm::vec3(-std::numeric_limits<float>::max());
    std::vector<cgltf_node *> roots;
    if (data_->scene) {
      roots.assign(data_->scene->nodes, data_->scene->nodes + data_->scene->nodes_count);
    } else if (data_->scenes_count) {
      for (cgltf_size s = 0; s < data_->scenes_count; ++s)
        roots.insert(roots.end(), data_->scenes[s].nodes,
                     data_->scenes[s].nodes + data_->scenes[s].nodes_count);
    } else {
      for (cgltf_size n = 0; n < data_->nodes_count; ++n)
        if (!data_->nodes[n].parent)
          roots.push_back(&data_->nodes[n]);
    }
    for (cgltf_node *n : roots)
      CollectSkins(n, 0);
    LinkSkeleton();
    for (cgltf_node *n : roots)
      Visit(n, 0);
    // Later vertices may not have had every target.
    for (MorphTarget &t : out_.morphTargets) {
      t.positionDeltas.resize(out_.vertices.size(), glm::vec3(0.0f));
      t.normalDeltas.resize(out_.vertices.size(), glm::vec3(0.0f));
    }
    if (out_.vertices.empty())
      out_.boundsMin = out_.boundsMax = glm::vec3(0.0f);
    if (data_->animations_count)
      out_.warnings.push_back(std::to_string(data_->animations_count) +
                              " animation(s) ignored");
    if (skippedPrimitives_)
      out_.warnings.push_back(std::to_string(skippedPrimitives_) +
                              " point/line primitive(s) skipped");
    if (defaultMorphWeights_)
      out_.warnings.push_back("default morph target weights not applied to the rest pose");
  }

private:
  // Adds the joints of every skin used in the scene to the skeleton. The first
  // skin keeps its own joint order; joints shared between skins are added once.
  void CollectSkins(const cgltf_node *node, int depth) {
    if (!node || depth > 256)
      return;
    if (node->mesh && node->skin && node->skin->joints_count) {
      out_.hasSkin = true;
      for (cgltf_size j = 0; j < node->skin->joints_count; ++j) {
        const cgltf_node *joint = node->skin->joints[j];
        const int index = (int)out_.skeleton.size();
        if (!boneOf_.emplace(joint, index).second)
          continue;
        ilmeee::SkeletonBone bone;
        bone.name = joint->name && *joint->name ? joint->name : "joint_" + std::to_string(index);
        bone.bindPosition = glm::vec3(NodeWorld(joint)[3]);
        out_.skeleton.push_back(std::move(bone));
      }
    }
    for (cgltf_size c = 0; c < node->children_count; ++c)
      CollectSkins(node->children[c], depth + 1);
  }

  void LinkSkeleton() {
    for (const auto &[node, index] : boneOf_)
      out_.skeleton[(size_t)index].parent = NearestBone(node->parent);
  }

  // Bone of the node or its closest ancestor that is a joint, -1 if none.
  // (cgltf_validate has already rejected cyclic hierarchies.)
  int NearestBone(const cgltf_node *node) const {
    for (; node; node = node->parent)
      if (auto it = boneOf_.find(node); it != boneOf_.end())
        return it->second;
    return -1;
  }

  // Joint world * inverse bind matrix for each joint of the skin (rest pose).
  static std::vector<glm::mat4> RestMatrices(const cgltf_skin &skin) {
    std::vector<glm::mat4> rest(skin.joints_count);
    const cgltf_accessor *ibm = skin.inverse_bind_matrices;
    std::vector<float> raw(ibm && ibm->type == cgltf_type_mat4 ? ibm->count * 16 : 0);
    if (!raw.empty() && !cgltf_accessor_unpack_floats(ibm, raw.data(), raw.size()))
      raw.clear();
    for (size_t j = 0; j < rest.size(); ++j) {
      rest[j] = NodeWorld(skin.joints[j]);
      if ((j + 1) * 16 <= raw.size()) // identity when absent
        rest[j] = rest[j] * glm::make_mat4(&raw[j * 16]);
    }
    return rest;
  }

  // Fills joints / weights of `verts` and the rest pose matrix of each. Returns false if the primitive has no usable skin data.
  bool SkinVertices(const cgltf_primitive &prim, const cgltf_skin &skin,
                    std::vector<Vertex> &verts, std::vector<glm::mat4> &transforms) {
    // JOINTS_n / WEIGHTS_n sets, 4 influences each.
    struct Set {
      const cgltf_accessor *joints;
      std::vector<glm::vec4> weights;
    };
    std::vector<Set> sets;
    for (int n = 0;; ++n) {
      const cgltf_accessor *j = cgltf_find_accessor(&prim, cgltf_attribute_type_joints, n);
      const cgltf_accessor *w = cgltf_find_accessor(&prim, cgltf_attribute_type_weights, n);
      if (!j || !w)
        break;
      sets.push_back({j, ReadVectors<glm::vec4>(w)});
    }
    if (sets.empty() || !skin.joints_count)
      return false;
    const std::vector<glm::mat4> rest = RestMatrices(skin);
    transforms.resize(verts.size());
    std::vector<std::pair<float, cgltf_uint>> influences; // weight, skin joint
    for (size_t i = 0; i < verts.size(); ++i) {
      influences.clear();
      for (const Set &set : sets) {
        cgltf_uint j[4] = {0, 0, 0, 0};
        if (i >= set.weights.size() || i >= set.joints->count ||
            !cgltf_accessor_read_uint(set.joints, i, j, 4))
          continue;
        for (int c = 0; c < 4; ++c) {
          const float w = set.weights[i][c];
          if (std::isfinite(w) && w > 0.0f && j[c] < skin.joints_count)
            influences.push_back({w, j[c]});
        }
      }
      if (influences.size() > 4) // keep the strongest four
        std::stable_sort(influences.begin(), influences.end(),
                         [](const auto &a, const auto &b) { return a.first > b.first; });
      influences.resize(std::min<size_t>(influences.size(), 4));
      float total = 0.0f;
      for (const auto &in : influences)
        total += in.first;
      if (!(total > 1e-8f) || !std::isfinite(total)) {
        influences.assign(1, {1.0f, 0});
        total = 1.0f;
      }
      verts[i].joints = glm::ivec4(0);
      verts[i].weights = glm::vec4(0.0f);
      transforms[i] = glm::mat4(0.0f);
      for (size_t k = 0; k < influences.size(); ++k) {
        const float w = influences[k].first / total;
        verts[i].joints[(int)k] = boneOf_.at(skin.joints[influences[k].second]);
        verts[i].weights[(int)k] = w;
        transforms[i] += rest[influences[k].second] * w;
      }
    }
    return true;
  }

  // Appends the primitive's morph targets for the vertices from `base` on.
  // `normalScale` is what each base normal was divided by when normalized, so
  // the deltas stay in proportion to it.
  void MorphTargets(const cgltf_primitive &prim, const cgltf_mesh &mesh, size_t base,
                    const std::vector<glm::mat4> &transforms,
                    const std::vector<float> &normalScale) {
    const size_t count = out_.vertices.size() - base;
    for (cgltf_size t = 0; t < prim.targets_count; ++t) {
      std::string name;
      if (t < mesh.target_names_count && mesh.target_names[t])
        name = mesh.target_names[t];
      if (name.empty())
        name = "target_" + std::to_string(t);
      auto it = std::find_if(out_.morphTargets.begin(), out_.morphTargets.end(),
                             [&](const MorphTarget &m) { return m.name == name; });
      if (it == out_.morphTargets.end())
        it = out_.morphTargets.insert(out_.morphTargets.end(), MorphTarget{name, {}, {}});
      it->positionDeltas.resize(out_.vertices.size(), glm::vec3(0.0f));
      it->normalDeltas.resize(out_.vertices.size(), glm::vec3(0.0f));

      std::vector<glm::vec3> dp, dn;
      const cgltf_morph_target &target = prim.targets[t];
      for (cgltf_size a = 0; a < target.attributes_count; ++a) {
        if (target.attributes[a].type == cgltf_attribute_type_position)
          dp = ReadVectors<glm::vec3>(target.attributes[a].data);
        else if (target.attributes[a].type == cgltf_attribute_type_normal)
          dn = ReadVectors<glm::vec3>(target.attributes[a].data);
      }
      for (size_t i = 0; i < std::min(count, dp.size()); ++i)
        it->positionDeltas[base + i] +=
            glm::mat3(transforms[transforms.size() == count ? i : 0]) * dp[i];
      for (size_t i = 0; i < std::min(count, dn.size()); ++i)
        if (dn[i] != glm::vec3(0.0f))
          it->normalDeltas[base + i] +=
              NormalMatrix(transforms[transforms.size() == count ? i : 0]) * dn[i] / normalScale[i];
    }
  }

  void Visit(cgltf_node *node, int depth) {
    if (!node || depth > 256) // a malformed file could loop
      return;
    if (node->mesh) {
      const cgltf_float *morph = node->weights ? node->weights : node->mesh->weights;
      const cgltf_size morphs = node->weights ? node->weights_count : node->mesh->weights_count;
      for (cgltf_size w = 0; morph && w < morphs; ++w)
        defaultMorphWeights_ |= morph[w] != 0.0f;
      const glm::mat4 world = NodeWorld(node);
      for (cgltf_size p = 0; p < node->mesh->primitives_count; ++p)
        Primitive(node->mesh->primitives[p], world, *node);
    }
    for (cgltf_size c = 0; c < node->children_count; ++c)
      Visit(node->children[c], depth + 1);
  }

  void Primitive(const cgltf_primitive &prim, const glm::mat4 &world, const cgltf_node &node) {
    if (prim.type != cgltf_primitive_type_triangles &&
        prim.type != cgltf_primitive_type_triangle_strip &&
        prim.type != cgltf_primitive_type_triangle_fan) {
      ++skippedPrimitives_;
      return;
    }
    const cgltf_accessor *pos = nullptr, *nrm = nullptr, *uv = nullptr;
    for (cgltf_size a = 0; a < prim.attributes_count; ++a) {
      const cgltf_attribute &at = prim.attributes[a];
      if (at.type == cgltf_attribute_type_position)
        pos = at.data;
      else if (at.type == cgltf_attribute_type_normal)
        nrm = at.data;
      else if (at.type == cgltf_attribute_type_texcoord && at.index == 0)
        uv = at.data;
    }
    if (!pos || pos->count == 0)
      return;

    const uint32_t base = (uint32_t)out_.vertices.size();
    const std::vector<glm::vec3> positions = ReadVectors<glm::vec3>(pos);
    const std::vector<glm::vec3> normals = ReadVectors<glm::vec3>(nrm);
    const std::vector<glm::vec2> uvs = ReadVectors<glm::vec2>(uv);
    if (positions.empty())
      return;
    std::vector<Vertex> verts(positions.size());
    // One matrix for the whole primitive, or one per vertex when skinned (the
    // node's own transform does not apply then).
    std::vector<glm::mat4> transforms;
    if (!node.skin || !SkinVertices(prim, *node.skin, verts, transforms)) {
      transforms.assign(1, world);
      if (out_.hasSkin) {
        // A rigid part of a skinned model (eyes, a hat) follows the joint it
        // is parented to.
        const int bone = NearestBone(&node);
        for (Vertex &v : verts) {
          v.joints = glm::ivec4(std::max(bone, 0), 0, 0, 0);
          v.weights = glm::vec4(1.0f, 0.0f, 0.0f, 0.0f);
        }
      }
    }
    const bool perVertex = transforms.size() == verts.size();
    glm::mat3 normalMat = NormalMatrix(transforms[0]);
    std::vector<float> normalScale(verts.size(), 1.0f);
    for (size_t i = 0; i < verts.size(); ++i) {
      Vertex &v = verts[i];
      const glm::mat4 &m = transforms[perVertex ? i : 0];
      v.pos = glm::vec3(m * glm::vec4(positions[i], 1.0f));
      if (i < normals.size()) {
        if (perVertex)
          normalMat = NormalMatrix(m);
        const glm::vec3 n = normalMat * normals[i];
        const float len = glm::length(n);
        v.normal = len > 1e-8f ? n / len : glm::vec3(0, 1, 0);
        if (len > 1e-8f)
          normalScale[i] = len;
      }
      if (i < uvs.size())
        v.uv = uvs[i];
      out_.boundsMin = glm::min(out_.boundsMin, v.pos);
      out_.boundsMax = glm::max(out_.boundsMax, v.pos);
    }
    out_.vertices.insert(out_.vertices.end(), verts.begin(), verts.end());
    MorphTargets(prim, *node.mesh, base, transforms, normalScale);

    // Index list (generated when the primitive has none), then triangles.
    std::vector<uint32_t> idx;
    if (prim.indices) {
      idx.resize(prim.indices->count);
      for (cgltf_size i = 0; i < prim.indices->count; ++i)
        idx[i] = (uint32_t)cgltf_accessor_read_index(prim.indices, i);
    } else {
      idx.resize(pos->count);
      for (cgltf_size i = 0; i < pos->count; ++i)
        idx[i] = (uint32_t)i;
    }
    std::vector<uint32_t> tris;
    if (prim.type == cgltf_primitive_type_triangles) {
      tris.assign(idx.begin(), idx.begin() + (long)(idx.size() / 3 * 3));
    } else if (prim.type == cgltf_primitive_type_triangle_strip) {
      for (size_t i = 2; i < idx.size(); ++i) {
        if (i % 2 == 0)
          tris.insert(tris.end(), {idx[i - 2], idx[i - 1], idx[i]});
        else
          tris.insert(tris.end(), {idx[i - 1], idx[i - 2], idx[i]});
      }
    } else { // fan
      for (size_t i = 2; i < idx.size(); ++i)
        tris.insert(tris.end(), {idx[0], idx[i - 1], idx[i]});
    }
    // A mirroring transform flips the winding.
    const bool mirrored = glm::determinant(glm::mat3(transforms[0])) < 0.0f;
    Part part;
    part.indexOffset = (uint32_t)out_.indices.size();
    for (size_t t = 0; t + 2 < tris.size(); t += 3) {
      uint32_t a = tris[t], b = tris[t + 1], c = tris[t + 2];
      if (a >= pos->count || b >= pos->count || c >= pos->count)
        continue; // out-of-range index in a broken file
      if (mirrored)
        std::swap(b, c);
      out_.indices.insert(out_.indices.end(), {base + a, base + b, base + c});
    }
    part.indexCount = (uint32_t)out_.indices.size() - part.indexOffset;
    if (!part.indexCount)
      return;
    if (!nrm)
      SmoothNormals(base, part);
    Material(prim.material, part, node.mesh->name);
    out_.parts.push_back(std::move(part));
  }

  // Area-weighted vertex normals for primitives without NORMAL.
  void SmoothNormals(uint32_t base, const Part &part) {
    const size_t n = out_.vertices.size() - base;
    std::vector<glm::vec3> acc(n, glm::vec3(0.0f));
    for (uint32_t i = part.indexOffset; i + 2 < part.indexOffset + part.indexCount; i += 3) {
      const uint32_t a = out_.indices[i] - base, b = out_.indices[i + 1] - base,
                     c = out_.indices[i + 2] - base;
      const glm::vec3 fn = glm::cross(out_.vertices[base + b].pos - out_.vertices[base + a].pos,
                                      out_.vertices[base + c].pos - out_.vertices[base + a].pos);
      acc[a] += fn;
      acc[b] += fn;
      acc[c] += fn;
    }
    for (size_t i = 0; i < n; ++i) {
      const float len = glm::length(acc[i]);
      out_.vertices[base + i].normal = len > 1e-12f ? acc[i] / len : glm::vec3(0, 1, 0);
    }
  }

  void Material(const cgltf_material *mat, Part &part, const char *meshName) {
    if (!mat) {
      part.name = meshName ? meshName : "";
      return;
    }
    part.name = mat->name ? mat->name : (meshName ? meshName : "");
    if (mat->alpha_mode == cgltf_alpha_mode_mask)
      part.alphaCutoff = glm::clamp(mat->alpha_cutoff, 0.0f, 1.0f);
    else if (mat->alpha_mode == cgltf_alpha_mode_blend)
      part.alphaCutoff = 0.4f;
    if (mat->extras.data && mat->has_pbr_metallic_roughness &&
        std::strstr(mat->extras.data, "\"ilmeeeSurface\"")) {
      const auto &pbr = mat->pbr_metallic_roughness;
      part.detailed = true;
      part.roughness = pbr.roughness_factor;
      part.metallic = pbr.metallic_factor;
      if (const cgltf_texture *t = mat->normal_texture.texture; t && t->image) {
        part.normalPath = ImagePath(t->image);
        part.normalScale = mat->normal_texture.scale;
      }
      if (const cgltf_texture *t = pbr.metallic_roughness_texture.texture; t && t->image)
        part.ormPath = ImagePath(t->image);
      // Occlusion is packed in the red channel of the same image.
      part.occlusion = mat->occlusion_texture.texture ? mat->occlusion_texture.scale : 0.0f;
    }
    const cgltf_texture *tex = nullptr;
    if (mat->has_pbr_metallic_roughness) {
      const auto &pbr = mat->pbr_metallic_roughness;
      part.baseColor = glm::make_vec4(pbr.base_color_factor);
      tex = pbr.base_color_texture.texture;
    } else if (mat->has_pbr_specular_glossiness) {
      const auto &sg = mat->pbr_specular_glossiness;
      part.baseColor = glm::make_vec4(sg.diffuse_factor);
      tex = sg.diffuse_texture.texture;
    }
    if (!tex)
      return;
    // The plain image is the PNG/JPEG fallback of WebP / Basis textures.
    const cgltf_image *img = tex->image;
    if (!img && tex->has_webp)
      img = tex->webp_image;
    if (!img && tex->has_basisu)
      img = tex->basisu_image;
    if (!img)
      return;
    part.texturePath = ImagePath(img);
    if (part.texturePath.empty())
      out_.warnings.push_back("texture for material '" + part.name + "' could not be found");
  }

  // On-disk path for an image: the referenced file, or the embedded bytes
  // written to the cache once.
  std::string ImagePath(const cgltf_image *img) {
    const cgltf_size index = (cgltf_size)(img - data_->images);
    if (auto it = imageCache_.find(index); it != imageCache_.end())
      return it->second;
    std::string result;
    std::error_code ec;
    if (img->uri && !IsDataUri(img->uri)) {
      const std::string rel = DecodedUri(img->uri);
      if (SafeRelative(rel)) {
        const fs::path p = (dir_ / fs::path(rel)).lexically_normal();
        if (fs::is_regular_file(p, ec))
          result = p.string();
      }
    } else {
      const unsigned char *bytes = nullptr;
      cgltf_size size = 0;
      void *decoded = nullptr;
      if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
        bytes = (const unsigned char *)img->buffer_view->buffer->data + img->buffer_view->offset;
        size = img->buffer_view->size;
      } else if (IsDataUri(img->uri)) {
        const char *comma = std::strchr(img->uri, ',');
        if (comma && std::strstr(img->uri, ";base64,")) {
          const char *b64 = comma + 1;
          const size_t len = std::strlen(b64);
          size_t pad = 0;
          while (pad < len && pad < 2 && b64[len - 1 - pad] == '=')
            ++pad;
          size = len / 4 * 3 - pad;
          cgltf_options opts{};
          if (cgltf_load_buffer_base64(&opts, size, b64, &decoded) == cgltf_result_success)
            bytes = (const unsigned char *)decoded;
        }
      }
      if (bytes && size) {
        const fs::path dir = EmbeddedCacheDir(path_);
        const std::string name = img->name ? img->name : "";
        const fs::path file = dir / ("image" + std::to_string(index) +
                                     ExtForMime(img->mime_type, name));
        if (!fs::is_regular_file(file, ec)) {
          fs::create_directories(dir, ec);
          const fs::path tmp = file.string() + ".tmp";
          std::ofstream f(tmp, std::ios::binary);
          f.write((const char *)bytes, (std::streamsize)size);
          f.close();
          if (f)
            fs::rename(tmp, file, ec);
          else
            fs::remove(tmp, ec);
        }
        if (fs::is_regular_file(file, ec))
          result = file.string();
      }
      std::free(decoded);
    }
    imageCache_[index] = result;
    return result;
  }

  std::string path_;
  fs::path dir_;
  cgltf_data *data_;
  Model &out_;
  std::map<cgltf_size, std::string> imageCache_;
  size_t skippedPrimitives_ = 0;
  bool defaultMorphWeights_ = false;
  std::unordered_map<const cgltf_node *, int> boneOf_; // joint -> skeleton index
};

// Decoders we do not have: the geometry would be garbage, so refuse.
bool CheckRequiredExtensions(const cgltf_data *data, std::string &error) {
  for (cgltf_size i = 0; i < data->extensions_required_count; ++i) {
    const std::string e = data->extensions_required[i];
    if (e == "KHR_draco_mesh_compression" || e == "EXT_meshopt_compression" ||
        e == "KHR_meshopt_compression") {
      error = "uses " + e + " (compressed geometry), which is not supported yet: export it "
              "again without mesh compression";
      return false;
    }
  }
  return true;
}

// VRM 0.x uses the "VRM" extension, VRM 1.0 "VRMC_vrm".
bool IsVrm0(const cgltf_data *data) {
  for (cgltf_size i = 0; i < data->extensions_used_count; ++i)
    if (std::string(data->extensions_used[i]) == "VRMC_vrm")
      return false;
  for (cgltf_size i = 0; i < data->data_extensions_count; ++i)
    if (data->data_extensions[i].name && std::string(data->data_extensions[i].name) == "VRM")
      return true;
  return false;
}

// Half a turn around Y.
void TurnAround(Model &m) {
  const auto turn = [](glm::vec3 &v) { v = {-v.x, v.y, -v.z}; };
  for (Vertex &v : m.vertices) {
    turn(v.pos);
    turn(v.normal);
  }
  for (MorphTarget &t : m.morphTargets) {
    for (glm::vec3 &d : t.positionDeltas)
      turn(d);
    for (glm::vec3 &d : t.normalDeltas)
      turn(d);
  }
  for (SkeletonBone &b : m.skeleton)
    turn(b.bindPosition);
  const glm::vec3 lo = m.boundsMin, hi = m.boundsMax;
  m.boundsMin = {-hi.x, lo.y, -hi.z};
  m.boundsMax = {-lo.x, hi.y, -lo.z};
}

} // namespace

bool IsGltfPath(const std::string &path) {
  const std::string e = Lower(fs::path(path).extension().string());
  return e == ".gltf" || e == ".glb" || e == ".vrm";
}

bool Load(const std::string &path, Model &out, std::string &error) {
  out = Model{};
  cgltf_options opts{};
  Data data;
  cgltf_result r = cgltf_parse_file(&opts, path.c_str(), &data.p);
  if (r != cgltf_result_success) {
    error = ResultText(r);
    return false;
  }
  if (!CheckRequiredExtensions(data.p, error))
    return false;
  r = cgltf_load_buffers(&opts, data.p, path.c_str());
  if (r != cgltf_result_success) {
    error = std::string("cannot load buffers: ") + ResultText(r);
    return false;
  }
  if (cgltf_validate(data.p) != cgltf_result_success) {
    error = "the file failed glTF validation (broken accessors or buffer views)";
    return false;
  }
  Importer(path, data.p, out).Run();
  if (out.indices.empty()) {
    error = "no triangle geometry";
    return false;
  }
  if (IsVrm0(data.p))
    TurnAround(out);
  return true;
}

bool ListDependencies(const std::string &path, std::vector<Dependency> &out,
                      std::string &error) {
  cgltf_options opts{};
  Data data;
  const cgltf_result r = cgltf_parse_file(&opts, path.c_str(), &data.p);
  if (r != cgltf_result_success) {
    error = ResultText(r);
    return false;
  }
  const fs::path dir = fs::path(path).parent_path();
  std::set<std::string> seen;
  auto add = [&](const char *uri) {
    if (!uri || IsDataUri(uri))
      return;
    const std::string rel = DecodedUri(uri);
    if (!SafeRelative(rel))
      return;
    const fs::path relPath = fs::path(rel).lexically_normal();
    std::error_code ec;
    const fs::path src = dir / relPath;
    if (fs::is_regular_file(src, ec) && seen.insert(relPath.generic_string()).second)
      out.push_back({src, relPath});
  };
  for (cgltf_size b = 0; b < data.p->buffers_count; ++b)
    add(data.p->buffers[b].uri);
  for (cgltf_size i = 0; i < data.p->images_count; ++i)
    add(data.p->images[i].uri);
  return true;
}

} // namespace ilmeee::gltf
