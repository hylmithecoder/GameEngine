#include "../../../include/core_engine/CharacterReference.hpp"
#include "../../../include/core_engine/ModelFormats.hpp"
#include "../../../include/core_engine/ModelThumbnail.hpp"
#include "../../../include/core_engine/SoftwareRaster.hpp"
#include "../../../vendor/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stb/stb_image.h>
#include <stdexcept>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {
[[noreturn]] void Fail(const std::string &why) { throw std::runtime_error(why); }
} // namespace

struct CharacterViewer::Impl {
  struct Camera {
    raster::View view;
    glm::vec2 center{0.0f};
    float extent = 1.0f; // metres across
  };

  Impl(const std::string &path, float yaw) : frontYaw(yaw) {
    std::string why;
    if (!LoadPreviewMesh(path, mesh, why))
      Fail("cannot load model " + path + ": " + why);
    lo = glm::vec3(INFINITY);
    hi = glm::vec3(-INFINITY);
    for (const auto &p : mesh.positions) {
      lo = glm::min(lo, p);
      hi = glm::max(hi, p);
    }
    const glm::vec3 size = hi - lo;
    if (!(size.y > 1e-6f) || !std::isfinite(size.x + size.y + size.z))
      Fail("the model has no usable size: " + path);
    // Sharper than the raster default: eyes are the point of the face view.
    for (const auto &part : mesh.parts)
      if (!part.texture.empty() && !textures.count(part.texture)) {
        raster::Texture tex;
        raster::LoadTexture(part.texture, tex, 1024);
        textures.emplace(part.texture, std::move(tex));
      }
  }

  Camera CameraFor(const std::string &view, const Closeup *closeup) const {
    Camera cam;
    if (view == "closeup") {
      if (!closeup)
        Fail("view 'closeup' needs a closeup camera");
      cam.view = raster::MakeView(closeup->yaw + frontYaw, closeup->pitch);
      cam.center = {glm::dot(closeup->center, cam.view.right), glm::dot(closeup->center, cam.view.up)};
      cam.extent = closeup->size;
      return cam;
    }
    const float yaw = view == "side" || view == "face_side" ? 90.0f
                      : view == "back"                      ? 180.0f
                      : view == "face_quarter"              ? 40.0f
                                                            : 0.0f;
    cam.view = raster::MakeView(yaw + frontYaw, 0.0f);
    const glm::vec3 size = hi - lo;
    glm::vec3 center = (lo + hi) * 0.5f;
    // One scale for every body view, so they can be compared to each other.
    cam.extent = std::max({size.x, size.y, size.z}) / 0.94f;
    if (view.rfind("face", 0) == 0) {
      float head = size.y / 6.5f; // typical anime proportions
      center.y = hi.y - head * 0.55f;
      if (mesh.hasHead && mesh.head.y > lo.y && mesh.head.y < hi.y) {
        head = std::clamp(hi.y - mesh.head.y, size.y * 0.08f, size.y * 0.3f);
        center = mesh.head + glm::vec3(0, head * 0.42f, 0);
      }
      cam.extent = head * 1.5f;
    }
    cam.center = {glm::dot(center, cam.view.right), glm::dot(center, cam.view.up)};
    return cam;
  }

  PreviewMesh mesh;
  float frontYaw;
  glm::vec3 lo, hi;
  std::unordered_map<std::string, raster::Texture> textures;
};

CharacterViewer::CharacterViewer() = default;
CharacterViewer::~CharacterViewer() = default;

const std::vector<std::string> &CharacterViewer::Views() {
  static const std::vector<std::string> views = {"front", "side",      "back",         "face",
                                                 "face_side", "face_quarter", "closeup"};
  return views;
}

