#include "../../../include/core_engine/CharacterSculpt.hpp"

#include <algorithm>
#include <cmath>
#ifndef GLM_ENABLE_EXPERIMENTAL
#define GLM_ENABLE_EXPERIMENTAL
#endif
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/quaternion.hpp>
#include <stdexcept>
#include <unordered_map>

using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {

[[noreturn]] void Fail(const std::string &why) { throw std::runtime_error("sculpt: " + why); }

const std::vector<std::string> kTools = {"move", "inflate", "scale", "rotate", "smooth"};

bool Has(const std::vector<std::string> &list, const std::string &v) {
  return std::find(list.begin(), list.end(), v) != list.end();
}

std::string Join(const std::vector<std::string> &list) {
  std::string out;
  for (const auto &s : list)
    out += (out.empty() ? "" : ", ") + s;
  return out;
}

float Number(const json &v, const std::string &what, float lo, float hi) {
  const float f = v.is_number() ? v.get<float>() : NAN;
  if (!std::isfinite(f))
    Fail(what + " must be a number");
  if (f < lo || f > hi)
    Fail(what + " must be between " + json(lo).dump() + " and " + json(hi).dump());
  return f;
}

glm::vec3 Vector(const json &v, const std::string &what, float lo, float hi) {
  if (!v.is_array() || v.size() != 3)
    Fail(what + " must be [x, y, z]");
  return {Number(v[0], what, lo, hi), Number(v[1], what, lo, hi), Number(v[2], what, lo, hi)};
}

// A single number stands for all three axes.
glm::vec3 NumberOrVector(const json &v, const std::string &what, float lo, float hi) {
  return v.is_array() ? Vector(v, what, lo, hi) : glm::vec3(Number(v, what, lo, hi));
}

double Tidy(float v) { return std::round((double)v * 1e5) / 1e5; }
json ToJson(const glm::vec3 &v) { return {Tidy(v.x), Tidy(v.y), Tidy(v.z)}; }

// 1 at the center, 0 with zero slope at the edge.
float Falloff(const glm::vec3 &p, const glm::vec3 &center, const glm::vec3 &radius) {
  const glm::vec3 q = (p - center) / radius;
  const float t = 1.0f - glm::dot(q, q);
  return t > 0.0f ? t * t : 0.0f;
}

// One stroke as a function of space.
class Brush {
public:
  Brush(const SculptStroke &s, const glm::vec3 &center) : s_(s) {
    sides_[0] = {center, s.value, s.amount};
    count_ = 1;
    if (!s.mirror)
      return;
    count_ = 2;
    sides_[1] = sides_[0];
    sides_[1].center.x *= -1.0f;
    if (s.tool == "move")
      sides_[1].value.x *= -1.0f;
    if (s.tool == "rotate") // a mirrored rotation
      sides_[1].value = {s.value.x, -s.value.y, -s.value.z};
  }

  bool Spatial() const { return s_.tool != "inflate" && s_.tool != "smooth"; }

  float Weight(const glm::vec3 &p) const {
    float w = 0.0f;
    for (int i = 0; i < count_; ++i)
      w = std::max(w, Falloff(p, sides_[i].center, s_.radius));
    return w;
  }

  // Displacement of move / scale / rotate. Where both sides overlap they are
  // averaged, so the middle neither tears nor moves twice.
  glm::vec3 Offset(const glm::vec3 &p) const {
    glm::vec3 sum(0.0f);
    float total = 0.0f, top = 0.0f;
    for (int i = 0; i < count_; ++i) {
      const Side &side = sides_[i];
      const float w = Falloff(p, side.center, s_.radius);
      if (w <= 0.0f)
        continue;
      const glm::vec3 q = p - side.center;
      glm::vec3 d = side.value;
      if (s_.tool == "scale")
        d = (side.value - 1.0f) * q;
      else if (s_.tool == "rotate")
        d = glm::angleAxis(glm::radians(side.amount), glm::normalize(side.value)) * q - q;
      sum += w * d;
      total += w;
      top = std::max(top, w);
    }
    return total > 0.0f ? sum * (top / total) : glm::vec3(0.0f);
  }

private:
  struct Side {
    glm::vec3 center{0.0f}, value{0.0f};
    float amount = 0.0f;
  };
  const SculptStroke &s_;
  Side sides_[2];
  int count_ = 0;
};

// All targets as one welded mesh: vertices split by UV or material seams are a
// single point here, so nothing can tear.
struct Welded {
  struct Copy {
    uint32_t target, vertex;
  };
  std::vector<glm::vec3> points;
  std::vector<std::vector<Copy>> copies;
  std::vector<std::vector<uint32_t>> neighbors;
  std::vector<glm::uvec3> triangles;

  explicit Welded(const std::vector<SculptTarget> &targets) {
    struct Hash {
      size_t operator()(const glm::ivec3 &k) const {
        return (size_t)k.x * 73856093u ^ (size_t)k.y * 19349663u ^ (size_t)k.z * 83492791u;
      }
    };
    std::unordered_map<glm::ivec3, uint32_t, Hash> index;
    std::vector<std::vector<uint32_t>> pointOf(targets.size());
    for (uint32_t t = 0; t < targets.size(); ++t) {
      const auto &vertices = *targets[t].vertices;
      pointOf[t].resize(vertices.size());
      for (uint32_t v = 0; v < vertices.size(); ++v) {
        const auto [it, added] = index.try_emplace(
            glm::ivec3(glm::round(vertices[v].pos * 1e5f)), (uint32_t)points.size());
        if (added) {
          points.push_back(vertices[v].pos);
          copies.emplace_back();
        }
        copies[it->second].push_back({t, v});
        pointOf[t][v] = it->second;
      }
    }
    neighbors.resize(points.size());
    for (uint32_t t = 0; t < targets.size(); ++t) {
      const auto &ix = *targets[t].indices;
      for (size_t i = 0; i + 2 < ix.size(); i += 3) {
        const glm::uvec3 tri(pointOf[t][ix[i]], pointOf[t][ix[i + 1]], pointOf[t][ix[i + 2]]);
        if (tri.x == tri.y || tri.y == tri.z || tri.z == tri.x)
          continue;
        triangles.push_back(tri);
        for (int k = 0; k < 3; ++k) {
          neighbors[tri[k]].push_back(tri[(k + 1) % 3]);
          neighbors[tri[k]].push_back(tri[(k + 2) % 3]);
        }
      }
    }
    for (auto &n : neighbors) {
      std::sort(n.begin(), n.end());
      n.erase(std::unique(n.begin(), n.end()), n.end());
    }
  }

  std::vector<glm::vec3> Normals() const {
    std::vector<glm::vec3> out(points.size(), glm::vec3(0.0f));
    for (const glm::uvec3 &t : triangles) {
      const glm::vec3 n = glm::cross(points[t.y] - points[t.x], points[t.z] - points[t.x]);
      for (int k = 0; k < 3; ++k)
        out[t[k]] += n;
    }
    for (glm::vec3 &n : out) {
      const float len = glm::length(n);
      n = len > 1e-12f ? n / len : glm::vec3(0.0f);
    }
    return out;
  }
};

} // namespace

