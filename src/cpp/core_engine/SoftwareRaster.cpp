#include "../../../include/core_engine/SoftwareRaster.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <stb/stb_image.h>

// The editor links no other stb_image_write TU (only the player has one), so
// keep these symbols private to this file.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace fs = std::filesystem;

namespace ilmeee::raster {
namespace {
std::string Lowercase(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return text;
}

glm::vec4 Sample(const Texture &tex, glm::vec2 uv) {
  uv -= glm::floor(uv); // repeat
  const int x = std::min(tex.width - 1, (int)(uv.x * tex.width));
  const int y = std::min(tex.height - 1, (int)(uv.y * tex.height));
  const unsigned char *p = &tex.rgba[((size_t)y * tex.width + x) * 4];
  return glm::vec4(p[0], p[1], p[2], p[3]) / 255.0f;
}
} // namespace

std::string ResolveFile(const fs::path &dir, std::string rel) {
  std::replace(rel.begin(), rel.end(), '\\', '/');
  if (rel.empty())
    return {};
  std::error_code ec;
  fs::path direct = fs::path(rel).is_absolute() ? fs::path(rel) : dir / rel;
  if (fs::is_regular_file(direct, ec))
    return direct.string();
  fs::path current = dir;
  for (const auto &part : fs::path(rel)) {
    if (part == ".")
      continue;
    if (part == "..") {
      current = current.parent_path();
      continue;
    }
    const std::string wanted = Lowercase(part.string());
    bool found = false;
    for (fs::directory_iterator it(current, ec), end; !ec && it != end;
         it.increment(ec)) {
      if (Lowercase(it->path().filename().string()) == wanted) {
        current = it->path();
        found = true;
        break;
      }
    }
    if (!found)
      break;
    if (fs::is_regular_file(current, ec))
      return current.string();
  }
  // Last resort: the bare file name next to the model.
  fs::path sibling = dir / fs::path(rel).filename();
  return fs::is_regular_file(sibling, ec) ? sibling.string() : std::string();
}

bool LoadTexture(const std::string &path, Texture &out, int maxSize) {
  int w = 0, h = 0, n = 0;
  unsigned char *pixels = stbi_load(path.c_str(), &w, &h, &n, 4);
  if (!pixels)
    return false;
  int step = 1;
  while (w / step > maxSize || h / step > maxSize)
    step *= 2;
  out.width = std::max(1, w / step);
  out.height = std::max(1, h / step);
  out.rgba.resize((size_t)out.width * out.height * 4);
  for (int y = 0; y < out.height; ++y)
    for (int x = 0; x < out.width; ++x)
      std::copy_n(pixels + ((size_t)(y * step) * w + x * step) * 4, 4,
                  out.rgba.data() + ((size_t)y * out.width + x) * 4);
  stbi_image_free(pixels);
  return true;
}

View MakeView(float yawDegrees, float pitchDegrees) {
  const float yaw = glm::radians(yawDegrees), pitch = glm::radians(pitchDegrees);
  View v;
  v.toCamera = {std::sin(yaw) * std::cos(pitch), std::sin(pitch),
                std::cos(yaw) * std::cos(pitch)};
  v.right = glm::normalize(glm::cross(glm::vec3(0, 1, 0), v.toCamera));
  v.up = glm::cross(v.toCamera, v.right);
  v.light = glm::normalize(-0.4f * v.right + 0.7f * v.up + 0.6f * v.toCamera);
  return v;
}

Canvas::Canvas(int size, int supersample)
    : size_(size), supersample_(supersample),
      depth_((size_t)Samples() * Samples()), color_((size_t)Samples() * Samples()) {
  Clear();
}

void Canvas::Clear() {
  std::fill(depth_.begin(), depth_.end(), -INFINITY);
  std::fill(color_.begin(), color_.end(), glm::vec4(0.0f));
}

void Canvas::Draw(const std::vector<glm::vec3> &world, const std::vector<glm::vec2> &uvs,
                  const std::vector<Part> &parts, const View &view, glm::vec2 viewCenter,
                  float pixelsPerUnit,
                  std::unordered_map<std::string, Texture> &textureCache,
                  const std::vector<glm::vec3> *normals) {
  const int S = Samples();
  const float scale = pixelsPerUnit * supersample_;
  const auto toScreen = [&](const glm::vec3 &p) {
    return glm::vec3(S * 0.5f + (glm::dot(p, view.right) - viewCenter.x) * scale,
                     S * 0.5f - (glm::dot(p, view.up) - viewCenter.y) * scale,
                     glm::dot(p, view.toCamera));
  };
  for (const auto &part : parts) {
    const Texture *tex = nullptr;
    if (!part.texture.empty()) {
      auto it = textureCache.find(part.texture);
      if (it == textureCache.end()) {
        Texture loaded;
        LoadTexture(part.texture, loaded);
        it = textureCache.emplace(part.texture, std::move(loaded)).first;
      }
      if (it->second.width > 0)
        tex = &it->second;
    }
    const uint32_t end = std::min<uint32_t>(part.first + part.count, (uint32_t)world.size());
    for (uint32_t t = part.first; t + 2 < end; t += 3) {
      const glm::vec3 a = toScreen(world[t]), b = toScreen(world[t + 1]),
                      c = toScreen(world[t + 2]);
      const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
      if (std::abs(area) < 1e-12f || !std::isfinite(area))
        continue;
      // Two-sided Lambert with a flat face normal.
      glm::vec3 n = glm::cross(world[t + 1] - world[t], world[t + 2] - world[t]);
      const float len = glm::length(n);
      n = len > 0 ? n / len : view.toCamera;
      if (glm::dot(n, view.toCamera) < 0)
        n = -n;
      const float flat = 0.45f + 0.55f * std::max(0.0f, glm::dot(n, view.light));
      glm::vec3 lit(0.0f); // light on each corner
      if (normals) {
        const glm::vec3 *v = &(*normals)[t];
        // Seen from behind: light the side that is visible.
        const float side = glm::dot(v[0] + v[1] + v[2], n) < 0 ? -1.0f : 1.0f;
        for (int k = 0; k < 3; ++k)
          lit[k] = side * glm::dot(v[k], view.light);
      }

      const int x0 = std::max(0, (int)std::floor(std::min({a.x, b.x, c.x})));
      const int x1 = std::min(S - 1, (int)std::ceil(std::max({a.x, b.x, c.x})));
      const int y0 = std::max(0, (int)std::floor(std::min({a.y, b.y, c.y})));
      const int y1 = std::min(S - 1, (int)std::ceil(std::max({a.y, b.y, c.y})));
      for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
          const float px = x + 0.5f, py = y + 0.5f;
          const float w0 = ((b.x - px) * (c.y - py) - (b.y - py) * (c.x - px)) / area;
          const float w1 = ((c.x - px) * (a.y - py) - (c.y - py) * (a.x - px)) / area;
          const float w2 = 1.0f - w0 - w1;
          if (w0 < 0 || w1 < 0 || w2 < 0)
            continue;
          const float z = w0 * a.z + w1 * b.z + w2 * c.z;
          const size_t pixel = (size_t)y * S + x;
          if (z <= depth_[pixel])
            continue;
          glm::vec4 base = part.color;
          if (tex) {
            const glm::vec2 uv = w0 * uvs[t] + w1 * uvs[t + 1] + w2 * uvs[t + 2];
            const glm::vec4 texel = Sample(*tex, uv);
            base = glm::vec4(glm::vec3(texel), texel.a * part.color.a);
          }
          if (base.a < part.alphaCutoff)
            continue;
          depth_[pixel] = z;
          float shade = flat;
          if (normals) { // two tones, with a hint of the form left in each
            const float l = w0 * lit[0] + w1 * lit[1] + w2 * lit[2];
            shade = 0.66f + 0.22f * glm::smoothstep(0.22f, 0.34f, l) + 0.12f * std::max(0.0f, l);
          }
          color_[pixel] = glm::vec4(glm::clamp(glm::vec3(base) * shade, 0.0f, 1.0f), 1.0f);
        }
    }
  }
}

