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

const std::vector<std::string> kTools = {"move",   "inflate", "scale",  "rotate",
                                         "smooth", "pinch",   "crease", "flatten"};
const std::vector<std::string> kFalloffs = {"smooth", "linear", "sharp", "constant"};

// How far (in radii) a point may be pushed before the surface folds: the
// inverse of the steepest slope of each falloff, with some margin.
float PushLimit(const std::string &falloff) {
  return falloff == "linear" ? 0.9f : falloff == "sharp" ? 0.45f : falloff == "constant" ? 0.18f : 0.6f;
}
float GrowLimit(const std::string &falloff) {
  return falloff == "linear" ? 1.9f : falloff == "constant" ? 1.2f : 2.0f;
}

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

// 1 at the center, 0 at the edge (d = distance in radii).
float Falloff(const std::string &kind, float d) {
  if (d >= 1.0f)
    return 0.0f;
  if (kind == "linear")
    return 1.0f - d;
  if (kind == "sharp")
    return (1.0f - d) * (1.0f - d);
  if (kind == "constant") { // full strength with a short soft rim
    const float t = glm::clamp((1.0f - d) / 0.3f, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
  }
  const float t = 1.0f - d * d;
  return t * t;
}

struct Area {
  glm::vec3 center, radius;
};
float AreaWeight(const std::vector<Area> &areas, const glm::vec3 &p) {
  float w = 0.0f;
  for (const Area &a : areas)
    w = std::max(w, 1.0f - glm::smoothstep(0.4f, 1.0f, glm::length((p - a.center) / a.radius)));
  return w;
}

// One stroke as a function of space. `line` is its center: one point, or the
// points of a path.
class Brush {
public:
  struct Reach { // where a point stands relative to one side of the brush
    float weight = 0.0f;
    glm::vec3 center{0.0f}; // closest point of the center line
  };

  Brush(const SculptStroke &s, const std::vector<glm::vec3> &line, std::vector<Area> only,
        std::vector<Area> protect)
      : s_(s), only_(std::move(only)), protect_(std::move(protect)) {
    if (s.mirror)
      for (auto *areas : {&only_, &protect_})
        for (size_t i = 0, n = areas->size(); i < n; ++i) {
          Area a = (*areas)[i];
          a.center.x *= -1.0f;
          areas->push_back(a);
        }
    sides_[0] = {line, s.value, s.amount};
    count_ = 1;
    if (!s.mirror)
      return;
    count_ = 2;
    sides_[1] = sides_[0];
    for (glm::vec3 &p : sides_[1].line)
      p.x *= -1.0f;
    if (s.tool == "rotate") // a mirrored rotation
      sides_[1].value = {s.value.x, -s.value.y, -s.value.z};
    else if (s.tool != "scale")
      sides_[1].value.x *= -1.0f;
  }

  bool Spatial() const { return s_.tool == "move" || s_.tool == "scale" || s_.tool == "rotate"; }
  int Sides() const { return count_; }
  const glm::vec3 &Value(int side) const { return sides_[side].value; }

  Reach At(int side, const glm::vec3 &p) const {
    const std::vector<glm::vec3> &line = sides_[side].line;
    Reach out;
    out.center = line[0];
    glm::vec3 q = (p - line[0]) / s_.radius;
    float best = glm::dot(q, q);
    for (size_t i = 0; i + 1 < line.size(); ++i) {
      const glm::vec3 a = (p - line[i]) / s_.radius, ab = (line[i + 1] - line[i]) / s_.radius;
      const float len = glm::dot(ab, ab);
      const float t = len > 0.0f ? glm::clamp(glm::dot(a, ab) / len, 0.0f, 1.0f) : 0.0f;
      const glm::vec3 d = a - t * ab;
      if (const float dist = glm::dot(d, d); dist < best) {
        best = dist;
        out.center = glm::mix(line[i], line[i + 1], t);
      }
    }
    if (best < 1.0f) {
      out.weight = Falloff(s_.falloff, std::sqrt(best));
      if (!only_.empty())
        out.weight *= AreaWeight(only_, p);
      if (!protect_.empty())
        out.weight *= 1.0f - AreaWeight(protect_, p);
    }
    return out;
  }

  float Weight(const glm::vec3 &p) const {
    float w = 0.0f;
    for (int i = 0; i < count_; ++i)
      w = std::max(w, At(i, p).weight);
    return w;
  }

  // Sums `move(side, reach)` over both sides. Where they overlap they are
  // averaged, so the middle neither tears nor moves twice.
  template <typename F> glm::vec3 Blend(const glm::vec3 &p, F move) const {
    glm::vec3 sum(0.0f);
    float total = 0.0f, top = 0.0f;
    for (int i = 0; i < count_; ++i) {
      const Reach at = At(i, p);
      if (at.weight <= 0.0f)
        continue;
      sum += at.weight * move(i, at);
      total += at.weight;
      top = std::max(top, at.weight);
    }
    return total > 0.0f ? sum * (top / total) : glm::vec3(0.0f);
  }

  // Displacement of move / scale / rotate.
  glm::vec3 Offset(const glm::vec3 &p) const {
    return Blend(p, [&](int side, const Reach &at) {
      const glm::vec3 q = p - at.center, &value = sides_[side].value;
      if (s_.tool == "scale")
        return (value - 1.0f) * q;
      if (s_.tool == "rotate")
        return glm::angleAxis(glm::radians(sides_[side].amount), glm::normalize(value)) * q - q;
      return value;
    });
  }

private:
  struct Side {
    std::vector<glm::vec3> line;
    glm::vec3 value{0.0f};
    float amount = 0.0f;
  };
  const SculptStroke &s_;
  std::vector<Area> only_, protect_;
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
  std::vector<std::vector<uint32_t>> pointOf; // [target][vertex]

  explicit Welded(const std::vector<SculptTarget> &targets) {
    struct Hash {
      size_t operator()(const glm::ivec3 &k) const {
        return (size_t)k.x * 73856093u ^ (size_t)k.y * 19349663u ^ (size_t)k.z * 83492791u;
      }
    };
    std::unordered_map<glm::ivec3, uint32_t, Hash> index;
    pointOf.resize(targets.size());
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

  bool On(uint32_t point, const std::vector<bool> &on) const {
    return std::any_of(copies[point].begin(), copies[point].end(),
                       [&](const Copy &c) { return on[c.target]; });
  }

  // Closest point on the triangles of the targets that are `on`.
  glm::vec3 Project(const glm::vec3 &p, const std::vector<bool> &on, float &distance) const {
    glm::vec3 best = p;
    float bestSq = INFINITY;
    for (const glm::uvec3 &t : triangles) {
      if (!On(t.x, on) || !On(t.y, on) || !On(t.z, on))
        continue;
      const glm::vec3 q = ClosestOnTriangle(p, points[t.x], points[t.y], points[t.z]);
      if (const float d = glm::dot(q - p, q - p); d < bestSq) {
        bestSq = d;
        best = q;
      }
    }
    distance = std::sqrt(bestSq);
    return best;
  }

private:
  // Ericson, Real-Time Collision Detection, 5.1.5.
  static glm::vec3 ClosestOnTriangle(const glm::vec3 &p, const glm::vec3 &a, const glm::vec3 &b,
                                     const glm::vec3 &c) {
    const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
    const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
    if (d1 <= 0 && d2 <= 0)
      return a;
    const glm::vec3 bp = p - b;
    const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
    if (d3 >= 0 && d4 <= d3)
      return b;
    const float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0)
      return a + ab * (d1 / (d1 - d3));
    const glm::vec3 cp = p - c;
    const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
    if (d6 >= 0 && d5 <= d6)
      return c;
    const float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0)
      return a + ac * (d2 / (d2 - d6));
    const float va = d3 * d6 - d5 * d4;
    if (va <= 0 && d4 - d3 >= 0 && d5 - d6 >= 0)
      return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    const float sum = va + vb + vc;
    return sum != 0.0f ? a + (ab * vb + ac * vc) / sum : a;
  }
};