const std::vector<std::string> &SculptSurfaces() {
  static const std::vector<std::string> ids = {"face",   "eyes",  "skin",
                                               "hair",   "top",   "top_accent",
                                               "bottom", "shoes", "accessory"};
  return ids;
}

std::string SurfaceMaterial(const std::string &surface) {
  std::string out;
  bool upper = true;
  for (char c : surface) { // top_accent -> TopAccent
    if (c != '_')
      out += upper ? (char)std::toupper((unsigned char)c) : c;
    upper = c == '_';
  }
  return out;
}

bool StrokeTouchesSurface(const SculptStroke &s, const std::string &surface) {
  return s.surfaces.empty() ? surface != "hair" && surface != "accessory"
                            : Has(s.surfaces, surface);
}

json StrokeToJson(const SculptStroke &s) {
  json j = {{"tool", s.tool}, {"anchor", s.anchor}, {"mirror", s.mirror}};
  if (s.offset != glm::vec3(0.0f))
    j["offset"] = ToJson(s.offset);
  const bool round = s.radius.x == s.radius.y && s.radius.y == s.radius.z;
  j["radius"] = round ? json(Tidy(s.radius.x)) : ToJson(s.radius);
  if (s.tool == "move")
    j["delta"] = ToJson(s.value);
  else if (s.tool == "scale")
    j["scale"] = ToJson(s.value);
  else
    j["amount"] = Tidy(s.amount);
  if (s.tool == "rotate")
    j["axis"] = ToJson(s.value);
  if (!s.surfaces.empty())
    j["surfaces"] = s.surfaces;
  return j;
}

