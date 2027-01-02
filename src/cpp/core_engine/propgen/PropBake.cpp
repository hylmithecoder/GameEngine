// Turns an assembly into one textured mesh: packs the charts into an atlas,
// ray-traces occlusion, paints materials, decals and wear.
#include "PropInternal.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>

#include <stb/stb_image.h> // implementation in the stb_impl library

#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#ifdef __GNUC__
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#endif
#include <stb/stb_truetype.h>
#ifdef __GNUC__
#pragma GCC diagnostic pop
#endif

namespace fs = std::filesystem;

namespace ilmeee::envgen::detail {
namespace {

// ---- Ray tracing ------------------------------------------------------------

class Bvh {
public:
  explicit Bvh(std::vector<std::array<vec3, 3>> triangles) : tris_(std::move(triangles)) {
    order_.resize(tris_.size());
    std::iota(order_.begin(), order_.end(), 0);
    for (const auto &t : tris_)
      centers_.push_back((t[0] + t[1] + t[2]) / 3.0f);
    nodes_.reserve(tris_.size());
    if (!tris_.empty())
      Build(0, (int)tris_.size());
  }
  // Distance to the nearest hit, or `limit`.
  float Trace(const vec3 &o, const vec3 &d, float limit) const {
    if (nodes_.empty())
      return limit;
    const vec3 inv = 1.0f / glm::mix(d, vec3(1e-9f), glm::lessThan(glm::abs(d), vec3(1e-9f)));
    int stack[64], top = 0;
    stack[top++] = 0;
    while (top) {
      const Node &n = nodes_[(size_t)stack[--top]];
      const vec3 a = (n.lo - o) * inv, b = (n.hi - o) * inv;
      const vec3 lo = glm::min(a, b), hi = glm::max(a, b);
      const float enter = std::max({lo.x, lo.y, lo.z, 0.0f}), leave = std::min({hi.x, hi.y, hi.z, limit});
      if (enter > leave)
        continue;
      if (n.count) {
        for (int i = n.first; i < n.first + n.count; ++i)
          Hit(tris_[(size_t)order_[(size_t)i]], o, d, limit);
      } else if (top < 62) {
        stack[top++] = n.first;
        stack[top++] = n.second;
      }
    }
    return limit;
  }

private:
  struct Node {
    vec3 lo, hi;
    int first = 0, second = 0, count = 0;
  };
  std::vector<std::array<vec3, 3>> tris_;
  std::vector<vec3> centers_;
  std::vector<int> order_;
  std::vector<Node> nodes_;