// Writes the welded points back. Normals turn with the surface instead of being
// replaced, which keeps the hand-tuned toon shading of the template.
void Commit(const Welded &mesh, const std::vector<glm::vec3> &before,
            std::vector<SculptTarget> &targets, float follow = 1.0f) {
  const std::vector<glm::vec3> after = mesh.Normals();
  for (size_t i = 0; i < mesh.points.size(); ++i) {
    const glm::vec3 &a = before[i], &b = after[i];
    const bool turn = a != b && a != glm::vec3(0.0f) && b != glm::vec3(0.0f) && glm::dot(a, b) > -0.99f;
    glm::quat q = turn ? glm::rotation(a, b) : glm::quat(1, 0, 0, 0);
    if (follow != 1.0f)
      q = glm::slerp(glm::quat(1, 0, 0, 0), q, follow);
    for (const Welded::Copy &c : mesh.copies[i]) {
      gltf::Vertex &v = (*targets[c.target].vertices)[c.vertex];
      v.pos = mesh.points[i];
      if (turn)
        v.normal = glm::normalize(q * v.normal);
    }
  }
}

// Splits the edges under the brush in half, following the curve of the
// surface. An edge is split in every triangle that shares it, so no cracks
// open, also across UV and material seams. False if there was nothing to split.
bool Subdivide(const Welded &mesh, const Brush &brush, const std::vector<bool> &on,
               std::vector<SculptTarget> &targets) {
  constexpr float kShortest = 0.0012f; // metres; finer edges are left alone
  const std::vector<glm::vec3> normals = mesh.Normals();
  const auto key = [](uint32_t a, uint32_t b) { return ((uint64_t)std::min(a, b) << 32) | std::max(a, b); };
  std::unordered_map<uint64_t, int> uses;
  for (const glm::uvec3 &t : mesh.triangles)
    for (int k = 0; k < 3; ++k)
      ++uses[key(t[k], t[(k + 1) % 3])];
  std::unordered_map<uint64_t, glm::vec3> middle; // split edges
  for (const auto &[edge, count] : uses) {
    const uint32_t a = (uint32_t)(edge >> 32), b = (uint32_t)edge;
    const glm::vec3 &pa = mesh.points[a], &pb = mesh.points[b], ab = pb - pa;
    const float len = glm::length(ab);
    glm::vec3 m = (pa + pb) * 0.5f;
    if (len < kShortest || !mesh.On(a, on) || !mesh.On(b, on) ||
        (brush.Weight(m) <= 0.0f && brush.Weight(pa) <= 0.0f && brush.Weight(pb) <= 0.0f))
      continue;
    if (count == 2) { // hems and layered cloth stay straight
      const glm::vec3 bend = (glm::dot(ab, normals[b]) * normals[b] - glm::dot(ab, normals[a]) * normals[a]) * 0.125f;
      const float size = glm::length(bend), most = len * 0.12f;
      m += size > most ? bend * (most / size) : bend;
    }
    middle.emplace(edge, m);
  }
  if (middle.empty())
    return false;

  size_t total = 0;
  for (size_t t = 0; t < targets.size(); ++t) {
    auto &vertices = *targets[t].vertices;
    std::vector<uint32_t> out;
    std::unordered_map<uint64_t, uint32_t> added; // by this target's own vertices
    const auto split = [&](uint32_t a, uint32_t b) -> int64_t {
      const auto it = middle.find(key(mesh.pointOf[t][a], mesh.pointOf[t][b]));
      if (it == middle.end())
        return -1;
      const auto [slot, fresh] = added.try_emplace(key(a, b), (uint32_t)vertices.size());
      if (fresh) {
        const gltf::Vertex va = vertices[a], vb = vertices[b];
        gltf::Vertex v = va;
        v.pos = it->second;
        const glm::vec3 n = va.normal + vb.normal;
        v.normal = glm::length(n) > 1e-4f ? glm::normalize(n) : va.normal;
        v.uv = (va.uv + vb.uv) * 0.5f;
        // The four strongest of both ends' joints.
        std::vector<std::pair<int, float>> joints;
        for (const gltf::Vertex *end : {&va, &vb})
          for (int k = 0; k < 4; ++k) {
            if (end->weights[k] <= 0.0f)
              continue;
            const auto j = std::find_if(joints.begin(), joints.end(),
                                        [&](const auto &x) { return x.first == end->joints[k]; });
            if (j == joints.end())
              joints.push_back({end->joints[k], end->weights[k]});
            else
              j->second += end->weights[k];
          }
        std::stable_sort(joints.begin(), joints.end(),
                         [](const auto &x, const auto &y) { return x.second > y.second; });
        v.joints = glm::ivec4(0);
        v.weights = glm::vec4(0.0f);
        float sum = 0.0f;
        for (size_t k = 0; k < joints.size() && k < 4; ++k)
          sum += joints[k].second;
        for (size_t k = 0; k < joints.size() && k < 4; ++k) {
          v.joints[(int)k] = joints[k].first;
          v.weights[(int)k] = joints[k].second / sum;
        }
        for (auto *e : targets[t].expressions)
          if (e->size() == vertices.size())
            e->push_back(((*e)[a] + (*e)[b]) * 0.5f);
        vertices.push_back(v);
      }
      return slot->second;
    };
    const std::vector<uint32_t> &ix = *targets[t].indices;
    out.reserve(ix.size());
    const auto tri = [&](int64_t a, int64_t b, int64_t c) {
      out.insert(out.end(), {(uint32_t)a, (uint32_t)b, (uint32_t)c});
    };
    for (size_t i = 0; i + 2 < ix.size(); i += 3) {
      int64_t v[3] = {ix[i], ix[i + 1], ix[i + 2]}, m[3];
      for (int k = 0; k < 3; ++k)
        m[k] = split((uint32_t)v[k], (uint32_t)v[(k + 1) % 3]);
      const int cuts = (m[0] >= 0) + (m[1] >= 0) + (m[2] >= 0);
      if (cuts == 0) {
        tri(v[0], v[1], v[2]);
      } else if (cuts == 3) {
        tri(v[0], m[0], m[2]);
        tri(m[0], v[1], m[1]);
        tri(m[2], m[1], v[2]);
        tri(m[0], m[1], m[2]);
      } else {
        // Turn the triangle so that edge 0 is cut and, of two cuts, edge 2 is not.
        int k = 0;
        while (m[k] < 0 || (cuts == 2 && m[(k + 1) % 3] < 0))
          ++k;
        const int64_t a = v[k], b = v[(k + 1) % 3], c = v[(k + 2) % 3], ab = m[k], bc = m[(k + 1) % 3];
        if (cuts == 1) {
          tri(a, ab, c);
          tri(ab, b, c);
        } else {
          tri(ab, b, bc);
          tri(a, ab, bc);
          tri(a, bc, c);
        }
      }
    }
    *targets[t].indices = std::move(out);
    total += vertices.size();
  }
  if (total > 150000)
    Fail("the character would get more than 150000 vertices: subdivide a smaller area");
  return true;
}