SculptStroke StrokeFromJson(const json &j, const Landmarks *landmarks, const StrokePlacer &place) {
  if (!j.is_object())
    Fail("each stroke must be an object");
  for (const auto &[key, v] : j.items())
    if (!Has({"tool", "anchor", "offset", "position", "pick", "radius", "delta", "scale", "axis",
              "amount", "mirror", "surfaces"}, key))
      Fail("unknown stroke field '" + key + "'");
  const auto need = [&](const char *key) -> const json & {
    if (!j.contains(key))
      Fail(std::string("a stroke needs '") + key + "'");
    return j[key];
  };
  SculptStroke s;
  if (!need("tool").is_string() || !Has(kTools, s.tool = j["tool"].get<std::string>()))
    Fail("tool must be one of " + Join(kTools));
  if (j.contains("mirror")) {
    if (!j["mirror"].is_boolean())
      Fail("mirror must be true or false");
    s.mirror = j["mirror"].get<bool>();
  }
  if (j.contains("surfaces")) {
    if (!j["surfaces"].is_array())
      Fail("surfaces must be an array");
    for (const json &v : j["surfaces"]) {
      if (!v.is_string() || !Has(SculptSurfaces(), v.get<std::string>()))
        Fail("surfaces can be " + Join(SculptSurfaces()));
      s.surfaces.push_back(v.get<std::string>());
    }
  }
  s.radius = NumberOrVector(need("radius"), "radius", 0.004f, 1.0f);

  // The limits keep one stroke from folding the surface over itself.
  const char *own = s.tool == "move" ? "delta" : s.tool == "scale" ? "scale" : "amount";
  for (const char *key : {"delta", "scale", "amount", "axis"})
    if (j.contains(key) && std::string(key) != own && !(s.tool == "rotate" && std::string(key) == "axis"))
      Fail(std::string("'") + key + "' does not belong to " + s.tool + " (it uses '" + own + "')");
  const json &value = need(own);
  if (s.tool == "move") {
    s.value = Vector(value, "delta", -1.0f, 1.0f);
    if (glm::length(s.value / s.radius) > 0.6f)
      Fail("delta is more than 0.6 x radius and would fold the mesh: use a larger radius or "
           "several smaller strokes");
  } else if (s.tool == "scale") {
    s.value = NumberOrVector(value, "scale", 0.3f, 2.0f);
  } else if (s.tool == "inflate") {
    s.amount = Number(value, "amount", -0.2f, 0.2f);
    if (std::abs(s.amount) > 0.6f * std::min({s.radius.x, s.radius.y, s.radius.z}))
      Fail("amount is more than 0.6 x radius: use a larger radius or several strokes");
  } else if (s.tool == "rotate") {
    s.amount = Number(value, "amount", -60.0f, 60.0f);
    s.value = Vector(need("axis"), "axis", -1000.0f, 1000.0f);
    if (glm::length(s.value) < 1e-4f)
      Fail("axis must not be zero");
    s.value = glm::normalize(s.value);
  } else {
    s.amount = Number(value, "amount", 0.0f, 1.0f);
  }

  const int ways = (int)j.contains("anchor") + (int)j.contains("position") + (int)j.contains("pick");
  if (ways != 1)
    Fail("place each stroke with exactly one of anchor, position or pick");
  if (j.contains("offset"))
    s.offset = Vector(j["offset"], "offset", -3.0f, 3.0f);
  if (j.contains("anchor")) {
    if (!j["anchor"].is_string())
      Fail("anchor must be a landmark name");
    s.anchor = j["anchor"].get<std::string>();
    if (landmarks && !landmarks->count(s.anchor)) {
      std::vector<std::string> names;
      for (const auto &[name, at] : *landmarks)
        names.push_back(name);
      Fail("unknown anchor '" + s.anchor + "' (use " + Join(names) + ")");
    }
    return s;
  }
  if (!place || !landmarks || landmarks->empty())
    Fail("position and pick cannot be stored in a recipe: use anchor + offset");
  const glm::vec3 center = place(s, j.contains("position") ? j["position"] : j["pick"]) + s.offset;
  float best = INFINITY;
  for (const auto &[name, at] : *landmarks)
    if (const float d = glm::length(center - at); d < best) {
      best = d;
      s.anchor = name;
      s.offset = center - at;
    }
  return s;
}

