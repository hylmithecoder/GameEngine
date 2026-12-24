#include "../../../include/core_engine/CharacterPaint.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <stdexcept>

using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {

[[noreturn]] void Fail(const std::string &why) { throw std::runtime_error("paint: " + why); }

const std::vector<std::string> kPaintSurfaces = {"face", "skin", "top", "bottom", "shoes", "accessory"};

double Tidy(float v) { return std::round((double)v * 1e5) / 1e5; }

struct Shape { // one side of a stroke in model space
  std::vector<glm::vec3> line;
  glm::vec3 lo{INFINITY}, hi{-INFINITY};
  // The inside: the line seen along the direction it faces.
  std::vector<glm::vec2> outline;
  glm::vec3 center{0.0f}, u{0.0f}, v{0.0f}, normal{0.0f};
  float depth = 0.0f;
};

float Distance(const Shape &s, const glm::vec3 &p) {
  float best = glm::distance(p, s.line[0]);
  for (size_t i = 0; i + 1 < s.line.size(); ++i) {
    const glm::vec3 a = p - s.line[i], ab = s.line[i + 1] - s.line[i];
    const float len = glm::dot(ab, ab);
    best = std::min(best, glm::length(a - ab * (len > 0.0f ? glm::clamp(glm::dot(a, ab) / len, 0.0f, 1.0f) : 0.0f)));
  }
  return best;
}

bool Inside(const Shape &s, const glm::vec3 &p) {
  const glm::vec3 d = p - s.center;
  if (std::abs(glm::dot(d, s.normal)) > s.depth)
    return false;
  const glm::vec2 q(glm::dot(d, s.u), glm::dot(d, s.v));
  bool in = false;
  for (size_t i = 0, j = s.outline.size() - 1; i < s.outline.size(); j = i++) {
    const glm::vec2 &a = s.outline[i], &b = s.outline[j];
    if ((a.y > q.y) != (b.y > q.y) && q.x < (b.x - a.x) * (q.y - a.y) / (b.y - a.y) + a.x)
      in = !in;
  }
  return in;
}

} // namespace

json PaintToJson(const PaintStroke &s) {
  json j = {{"surface", s.surface}, {"color", s.color}, {"width", Tidy(s.width)}, {"mirror", s.mirror},
            {"path", json::array()}};
  for (const SculptPoint &p : s.path) {
    json knot = {{"anchor", p.anchor}};
    if (p.offset != glm::vec3(0.0f))
      knot["offset"] = {Tidy(p.offset.x), Tidy(p.offset.y), Tidy(p.offset.z)};
    j["path"].push_back(std::move(knot));
  }
  if (s.opacity != 1.0f)
    j["opacity"] = Tidy(s.opacity);
  if (s.softness != 0.0f)
    j["softness"] = Tidy(s.softness);
  for (const auto &[key, on] : {std::pair{"closed", s.closed}, {"fill", s.fill}, {"curve", s.curve}})
    if (on)
      j[key] = true;
  return j;
}