// Smooth curve through `knots`; sections between two points on the surface are
// laid onto it (a straight line from ear to chin runs inside the head).
std::vector<glm::vec3> TracePath(const std::vector<glm::vec3> &knots, const glm::vec3 &radius,
                                 const Welded &mesh, const std::vector<bool> &on) {
  std::vector<bool> outside;
  for (const glm::vec3 &k : knots) {
    float d = 0.0f;
    mesh.Project(k, on, d);
    outside.push_back(d < 0.008f);
  }
  const float step = std::max(0.002f, 0.35f * std::min({radius.x, radius.y, radius.z}));
  std::vector<glm::vec3> line = {knots[0]};
  for (size_t i = 0; i + 1 < knots.size(); ++i) {
    const glm::vec3 &b = knots[i], &c = knots[i + 1];
    const glm::vec3 a = i ? knots[i - 1] : b + (b - c), d = i + 2 < knots.size() ? knots[i + 2] : c + (c - b);
    const int n = std::clamp((int)std::ceil(glm::distance(b, c) / step), 1, 64);
    for (int k = 1; k <= n; ++k) {
      const float t = (float)k / (float)n;
      glm::vec3 p = 0.5f * (2.0f * b + (c - a) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t * t +
                            (3.0f * b - a - 3.0f * c + d) * t * t * t);
      float distance = 0.0f;
      if (outside[i] && outside[i + 1])
        p = mesh.Project(p, on, distance);
      line.push_back(k == n ? c : p);
    }
  }
  return line;
}