  int Build(int begin, int end) {
    const int id = (int)nodes_.size();
    nodes_.emplace_back();
    Node n;
    n.lo = vec3(std::numeric_limits<float>::max());
    n.hi = -n.lo;
    vec3 clo = n.lo, chi = n.hi;
    for (int i = begin; i < end; ++i) {
      const size_t t = (size_t)order_[(size_t)i];
      for (const vec3 &p : tris_[t]) {
        n.lo = glm::min(n.lo, p);
        n.hi = glm::max(n.hi, p);
      }
      clo = glm::min(clo, centers_[t]);
      chi = glm::max(chi, centers_[t]);
    }
    n.lo -= 1e-5f;
    n.hi += 1e-5f;
    if (end - begin <= 4) {
      n.first = begin;
      n.count = end - begin;
    } else {
      const vec3 e = chi - clo;
      const int axis = e.x >= e.y && e.x >= e.z ? 0 : e.y >= e.z ? 1 : 2;
      const int mid = (begin + end) / 2;
      std::nth_element(order_.begin() + begin, order_.begin() + mid, order_.begin() + end, [&](int a, int b) {
        const float ca = centers_[(size_t)a][axis], cb = centers_[(size_t)b][axis];
        return ca < cb || (ca == cb && a < b);
      });
      n.first = Build(begin, mid);
      n.second = Build(mid, end);
    }
    nodes_[(size_t)id] = n;
    return id;
  }
  static void Hit(const std::array<vec3, 3> &t, const vec3 &o, const vec3 &d, float &limit) {
    const vec3 e1 = t[1] - t[0], e2 = t[2] - t[0], p = glm::cross(d, e2);
    const float det = glm::dot(e1, p);
    if (std::abs(det) < 1e-12f)
      return;
    const float inv = 1.0f / det;
    const vec3 s = o - t[0];
    const float u = glm::dot(s, p) * inv;
    if (u < 0.0f || u > 1.0f)
      return;
    const vec3 q = glm::cross(s, e1);
    const float v = glm::dot(d, q) * inv;
    if (v < 0.0f || u + v > 1.0f)
      return;
    const float dist = glm::dot(e2, q) * inv;
    if (dist > 1e-5f && dist < limit)
      limit = dist;
  }
};

struct Occlusion {
  const Bvh &bvh;
  float reach;
  bool grounded;
  float ground;
  // 1 = open sky, 0 = buried.
  float At(const vec3 &pos, const vec3 &normal, int rays, uint32_t seed) const {
    const vec3 s = glm::normalize(std::abs(normal.y) < 0.9f ? glm::cross(normal, vec3(0, 1, 0)) : glm::cross(normal, vec3(1, 0, 0)));
    const vec3 t = glm::cross(normal, s);
    const vec3 o = pos + normal * 0.0012f;
    const float turn = Unit(Hash(seed));
    float blocked = 0.0f;
    for (int i = 0; i < rays; ++i) { // cosine-weighted spiral
      const float r2 = ((float)i + 0.5f) / (float)rays;
      const float a = 2.0f * kPi * (turn + (float)i * 0.61803399f), r = std::sqrt(r2);
      const vec3 d = s * (r * std::cos(a)) + t * (r * std::sin(a)) + normal * std::sqrt(1.0f - r2);
      float dist = bvh.Trace(o, d, reach);
      if (grounded && d.y < -1e-4f)
        dist = std::min(dist, std::max(0.0f, (o.y - ground) / -d.y));
      const float open = Saturate(dist / reach);
      blocked += 1.0f - open * std::sqrt(open) * 0.5f - open * 0.5f;
    }
    return 1.0f - blocked / (float)rays;
  }
};

// ---- Atlas ------------------------------------------------------------------

constexpr int kPad = 2;
constexpr int kBlock = 4; // occlusion is traced once per block

glm::ivec2 ChartPixels(const Chart &c, float density) {
  glm::ivec2 n = glm::ivec2(glm::ceil(c.size * density * c.surface.density)) + 1 + 2 * kPad;
  n = (n + kBlock - 1) / kBlock * kBlock;
  return n;
}

// First-fit shelves, tallest charts first.
bool Pack(std::vector<Chart> &charts, int size, float density) {
  struct Item { int chart; glm::ivec2 n; };
  std::vector<Item> items;
  for (size_t i = 0; i < charts.size(); ++i) {
    glm::ivec2 n = ChartPixels(charts[i], density);
    charts[i].rotated = n.y > n.x;
    if (charts[i].rotated)
      std::swap(n.x, n.y);
    if (n.x > size)
      return false;
    items.push_back({(int)i, n});
  }
  std::stable_sort(items.begin(), items.end(), [](const Item &a, const Item &b) {
    return a.n.y != b.n.y ? a.n.y > b.n.y : a.n.x > b.n.x;
  });
  struct Shelf { int y, h, x; };
  std::vector<Shelf> shelves;
  int bottom = 0;
  for (const Item &it : items) {
    Shelf *best = nullptr;
    for (Shelf &s : shelves)
      if (s.x + it.n.x <= size && it.n.y <= s.h && (!best || s.h < best->h))
        best = &s;
    if (!best) {
      if (bottom + it.n.y > size)
        return false;
      shelves.push_back({bottom, it.n.y, 0});
      bottom += it.n.y;
      best = &shelves.back();
    }
    charts[(size_t)it.chart].origin = vec2((float)best->x, (float)best->y);
    best->x += it.n.x;
  }
  return true;
}

vec2 ToPixels(const Chart &c, float density, const vec2 &st) {
  const float k = density * c.surface.density;
  const vec2 p = c.rotated ? vec2(st.y, c.size.x - st.x) : st;
  return c.origin + (float)kPad + 0.5f + p * k;
}

// ---- Images and text --------------------------------------------------------

struct Picture {
  int w = 0, h = 0;
  std::vector<uint8_t> rgba;
  glm::vec4 Sample(vec2 uv, bool repeat) const {
    if (w == 0)
      return glm::vec4(1, 1, 1, 0);
    const float x = uv.x * (float)w - 0.5f, y = uv.y * (float)h - 0.5f;
    const int x0 = (int)std::floor(x), y0 = (int)std::floor(y);
    const auto at = [&](int i, int j) {
      if (repeat)
        i = ((i % w) + w) % w, j = ((j % h) + h) % h;
      else
        i = std::clamp(i, 0, w - 1), j = std::clamp(j, 0, h - 1);
      const uint8_t *p = &rgba[((size_t)j * (size_t)w + (size_t)i) * 4];
      return glm::vec4(p[0], p[1], p[2], p[3]) / 255.0f;
    };
    const float fx = x - (float)x0, fy = y - (float)y0;
    return glm::mix(glm::mix(at(x0, y0), at(x0 + 1, y0), fx), glm::mix(at(x0, y0 + 1), at(x0 + 1, y0 + 1), fx), fy);
  }
  // Halves the picture until a texel is about one target texel wide.
  void Shrink(float pixelsPerTexel) {
    while (pixelsPerTexel >= 1.9f && w > 2 && h > 2) {
      Picture half;
      half.w = w / 2, half.h = h / 2;
      half.rgba.resize((size_t)half.w * (size_t)half.h * 4);
      for (int y = 0; y < half.h; ++y)
        for (int x = 0; x < half.w; ++x)
          for (int c = 0; c < 4; ++c) {
            int sum = 0;
            for (int k = 0; k < 4; ++k)
              sum += rgba[((size_t)(y * 2 + k / 2) * (size_t)w + (size_t)(x * 2 + k % 2)) * 4 + (size_t)c];
            half.rgba[((size_t)y * (size_t)half.w + (size_t)x) * 4 + (size_t)c] = (uint8_t)((sum + 2) / 4);
          }
      *this = std::move(half);
      pixelsPerTexel *= 0.5f;
    }
  }
};

bool LoadPicture(const std::string &path, Picture &out, std::string &error) {
  int n = 0;
  stbi_uc *data = stbi_load(path.c_str(), &out.w, &out.h, &n, 4);
  if (!data) {
    error = "Cannot read image " + path;
    return false;
  }
  out.rgba.assign(data, data + (size_t)out.w * (size_t)out.h * 4);
  stbi_image_free(data);
  return true;
}

const stbtt_fontinfo *Font() {
  static std::vector<uint8_t> bytes;
  static stbtt_fontinfo info;
  static const bool ok = [] {
    std::vector<fs::path> roots = {fs::path("."), fs::path("..")};
    std::error_code ec;
    const fs::path exe = fs::read_symlink("/proc/self/exe", ec);
    if (!ec)
      for (fs::path p = exe.parent_path(); roots.size() < 7 && p != p.root_path(); p = p.parent_path())
        roots.push_back(p);
    for (const char *name : {"MiSansLatin-Demibold.ttf", "MiSansLatin-Regular.ttf"})
      for (const fs::path &root : roots) {
        std::ifstream in(root / "assets" / "fonts" / name, std::ios::binary);
        if (!in)
          continue;
        bytes.assign(std::istreambuf_iterator<char>(in), {});
        if (stbtt_InitFont(&info, bytes.data(), stbtt_GetFontOffsetForIndex(bytes.data(), 0)))
          return true;
      }
    return false;
  }();
  return ok ? &info : nullptr;
}

std::vector<int> Codepoints(const std::string &s) {
  std::vector<int> out;
  for (size_t i = 0; i < s.size();) {
    const unsigned char c = (unsigned char)s[i];
    const int extra = c < 0x80 ? 0 : c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    int cp = extra == 0 ? c : c & (0x3F >> extra);
    for (int k = 1; k <= extra && i + (size_t)k < s.size(); ++k)
      cp = cp << 6 | (s[i + (size_t)k] & 0x3F);
    out.push_back(cp);
    i += (size_t)extra + 1;
  }
  return out;
}

// Coverage image of centred lines; empty when there is no font.
struct TextImage {
  int w = 0, h = 0;
  std::vector<uint8_t> a;
  float At(float x, float y) const {
    const int x0 = (int)std::floor(x - 0.5f), y0 = (int)std::floor(y - 0.5f);
    const auto v = [&](int i, int j) {
      return i < 0 || j < 0 || i >= w || j >= h ? 0.0f : (float)a[(size_t)j * (size_t)w + (size_t)i] / 255.0f;
    };
    const float fx = x - 0.5f - (float)x0, fy = y - 0.5f - (float)y0;
    return glm::mix(glm::mix(v(x0, y0), v(x0 + 1, y0), fx), glm::mix(v(x0, y0 + 1), v(x0 + 1, y0 + 1), fx), fy);
  }
};

TextImage RenderText(const std::string &text, float pixelHeight) {
  TextImage img;
  const stbtt_fontinfo *font = Font();
  if (!font || text.empty())
    return img;
  std::vector<std::vector<int>> lines(1);
  for (const int cp : Codepoints(text))
    if (cp == '\n')
      lines.emplace_back();
    else
      lines.back().push_back(cp);
  const float scale = stbtt_ScaleForPixelHeight(font, pixelHeight);
  int ascent, descent, gap;
  stbtt_GetFontVMetrics(font, &ascent, &descent, &gap);
  std::vector<float> widths;
  float widest = 1.0f;
  for (const auto &line : lines) {
    float x = 0.0f;
    for (size_t i = 0; i < line.size(); ++i) {
      int adv, lsb;
      stbtt_GetCodepointHMetrics(font, line[i], &adv, &lsb);
      x += (float)adv * scale;
      if (i + 1 < line.size())
        x += (float)stbtt_GetCodepointKernAdvance(font, line[i], line[i + 1]) * scale;
    }
    widths.push_back(x);
    widest = std::max(widest, x);
  }
  img.w = (int)std::ceil(widest) + 2;
  img.h = (int)std::ceil(pixelHeight * (float)lines.size()) + 2;
  img.a.assign((size_t)img.w * (size_t)img.h, 0);
  for (size_t l = 0; l < lines.size(); ++l) {
    float x = ((float)img.w - widths[l]) * 0.5f;
    const int base = (int)std::lround((float)ascent * scale + (float)l * pixelHeight) + 1;
    for (size_t i = 0; i < lines[l].size(); ++i) {
      const int cp = lines[l][i];
      int gw, gh, ox, oy, adv, lsb;
      if (uint8_t *glyph = stbtt_GetCodepointBitmapSubpixel(font, scale, scale, x - std::floor(x), 0, cp, &gw, &gh, &ox, &oy)) {
        for (int j = 0; j < gh; ++j)
          for (int k = 0; k < gw; ++k) {
            const int px = (int)std::floor(x) + ox + k, py = base + oy + j;
            if (px >= 0 && py >= 0 && px < img.w && py < img.h) {
              uint8_t &d = img.a[(size_t)py * (size_t)img.w + (size_t)px];
              d = std::max(d, glyph[j * gw + k]);
            }
          }
        stbtt_FreeBitmap(glyph, nullptr);
      }
      stbtt_GetCodepointHMetrics(font, cp, &adv, &lsb);
      x += (float)adv * scale;
      if (i + 1 < lines[l].size())
        x += (float)stbtt_GetCodepointKernAdvance(font, cp, lines[l][i + 1]) * scale;
    }
  }
  return img;
}

// ---- Decals -----------------------------------------------------------------

struct ReadyDecal {
  const DecalPlacement *src = nullptr;
  vec3 color{0.0f};
  vec2 half{0.0f}; // extent in metres
  float c = 1.0f, s = 0.0f;
  TextImage text;
  vec2 textHalf{0.0f};
  Picture picture;
  bool under = false; // printed on the material, so wear lands on top
};

vec3 DecalColor(const PropDecal &d, uint32_t seed) {
  vec3 c;
  if (ParseColor(d.color, c))
    return c;
  if (d.type == "sticker") {
    static const vec3 colors[] = {{0.86f, 0.25f, 0.20f}, {0.95f, 0.76f, 0.22f}, {0.22f, 0.52f, 0.78f}, {0.30f, 0.62f, 0.36f}, {0.90f, 0.88f, 0.82f}, {0.80f, 0.42f, 0.60f}};
    return colors[Hash(seed, 5) % 6];
  }
  if (d.type == "label") return {0.90f, 0.87f, 0.78f};
  if (d.type == "text") return {0.10f, 0.10f, 0.11f};
  if (d.type == "rust") return {0.42f, 0.20f, 0.09f};
  return {0.26f, 0.18f, 0.09f};
}

bool PrepareDecal(const DecalPlacement &p, float texelsPerMetre, ReadyDecal &out, std::string &error) {
  const PropDecal &d = p.decal;
  out.src = &p;
  out.color = DecalColor(d, p.seed);
  out.c = std::cos(glm::radians(d.rotation));
  out.s = std::sin(glm::radians(d.rotation));
  const float size = std::max(0.002f, d.size);
  out.half = vec2(size * 0.5f);
  out.under = d.type == "text" || d.type == "label" || d.type == "sticker" || d.type == "image";
  if (d.type == "drip")
    out.half = vec2(size * 0.22f, size * 0.5f);
  else if (d.type == "rust")
    out.half = vec2(size * 0.5f, size * 0.8f);
  else if (d.type == "label")
    out.half = vec2(size * 0.5f, size * 0.22f);
  else if (d.type == "image") {
    if (!LoadPicture(d.image, out.picture, error))
      return false;
    out.half.y = size * 0.5f * (float)out.picture.h / (float)std::max(1, out.picture.w);
    out.picture.Shrink((float)out.picture.w / (size * texelsPerMetre));
  }
  if (p.box.x > 0.0f)
    out.half = p.box * 0.5f;
  if (!d.text.empty() && out.under && d.type != "image") {
    // Measure once, then render at the size it ends up on the atlas.
    const TextImage probe = RenderText(d.text, 32.0f);
    if (probe.w > 0) {
      const vec2 room = d.type == "text" ? (p.box.x > 0.0f ? out.half : vec2(out.half.x, 1e3f)) : out.half * vec2(0.86f, 0.74f);
      const float k = std::min(room.x / (float)probe.w, room.y / (float)probe.h);
      out.textHalf = vec2((float)probe.w, (float)probe.h) * k;
      const float pixels = 32.0f * k * 2.0f * texelsPerMetre * 1.5f;
      out.text = RenderText(d.text, std::clamp(pixels, 8.0f, 220.0f));
      if (d.type == "text")
        out.half = out.textHalf;
    }
  }
  return true;
}

// Coverage of the text at local metres q, box-filtered over one texel.
float TextCover(const ReadyDecal &d, const vec2 &q, float texel) {
  if (d.text.w == 0)
    return 0.0f;
  const vec2 scale = vec2((float)d.text.w, (float)d.text.h) / (2.0f * d.textHalf);
  float sum = 0.0f;
  for (int i = 0; i < 4; ++i) {
    const vec2 p = (q + d.textHalf + texel * 0.25f * vec2(i & 1 ? 1 : -1, i & 2 ? 1 : -1)) * scale;
    sum += d.text.At(p.x, p.y);
  }
  return sum * 0.25f;
}

void PaintDecal(const ReadyDecal &d, const Surface &surface, const vec2 &st, const vec3 &pos, float texel, float wear, Shade &o) {
  const vec2 r = st - d.src->center;
  const vec2 q(r.x * d.c + r.y * d.s, -r.x * d.s + r.y * d.c);
  const vec2 margin = d.half * 1.25f + texel;
  if (std::abs(q.x) > margin.x || std::abs(q.y) > margin.y)
    return;
  const PropDecal &decal = d.src->decal;
  const uint32_t seed = d.src->seed;
  const vec2 n = q / d.half; // -1..1
  const float wobble = Fbm(vec2(q) * (3.2f / std::max(d.half.x, 1e-3f)) + 11.0f * Unit(Hash(seed)), 4, seed);
  const float fine = Fbm(vec2(pos.x + pos.z, pos.y + pos.z * 0.7f) * 130.0f, 2, seed + 3u);
  if (decal.type == "text") {
    const float a = TextCover(d, q, texel) * decal.opacity;
    if (surface.engraved) {
      o.albedo = glm::mix(o.albedo, o.albedo * 0.42f, a);
      o.height -= 0.0022f * a;
    } else {
      o.albedo = glm::mix(o.albedo, d.color, a * (1.0f - 0.5f * wear * Smooth(0.45f, 0.75f, wobble)));
      o.roughness = glm::mix(o.roughness, 0.55f, a * 0.5f);
    }
  } else if (decal.type == "label" || decal.type == "sticker") {
    const float corner = std::min(d.half.x, d.half.y) * (decal.type == "label" ? 0.08f : 0.45f);
    const vec2 e = glm::abs(q) - (d.half - corner);
    const float dist = glm::length(glm::max(e, vec2(0.0f))) + std::min(std::max(e.x, e.y), 0.0f) - corner;
    // Torn and peeled from the rim when worn.
    const float tear = wear * std::min(d.half.x, d.half.y) * 1.1f * std::max(0.0f, wobble - 0.45f) * 2.0f;
    const float cover = (1.0f - Smooth(-texel, texel, dist + tear)) * decal.opacity;
    if (cover <= 0.0f)
      return;
    vec3 c = d.color * (0.95f + 0.1f * fine);
    vec3 ink(0.13f, 0.13f, 0.15f);
    if (decal.type == "sticker") {
      const float border = Smooth(-0.16f, -0.13f, dist / std::min(d.half.x, d.half.y));
      c = glm::mix(c, vec3(0.93f, 0.92f, 0.88f), border);
      if (glm::dot(d.color, vec3(0.3f, 0.59f, 0.11f)) < 0.55f)
        ink = vec3(0.96f);
      if (d.text.w == 0) { // a plain star-ish emblem
        const float a = std::atan2(n.y, n.x), star = 0.42f + 0.14f * std::cos(a * 5.0f + 1.57f);
        c = glm::mix(c, ink, 1.0f - Smooth(star - 0.05f, star + 0.02f, glm::length(n)));
      }
    } else {
      c = glm::mix(c, vec3(0.66f, 0.52f, 0.30f), 0.45f * wear * wobble);
    }
    c = glm::mix(c, ink, TextCover(d, q, texel));
    o.albedo = glm::mix(o.albedo, c, cover);
    o.roughness = glm::mix(o.roughness, decal.type == "label" ? 0.85f : 0.45f, cover);
    o.metallic *= 1.0f - cover;
    o.height += 0.00025f * cover;
  } else if (decal.type == "image") {
    if (std::abs(n.x) > 1.0f || std::abs(n.y) > 1.0f)
      return;
    const glm::vec4 c = d.picture.Sample(n * 0.5f + 0.5f, false);
    o.albedo = glm::mix(o.albedo, vec3(c), c.a * decal.opacity);
    o.metallic *= 1.0f - c.a * decal.opacity;
  } else if (decal.type == "drip") {
    const float along = Saturate((n.y + 1.0f) * 0.5f);
    const float center = 0.25f * (Noise(vec2(along * 5.0f, 0.5f), seed + 7u) - 0.5f);
    const float width = glm::mix(0.55f, 0.16f, along) * (0.7f + 0.6f * wobble);
    const float side = 1.0f - Smooth(width * 0.35f, width, std::abs(n.x - center));
    const float a = side * (1.0f - Smooth(0.55f, 1.0f, along)) * Smooth(-1.05f, -0.9f, n.y) * (0.55f + 0.5f * fine) * decal.opacity;
    o.albedo = glm::mix(o.albedo, glm::mix(o.albedo * d.color * 2.0f, d.color, 0.45f), Saturate(a));
    o.roughness = glm::mix(o.roughness, 0.75f, Saturate(a) * 0.7f);
  } else if (decal.type == "rust") {
    const vec2 m(n.x, n.y < 0.0f ? n.y * 1.6f : n.y * 0.95f);
    const float streak = Noise(vec2(n.x * 7.0f, n.y * 0.8f), seed + 9u);
    const float rad = glm::length(m) + 0.9f * (wobble - 0.5f) - (n.y > 0.0f ? 0.35f * (streak - 0.5f) : 0.0f);
    const float a = (1.0f - Smooth(0.35f, 0.95f, rad)) * decal.opacity * (0.65f + 0.5f * fine);
    o.albedo = glm::mix(o.albedo, decal.color.empty() ? RustColor(pos, seed) : d.color, Saturate(a));
    o.roughness = glm::mix(o.roughness, 0.92f, Saturate(a));
    o.metallic *= 1.0f - Saturate(a);
    o.height += 0.0004f * a * fine;
  } else if (decal.type == "crack") {
    // A few jagged lines that leave the centre.
    const float rad = glm::length(n);
    const float warp = 0.55f * (wobble - 0.5f) + 0.16f * (fine - 0.5f);
    float line = 0.0f;
    const int arms = 3 + (int)(Hash(seed, 21) % 3u);
    for (int i = 0; i < arms; ++i) {
      const float a = 2.0f * kPi * ((float)i + 0.7f * Unit(Hash(seed, 31u + (uint32_t)i))) / (float)arms;
      const float length = 0.55f + 0.45f * Unit(Hash(seed, 41u + (uint32_t)i));
      const vec2 dir(std::cos(a), std::sin(a));
      const float along = glm::dot(n, dir), off = std::abs(dir.x * n.y - dir.y * n.x + warp * along) * d.half.x;
      if (along > 0.0f && along < length) {
        const float width = std::max(0.55f * texel, 0.0011f * (1.0f - along / length) + 0.0003f);
        line = std::max(line, 1.0f - Smooth(width * 0.4f, width * 1.3f, off));
      }
    }
    const float a = line * (1.0f - Smooth(0.9f, 1.05f, rad)) * decal.opacity;
    o.albedo *= 1.0f - 0.72f * a;
    o.roughness = glm::mix(o.roughness, 0.9f, a);
    o.height -= 0.0012f * a;
  } else { // stain
    const float rad = glm::length(n) + 0.95f * (wobble - 0.5f);
    const float body = 1.0f - Smooth(0.45f, 0.92f, rad);
    const float rim = Smooth(0.45f, 0.78f, rad) * (1.0f - Smooth(0.80f, 0.93f, rad));
    const float a = Saturate((0.55f * body + 0.45f * rim) * (0.7f + 0.4f * fine)) * decal.opacity;
    o.albedo = glm::mix(o.albedo, glm::mix(o.albedo * d.color * 2.2f, d.color, 0.35f), a);
    o.roughness = glm::mix(o.roughness, 0.8f, a * 0.6f);
  }
}

// ---- Gap filling ------------------------------------------------------------

// Spreads colours into unused texels so mip levels do not pick up seams.
void FillGaps(Image &img, const std::vector<uint8_t> &used) {
  struct Level { int w, h; std::vector<glm::vec4> px; };
  std::vector<Level> levels(1);
  levels[0] = {img.width, img.height, std::vector<glm::vec4>((size_t)img.width * (size_t)img.height)};
  for (size_t i = 0; i < used.size(); ++i)
    if (used[i])
      levels[0].px[i] = glm::vec4(img.pixels[i * 3], img.pixels[i * 3 + 1], img.pixels[i * 3 + 2], 1.0f);
  while (levels.back().w > 1) {
    const Level &a = levels.back();
    Level b{a.w / 2, a.h / 2, std::vector<glm::vec4>((size_t)(a.w / 2) * (size_t)(a.h / 2))};
    for (int y = 0; y < b.h; ++y)
      for (int x = 0; x < b.w; ++x) {
        glm::vec4 sum(0.0f);
        for (int k = 0; k < 4; ++k)
          sum += a.px[(size_t)(y * 2 + k / 2) * (size_t)a.w + (size_t)(x * 2 + k % 2)];
        b.px[(size_t)y * (size_t)b.w + (size_t)x] = sum.w > 0.0f ? glm::vec4(vec3(sum) / sum.w, 1.0f) : sum;
      }
    levels.push_back(std::move(b));
  }
  for (size_t l = levels.size() - 1; l-- > 0;) {
    Level &a = levels[l];
    const Level &b = levels[l + 1];
    for (int y = 0; y < a.h; ++y)
      for (int x = 0; x < a.w; ++x) {
        glm::vec4 &p = a.px[(size_t)y * (size_t)a.w + (size_t)x];
        if (p.w == 0.0f)
          p = b.px[(size_t)(y / 2) * (size_t)b.w + (size_t)(x / 2)];
      }
  }
  for (size_t i = 0; i < used.size(); ++i)
    if (!used[i])
      for (size_t c = 0; c < 3; ++c)
        img.pixels[i * 3 + c] = (uint8_t)std::lround(levels[0].px[i][(int)c]);
}

uint8_t Byte(float v) { return (uint8_t)std::lround(Saturate(v) * 255.0f); }
float SegmentDistance(const vec2 &p, const EdgeLine &e) {
  const vec2 d = e.b - e.a, r = p - e.a;
  const float t = Saturate(glm::dot(r, d) / std::max(glm::dot(d, d), 1e-12f));
  return glm::length(r - d * t);
}

struct TriRef { int part = -1, tri = 0; };
struct Texel { int tri = -1; float b1 = 0, b2 = 0; };

} // namespace

// ---- Bake -------------------------------------------------------------------

bool BakeAssembly(Assembly &a, float wear, int textureSize, BakedProp &out, std::string &error, int maxTexture) {
  out = {};
  // Charts without triangles (hidden parts) take no room.
  std::vector<bool> usedChart(a.charts.size(), false);
  std::vector<std::array<vec3, 3>> blockers;
  std::vector<TriRef> refs;
  for (size_t p = 0; p < a.parts.size(); ++p) {
    const Part &part = a.parts[p];
    for (size_t t = 0; t < part.triChart.size(); ++t) {
      usedChart[(size_t)part.triChart[t]] = true;
      refs.push_back({(int)p, (int)t});
      blockers.push_back({part.verts[part.tris[t * 3]].pos, part.verts[part.tris[t * 3 + 1]].pos, part.verts[part.tris[t * 3 + 2]].pos});
    }
  }
  for (const ImportedPart &part : a.imported)
    for (const auto &piece : part.pieces)
      for (size_t t = 0; t + 2 < piece.tris.size(); t += 3)
        blockers.push_back({piece.verts[piece.tris[t]].pos, piece.verts[piece.tris[t + 1]].pos, piece.verts[piece.tris[t + 2]].pos});
  if (refs.empty())
    return true; // everything was replaced by imported meshes

  vec3 lo, hi;
  a.Bounds(lo, hi);
  const float diagonal = glm::length(hi - lo);
  const Bvh bvh(std::move(blockers));
  const Occlusion ao{bvh, std::clamp(diagonal * 0.45f, 0.06f, 0.75f), a.grounded, a.groundY};

  std::vector<int> chartIndex; // packed chart -> assembly chart
  std::vector<Chart> charts;
  std::vector<int> packed(a.charts.size(), -1);
  for (size_t i = 0; i < a.charts.size(); ++i)
    if (usedChart[i]) {
      packed[i] = (int)charts.size();
      chartIndex.push_back((int)i);
      charts.push_back(a.charts[i]);
    }

  // Sides nobody can see get fewer texels.
  {
    std::vector<vec2> sums(charts.size(), vec2(0.0f));
    std::vector<int> counts(charts.size(), 0);
    std::vector<int> probes;
    for (size_t r = 0; r < refs.size(); ++r) {
      const int c = packed[(size_t)a.parts[(size_t)refs[r].part].triChart[(size_t)refs[r].tri]];
      if (counts[(size_t)c]++ % 7 == 0)
        probes.push_back((int)r);
    }
    std::vector<float> open(probes.size());
    Parallel((int)probes.size(), 64, [&](int b, int e) {
      for (int i = b; i < e; ++i) {
        const TriRef &r = refs[(size_t)probes[(size_t)i]];
        const Part &part = a.parts[(size_t)r.part];
        const Vertex &v0 = part.verts[part.tris[(size_t)r.tri * 3]], &v1 = part.verts[part.tris[(size_t)r.tri * 3 + 1]], &v2 = part.verts[part.tris[(size_t)r.tri * 3 + 2]];
        const vec3 n = glm::cross(v1.pos - v0.pos, v2.pos - v0.pos);
        open[(size_t)i] = ao.At((v0.pos + v1.pos + v2.pos) / 3.0f, glm::normalize(n), 12, (uint32_t)probes[(size_t)i]);
      }
    });
    for (size_t i = 0; i < probes.size(); ++i) {
      const TriRef &r = refs[(size_t)probes[i]];
      sums[(size_t)packed[(size_t)a.parts[(size_t)r.part].triChart[(size_t)r.tri]]] += vec2(open[i], 1.0f);
    }
    for (size_t i = 0; i < charts.size(); ++i)
      charts[i].surface.density *= glm::mix(0.28f, 1.0f, Smooth(0.04f, 0.28f, sums[i].x / std::max(1.0f, sums[i].y)));
  }

  float needed = 0.0f;
  for (const Chart &c : charts)
    needed += c.size.x * c.size.y * c.surface.density * c.surface.density;
  const float target = 430.0f * std::clamp(0.9f / std::max(diagonal, 0.05f), 1.0f, 2.6f);
  int size = textureSize;
  if (size <= 0) {
    const float side = std::sqrt(needed / 0.72f) * target;
    size = side <= 300.0f ? 256 : side <= 520.0f ? 512 : side <= 1500.0f ? 1024 : 2048;
  }
  size = std::min(size, std::max(64, maxTexture));
  // More texels than this cannot be seen; the atlas just stays partly empty.
  float low = 0.0f;
  for (;; size *= 2) {
    float high = target * 2.0f;
    if (Pack(charts, size, high))
      low = high;
    for (int i = 0; i < 18 && low < high; ++i) {
      const float mid = (low + high) * 0.5f;
      (Pack(charts, size, mid) ? low : high) = mid;
    }
    // A full bookcase has hundreds of faces, and every one needs its margin:
    // a small texture that cannot hold them grows.
    if (low > 0.0f || size >= 2048)
      break;
  }
  if (low <= 0.0f) {
    error = "The prop has too many faces for a " + std::to_string(size) + " px texture";
    return false;
  }
  const float density = low;
  Pack(charts, size, density);

  // Rasterize the unwrapped triangles.
  const size_t texels = (size_t)size * (size_t)size;
  std::vector<Texel> grid(texels);
  for (size_t r = 0; r < refs.size(); ++r) {
    const Part &part = a.parts[(size_t)refs[r].part];
    const size_t t = (size_t)refs[r].tri;
    const Chart &c = charts[(size_t)packed[(size_t)part.triChart[t]]];
    vec2 p[3];
    for (size_t k = 0; k < 3; ++k)
      p[k] = ToPixels(c, density, part.verts[part.tris[t * 3 + k]].st);
    const float det = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[2].x - p[0].x) * (p[1].y - p[0].y);
    if (std::abs(det) < 1e-9f)
      continue;
    const vec2 mn = glm::min(glm::min(p[0], p[1]), p[2]), mx = glm::max(glm::max(p[0], p[1]), p[2]);
    for (int y = std::max(0, (int)std::floor(mn.y - 1.0f)); y <= std::min(size - 1, (int)std::ceil(mx.y + 1.0f)); ++y)
      for (int x = std::max(0, (int)std::floor(mn.x - 1.0f)); x <= std::min(size - 1, (int)std::ceil(mx.x + 1.0f)); ++x) {
        const vec2 q = vec2((float)x, (float)y) + 0.5f - p[0];
        const float b1 = (q.x * (p[2].y - p[0].y) - (p[2].x - p[0].x) * q.y) / det;
        const float b2 = ((p[1].x - p[0].x) * q.y - q.x * (p[1].y - p[0].y)) / det;
        const float inside = std::min({b1, b2, 1.0f - b1 - b2});
        if (inside < -1e-4f) {
          // Texels that the triangle only grazes: keep them if still free.
          const vec2 s = glm::clamp(vec2(b1, b2), 0.0f, 1.0f);
          const float total = std::max(1.0f, s.x + s.y);
          const vec2 near = (p[1] - p[0]) * (s.x / total) + (p[2] - p[0]) * (s.y / total);
          if (glm::length(near - q) > 1.1f)
            continue;
          Texel &g = grid[(size_t)y * (size_t)size + (size_t)x];
          if (g.tri < 0)
            g = {(int)r, s.x / total, s.y / total};
          continue;
        }
        grid[(size_t)y * (size_t)size + (size_t)x] = {(int)r, b1, b2};
      }
  }