PaintStroke PaintFromJson(const json &j, const Landmarks *landmarks, const StrokePlacer &place) {
  if (!j.is_object())
    Fail("each stroke must be an object");
  const auto known = [](const std::string &key, std::initializer_list<const char *> keys) {
    return std::any_of(keys.begin(), keys.end(), [&](const char *k) { return key == k; });
  };
  for (const auto &[key, v] : j.items())
    if (!known(key, {"surface", "path", "color", "width", "opacity", "softness", "closed", "fill", "curve", "mirror"}))
      Fail("unknown stroke field '" + key + "'");
  PaintStroke s;
  const auto number = [&](const char *key, float lo, float hi, float &out) {
    if (!j.contains(key))
      return;
    out = j[key].is_number() ? j[key].get<float>() : NAN;
    if (!(out >= lo && out <= hi))
      Fail(std::string(key) + " must be between " + json(Tidy(lo)).dump() + " and " + json(Tidy(hi)).dump());
  };
  const auto flag = [&](const char *key, bool &out) {
    if (!j.contains(key))
      return;
    if (!j[key].is_boolean())
      Fail(std::string(key) + " must be true or false");
    out = j[key].get<bool>();
  };
  number("width", 0.0004f, 0.2f, s.width);
  number("opacity", 0.0f, 1.0f, s.opacity);
  number("softness", 0.0f, 1.0f, s.softness);
  flag("closed", s.closed);
  flag("fill", s.fill);
  flag("curve", s.curve);
  flag("mirror", s.mirror);
  s.closed |= s.fill;
  if (j.contains("surface")) {
    s.surface = j["surface"].is_string() ? j["surface"].get<std::string>() : "";
    if (std::find(kPaintSurfaces.begin(), kPaintSurfaces.end(), s.surface) == kPaintSurfaces.end())
      Fail("surface can be face, skin, top, bottom, shoes, accessory");
  }
  s.color = j.contains("color") && j["color"].is_string() ? j["color"].get<std::string>() : "";
  if (s.color.size() != 7 || s.color[0] != '#' ||
      !std::all_of(s.color.begin() + 1, s.color.end(), [](unsigned char c) { return std::isxdigit(c); }))
    Fail("a stroke needs a color '#RRGGBB'");
  if (!j.contains("path") || !j["path"].is_array() || j["path"].empty() || j["path"].size() > 64)
    Fail("path must be a list of 1 to 64 points");
  if (s.closed && j["path"].size() < 3)
    Fail("a closed or filled path needs at least 3 points");
  SculptStroke on; // tells `place` what to pick from
  on.surfaces = {s.surface};
  for (const json &knot : j["path"])
    s.path.push_back(PathPointFromJson(knot, on, landmarks, place));
  return s;
}