void Canvas::Outline(float depthStep, int samples) {
  const int S = Samples();
  std::vector<bool> line(depth_.size());
  for (int y = 0; y < S; ++y)
    for (int x = 0; x < S; ++x) {
      const size_t pixel = (size_t)y * S + x;
      if (color_[pixel].a <= 0.0f)
        continue;
      for (const glm::ivec2 d : {glm::ivec2(samples, 0), glm::ivec2(-samples, 0),
                                 glm::ivec2(0, samples), glm::ivec2(0, -samples)}) {
        const int nx = x + d.x, ny = y + d.y;
        if (nx >= 0 && ny >= 0 && nx < S && ny < S &&
            depth_[(size_t)ny * S + nx] < depth_[pixel] - depthStep)
          line[pixel] = true;
      }
    }
  for (size_t i = 0; i < line.size(); ++i)
    if (line[i])
      color_[i] = glm::vec4(glm::vec3(color_[i]) * 0.3f, color_[i].a);
}

std::vector<unsigned char> Canvas::Resolve(glm::vec4 background) const {
  const int S = Samples(), ss = supersample_;
  std::vector<unsigned char> out((size_t)size_ * size_ * 4);
  for (int y = 0; y < size_; ++y)
    for (int x = 0; x < size_; ++x) {
      glm::vec4 sum(0.0f); // premultiplied
      for (int sy = 0; sy < ss; ++sy)
        for (int sx = 0; sx < ss; ++sx) {
          const glm::vec4 c = color_[(size_t)(y * ss + sy) * S + x * ss + sx];
          sum += glm::vec4(glm::vec3(c) * c.a, c.a);
        }
      sum /= float(ss * ss);
      glm::vec4 px;
      if (background.a > 0) {
        px = glm::vec4(glm::vec3(sum) + glm::vec3(background) * (1 - sum.a), 1.0f);
      } else {
        px = glm::vec4(sum.a > 0 ? glm::vec3(sum) / sum.a : glm::vec3(0), sum.a);
      }
      unsigned char *o = &out[((size_t)y * size_ + x) * 4];
      for (int k = 0; k < 4; ++k)
        o[k] = (unsigned char)std::lround(std::clamp(px[k], 0.0f, 1.0f) * 255);
    }
  return out;
}

