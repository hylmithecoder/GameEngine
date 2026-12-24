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
#include <unordered_map>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {
[[noreturn]] void Fail(const std::string &why) { throw std::runtime_error(why); }

using Pixels = std::vector<unsigned char>;
constexpr unsigned char kOutline[4] = {235, 20, 40, 255};

// Smooth normals for formats whose preview has none.
std::vector<glm::vec3> SmoothNormals(const std::vector<glm::vec3> &positions) {
  struct Hash {
    size_t operator()(const glm::vec3 &p) const {
      const std::hash<float> h;
      return h(p.x) * 73856093u ^ h(p.y) * 19349663u ^ h(p.z) * 83492791u;
    }
  };
  std::unordered_map<glm::vec3, glm::vec3, Hash> sums;
  for (size_t t = 0; t + 2 < positions.size(); t += 3) {
    const glm::vec3 n = glm::cross(positions[t + 1] - positions[t], positions[t + 2] - positions[t]);
    for (int k = 0; k < 3; ++k)
      sums.try_emplace(positions[t + k], 0.0f).first->second += n;
  }
  std::vector<glm::vec3> out;
  out.reserve(positions.size());
  for (const glm::vec3 &p : positions) {
    const auto it = sums.find(p);
    const float len = it == sums.end() ? 0.0f : glm::length(it->second);
    out.push_back(len > 0.0f ? it->second / len : glm::vec3(0, 1, 0));
  }
  return out;
}

void DrawLine(Pixels &rgba, int size, glm::vec2 a, glm::vec2 b) {
  const int steps = std::clamp((int)std::ceil(glm::distance(a, b)), 1, 4 * size);
  for (int i = 0; i <= steps; ++i) {
    const glm::ivec2 p(glm::round(glm::mix(a, b, (float)i / (float)steps)));
    raster::DrawFilledRect(rgba, size, size, p.x, p.y, p.x + 1, p.y + 1, kOutline);
  }
}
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
    if (mesh.normals.size() != mesh.positions.size())
      mesh.normals = SmoothNormals(mesh.positions);
    MeasureFace(mesh, frontYaw, face, faceNote);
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
  FaceShape face;
  std::string faceNote;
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

std::vector<unsigned char> CharacterViewer::Render(const std::string &view, const Closeup *closeup,
                                                   bool hideHair, bool transparent) {
  Impl::Camera cam = impl_->CameraFor(view, closeup);
  // Mostly from the front: the shadow edge then follows the shape of the jaw.
  // Straight at the face, both sides get the same light.
  const float aside = std::abs(cam.view.toCamera.z) > 0.999f ? 0.0f : -0.2f;
  cam.view.light = glm::normalize(aside * cam.view.right + 0.5f * cam.view.up + 0.85f * cam.view.toCamera);
  const PreviewMesh &mesh = impl_->mesh;
  std::vector<raster::Part> parts;
  for (size_t p = 0; p < mesh.parts.size(); ++p)
    if (!hideHair || p >= mesh.partNames.size() ||
        (mesh.partNames[p] != "Hair" && mesh.partNames[p] != "Accessory"))
      parts.push_back(mesh.parts[p]);
  raster::Canvas canvas(kSize, 2);
  canvas.Draw(mesh.positions, mesh.uvs, parts, cam.view, cam.center, kSize / cam.extent,
              impl_->textures, &mesh.normals);
  canvas.Outline(cam.extent * 0.02f, 2);
  return canvas.Resolve({0.82f, 0.84f, 0.87f, transparent ? 0.0f : 1.0f});
}