// Reads one place: {anchor | position | pick, offset}.
SculptPoint PointFromJson(const json &at, const SculptStroke &s, const Landmarks *landmarks,
                          const StrokePlacer &place) {
  const int ways = (int)at.contains("anchor") + (int)at.contains("position") + (int)at.contains("pick");
  if (ways != 1)
    Fail("place each stroke with exactly one of anchor, position, pick or path");
  SculptPoint p;
  if (at.contains("offset"))
    p.offset = Vector(at["offset"], "offset", -3.0f, 3.0f);
  if (at.contains("anchor")) {
    if (!at["anchor"].is_string())
      Fail("anchor must be a landmark name");
    p.anchor = at["anchor"].get<std::string>();
    if (landmarks && !landmarks->count(p.anchor)) {
      std::vector<std::string> names;
      for (const auto &[name, spot] : *landmarks)
        names.push_back(name);
      Fail("unknown anchor '" + p.anchor + "' (use " + Join(names) + ")");
    }
    return p;
  }
  if (!place || !landmarks || landmarks->empty())
    Fail("position and pick cannot be stored in a recipe: use anchor + offset");
  if (at.contains("position"))
    Vector(at["position"], "position", -100.0f, 100.0f);
  const glm::vec3 center = place(s, at.contains("position") ? at["position"] : at["pick"]) + p.offset;
  float best = INFINITY;
  for (const auto &[name, spot] : *landmarks)
    if (const float d = glm::length(center - spot); d < best) {
      best = d;
      p.anchor = name;
      p.offset = center - spot;
    }
  return p;
}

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
  json j = {{"tool", s.tool}, {"mirror", s.mirror}};
  const auto point = [](json &out, const std::string &anchor, const glm::vec3 &offset) {
    out["anchor"] = anchor;
    if (offset != glm::vec3(0.0f))
      out["offset"] = ToJson(offset);
  };
  if (s.path.empty())
    point(j, s.anchor, s.offset);
  for (const SculptPoint &p : s.path) {
    json knot = json::object();
    point(knot, p.anchor, p.offset);
    j["path"].push_back(std::move(knot));
  }
  if (s.falloff != "smooth" || s.tool == "crease")
    j["falloff"] = s.falloff;
  if (s.subdivide)
    j["subdivide"] = s.subdivide;
  if (s.follow)
    j["follow"] = true;
  const bool round = s.radius.x == s.radius.y && s.radius.y == s.radius.z;
  j["radius"] = round ? json(Tidy(s.radius.x)) : ToJson(s.radius);
  if (s.tool == "move")
    j["delta"] = ToJson(s.value);
  else if (s.tool == "scale")
    j["scale"] = ToJson(s.value);
  else
    j["amount"] = Tidy(s.amount);
  if (s.tool == "rotate" || (s.tool == "pinch" && s.value != glm::vec3(0.0f)))
    j["axis"] = ToJson(s.value);
  if (s.tool == "flatten" && s.value != glm::vec3(0.0f))
    j["normal"] = ToJson(s.value);
  if (!s.surfaces.empty())
    j["surfaces"] = s.surfaces;
  const auto size = [](const glm::vec3 &r) {
    return r.x == r.y && r.y == r.z ? json(Tidy(r.x)) : ToJson(r);
  };
  for (const auto &[key, areas] : {std::pair{"only", &s.only}, std::pair{"protect", &s.protect}})
    for (const SculptArea &a : *areas) {
      json area = {{"radius", size(a.radius)}};
      point(area, a.center.anchor, a.center.offset);
      j[key].push_back(std::move(area));
    }
  return j;
}