bool CharacterViewer::Load(const std::string &path, float frontYaw, std::string &error) {
  try {
    impl_ = std::make_unique<Impl>(path, frontYaw);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

std::vector<unsigned char> CharacterViewer::Render(const std::string &view, const Closeup *closeup) {
  const Impl::Camera cam = impl_->CameraFor(view, closeup);
  raster::Canvas canvas(kSize, 2);
  canvas.Draw(impl_->mesh.positions, impl_->mesh.uvs, impl_->mesh.parts, cam.view, cam.center,
              kSize / cam.extent, impl_->textures);
  return canvas.Resolve({0.82f, 0.84f, 0.87f, 1.0f});
}

bool CharacterViewer::Pick(const std::string &view, const Closeup *closeup, float x, float y,
                           const std::vector<std::string> &materials, glm::vec3 &out) const {
  const Impl::Camera cam = impl_->CameraFor(view, closeup);
  const PreviewMesh &mesh = impl_->mesh;
  const glm::vec2 at = cam.center + glm::vec2(x - 0.5f, 0.5f - y) * cam.extent;
  float best = -INFINITY;
  for (size_t p = 0; p < mesh.parts.size(); ++p) {
    if (!materials.empty() &&
        (p >= mesh.partNames.size() ||
         std::find(materials.begin(), materials.end(), mesh.partNames[p]) == materials.end()))
      continue;
    const raster::Part &part = mesh.parts[p];
    for (size_t t = part.first; t + 2 < (size_t)part.first + part.count; t += 3) {
      const glm::vec3 *v = &mesh.positions[t];
      glm::vec2 q[3];
      for (int k = 0; k < 3; ++k)
        q[k] = glm::vec2(glm::dot(v[k], cam.view.right), glm::dot(v[k], cam.view.up)) - at;
      const auto cross = [](glm::vec2 a, glm::vec2 b) { return a.x * b.y - a.y * b.x; };
      const float w0 = cross(q[1], q[2]), w1 = cross(q[2], q[0]), w2 = cross(q[0], q[1]);
      const float area = w0 + w1 + w2;
      if (std::abs(area) < 1e-14f || w0 * area < 0 || w1 * area < 0 || w2 * area < 0)
        continue;
      const glm::vec3 point = (w0 * v[0] + w1 * v[1] + w2 * v[2]) / area;
      if (const float depth = glm::dot(point, cam.view.toCamera); depth > best) {
        best = depth;
        out = point;
      }
    }
  }
  return std::isfinite(best);
}

namespace {

constexpr int kCell = CharacterViewer::kSize; // one side of a comparison
constexpr int kMaxStored = 2048;     // stored pictures are at most this large
constexpr int kMaxImageSide = 16384; // refuse to decode anything larger
constexpr const char *kIndexFile = "reference.json";
const glm::vec4 kBackground(0.82f, 0.84f, 0.87f, 1.0f);

using Pixels = std::vector<unsigned char>;

struct Image {
  int width = 0, height = 0;
  Pixels rgba;
};

std::string PictureFile(const std::string &dir, const std::string &view) {
  return (fs::path(dir) / (view + ".png")).string();
}

Image ReadImage(const std::string &path) {
  int w = 0, h = 0, n = 0;
  if (!stbi_info(path.c_str(), &w, &h, &n))
    Fail("cannot read image " + path + " (use PNG or JPG)");
  if (w > kMaxImageSide || h > kMaxImageSide)
    Fail("image is too large: " + path);
  raster::Texture tex;
  if (!raster::LoadTexture(path, tex, kMaxStored))
    Fail("cannot decode image " + path);
  return {tex.width, tex.height, std::move(tex.rgba)};
}

Image Crop(const Image &in, const std::array<float, 4> &r) {
  const int x0 = std::clamp((int)std::lround(r[0] * in.width), 0, in.width - 1);
  const int y0 = std::clamp((int)std::lround(r[1] * in.height), 0, in.height - 1);
  const int x1 = std::clamp((int)std::lround((r[0] + r[2]) * in.width), x0 + 1, in.width);
  const int y1 = std::clamp((int)std::lround((r[1] + r[3]) * in.height), y0 + 1, in.height);
  Image out{x1 - x0, y1 - y0, {}};
  out.rgba.reserve((size_t)out.width * out.height * 4);
  for (int y = y0; y < y1; ++y) {
    const auto row = in.rgba.begin() + ((size_t)y * in.width + x0) * 4;
    out.rgba.insert(out.rgba.end(), row, row + (size_t)out.width * 4);
  }
  return out;
}

// Whole picture inside a kCell square, over the background color.
Pixels FitCell(const Image &in) {
  const float scale = (float)kCell / std::max(in.width, in.height);
  const int w = std::clamp((int)std::lround(in.width * scale), 1, kCell);
  const int h = std::clamp((int)std::lround(in.height * scale), 1, kCell);
  const int ox = (kCell - w) / 2, oy = (kCell - h) / 2;
  Pixels out((size_t)kCell * kCell * 4);
  for (int y = 0; y < kCell; ++y)
    for (int x = 0; x < kCell; ++x) {
      glm::vec4 sum(0.0f); // premultiplied average of the covered source pixels
      if (x >= ox && x < ox + w && y >= oy && y < oy + h) {
        const int sx0 = (int)((int64_t)(x - ox) * in.width / w);
        const int sy0 = (int)((int64_t)(y - oy) * in.height / h);
        const int sx1 = std::max(sx0 + 1, (int)((int64_t)(x - ox + 1) * in.width / w));
        const int sy1 = std::max(sy0 + 1, (int)((int64_t)(y - oy + 1) * in.height / h));
        for (int sy = sy0; sy < sy1; ++sy)
          for (int sx = sx0; sx < sx1; ++sx) {
            const unsigned char *p = &in.rgba[((size_t)sy * in.width + sx) * 4];
            const float a = p[3] / 255.0f;
            sum += glm::vec4(p[0] * a, p[1] * a, p[2] * a, a);
          }
        sum /= (float)((sx1 - sx0) * (sy1 - sy0));
      }
      unsigned char *o = &out[((size_t)y * kCell + x) * 4];
      for (int k = 0; k < 3; ++k)
        o[k] = (unsigned char)std::lround(
            std::clamp(sum[k] + kBackground[k] * 255.0f * (1 - sum.a), 0.0f, 255.0f));
      o[3] = 255;
    }
  return out;
}

void LoadViewer(CharacterViewer &viewer, const std::string &path, float frontYaw) {
  std::string why;
  if (!viewer.Load(path, frontYaw, why))
    Fail(why);
}

bool KnownView(const std::string &view) {
  const auto &all = ReferenceViews();
  return std::find(all.begin(), all.end(), view) != all.end();
}

void Set(const std::string &dir, const ReferenceInput &in, CharacterReference &out) {
  if (in.model.empty() && in.images.empty() && !in.hasFaceCrop && !in.clear)
    Fail("give a model, images, faceCrop or clear");
  const auto name = [](const std::string &path) { return fs::path(path).filename().string(); };

  CharacterReference ref = in.clear ? CharacterReference{} : LoadCharacterReference(dir);
  std::map<std::string, Image> pictures;
  if (!in.model.empty()) {
    if (!IsModelPath(in.model))
      Fail(std::string("the model must be ") + ModelFormatList());
    CharacterViewer model;
    LoadViewer(model, in.model, in.frontYaw);
    for (const std::string &view : ReferenceViews()) {
      pictures[view] = {kCell, kCell, model.Render(view)};
      ref.views[view] = {"model", name(in.model)};
    }
  }
  for (const auto &[view, path] : in.images) {
    if (!KnownView(view))
      Fail("unknown view '" + view + "' (front, side, back, face, face_side)");
    pictures[view] = ReadImage(path);
    ref.views[view] = {"image", name(path)};
  }
  if (in.hasFaceCrop) {
    const auto &r = in.faceCrop;
    for (float v : r)
      if (!std::isfinite(v))
        Fail("faceCrop must be finite numbers");
    if (r[0] < 0 || r[1] < 0 || r[2] <= 0 || r[3] <= 0 || r[0] + r[2] > 1.001f ||
        r[1] + r[3] > 1.001f)
      Fail("faceCrop must be [x, y, width, height] inside 0..1");
    if (in.images.count("face"))
      Fail("give either faceCrop or a face image, not both");
    if (!ref.views.count("front"))
      Fail("faceCrop needs a front image");
    const auto it = pictures.find("front");
    pictures["face"] = Crop(it != pictures.end() ? it->second : ReadImage(PictureFile(dir, "front")), r);
    ref.views["face"] = ref.views["front"];
  }

  std::error_code ec;
  if (!pictures.empty()) {
    fs::create_directories(dir, ec);
    if (!fs::is_directory(dir, ec))
      Fail("cannot create folder " + dir);
  }
  for (const auto &[view, image] : pictures)
    if (!raster::WritePng(PictureFile(dir, view), image.rgba, image.width, image.height))
      Fail("cannot write " + PictureFile(dir, view));
  // Only files this module writes; anything else in the folder is not ours.
  for (const std::string &view : ReferenceViews())
    if (!ref.views.count(view))
      fs::remove(PictureFile(dir, view), ec);
  const fs::path index = fs::path(dir) / kIndexFile;
  if (ref.views.empty()) {
    fs::remove(index, ec);
  } else {
    json views = json::object();
    for (const auto &[view, v] : ref.views)
      views[view] = {{"kind", v.kind}, {"source", v.source}};
    const fs::path temp = index.string() + ".tmp";
    {
      std::ofstream file(temp, std::ios::binary);
      file << json{{"version", 1}, {"views", views}}.dump(
                  2, ' ', false, json::error_handler_t::replace)
           << "\n";
      if (!file.flush())
        Fail("cannot write " + temp.string());
    }
    fs::rename(temp, index, ec);
    if (ec)
      Fail("cannot write " + index.string());
  }
  out = std::move(ref);
}

} // namespace

const std::vector<std::string> &ReferenceViews() {
  static const std::vector<std::string> views = {"front", "side", "back", "face", "face_side"};
  return views;
}

std::string ReferenceDirForAsset(const std::string &modelPath) {
  return (fs::path(modelPath).parent_path() / "reference").string();
}

CharacterReference LoadCharacterReference(const std::string &dir) {
  CharacterReference ref;
  std::ifstream file(fs::path(dir) / kIndexFile, std::ios::binary);
  const json j = file ? json::parse(file, nullptr, false) : json();
  if (!j.is_object() || !j.contains("views") || !j["views"].is_object())
    return ref;
  std::error_code ec;
  for (const auto &[view, v] : j["views"].items()) {
    const auto text = [&](const char *key) {
      return v.is_object() && v.contains(key) && v[key].is_string() ? v[key].get<std::string>()
                                                                    : std::string();
    };
    if (KnownView(view) && fs::is_regular_file(PictureFile(dir, view), ec))
      ref.views[view] = {text("kind"), text("source")};
  }
  return ref;
}

bool SetCharacterReference(const std::string &dir, const ReferenceInput &input,
                           CharacterReference &out, std::string &error) {
  try {
    Set(dir, input, out);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

ReferencePicture JoinPictures(
    const std::string &view,
    const std::vector<std::pair<std::string, std::vector<unsigned char>>> &cells) {
  ReferencePicture sheet;
  sheet.view = view;
  std::vector<Pixels> frames;
  std::vector<std::string> labels;
  for (const auto &[label, pixels] : cells) {
    frames.push_back(pixels);
    labels.push_back(label + " " + view);
  }
  const Pixels rgba = raster::BuildContactSheet(frames, kCell, kCell, (int)frames.size(), labels,
                                                sheet.width, sheet.height);
  sheet.png = raster::EncodePng(rgba, sheet.width, sheet.height);
  if (sheet.png.empty())
    Fail("cannot encode the pictures");
  return sheet;
}

std::vector<unsigned char> ReferenceCell(const std::string &dir, const std::string &view) {
  if (!LoadCharacterReference(dir).views.count(view))
    return {};
  return FitCell(ReadImage(PictureFile(dir, view)));
}

bool CompareCharacterReference(const std::string &modelPath, const std::string &dir,
                               const std::vector<std::string> &wanted,
                               std::vector<ReferencePicture> &out, std::string &error) {
  try {
    const CharacterReference ref = LoadCharacterReference(dir);
    if (ref.views.empty())
      Fail("this character has no reference yet (set_character_reference)");
    for (const std::string &view : wanted)
      if (!ref.views.count(view))
        Fail("no reference for view '" + view + "'");
    CharacterViewer model;
    LoadViewer(model, modelPath, 0.0f);
    std::vector<ReferencePicture> sheets;
    for (const std::string &view : ReferenceViews()) {
      if (!ref.views.count(view) ||
          (!wanted.empty() && std::find(wanted.begin(), wanted.end(), view) == wanted.end()))
        continue;
      sheets.push_back(JoinPictures(view, {{"REFERENCE", ReferenceCell(dir, view)},
                                           {"CHARACTER", model.Render(view)}}));
    }
    out = std::move(sheets);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

} // namespace ilmeee::chargen