const FaceShape &CharacterViewer::Face(std::string *why) const {
  if (why)
    *why = impl_->faceNote;
  return impl_->face;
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

// Whole picture inside a kCell square, over the background color. `shape` gets
// which pixels it covers.
Pixels FitCell(const Image &in, std::vector<bool> *shape = nullptr) {
  const float scale = (float)kCell / std::max(in.width, in.height);
  const int w = std::clamp((int)std::lround(in.width * scale), 1, kCell);
  const int h = std::clamp((int)std::lround(in.height * scale), 1, kCell);
  const int ox = (kCell - w) / 2, oy = (kCell - h) / 2;
  Pixels out((size_t)kCell * kCell * 4);
  if (shape)
    shape->assign((size_t)kCell * kCell, false);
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
      if (shape)
        (*shape)[(size_t)y * kCell + x] = sum.a > 0.5f;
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
  if (in.model.empty() && in.styleId.empty() && in.images.empty() && !in.hasFaceCrop && !in.clear)
    Fail("give a model, faceStyle, images, faceCrop or clear");
  if (!in.model.empty() && !in.styleId.empty())
    Fail("give either a model or a faceStyle, not both");
  const auto name = [](const std::string &path) { return fs::path(path).filename().string(); };

  CharacterReference ref = in.clear ? CharacterReference{} : LoadCharacterReference(dir);
  std::map<std::string, Image> pictures;
  if (!in.model.empty()) {
    if (!IsModelPath(in.model))
      Fail(std::string("the model must be ") + ModelFormatList());
    CharacterViewer model;
    LoadViewer(model, in.model, in.frontYaw);
    for (const std::string &view : ReferenceViews()) {
      pictures[view] = {kCell, kCell, model.Render(view, nullptr, false, true)};
      ref.views[view] = {"model", name(in.model)};
    }
    ref.face = model.Face(&ref.faceNote);
  }
  if (!in.styleId.empty()) {
    for (const char *view : {"face", "face_side"}) {
      pictures[view] = ReadImage((fs::path(in.styleFolder) / (in.styleId + "_" + view + ".png")).string());
      ref.views[view] = {"style", in.styleId};
    }
    ref.face = in.styleShape;
    ref.faceNote.clear();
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

  if (in.images.count("face") || in.hasFaceCrop) {
    ref.face = {}; // belongs to the picture that was replaced
    ref.faceNote.clear();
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
      json stored = {{"version", 1}, {"views", views}};
      if (ref.face.Valid())
        stored["face"] = FaceShapeToJson(ref.face);
      else if (!ref.faceNote.empty())
        stored["faceNote"] = ref.faceNote;
      file << stored.dump(-1, ' ', false, json::error_handler_t::replace)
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
  if (ref.views.count("face") && ref.views["face"].kind != "image") {
    if (j.contains("face"))
      ref.face = FaceShapeFromJson(j["face"]);
    if (j.contains("faceNote") && j["faceNote"].is_string())
      ref.faceNote = j["faceNote"].get<std::string>();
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
  const Pixels rgba = raster::BuildContactSheet(frames, kCell, kCell, frames.size() == 4 ? 2 : (int)frames.size(), labels,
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

std::string FaceShapeProblem(const CharacterReference &ref, const CharacterViewer &character) {
  std::string why;
  if (!ref.face.Valid()) {
    const auto it = ref.views.find("face");
    if (it == ref.views.end() || it->second.kind == "image")
      return "face shape numbers need a 3D model or a faceStyle as reference, not a picture";
    return ref.faceNote.empty() ? "this reference was stored by an older version: run "
                                  "set_character_reference with the same model again"
                                : "no face shape: " + ref.faceNote;
  }
  return character.Face(&why).Valid() ? "" : "no face shape of the character: " + why;
}

std::vector<unsigned char> CharacterViewer::RenderOverlay(const std::string &dir, const std::string &view,
                                                          const Closeup *closeup) {
  const CharacterReference ref = LoadCharacterReference(dir);
  const Impl::Camera cam = impl_->CameraFor(view, closeup);
  if (view == "front" || view == "side" || view == "back") {
    const auto it = ref.views.find(view);
    if (it == ref.views.end() || it->second.kind != "model") // pictures are framed freely
      return {};
    std::vector<bool> shape;
    FitCell(ReadImage(PictureFile(dir, view)), &shape);
    if (shape[0]) // stored without transparency by an older version
      return {};
    Pixels out = Render(view, closeup);
    for (int y = 1; y + 1 < kSize; ++y)
      for (int x = 1; x + 1 < kSize; ++x) {
        const size_t i = (size_t)y * kSize + x;
        if (shape[i] && !(shape[i - 1] && shape[i + 1] && shape[i - kSize] && shape[i + kSize]))
          raster::DrawFilledRect(out, kSize, kSize, x, y, x + 1, y + 1, kOutline);
      }
    return out;
  }
  const bool front = cam.view.toCamera.z > 0.999f, side = std::abs(cam.view.toCamera.x) > 0.999f;
  const FaceShape &own = impl_->face;
  if (!ref.face.Valid() || !own.Valid() || !(front || side))
    return {};
  Pixels out = Render(view, closeup, true);
  const float scale = own.Height() / ref.face.Height();
  const auto pixel = [&](const glm::vec3 &p) {
    const glm::vec2 v = glm::vec2(glm::dot(p, cam.view.right), glm::dot(p, cam.view.up)) - cam.center;
    return (glm::vec2(v.x, -v.y) / cam.extent + 0.5f) * (float)kSize;
  };
  for (const float sign : front ? std::vector<float>{1.0f, -1.0f} : std::vector<float>{1.0f}) {
    bool started = false;
    glm::vec2 last(0.0f);
    for (int i = 0; i < FaceShape::kLevels; ++i) {
      const float level = FaceShape::Level(i), half = ref.face.halfWidth[(size_t)i];
      if (front ? half <= 0.0f : level < -0.001f)
        continue;
      const glm::vec3 at = front ? glm::vec3(sign * half * scale, own.Y(level), 0.0f)
                                 : glm::vec3(0.0f, own.Y(level), own.eyeZ + ref.face.profile[(size_t)i] * scale);
      if (!started && front) // close the chin
        last = pixel({0.0f, at.y, 0.0f});
      if (started || front)
        DrawLine(out, kSize, last, pixel(at));
      last = pixel(at);
      started = true;
    }
  }
  if (!front) {
    for (int i = 0; i + 1 < FaceShape::kJaw && ref.face.HasJaw(); ++i) {
      const auto at = [&](int k) {
        return pixel({0.0f, own.chinY + ref.face.jaw[(size_t)k] * scale,
                      own.eyeZ - FaceShape::JawDepth(k) * own.Height()});
      };
      DrawLine(out, kSize, at(i), at(i + 1));
    }
    return out;
  }
  const auto line = [&](const std::vector<glm::vec2> &points) {
    for (size_t i = 0; i + 1 < points.size(); ++i)
      DrawLine(out, kSize, pixel({points[i], 0.0f}), pixel({points[i + 1], 0.0f}));
  };
  for (const float sign : {1.0f, -1.0f})
    if (ref.face.HasEyes())
      for (const auto *lid : {&ref.face.lidTop, &ref.face.lidBottom}) {
        std::vector<glm::vec2> points;
        for (size_t i = 0; i < lid->size(); ++i)
          points.push_back({sign * scale * glm::mix(ref.face.eyeInner, ref.face.eyeOuter, (float)i / (float)(lid->size() - 1)),
                            own.eyeY + scale * (*lid)[i]});
        line(points);
      }
  if (ref.face.HasMouth()) {
    std::vector<glm::vec2> points;
    for (int i = -6; i <= 6; ++i)
      points.push_back({scale * ref.face.mouthHalf * (float)i / 6.0f,
                        own.chinY + scale * (ref.face.mouthY + ref.face.mouthCorner * (float)(i * i) / 36.0f)});
    line(points);
  }
  return out;
}

std::vector<unsigned char> CharacterViewer::RenderProportions(const std::string &view) {
  const Impl::Camera cam = impl_->CameraFor(view, nullptr);
  const FaceShape &f = impl_->face;
  Pixels out = Render(view, nullptr, true);
  if (!f.Valid())
    return out;
  const bool side = view == "face_side";
  constexpr unsigned char kRow[4] = {40, 90, 200, 255}, kColumn[4] = {20, 140, 90, 255};
  const auto pixel = [&](const glm::vec3 &p) {
    const glm::vec2 v = glm::vec2(glm::dot(p, cam.view.right), glm::dot(p, cam.view.up)) - cam.center;
    return glm::ivec2(glm::round((glm::vec2(v.x, -v.y) / cam.extent + 0.5f) * (float)kSize));
  };
  const auto dashes = [&](glm::ivec2 a, glm::ivec2 b, const unsigned char *color) {
    const bool flat = a.y == b.y;
    for (int i = flat ? a.x : a.y; i < (flat ? b.x : b.y); i += 9)
      raster::DrawFilledRect(out, kSize, kSize, flat ? i : a.x, flat ? a.y : i, flat ? i + 5 : a.x + 1,
                             flat ? a.y + 1 : i + 5, color);
  };
  const auto number = [](float v) {
    char text[16];
    std::snprintf(text, sizeof text, "%.2f", v);
    return std::string(text);
  };
  std::vector<std::pair<const char *, float>> rows = {
      {"BROWS", 1.4f}, {"EYE LINE", 1.0f}, {"NOSE TIP", f.noseLevel}};
  if (f.HasMouth())
    rows.push_back({"MOUTH", f.mouthY / f.Height()});
  rows.push_back({"CHIN WIDTH", 0.1f});
  rows.push_back({"CHIN", 0.0f});
  for (const auto &[name, level] : rows) {
    const int y = pixel({0.0f, f.Y(level), 0.0f}).y;
    dashes({6, y}, {kSize - 6, y}, kRow);
    const bool below = level == 0.0f; // the last two rows are close together
    raster::DrawTinyText(out, kSize, kSize, 8, below ? y + 4 : y - 17, name + (" " + number(level)), kRow, 2);
    if (!side) {
      const std::string half = "HALF " + number(FaceShape::At(f.halfWidth, level) / f.Height());
      raster::DrawTinyText(out, kSize, kSize, kSize - 8 - 12 * (int)half.size(), below ? y + 4 : y - 17, half, kRow, 2);
    }
  }
  const int top = pixel({0.0f, f.Y(1.3f), 0.0f}).y, bottom = pixel({0.0f, f.Y(-0.1f), 0.0f}).y;
  if (side) {
    const int x = pixel({0.0f, f.eyeY, f.eyeZ}).x; // straight down from the eye line
    dashes({x, top}, {x, bottom}, kColumn);
    for (int i = 0; i + 1 < FaceShape::kJaw && f.HasJaw(); ++i) { // the jaw line
      const auto at = [&](int k) {
        return pixel({0.0f, f.chinY + f.jaw[(size_t)k], f.eyeZ - FaceShape::JawDepth(k) * f.Height()});
      };
      DrawLine(out, kSize, glm::vec2(at(i)), glm::vec2(at(i + 1)));
    }
  } else if (f.HasEyes()) {
    for (const float at : {-f.eyeOuter, -f.eyeInner, f.eyeInner, f.eyeOuter})
      dashes({pixel({at, 0, 0}).x, top}, {pixel({at, 0, 0}).x, pixel({0.0f, f.Y(0.6f), 0.0f}).y}, kColumn);
    if (f.HasMouth())
      for (const float at : {-f.mouthHalf, f.mouthHalf})
        dashes({pixel({at, 0, 0}).x, pixel({0.0f, f.Y(0.5f), 0.0f}).y}, {pixel({at, 0, 0}).x, bottom}, kColumn);
  }
  return out;
}

json FaceProportions(const FaceShape &f) {
  if (!f.Valid())
    return nullptr;
  const float size = f.Height();
  const auto tidy = [&](float metres) { return std::round((double)(metres / size) * 1000.0) / 1000.0; };
  json half = json::object(), forward = json::object();
  for (const auto &[name, level] : {std::pair("temples", 1.3f), std::pair("eyes", 1.0f), std::pair("cheeks", 0.8f),
                                    std::pair("nose", 0.6f), std::pair("jaw", 0.45f), std::pair("mouth", 0.3f),
                                    std::pair("belowMouth", 0.2f), std::pair("chin", 0.1f)}) {
    half[name] = tidy(FaceShape::At(f.halfWidth, level));
    forward[name] = tidy(FaceShape::At(f.profile, level));
  }
  json out = {{"unit", "face heights (chin to eye line)"}, {"halfWidth", half}, {"profileForward", forward},
              {"noseTipHeight", std::round((double)f.noseLevel * 1000.0) / 1000.0}};
  if (f.HasJaw())
    out["jawLineHeight"] = {{"front", tidy(f.jaw[0])}, {"middle", tidy(f.jaw[3])}, {"belowEar", tidy(f.jaw[6])}};
  if (f.HasEyes())
    out["eyes"] = {{"width", tidy(f.eyeOuter - f.eyeInner)},
                   {"height", tidy(f.lidTop[4] - f.lidBottom[4])},
                   {"innerCornerFromMiddle", tidy(f.eyeInner)},
                   {"outerCornerAboveInner", tidy(f.lidTop[8] - f.lidTop[0])}};
  if (f.HasMouth())
    out["mouth"] = {{"halfWidth", tidy(f.mouthHalf)}, {"height", tidy(f.mouthY)}, {"cornersRaised", tidy(f.mouthCorner)}};
  return out;
}

bool CompareCharacterReference(const std::string &modelPath, const std::string &dir,
                               const CompareOptions &options, ReferenceComparison &out,
                               std::string &error) {
  try {
    const CharacterReference ref = LoadCharacterReference(dir);
    const std::vector<std::string> &wanted = options.views;
    if (ref.views.empty())
      Fail("this character has no reference yet (set_character_reference)");
    for (const std::string &view : wanted)
      if (!ref.views.count(view))
        Fail("no reference for view '" + view + "'");
    CharacterViewer model;
    LoadViewer(model, modelPath, 0.0f);
    ReferenceComparison result;
    for (const std::string &view : ReferenceViews()) {
      if (!ref.views.count(view) ||
          (!wanted.empty() && std::find(wanted.begin(), wanted.end(), view) == wanted.end()))
        continue;
      std::vector<std::pair<std::string, Pixels>> cells = {
          {"REFERENCE", ReferenceCell(dir, view)},
          {"CHARACTER", model.Render(view, nullptr, options.hideHair)}};
      if (options.overlay)
        if (Pixels overlay = model.RenderOverlay(dir, view); !overlay.empty())
          cells.push_back({"OVERLAY", std::move(overlay)});
      result.pictures.push_back(JoinPictures(view, cells));
    }
    result.note = FaceShapeProblem(ref, model);
    if (result.note.empty())
      result.faceShape = CompareFaceShapes(ref.face, model.Face());
    out = std::move(result);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

} // namespace ilmeee::chargen