  struct Point { vec3 pos, normal; vec2 st; int chart, part; };
  const auto pointAt = [&](const Texel &g) {
    const TriRef &r = refs[(size_t)g.tri];
    const Part &part = a.parts[(size_t)r.part];
    const Vertex &v0 = part.verts[part.tris[(size_t)r.tri * 3]], &v1 = part.verts[part.tris[(size_t)r.tri * 3 + 1]], &v2 = part.verts[part.tris[(size_t)r.tri * 3 + 2]];
    const float b0 = 1.0f - g.b1 - g.b2;
    return Point{v0.pos * b0 + v1.pos * g.b1 + v2.pos * g.b2, glm::normalize(v0.normal * b0 + v1.normal * g.b1 + v2.normal * g.b2),
                 v0.st * b0 + v1.st * g.b1 + v2.st * g.b2, packed[(size_t)part.triChart[(size_t)r.tri]], r.part};
  };

  // Occlusion per block; blocks never span two charts.
  const int blocks = size / kBlock;
  struct Coarse { float open = 1.0f; int chart = -1; };
  std::vector<Coarse> coarse((size_t)blocks * (size_t)blocks);
  Parallel(blocks, 4, [&](int b0, int b1) {
    for (int by = b0; by < b1; ++by)
      for (int bx = 0; bx < blocks; ++bx) {
        static const int order[16] = {5, 10, 6, 9, 1, 14, 4, 7, 8, 11, 2, 13, 0, 3, 12, 15};
        for (const int k : order) {
          const Texel &g = grid[(size_t)(by * kBlock + k / 4) * (size_t)size + (size_t)(bx * kBlock + k % 4)];
          if (g.tri < 0)
            continue;
          const Point p = pointAt(g);
          coarse[(size_t)by * (size_t)blocks + (size_t)bx] = {ao.At(p.pos, p.normal, 28, (uint32_t)(by * blocks + bx)), p.chart};
          break;
        }
      }
  });

