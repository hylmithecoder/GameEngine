#pragma once
// Model previews for the asset Explorer (see ModelFormats.hpp).
//
// Rendering is a small CPU rasterizer (z-buffer, Lambert light, diffuse
// texture, 2x supersampling) so it needs no Vulkan context and can run on a
// background thread. Results are cached as PNG files under
// ~/.ilmeeeengine/thumbnails, keyed by path + size + mtime, so a model is only
// rendered again after it changes.

#include "SoftwareRaster.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

namespace ilmeee {

bool IsPreviewableModel(const std::string &path);

// Any supported model as plain triangles for the software rasterizer.
struct PreviewMesh {
  std::vector<glm::vec3> positions; // one per corner, 3 per triangle
  std::vector<glm::vec2> uvs;       // top-left origin
  std::vector<raster::Part> parts;
  std::vector<glm::vec3> normals;     // one per corner, glTF only (else empty)
  std::vector<uint32_t> vertices;     // the vertex behind each corner, glTF only (else empty)
  std::vector<std::string> partNames; // material names, one per part (empty: .obj)
  bool hasHead = false; // the rig has a head bone
  glm::vec3 head{0.0f}; // its joint (base of the skull)
};
bool LoadPreviewMesh(const std::string &path, PreviewMesh &out, std::string &error);

// Render `modelPath` to a transparent `size` x `size` PNG at `pngPath`.
bool RenderModelThumbnail(const std::string &modelPath,
                          const std::string &pngPath, int size,
                          std::string &error);

class ModelThumbnailCache {
public:
  ModelThumbnailCache() = default;
  ~ModelThumbnailCache();
  ModelThumbnailCache(const ModelThumbnailCache &) = delete;
  ModelThumbnailCache &operator=(const ModelThumbnailCache &) = delete;

  // Returns the cached PNG path once it is ready, "" while it is rendering
  // or when the model cannot be previewed. Never blocks on rendering.
  std::string Request(const std::string &modelPath);

private:
  enum class State { Pending, Ready, Failed };
  struct Entry {
    State state = State::Pending;
    std::string png;
  };
  void Worker();

  std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<std::string> queue_;
  std::unordered_map<std::string, Entry> entries_;
  std::thread worker_;
  bool stopping_ = false;
};

} // namespace ilmeee