std::vector<size_t> ApplySculpt(const std::vector<SculptStroke> &strokes,
                                const Landmarks &landmarks, std::vector<SculptTarget> &targets,
                                std::vector<SkeletonBone> &skeleton) {
  std::vector<size_t> touched;
  if (strokes.empty())
    return touched;
  Welded mesh(targets);
  const std::vector<glm::vec3> normalsBefore = mesh.Normals();

  // Which surfaces hang on which joint.
  std::vector<std::vector<bool>> jointOn(skeleton.size(), std::vector<bool>(targets.size()));
  for (size_t t = 0; t < targets.size(); ++t)
    for (const gltf::Vertex &v : *targets[t].vertices)
      for (int k = 0; k < 4; ++k)
        if (v.weights[k] > 0.05f)
          jointOn[(size_t)v.joints[k]][t] = true;

  for (const SculptStroke &s : strokes) {
    const auto at = landmarks.find(s.anchor);
    if (at == landmarks.end())
      Fail("unknown anchor '" + s.anchor + "'");
    const Brush brush(s, at->second + s.offset);
    std::vector<bool> on(targets.size());
    for (size_t t = 0; t < targets.size(); ++t)
      on[t] = StrokeTouchesSurface(s, targets[t].surface);

    std::vector<std::pair<uint32_t, float>> hit;
    for (uint32_t i = 0; i < mesh.points.size(); ++i) {
      const float w = brush.Weight(mesh.points[i]);
      if (w > 0.0f && std::any_of(mesh.copies[i].begin(), mesh.copies[i].end(),
                                  [&](const Welded::Copy &c) { return on[c.target]; }))
        hit.push_back({i, w});
    }
    touched.push_back(hit.size());

    if (brush.Spatial()) {
      for (const auto &[i, w] : hit) {
        const glm::vec3 p = mesh.points[i], d = brush.Offset(p);
        // An expression's end position is moved by the same field, so a
        // closing lid still lands on a reshaped eye.
        for (const Welded::Copy &c : mesh.copies[i])
          for (auto *e : targets[c.target].expressions)
            if (c.vertex < e->size() && (*e)[c.vertex] != glm::vec3(0.0f))
              (*e)[c.vertex] += brush.Offset(p + (*e)[c.vertex]) - d;
        mesh.points[i] = p + d;
      }
      for (size_t b = 0; b < skeleton.size(); ++b)
        for (size_t t = 0; t < targets.size(); ++t)
          if (on[t] && jointOn[b][t]) {
            skeleton[b].bindPosition += brush.Offset(skeleton[b].bindPosition);
            break;
          }
    } else if (s.tool == "inflate") {
      const std::vector<glm::vec3> normals = mesh.Normals();
      for (const auto &[i, w] : hit)
        mesh.points[i] += w * s.amount * normals[i];
    } else {
      const int rounds = 1 + (int)std::lround(s.amount * 9.0f);
      std::vector<glm::vec3> next(hit.size());
      for (int r = 0; r < rounds && s.amount > 0.0f; ++r) {
        for (size_t k = 0; k < hit.size(); ++k) {
          const auto &[i, w] = hit[k];
          next[k] = mesh.points[i];
          if (mesh.neighbors[i].empty())
            continue;
          glm::vec3 mean(0.0f);
          for (uint32_t n : mesh.neighbors[i])
            mean += mesh.points[n];
          mean /= (float)mesh.neighbors[i].size();
          next[k] += w * 0.5f * (mean - mesh.points[i]);
        }
        for (size_t k = 0; k < hit.size(); ++k)
          mesh.points[hit[k].first] = next[k];
      }
    }
  }

  // Normals turn with the surface instead of being replaced, which keeps the
  // hand-tuned toon shading of the template.
  const std::vector<glm::vec3> normalsAfter = mesh.Normals();
  for (size_t i = 0; i < mesh.points.size(); ++i) {
    const glm::vec3 &a = normalsBefore[i], &b = normalsAfter[i];
    const bool turn = a != b && a != glm::vec3(0.0f) && b != glm::vec3(0.0f) && glm::dot(a, b) > -0.99f;
    const glm::quat q = turn ? glm::rotation(a, b) : glm::quat(1, 0, 0, 0);
    for (const Welded::Copy &c : mesh.copies[i]) {
      gltf::Vertex &v = (*targets[c.target].vertices)[c.vertex];
      v.pos = mesh.points[i];
      if (turn)
        v.normal = glm::normalize(q * v.normal);
    }
  }
  return touched;
}

} // namespace ilmeee::chargen