std::vector<size_t> ApplyPaint(const std::vector<PaintStroke> &strokes, const std::string &surface,
                               const std::vector<gltf::Vertex> &vertices, const std::vector<uint32_t> &indices,
                               const Landmarks &landmarks, Image &image) {
  std::vector<size_t> painted(strokes.size(), 0);
  std::vector<float> cover;
  const glm::vec2 scale((float)image.width, (float)image.height);
  for (size_t n = 0; n < strokes.size(); ++n) {
    const PaintStroke &s = strokes[n];
    if (s.surface != surface || indices.empty())
      continue;
    std::vector<glm::vec3> knots;
    for (const SculptPoint &p : s.path) {
      const auto at = landmarks.find(p.anchor);
      if (at == landmarks.end())
        Fail("unknown anchor '" + p.anchor + "'");
      knots.push_back(at->second + p.offset);
    }
    if (s.closed)
      knots.push_back(knots[0]);
    const float radius = s.width * 0.5f;
    std::vector<Shape> sides;
    for (int side = 0; side < (s.mirror ? 2 : 1); ++side) {
      if (side)
        for (glm::vec3 &k : knots)
          k.x = -k.x;
      Shape shape;
      shape.line = TraceOnSurface(knots, 0.002f, !s.curve, vertices, indices);
      for (const glm::vec3 &p : shape.line) {
        shape.lo = glm::min(shape.lo, p);
        shape.hi = glm::max(shape.hi, p);
      }
      if (s.fill) {
        for (size_t i = 0; i + 1 < shape.line.size(); ++i) {
          shape.normal += glm::cross(shape.line[i] - shape.line[0], shape.line[i + 1] - shape.line[0]);
          shape.center += shape.line[i] / (float)(shape.line.size() - 1);
        }
        if (glm::length(shape.normal) < 1e-9f)
          Fail("the points of a filled path lie on one line");
        shape.normal = glm::normalize(shape.normal);
        shape.u = glm::normalize(glm::cross(shape.normal, std::abs(shape.normal.y) < 0.9f ? glm::vec3(0, 1, 0)
                                                                                          : glm::vec3(1, 0, 0)));
        shape.v = glm::cross(shape.normal, shape.u);
        for (const glm::vec3 &p : shape.line)
          shape.outline.push_back({glm::dot(p - shape.center, shape.u), glm::dot(p - shape.center, shape.v)});
        shape.depth = 0.35f * glm::distance(shape.lo, shape.hi);
      }
      const float margin = radius + 0.002f + shape.depth;
      shape.lo -= margin;
      shape.hi += margin;
      sides.push_back(std::move(shape));
    }

    cover.assign((size_t)image.width * image.height, 0.0f);
    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
      const gltf::Vertex &a = vertices[indices[t]], &b = vertices[indices[t + 1]], &c = vertices[indices[t + 2]];
      const glm::vec3 lo = glm::min(a.pos, glm::min(b.pos, c.pos)), hi = glm::max(a.pos, glm::max(b.pos, c.pos));
      const auto near = [&](const Shape &s) {
        return glm::all(glm::lessThanEqual(lo, s.hi)) && glm::all(glm::greaterThanEqual(hi, s.lo));
      };
      if (std::none_of(sides.begin(), sides.end(), near))
        continue;
      const glm::vec2 pa = a.uv * scale, pb = b.uv * scale, pc = c.uv * scale;
      const glm::vec2 ab = pb - pa, ac = pc - pa;
      const float area = ab.x * ac.y - ab.y * ac.x;
      if (std::abs(area) < 1e-3f)
        continue; // a swatch of plain color
      const float texel = std::sqrt(glm::length(glm::cross(b.pos - a.pos, c.pos - a.pos)) / std::abs(area)); // metres
      // A little beyond the edges, so seams stay closed when filtered.
      constexpr float kBleed = 1.5f;
      const float longest = std::max({glm::length(ab), glm::length(ac), glm::length(pc - pb)});
      const float slack = kBleed * longest / std::abs(area);
      const glm::ivec2 from = glm::max(glm::ivec2(glm::floor(glm::min(pa, glm::min(pb, pc)) - kBleed)), glm::ivec2(0));
      const glm::ivec2 to = glm::min(glm::ivec2(glm::ceil(glm::max(pa, glm::max(pb, pc)) + kBleed)),
                                     glm::ivec2(image.width, image.height) - 1);
      for (int y = from.y; y <= to.y; ++y)
        for (int x = from.x; x <= to.x; ++x) {
          const glm::vec2 q = glm::vec2((float)x + 0.5f, (float)y + 0.5f) - pa;
          const float wb = (q.x * ac.y - q.y * ac.x) / area, wc = (ab.x * q.y - ab.y * q.x) / area;
          if (wb < -slack || wc < -slack || 1.0f - wb - wc < -slack)
            continue;
          const glm::vec3 p = a.pos + wb * (b.pos - a.pos) + wc * (c.pos - a.pos);
          const float soft = std::max(0.7f * texel, s.softness * radius);
          float k = 0.0f;
          for (const Shape &shape : sides) {
            if (glm::any(glm::lessThan(p, shape.lo)) || glm::any(glm::greaterThan(p, shape.hi)))
              continue;
            k = std::max(k, s.fill && Inside(shape, p)
                                ? 1.0f
                                : 1.0f - glm::smoothstep(radius - soft, radius + soft, Distance(shape, p)));
          }
          float &old = cover[(size_t)y * image.width + x];
          old = std::max(old, k);
        }
    }
    const unsigned rgb = (unsigned)std::stoul(s.color.substr(1), nullptr, 16);
    const float over[3] = {(float)(rgb >> 16 & 255), (float)(rgb >> 8 & 255), (float)(rgb & 255)};
    for (size_t i = 0; i < cover.size(); ++i) {
      if (cover[i] <= 0.0f)
        continue;
      painted[n] += cover[i] > 0.5f;
      for (int k = 0; k < 3; ++k) {
        unsigned char &out = image.rgb[i * 3 + (size_t)k];
        out = (unsigned char)(glm::mix((float)out, over[k], cover[i] * s.opacity) + 0.5f);
      }
    }
  }
  return painted;
}

} // namespace ilmeee::chargen