SculptStroke StrokeFromJson(const json &j, const Landmarks *landmarks, const StrokePlacer &place) {
  if (!j.is_object())
    Fail("each stroke must be an object");
  for (const auto &[key, v] : j.items())
    if (!Has({"tool", "anchor", "offset", "position", "pick", "radius", "delta", "scale", "axis",
              "normal", "amount", "mirror", "surfaces", "falloff", "path", "subdivide", "follow",
              "only", "protect"}, key))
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

  if (s.tool == "crease")
    s.falloff = "sharp";
  if (j.contains("falloff") &&
      (!j["falloff"].is_string() || !Has(kFalloffs, s.falloff = j["falloff"].get<std::string>())))
    Fail("falloff must be one of " + Join(kFalloffs));
  if (j.contains("subdivide"))
    s.subdivide = (int)std::lround(Number(j["subdivide"], "subdivide", 0.0f, 2.0f));
  s.follow = (bool)place;
  if (j.contains("follow")) {
    if (!j["follow"].is_boolean())
      Fail("follow must be true or false");
    s.follow = j["follow"].get<bool>();
  }

  // The limits keep one stroke from folding the surface over itself.
  const char *own = s.tool == "move" ? "delta" : s.tool == "scale" ? "scale" : "amount";
  const auto extra = [&](const std::string &key) {
    return key == "axis" ? s.tool == "rotate" || s.tool == "pinch"
                         : key == "normal" && s.tool == "flatten";
  };
  for (const char *key : {"delta", "scale", "amount", "axis", "normal"})
    if (j.contains(key) && std::string(key) != own && !extra(key))
      Fail(std::string("'") + key + "' does not belong to " + s.tool + " (it uses '" + own + "')");
  const json &value = need(own);
  if (s.tool == "move") {
    s.value = Vector(value, "delta", -1.0f, 1.0f);
    if (glm::length(s.value / s.radius) > PushLimit(s.falloff))
      Fail("delta is more than " + json(Tidy(PushLimit(s.falloff))).dump() +
           " x radius and would fold the mesh (" + s.falloff +
           " falloff): use a larger radius or several smaller strokes");
  } else if (s.tool == "scale") {
    s.value = NumberOrVector(value, "scale", 0.3f, GrowLimit(s.falloff));
  } else if (s.tool == "inflate" || s.tool == "crease") {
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
    const char *direction = s.tool == "pinch" ? "axis" : "normal";
    if (j.contains(direction)) {
      s.value = Vector(j[direction], direction, -1000.0f, 1000.0f);
      if (glm::length(s.value) < 1e-4f)
        Fail(std::string(direction) + " must not be zero");
      s.value = glm::normalize(s.value);
    }
  }

  const auto locate = [&](const json &at) { return PointFromJson(at, s, landmarks, place); };
  for (const auto &[key, areas] : {std::pair{"only", &s.only}, std::pair{"protect", &s.protect}}) {
    if (!j.contains(key))
      continue;
    const std::string what = key;
    if (!j[key].is_array() || j[key].empty() || j[key].size() > 8)
      Fail(what + " must be a list of 1 to 8 areas");
    for (const json &at : j[key]) {
      if (!at.is_object() || !at.contains("radius"))
        Fail("each area of " + what + " is {anchor | position | pick, offset, radius}");
      for (const auto &[field, v] : at.items())
        if (!Has({"anchor", "position", "pick", "offset", "radius"}, field))
          Fail("unknown field '" + field + "' in " + what);
      SculptArea area;
      area.radius = NumberOrVector(at["radius"], what + " radius", 0.004f, 1.0f);
      if (s.tool == "move" && glm::length(s.value / area.radius) > 0.36f)
        Fail("delta is more than 0.36 x the radius of an area in " + what +
             " and would fold the mesh at its edge: use a larger area or a smaller delta");
      area.center = locate(at);
      areas->push_back(std::move(area));
    }
  }
  if (!j.contains("path")) {
    const SculptPoint p = locate(j);
    s.anchor = p.anchor;
    s.offset = p.offset;
    return s;
  }
  if (j.contains("anchor") || j.contains("position") || j.contains("pick") || j.contains("offset"))
    Fail("a path replaces anchor, position, pick and offset");
  if (s.tool == "rotate" || s.tool == "flatten" || (s.tool == "pinch" && s.value != glm::vec3(0.0f)))
    Fail(s.tool == "pinch" ? "a pinch along a path takes no axis" : s.tool + " works at one spot, not along a path");
  if (!j["path"].is_array() || j["path"].size() < 2 || j["path"].size() > 16)
    Fail("path must be a list of 2 to 16 points");
  for (const json &knot : j["path"])
    s.path.push_back(PathPointFromJson(knot, s, landmarks, place));
  return s;
}