bool WritePng(const std::string &path, const std::vector<unsigned char> &rgba,
              int width, int height) {
  std::error_code ec;
  fs::create_directories(fs::path(path).parent_path(), ec);
  const std::string temp = path + ".tmp";
  if (!stbi_write_png(temp.c_str(), width, height, 4, rgba.data(), width * 4))
    return false;
  fs::rename(temp, path, ec);
  return !ec;
}

std::vector<unsigned char> EncodePng(const std::vector<unsigned char> &rgba,
                                     int width, int height) {
  std::vector<unsigned char> out;
  stbi_write_png_to_func(
      [](void *context, void *data, int size) {
        auto *bytes = static_cast<std::vector<unsigned char> *>(context);
        const auto *p = static_cast<unsigned char *>(data);
        bytes->insert(bytes->end(), p, p + size);
      },
      &out, width, height, 4, rgba.data(), width * 4);
  return out;
}

namespace {
void BlendPixel(std::vector<unsigned char> &rgba, int width, int height, int x,
                int y, const unsigned char c[4]) {
  if (x < 0 || y < 0 || x >= width || y >= height || c[3] == 0)
    return;
  unsigned char *dst = &rgba[((size_t)y * width + x) * 4];
  if (c[3] == 255) {
    dst[0] = c[0];
    dst[1] = c[1];
    dst[2] = c[2];
    dst[3] = 255;
    return;
  }
  const int a = c[3], inv = 255 - a;
  dst[0] = (unsigned char)((dst[0] * inv + c[0] * a + 127) / 255);
  dst[1] = (unsigned char)((dst[1] * inv + c[1] * a + 127) / 255);
  dst[2] = (unsigned char)((dst[2] * inv + c[2] * a + 127) / 255);
  dst[3] = (unsigned char)std::min(255, dst[3] + a);
}

// 5x7 uppercase + digit + punctuation bitmaps (MSB = left column).
std::array<unsigned char, 7> GlyphRows(char raw) {
  const unsigned char u = (unsigned char)std::toupper((unsigned char)raw);
  switch (u) {
  case '0': return {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E};
  case '1': return {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E};
  case '2': return {0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F};
  case '3': return {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E};
  case '4': return {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02};
  case '5': return {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E};
  case '6': return {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E};
  case '7': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08};
  case '8': return {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E};
  case '9': return {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C};
  case 'A': return {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
  case 'B': return {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E};
  case 'C': return {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E};
  case 'D': return {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E};
  case 'E': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F};
  case 'F': return {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10};
  case 'G': return {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F};
  case 'H': return {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11};
  case 'I': return {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E};
  case 'J': return {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C};
  case 'K': return {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11};
  case 'L': return {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F};
  case 'M': return {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11};
  case 'N': return {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11};
  case 'O': return {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
  case 'P': return {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10};
  case 'Q': return {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D};
  case 'R': return {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11};
  case 'S': return {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E};
  case 'T': return {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04};
  case 'U': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E};
  case 'V': return {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04};
  case 'W': return {0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11};
  case 'X': return {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11};
  case 'Y': return {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04};
  case 'Z': return {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F};
  case '.': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C};
  case ',': return {0x00, 0x00, 0x00, 0x00, 0x04, 0x04, 0x08};
  case ':': return {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00};
  case '-': return {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00};
  case '+': return {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
  case '/': return {0x01, 0x01, 0x02, 0x04, 0x08, 0x10, 0x10};
  case '#': return {0x0A, 0x1F, 0x0A, 0x0A, 0x1F, 0x0A, 0x00};
  case '[': return {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E};
  case ']': return {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E};
  case '(': return {0x02, 0x04, 0x08, 0x08, 0x08, 0x04, 0x02};
  case ')': return {0x08, 0x04, 0x02, 0x02, 0x02, 0x04, 0x08};
  case '_': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F};
  case '!': return {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04};
  case '?': return {0x0E, 0x11, 0x01, 0x06, 0x04, 0x00, 0x04};
  case '=': return {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00};
  case ' ': return {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
  default:  return {0x1F, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1F};
  }
}
} // namespace