  // Decals and colour images.
  std::vector<std::vector<ReadyDecal>> decals(charts.size());
  for (const DecalPlacement &d : a.decals) {
    if (d.chart < 0 || (size_t)d.chart >= packed.size() || packed[(size_t)d.chart] < 0)
      continue;
    const int c = packed[(size_t)d.chart];
    ReadyDecal ready;
    if (!PrepareDecal(d, density * charts[(size_t)c].surface.density, ready, error))
      return false;
    decals[(size_t)c].push_back(std::move(ready));
  }
  std::map<std::string, Picture> pictures;
  std::vector<const Picture *> partPicture(a.parts.size(), nullptr);
  for (size_t i = 0; i < a.parts.size(); ++i)
    if (!a.parts[i].texture.empty()) {
      auto [it, added] = pictures.try_emplace(a.parts[i].texture);
      if (added && !LoadPicture(a.parts[i].texture, it->second, error))
        return false;
      if (added) {
        const float metres = a.parts[i].textureTile > 0.0f ? a.parts[i].textureTile : 1.0f;
        it->second.Shrink((float)it->second.w / (metres * density));
      }
      partPicture[i] = &it->second;
    }

  out.maps.albedo.Resize(size, size, 3);
  out.maps.normal.Resize(size, size, 3);
  out.maps.orm.Resize(size, size, 3);
  std::vector<float> height(texels, 0.0f);
  std::vector<uint8_t> used(texels, 0);
  std::vector<int> owner(texels, -1);
  Parallel(size, 8, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < size; ++x) {
        const size_t i = (size_t)y * (size_t)size + (size_t)x;
        if (grid[i].tri < 0)
          continue;
        const Point p = pointAt(grid[i]);
        const Chart &c = charts[(size_t)p.chart];
        // Smooth occlusion between the blocks of this chart.
        const float fx = ((float)x + 0.5f) / (float)kBlock - 0.5f, fy = ((float)y + 0.5f) / (float)kBlock - 0.5f;
        const int cx = (int)std::floor(fx), cy = (int)std::floor(fy);
        float sum = 0.0f, weight = 0.0f;
        for (int k = 0; k < 4; ++k) {
          const int ix = cx + k % 2, iy = cy + k / 2;
          if (ix < 0 || iy < 0 || ix >= blocks || iy >= blocks)
            continue;
          const Coarse &s = coarse[(size_t)iy * (size_t)blocks + (size_t)ix];
          if (s.chart != p.chart)
            continue;
          const float w = (k % 2 ? fx - (float)cx : 1.0f - fx + (float)cx) * (k / 2 ? fy - (float)cy : 1.0f - fy + (float)cy) + 1e-4f;
          sum += s.open * w;
          weight += w;
        }
        ShadeInput in;
        in.pos = p.pos;
        in.normal = p.normal;
        in.st = p.st;
        in.size = c.size;
        in.occlusion = weight > 0.0f ? sum / weight : 1.0f;
        in.height = a.grounded ? p.pos.y - a.groundY : 1.0f;
        for (const EdgeLine &e : c.edges)
          in.edge = std::min(in.edge, SegmentDistance(p.st, e));

        const float texel = 1.0f / (density * c.surface.density);
        const float partWear = Saturate(wear * c.surface.wear);
        const auto &list = decals[(size_t)p.chart];
        const Picture *picture = partPicture[(size_t)p.part];
        const std::function<void(Shade &)> between = [&](Shade &o) {
          if (picture) {
            const float tile = a.parts[(size_t)p.part].textureTile;
            const vec2 uv = tile > 0.0f ? p.st / vec2(tile, tile * (float)picture->h / (float)std::max(1, picture->w)) : p.st / c.size;
            const glm::vec4 t = picture->Sample(uv, tile > 0.0f);
            o.albedo = glm::mix(o.albedo, vec3(t), t.a);
          }
          for (const ReadyDecal &d : list)
            if (d.under)
              PaintDecal(d, c.surface, p.st, p.pos, texel, partWear, o);
        };
        Shade s = EvaluateSurface(c.surface, wear, in, picture || !list.empty() ? &between : nullptr);
        for (const ReadyDecal &d : list)
          if (!d.under)
            PaintDecal(d, c.surface, p.st, p.pos, texel, partWear, s);
        for (int k = 0; k < 3; ++k)
          out.maps.albedo.pixels[i * 3 + (size_t)k] = Byte(s.albedo[k]);
        out.maps.orm.pixels[i * 3] = Byte(in.occlusion);
        out.maps.orm.pixels[i * 3 + 1] = Byte(s.roughness);
        out.maps.orm.pixels[i * 3 + 2] = Byte(s.metallic);
        height[i] = s.height * density * c.surface.density; // in texels
        owner[i] = p.chart;
        used[i] = 1;
      }
  });

  Parallel(size, 32, [&](int y0, int y1) {
    for (int y = y0; y < y1; ++y)
      for (int x = 0; x < size; ++x) {
        const size_t i = (size_t)y * (size_t)size + (size_t)x;
        vec3 n(0, 0, 1);
        if (used[i]) {
          const auto slope = [&](int dx, int dy) {
            const auto at = [&](int s, float &v) {
              const int X = x + dx * s, Y = y + dy * s;
              if (X < 0 || Y < 0 || X >= size || Y >= size)
                return false;
              const size_t j = (size_t)Y * (size_t)size + (size_t)X;
              if (owner[j] != owner[i])
                return false;
              v = height[j];
              return true;
            };
            float b = height[i], f = height[i];
            const int steps = (at(-1, b) ? 1 : 0) + (at(1, f) ? 1 : 0);
            return steps ? (f - b) / (float)steps : 0.0f;
          };
          n = glm::normalize(vec3(-std::clamp(slope(1, 0), -1.5f, 1.5f), std::clamp(slope(0, 1), -1.5f, 1.5f), 1.0f));
        }
        for (int k = 0; k < 3; ++k)
          out.maps.normal.pixels[i * 3 + (size_t)k] = Byte(n[k] * 0.5f + 0.5f);
      }
  });
  Parallel(2, 1, [&](int b, int e) {
    for (int i = b; i < e; ++i)
      FillGaps(i ? out.maps.orm : out.maps.albedo, used);
  });

  if (size >= 1024) { // occlusion and roughness are smooth: half size is enough
    Image half;
    half.Resize(size / 2, size / 2, 3);
    for (int y = 0; y < half.height; ++y)
      for (int x = 0; x < half.width; ++x)
        for (int c = 0; c < 3; ++c) {
          int sum = 0;
          for (int k = 0; k < 4; ++k)
            sum += out.maps.orm.pixels[((size_t)(y * 2 + k / 2) * (size_t)size + (size_t)(x * 2 + k % 2)) * 3 + (size_t)c];
          half.pixels[((size_t)y * (size_t)half.width + (size_t)x) * 3 + (size_t)c] = (uint8_t)((sum + 2) / 4);
        }
    out.maps.orm = std::move(half);
  }

  for (const Part &part : a.parts) {
    const uint32_t base = (uint32_t)out.verts.size();
    std::vector<int> chartOf(part.verts.size(), -1);
    for (size_t t = 0; t < part.triChart.size(); ++t)
      for (size_t k = 0; k < 3; ++k)
        chartOf[part.tris[t * 3 + k]] = part.triChart[t];
    std::vector<uint32_t> index(part.verts.size(), 0);
    uint32_t count = 0;
    for (size_t v = 0; v < part.verts.size(); ++v) {
      if (chartOf[v] < 0)
        continue;
      index[v] = base + count++;
      const Chart &c = charts[(size_t)packed[(size_t)chartOf[v]]];
      out.verts.push_back({part.verts[v].pos, part.verts[v].normal, ToPixels(c, density, part.verts[v].st) / (float)size});
    }
    for (const uint32_t t : part.tris)
      out.tris.push_back(index[t]);
  }
  return true;
}

} // namespace ilmeee::envgen::detail