SculptPoint PathPointFromJson(const json &knot, const SculptStroke &stroke, const Landmarks *landmarks,
                              const StrokePlacer &place) {
  if (knot.is_string())
    return PointFromJson({{"anchor", knot}}, stroke, landmarks, place);
  if (knot.is_array())
    return PointFromJson({{"position", knot}}, stroke, landmarks, place);
  if (!knot.is_object())
    Fail("a path point is a landmark name, [x, y, z] or {anchor | position | pick, offset}");
  for (const auto &[key, v] : knot.items())
    if (!Has({"anchor", "position", "pick", "offset"}, key))
      Fail("unknown path point field '" + key + "'");
  return PointFromJson(knot, stroke, landmarks, place);
}

void BendTargets(std::vector<SculptTarget> &targets,
                 const std::function<glm::vec3(const glm::vec3 &)> &offset, float turn, bool expressions) {
  Welded mesh(targets);
  const std::vector<glm::vec3> normals = mesh.Normals();
  for (size_t i = 0; i < mesh.points.size(); ++i) {
    const glm::vec3 p = mesh.points[i], d = offset(p);
    // A closing lid still lands on the eye.
    for (const Welded::Copy &c : mesh.copies[i])
      for (auto *e : targets[c.target].expressions)
        if (expressions && c.vertex < e->size() && (*e)[c.vertex] != glm::vec3(0.0f))
          (*e)[c.vertex] += offset(p + (*e)[c.vertex]) - d;
    mesh.points[i] = p + d;
  }
  Commit(mesh, normals, targets, turn);
}