void DrawFilledRect(std::vector<unsigned char> &rgba, int width, int height,
                    int x0, int y0, int x1, int y1,
                    const unsigned char color[4]) {
  if (width <= 0 || height <= 0 || rgba.size() < (size_t)width * height * 4)
    return;
  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  x0 = std::max(0, x0);
  y0 = std::max(0, y0);
  x1 = std::min(width - 1, x1);
  y1 = std::min(height - 1, y1);
  for (int y = y0; y <= y1; ++y)
    for (int x = x0; x <= x1; ++x)
      BlendPixel(rgba, width, height, x, y, color);
}

void DrawRectOutline(std::vector<unsigned char> &rgba, int width, int height,
                     int x0, int y0, int x1, int y1,
                     const unsigned char color[4], int thickness) {
  if (thickness < 1) thickness = 1;
  if (x0 > x1) std::swap(x0, x1);
  if (y0 > y1) std::swap(y0, y1);
  DrawFilledRect(rgba, width, height, x0, y0, x1, y0 + thickness - 1, color);
  DrawFilledRect(rgba, width, height, x0, y1 - thickness + 1, x1, y1, color);
  DrawFilledRect(rgba, width, height, x0, y0, x0 + thickness - 1, y1, color);
  DrawFilledRect(rgba, width, height, x1 - thickness + 1, y0, x1, y1, color);
}

void DrawTinyText(std::vector<unsigned char> &rgba, int width, int height,
                  int x, int y, const std::string &text,
                  const unsigned char color[4], int scale) {
  if (scale < 1) scale = 1;
  if (width <= 0 || height <= 0 || rgba.size() < (size_t)width * height * 4)
    return;
  int cx = x;
  for (char c : text) {
    const auto rows = GlyphRows(c);
    for (int r = 0; r < 7; ++r) {
      for (int col = 0; col < 5; ++col) {
        if (rows[r] & (1 << (4 - col))) {
          for (int sy = 0; sy < scale; ++sy)
            for (int sx = 0; sx < scale; ++sx)
              BlendPixel(rgba, width, height, cx + col * scale + sx,
                         y + r * scale + sy, color);
        }
      }
    }
    cx += 6 * scale;
  }
}

std::vector<unsigned char> BuildContactSheet(
    const std::vector<std::vector<unsigned char>> &frames, int cellW, int cellH,
    int columns, const std::vector<std::string> &labels, int &outWidth,
    int &outHeight, int labelScale) {
  outWidth = outHeight = 0;
  if (frames.empty() || cellW <= 0 || cellH <= 0)
    return {};
  columns = std::clamp(columns, 1, (int)frames.size());
  const int rows = ((int)frames.size() + columns - 1) / columns;
  constexpr int kGap = 2;
  outWidth = columns * cellW + (columns + 1) * kGap;
  outHeight = rows * cellH + (rows + 1) * kGap;
  std::vector<unsigned char> sheet((size_t)outWidth * outHeight * 4);
  for (size_t p = 0; p < (size_t)outWidth * outHeight; ++p) {
    sheet[p * 4 + 0] = 20;
    sheet[p * 4 + 1] = 24;
    sheet[p * 4 + 2] = 32;
    sheet[p * 4 + 3] = 255;
  }
  const unsigned char badgeBg[4] = {12, 16, 24, 200};
  const unsigned char badgeFg[4] = {245, 248, 255, 255};
  const unsigned char border[4] = {55, 65, 85, 255};
  const size_t rowBytes = (size_t)cellW * 4;
  for (size_t i = 0; i < frames.size(); ++i) {
    if (frames[i].size() < (size_t)cellW * cellH * 4)
      continue;
    const int col = (int)i % columns;
    const int row = (int)i / columns;
    const int ox = kGap + col * (cellW + kGap);
    const int oy = kGap + row * (cellH + kGap);
    for (int y = 0; y < cellH; ++y) {
      std::copy_n(frames[i].data() + (size_t)y * rowBytes, rowBytes,
                  sheet.data() + ((size_t)(oy + y) * outWidth + ox) * 4);
    }
    DrawRectOutline(sheet, outWidth, outHeight, ox, oy, ox + cellW - 1,
                    oy + cellH - 1, border, 1);
    if (i < labels.size() && !labels[i].empty()) {
      const int s = std::max(1, labelScale);
      const int textW = (int)labels[i].size() * 6 * s;
      const int textH = 7 * s;
      DrawFilledRect(sheet, outWidth, outHeight, ox + 3, oy + 3,
                     ox + 3 + textW + 4, oy + 3 + textH + 4, badgeBg);
      DrawTinyText(sheet, outWidth, outHeight, ox + 6, oy + 6, labels[i],
                   badgeFg, s);
    }
  }
  return sheet;
}

} // namespace ilmeee::raster
