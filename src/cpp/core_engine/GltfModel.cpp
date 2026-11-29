#include <core_engine/GltfModel.hpp>

#include <core_engine/UserDataDir.hpp>

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <set>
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
      Visit(n, 0);
    if (out_.vertices.empty())
      out_.boundsMin = out_.boundsMax = glm::vec3(0.0f);
    if (data_->skins_count)
      out_.warnings.push_back("skins ignored: the model is imported in its rest pose");
    if (data_->animations_count)
      out_.warnings.push_back(std::to_string(data_->animations_count) +
                              " animation(s) ignored");
    if (skippedPrimitives_)
      out_.warnings.push_back(std::to_string(skippedPrimitives_) +
                              " point/line primitive(s) skipped");
    if (morphTargets_)
      out_.warnings.push_back("morph targets ignored");
  }

private:
  void Visit(cgltf_node *node, int depth) {
    if (!node || depth > 256) // a malformed file could loop
      return;
    if (node->mesh) {
      float m[16];
      cgltf_node_transform_world(node, m);
      const glm::mat4 world = glm::make_mat4(m);
      for (cgltf_size p = 0; p < node->mesh->primitives_count; ++p)
        Primitive(node->mesh->primitives[p], world, node->mesh->name);
    }
    for (cgltf_size c = 0; c < node->children_count; ++c)
      Visit(node->children[c], depth + 1);
  }

  void Primitive(const cgltf_primitive &prim, const glm::mat4 &world, const char *meshName) {
    if (prim.type != cgltf_primitive_type_triangles &&
        prim.type != cgltf_primitive_type_triangle_strip &&
        prim.type != cgltf_primitive_type_triangle_fan) {
      ++skippedPrimitives_;
      return;
    }
    if (prim.targets_count)
      ++morphTargets_;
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
    const glm::mat3 normalMat = glm::transpose(glm::inverse(glm::mat3(world)));
    for (cgltf_size i = 0; i < pos->count; ++i) {
      Vertex v;
      float f[4] = {0, 0, 0, 0};
      cgltf_accessor_read_float(pos, i, f, 3);
      v.pos = glm::vec3(world * glm::vec4(f[0], f[1], f[2], 1.0f));
      if (nrm && i < nrm->count) {
        cgltf_accessor_read_float(nrm, i, f, 3);
        const glm::vec3 n = normalMat * glm::vec3(f[0], f[1], f[2]);
        const float len = glm::length(n);
        v.normal = len > 1e-8f ? n / len : glm::vec3(0, 1, 0);
      }
      if (uv && i < uv->count) {
        cgltf_accessor_read_float(uv, i, f, 2);
        v.uv = glm::vec2(f[0], f[1]);
      }
      out_.boundsMin = glm::min(out_.boundsMin, v.pos);
      out_.boundsMax = glm::max(out_.boundsMax, v.pos);
      out_.vertices.push_back(v);
    }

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
    const bool mirrored = glm::determinant(glm::mat3(world)) < 0.0f;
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
    Material(prim.material, part, meshName);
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
  size_t morphTargets_ = 0;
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

} // namespace

bool IsGltfPath(const std::string &path) {
  const std::string e = Lower(fs::path(path).extension().string());
  return e == ".gltf" || e == ".glb";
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