std::vector<glm::vec3> TraceOnSurface(const std::vector<glm::vec3> &knots, float step, bool straight,
                                      const std::vector<gltf::Vertex> &vertices,
                                      const std::vector<uint32_t> &indices) {
  auto v = vertices;
  auto ix = indices;
  const Welded mesh({SculptTarget{"", &v, &ix, {}}});
  const std::vector<bool> on = {true};
  float distance = 0.0f;
  std::vector<glm::vec3> spots;
  for (const glm::vec3 &k : knots)
    spots.push_back(mesh.Project(k, on, distance));
  if (straight) {
    std::vector<glm::vec3> line = {spots[0]};
    for (size_t i = 0; i + 1 < spots.size(); ++i) {
      const int n = std::clamp((int)std::ceil(glm::distance(spots[i], spots[i + 1]) / step), 1, 64);
      for (int k = 1; k <= n; ++k)
        line.push_back(k == n ? spots[i + 1]
                              : mesh.Project(glm::mix(spots[i], spots[i + 1], (float)k / (float)n), on, distance));
    }
    return line;
  }
  return TracePath(spots, glm::vec3(step / 0.35f), mesh, on);
}

SculptReport ApplySculpt(const std::vector<SculptStroke> &strokes, Landmarks &landmarks,
                         std::vector<SculptTarget> &targets, std::vector<SkeletonBone> &skeleton) {
  SculptReport report;
  if (strokes.empty())
    return report;
  std::vector<std::pair<size_t, std::vector<glm::vec3>>> edges; // creases and pinches so far
  const Landmarks original = landmarks;
  Welded mesh(targets);
  std::vector<glm::vec3> normalsBefore = mesh.Normals();

  // Which surfaces hang on which joint.
  std::vector<std::vector<bool>> jointOn(skeleton.size(), std::vector<bool>(targets.size()));
  for (size_t t = 0; t < targets.size(); ++t)
    for (const gltf::Vertex &v : *targets[t].vertices)
      for (int k = 0; k < 4; ++k)
        if (v.weights[k] > 0.05f)
          jointOn[(size_t)v.joints[k]][t] = true;

  // Landmarks on the body ride on their nearest point; those inside the limbs
  // follow the brush like joints do.
  std::vector<bool> body(targets.size());
  for (size_t t = 0; t < targets.size(); ++t)
    body[t] = targets[t].surface == "face" || targets[t].surface == "eyes" || targets[t].surface == "skin";
  std::map<std::string, uint32_t> rides;
  const auto attach = [&](bool first) {
    for (const auto &[name, at] : landmarks) {
      if (!first && !rides.count(name))
        continue;
      float best = INFINITY;
      uint32_t nearest = 0;
      for (uint32_t i = 0; i < mesh.points.size(); ++i)
        if (const float d = glm::distance(mesh.points[i], at); d < best && mesh.On(i, body)) {
          best = d;
          nearest = i;
        }
      if (!first || best < 0.006f)
        rides[name] = nearest;
    }
  };
  attach(true);

  for (size_t number = 0; number < strokes.size(); ++number) {
    const SculptStroke &s = strokes[number];
    const Landmarks &marks = s.follow ? landmarks : original;
    const auto locate = [&](const std::string &anchor, const glm::vec3 &offset) {
      const auto at = marks.find(anchor);
      if (at == marks.end())
        Fail("unknown anchor '" + anchor + "'");
      return at->second + offset;
    };
    std::vector<bool> on(targets.size());
    for (size_t t = 0; t < targets.size(); ++t)
      on[t] = StrokeTouchesSurface(s, targets[t].surface);
    std::vector<glm::vec3> line;
    if (s.path.empty())
      line.push_back(locate(s.anchor, s.offset));
    for (const SculptPoint &p : s.path)
      line.push_back(locate(p.anchor, p.offset));
    if (line.size() > 1)
      line = TracePath(line, s.radius, mesh, on);
    const auto areas = [&](const std::vector<SculptArea> &in) {
      std::vector<Area> out;
      for (const SculptArea &a : in)
        out.push_back({locate(a.center.anchor, a.center.offset), a.radius});
      return out;
    };
    const Brush brush(s, line, areas(s.only), areas(s.protect));
    if ((s.tool == "crease" || s.tool == "pinch") && s.amount != 0.0f)
      edges.push_back({number, line});
    if (s.tool == "smooth" && s.amount > 0.0f)
      for (const auto &[edge, points] : edges) {
        const auto softened = std::count_if(points.begin(), points.end(), [&](const glm::vec3 &p) {
          return brush.Weight(p) > 0.2f;
        });
        if ((size_t)softened * 3 >= points.size())
          report.blunted.push_back({number, edge});
      }

    for (int level = 0; level < s.subdivide; ++level) {
      Commit(mesh, normalsBefore, targets);
      if (!Subdivide(mesh, brush, on, targets))
        break;
      mesh = Welded(targets);
      normalsBefore = mesh.Normals();
      attach(false);
    }

    std::vector<std::pair<uint32_t, float>> hit;
    for (uint32_t i = 0; i < mesh.points.size(); ++i)
      if (const float w = brush.Weight(mesh.points[i]); w > 0.0f && mesh.On(i, on))
        hit.push_back({i, w});
    report.touched.push_back(hit.size());
    std::map<std::string, glm::vec3> ridden;
    for (const auto &[name, i] : rides)
      ridden[name] = mesh.points[i];

    std::vector<glm::vec3> start;
    for (const auto &[i, w] : hit)
      start.push_back(mesh.points[i]);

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
      for (auto &[name, at] : landmarks)
        if (!rides.count(name))
          at += brush.Offset(at);
    } else if (s.tool == "smooth") {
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
    } else {
      const std::vector<glm::vec3> normals = mesh.Normals();
      struct Plane {
        glm::vec3 center{0.0f}, normal{0.0f};
      } planes[2];
      if (s.tool == "flatten")
        for (int side = 0; side < brush.Sides(); ++side) {
          Plane &plane = planes[side];
          // Points facing away (the inside of the mouth, the back of a thin
          // part) belong to another layer.
          glm::vec3 facing = brush.Value(side);
          if (facing == glm::vec3(0.0f)) {
            float best = INFINITY;
            for (const auto &[i, w] : hit)
              if (const float d = glm::distance(mesh.points[i], brush.At(side, mesh.points[i]).center); d < best) {
                best = d;
                facing = normals[i];
              }
          }
          float total = 0.0f;
          for (const auto &[i, w] : hit)
            if (const float k = brush.At(side, mesh.points[i]).weight; k > 0.0f && glm::dot(normals[i], facing) > 0.0f) {
              plane.center += k * mesh.points[i];
              plane.normal += k * normals[i];
              total += k;
            }
          if (total > 0.0f)
            plane.center /= total;
          if (brush.Value(side) != glm::vec3(0.0f))
            plane.normal = brush.Value(side);
          const float len = glm::length(plane.normal);
          plane.normal = len > 1e-6f ? plane.normal / len : glm::vec3(0.0f);
        }
      std::vector<glm::vec3> moved(hit.size());
      for (size_t k = 0; k < hit.size(); ++k) {
        const auto &[i, w] = hit[k];
        const glm::vec3 p = mesh.points[i], n = normals[i];
        if (s.tool == "inflate") {
          moved[k] = w * s.amount * n;
          continue;
        }
        moved[k] = brush.Blend(p, [&](int side, const Brush::Reach &at) {
          if (s.tool == "flatten") {
            const Plane &plane = planes[side];
            const float same = glm::clamp(glm::dot(n, plane.normal) * 4.0f, 0.0f, 1.0f);
            return -s.amount * same * glm::dot(p - plane.center, plane.normal) * plane.normal;
          }
          glm::vec3 pull = at.center - p;
          if (s.tool == "pinch" && s.value != glm::vec3(0.0f)) // towards a line, not a spot
            pull -= glm::dot(pull, brush.Value(side)) * brush.Value(side);
          pull -= glm::dot(pull, n) * n; // along the surface: gather, do not dent
          return s.tool == "pinch" ? 0.9f * s.amount * pull : 0.5f * pull + s.amount * n;
        });
      }
      for (size_t k = 0; k < hit.size(); ++k)
        mesh.points[hit[k].first] += moved[k];
    }

    float furthest = 0.0f;
    for (size_t k = 0; k < hit.size(); ++k)
      furthest = std::max(furthest, glm::distance(mesh.points[hit[k].first], start[k]));
    report.moved.push_back(furthest);

    for (const auto &[name, i] : rides) {
      glm::vec3 d = mesh.points[i] - ridden[name];
      if (s.mirror && landmarks[name].x == 0.0f)
        d.x = 0.0f; // the point may sit beside the middle
      landmarks[name] += d;
    }
  }
  Commit(mesh, normalsBefore, targets);
  return report;
}

} // namespace ilmeee::chargen
