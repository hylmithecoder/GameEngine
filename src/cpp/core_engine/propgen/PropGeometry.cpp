// Geometry of the part-based props: every primitive also unwraps itself into
// charts measured in metres, with its convex edges marked for the wear bake.
#include "PropInternal.hpp"

#include <limits>
#include <map>

namespace ilmeee::envgen::detail {

namespace {
constexpr float kCreaseAngle = 0.70f; // radians: sharper bends get split normals
constexpr float kRidgeAngle = 0.35f;  // convex bends that wear like an edge

float Cross(const vec2 &a, const vec2 &b) { return a.x * b.y - a.y * b.x; }
vec2 Dir(const vec2 &v) {
  const float l = glm::length(v);
  return l > 1e-9f ? v / l : vec2(0.0f);
}
vec3 Dir(const vec3 &v, const vec3 &fallback = vec3(0, 1, 0)) {
  const float l = glm::length(v);
  return l > 1e-9f ? v / l : fallback;
}
// Two directions spanning the plane of `n`: s = image right, t = image down.
void FaceAxes(const vec3 &n, vec3 &s, vec3 &t) {
  if (std::abs(n.y) > 0.7f) {
    s = vec3(1, 0, 0);
    t = -Dir(glm::cross(n, s));
  } else {
    s = Dir(glm::cross(vec3(0, 1, 0), n));
    t = -Dir(glm::cross(n, s));
  }
}

// Ear clipping; `p` is counter-clockwise.
std::vector<std::array<int, 3>> Triangulate(const std::vector<vec2> &p) {
  std::vector<std::array<int, 3>> out;
  std::vector<int> idx(p.size());
  for (size_t i = 0; i < p.size(); ++i)
    idx[i] = (int)i;
  const auto inside = [](const vec2 &q, const vec2 &a, const vec2 &b, const vec2 &c) {
    return Cross(b - a, q - a) > 1e-10f && Cross(c - b, q - b) > 1e-10f &&
           Cross(a - c, q - c) > 1e-10f;
  };
  while (idx.size() > 3) {
    size_t best = idx.size();
    float bestQuality = -1.0f;
    for (size_t i = 0; i < idx.size(); ++i) {
      const int a = idx[(i + idx.size() - 1) % idx.size()], b = idx[i], c = idx[(i + 1) % idx.size()];
      const vec2 &A = p[(size_t)a], &B = p[(size_t)b], &C = p[(size_t)c];
      const float area = Cross(B - A, C - A);
      if (area <= 1e-12f)
        continue;
      bool ear = true;
      for (int k : idx)
        if (k != a && k != b && k != c && inside(p[(size_t)k], A, B, C)) {
          ear = false;
          break;
        }
      if (!ear)
        continue;
      const float longest = std::max({glm::dot(B - A, B - A), glm::dot(C - B, C - B), glm::dot(A - C, A - C)});
      if (area / longest > bestQuality) {
        bestQuality = area / longest;
        best = i;
      }
    }
    if (best == idx.size()) // collinear leftovers
      best = 0;
    out.push_back({idx[(best + idx.size() - 1) % idx.size()], idx[best], idx[(best + 1) % idx.size()]});
    idx.erase(idx.begin() + (long)best);
  }
  if (idx.size() == 3)
    out.push_back({idx[0], idx[1], idx[2]});
  return out;
}
} // namespace

std::vector<vec2> RectOutline(float w, float h) {
  return {{-w * 0.5f, 0}, {w * 0.5f, 0}, {w * 0.5f, h}, {-w * 0.5f, h}};
}

std::vector<vec2> RoundedOutline(float w, float h, float r, int segs) {
  r = std::min({r, w * 0.49f, h * 0.49f});
  std::vector<vec2> out;
  const vec2 c[4] = {{w * 0.5f - r, r}, {w * 0.5f - r, h - r}, {-w * 0.5f + r, h - r}, {-w * 0.5f + r, r}};
  for (int k = 0; k < 4; ++k)
    for (int i = 0; i <= segs; ++i) {
      const float a = -kPi * 0.5f + kPi * 0.5f * ((float)k + (float)i / (float)segs);
      out.push_back(c[k] + r * vec2(std::cos(a), std::sin(a)));
    }
  return out;
}

// ---- Bookkeeping ------------------------------------------------------------

void Assembly::Begin(const std::string &name, const Surface &surface) {
  surface_ = surface;
  if (surface_.seed == 0)
    surface_.seed = Hash(HashText(name), 77u);
  current_ = FindPart(name);
  if (current_ >= 0)
    return;
  Part p;
  p.name = name;
  parts.push_back(std::move(p));
  current_ = (int)parts.size() - 1;
}

int Assembly::FindPart(const std::string &name) const {
  for (size_t i = 0; i < parts.size(); ++i)
    if (parts[i].name == name)
      return (int)i;
  return -1;
}

int Assembly::NewChart(const vec2 &size) {
  Chart c;
  c.part = current_;
  c.surface = surface_;
  c.size = glm::max(size, vec2(1e-4f));
  charts.push_back(std::move(c));
  return (int)charts.size() - 1;
}

uint32_t Assembly::Put(const vec3 &pos, const vec3 &normal, const vec2 &st) {
  vec3 p = pos, n = normal;
  if (warp) {
    // Push the tangent plane through the bend.
    const vec3 a = Dir(std::abs(n.y) < 0.9f ? glm::cross(n, vec3(0, 1, 0)) : glm::cross(n, vec3(1, 0, 0)));
    const vec3 b = glm::cross(n, a);
    const float e = 1e-3f;
    const vec3 wn = glm::cross(warp(pos + a * e) - warp(pos - a * e), warp(pos + b * e) - warp(pos - b * e));
    const vec3 out = warp(pos + n * e) - warp(pos - n * e);
    p = warp(pos);
    n = Dir(wn, n);
    if (glm::dot(n, out) < 0.0f) // a mirroring bend
      n = -n;
  }
  const glm::mat3 m(xform);
  Vertex v;
  v.pos = vec3(xform * glm::vec4(p, 1.0f));
  v.normal = Dir(glm::transpose(glm::inverse(m)) * n);
  v.st = st;
  auto &verts = Cur().verts;
  verts.push_back(v);
  return (uint32_t)verts.size() - 1;
}

void Assembly::Tri(uint32_t a, uint32_t b, uint32_t c, int chart) {
  const auto &v = Cur().verts;
  const vec3 n = glm::cross(v[b].pos - v[a].pos, v[c].pos - v[a].pos);
  glm::dot(n, v[a].normal + v[b].normal + v[c].normal) < 0.0f ? AddTri(a, c, b, chart) : AddTri(a, b, c, chart);
}

void Assembly::AddTri(uint32_t a, uint32_t b, uint32_t c, int chart) {
  Part &p = Cur();
  const vec3 n = glm::cross(p.verts[b].pos - p.verts[a].pos, p.verts[c].pos - p.verts[a].pos);
  const float area = glm::length(n) * 0.5f;
  if (area < 1e-11f)
    return;
  p.tris.insert(p.tris.end(), {a, b, c});
  p.triChart.push_back(chart);
  charts[(size_t)chart].facing += n * 0.5f;
  charts[(size_t)chart].area += area;
}

void Assembly::Grid(int chart, int nu, int nv, const std::function<void(int, int, Vertex &)> &at) {
  const uint32_t base = (uint32_t)Cur().verts.size();
  for (int j = 0; j <= nv; ++j)
    for (int i = 0; i <= nu; ++i) {
      Vertex v{};
      at(i, j, v);
      Put(v.pos, v.normal, v.st);
    }
  const uint32_t row = (uint32_t)nu + 1;
  const auto each = [&](const auto &fn) {
    for (int j = 0; j < nv; ++j)
      for (int i = 0; i < nu; ++i) {
        const uint32_t a = base + (uint32_t)j * row + (uint32_t)i;
        fn(a, a + 1, a + row + 1);
        fn(a, a + row + 1, a + row);
      }
  };
  // The whole patch winds one way, whatever a single odd normal says.
  const auto &v = Cur().verts;
  float side = 0.0f;
  each([&](uint32_t a, uint32_t b, uint32_t c) {
    side += glm::dot(glm::cross(v[b].pos - v[a].pos, v[c].pos - v[a].pos), v[a].normal + v[b].normal + v[c].normal);
  });
  each([&](uint32_t a, uint32_t b, uint32_t c) { side < 0.0f ? AddTri(a, c, b, chart) : AddTri(a, b, c, chart); });
}

// ---- Rounded box ------------------------------------------------------------

void Assembly::RoundedBox(vec3 lo, vec3 hi, float bevel, int segs, glm::ivec3 sub,
                          unsigned mask) {
  const vec3 size = hi - lo;
  if (size.x <= 1e-5f || size.y <= 1e-5f || size.z <= 1e-5f)
    return;
  const float b = std::min(bevel, 0.48f * std::min({size.x, size.y, size.z}));
  segs = b > 1e-5f ? std::max(1, lod < 0.8f ? segs - 1 : segs) : 0;
  struct Step {
    float flat;  // position between the bevels, 0..1
    float angle; // -45..45 degrees across the bevel
    float arc;   // metres along the chart
  };
  const auto steps = [&](float length, int parts) {
    std::vector<Step> out;
    const float inner = length - 2.0f * b, arc = b * kPi * 0.25f;
    for (int i = 0; i < segs; ++i) {
      const float f = (float)i / (float)segs;
      out.push_back({0.0f, -(1.0f - f) * kPi * 0.25f, arc * f});
    }
    for (int i = 0; i <= parts; ++i) {
      const float f = (float)i / (float)parts;
      out.push_back({f, 0.0f, arc * (segs ? 1.0f : 0.0f) + inner * f});
    }
    for (int i = 1; i <= segs; ++i) {
      const float f = (float)i / (float)segs;
      out.push_back({1.0f, f * kPi * 0.25f, arc + inner + arc * f});
    }
    return out;
  };
  struct Face { vec3 n, s, t; };
  static const Face faces[6] = {{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},  {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}},
                                {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
                                {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},   {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}};
  const vec3 mid = (lo + hi) * 0.5f, half = size * 0.5f;
  for (int side = 0; side < 6; ++side) {
    if (!(mask >> side & 1u))
      continue;
    const Face &f = faces[side];
    const float ls = glm::dot(glm::abs(f.s), size), lt = glm::dot(glm::abs(f.t), size);
    const auto su = steps(ls, std::max(1, (int)glm::dot(glm::abs(f.s), vec3(sub))));
    const auto sv = steps(lt, std::max(1, (int)glm::dot(glm::abs(f.t), vec3(sub))));
    const vec2 total(su.back().arc, sv.back().arc);
    const int chart = NewChart(total);
    charts[(size_t)chart].edges = {{{0, 0}, {total.x, 0}}, {{0, total.y}, total},
                                   {{0, 0}, {0, total.y}}, {{total.x, 0}, total}};
    Grid(chart, (int)su.size() - 1, (int)sv.size() - 1, [&](int i, int j, Vertex &v) {
      const Step &a = su[(size_t)i], &c = sv[(size_t)j];
      const float hs = glm::dot(glm::abs(f.s), half) - b, ht = glm::dot(glm::abs(f.t), half) - b;
      const float hn = glm::dot(glm::abs(f.n), half) - b;
      const vec3 core = mid + f.n * hn + f.s * (hs * (a.flat * 2.0f - 1.0f)) + f.t * (ht * (c.flat * 2.0f - 1.0f));
      v.normal = glm::normalize(f.n + f.s * std::tan(a.angle) + f.t * std::tan(c.angle));
      v.pos = core + v.normal * b;
      v.st = {a.arc, c.arc};
    });
  }
}

// ---- Lofts, lathes, tubes ---------------------------------------------------

void Assembly::Disc(const std::vector<vec3> &outline, const vec3 &normal) {
  const vec3 n = Dir(normal);
  vec3 s, t;
  FaceAxes(n, s, t);
  vec2 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
  vec3 center(0.0f);
  for (const vec3 &p : outline) {
    const vec2 q(glm::dot(p, s), glm::dot(p, t));
    lo = glm::min(lo, q);
    hi = glm::max(hi, q);
    center += p / (float)outline.size();
  }
  const int chart = NewChart(hi - lo);
  const auto st = [&](const vec3 &p) { return vec2(glm::dot(p, s), glm::dot(p, t)) - lo; };
  const uint32_t c = Put(center, n, st(center));
  const uint32_t base = (uint32_t)Cur().verts.size();
  for (const vec3 &p : outline)
    Put(p, n, st(p));
  const uint32_t count = (uint32_t)outline.size();
  for (uint32_t i = 0; i < count; ++i) {
    Tri(c, base + i, base + (i + 1) % count, chart);
    charts[(size_t)chart].edges.push_back({st(outline[i]), st(outline[(i + 1) % count])});
  }
}

void Assembly::Loft(const std::vector<Ring> &rings, int segments, bool capStart, bool capEnd) {
  const int count = (int)rings.size();
  if (count < 2 || segments < 3)
    return;
  if (lod < 1.0f) // keep multiples of 4: the corners of squarish sections
    segments = std::max(std::min(segments, 8), (int)((float)segments * lod) / 4 * 4);
  const auto point = [&](int i, int j) {
    const Ring &r = rings[(size_t)i];
    const float a = 2.0f * kPi * (float)j / (float)segments;
    const float e = 2.0f / std::max(r.power, 0.5f);
    const float c = std::cos(a), s = std::sin(a);
    const auto bend = [e](float v) { return std::copysign(std::pow(std::abs(v), e), v); };
    // u = 0 at the back, 0.5 at the front, left to right seen from outside.
    return vec3(r.cx - r.rx * bend(s), r.y, r.cz - r.rz * bend(c));
  };
  // Profile in (mean radius, height) decides where the surface creases.
  std::vector<vec2> profile;
  int widest = 0;
  for (int i = 0; i < count; ++i) {
    const Ring &r = rings[(size_t)i];
    profile.push_back({(r.rx + r.rz) * 0.5f, r.y});
    if (r.rx + r.rz > rings[(size_t)widest].rx + rings[(size_t)widest].rz)
      widest = i;
  }
  // Real distances around the widest ring: squarish sections would stretch
  // the texture if the angle were used.
  std::vector<float> around(1, 0.0f);
  for (int j = 1; j <= segments; ++j)
    around.push_back(around.back() + glm::length(point(widest, j) - point(widest, j - 1)));
  const float circumference = around.back();
  std::vector<float> along(1, 0.0f);
  for (int i = 1; i < count; ++i)
    along.push_back(along.back() + std::max(1e-5f, glm::length(profile[(size_t)i] - profile[(size_t)i - 1])));
  const float total = along.back();
  const int chart = NewChart({circumference, total});

  std::vector<bool> crease((size_t)count, false);
  for (int i = 1; i + 1 < count; ++i) {
    const vec2 d1 = Dir(profile[(size_t)i] - profile[(size_t)i - 1]);
    const vec2 d2 = Dir(profile[(size_t)i + 1] - profile[(size_t)i]);
    const float turn = std::atan2(Cross(d1, d2), glm::dot(d1, d2));
    crease[(size_t)i] = rings[(size_t)i].sharp || std::abs(turn) > kCreaseAngle;
    if (turn > kRidgeAngle) {
      const float t = total - along[(size_t)i];
      charts[(size_t)chart].edges.push_back({{0, t}, {circumference, t}});
    }
  }
  if (capStart)
    charts[(size_t)chart].edges.push_back({{0, total}, {circumference, total}});
  if (capEnd)
    charts[(size_t)chart].edges.push_back({{0, 0}, {circumference, 0}});

  for (int first = 0; first + 1 < count;) {
    int last = first + 1;
    while (last + 1 < count && !crease[(size_t)last])
      ++last;
    Grid(chart, segments, last - first, [&](int j, int k, Vertex &v) {
      const int i = first + k;
      v.pos = point(i, j);
      const vec3 up = point(std::min(i + 1, last), j) - point(std::max(i - 1, first), j);
      // A pole has no direction around it: borrow the neighbour's.
      const int ring = rings[(size_t)i].rx + rings[(size_t)i].rz > 1e-5f ? i : (i == first ? i + 1 : i - 1);
      const vec3 tangent = point(ring, j + 1) - point(ring, j - 1 + segments);
      v.normal = Dir(glm::cross(tangent, up));
      v.st = {around[(size_t)j], total - along[(size_t)i]};
    });
    first = last;
  }
  const auto cap = [&](int i) {
    if (rings[(size_t)i].rx < 1e-5f)
      return;
    std::vector<vec3> outline;
    for (int j = 0; j < segments; ++j)
      outline.push_back(point(i, j));
    Disc(outline, vec3(0, i == 0 ? -1 : 1, 0)); // profiles run from the bottom up
  };
  if (capStart)
    cap(0);
  if (capEnd)
    cap(count - 1);
}

void Assembly::Lathe(const std::vector<vec2> &profile, int segments, bool capStart, bool capEnd) {
  std::vector<Ring> rings;
  for (const vec2 &p : profile) {
    Ring r;
    r.y = p.y;
    r.rx = r.rz = p.x;
    rings.push_back(r);
  }
  Loft(rings, segments, capStart, capEnd);
}

void Assembly::Cylinder(const vec3 &base, float radius, float height, int segments, float bevel) {
  const mat4 keep = xform;
  xform = glm::translate(xform, base);
  bevel = std::min({bevel, radius * 0.45f, height * 0.45f});
  if (bevel > 1e-5f) {
    std::vector<vec2> p;
    for (int i = 0; i <= 3; ++i) {
      const float a = kPi * 0.5f * (float)i / 3.0f;
      p.push_back({radius - bevel + bevel * std::sin(a), bevel - bevel * std::cos(a)});
    }
    for (int i = 0; i <= 3; ++i) {
      const float a = kPi * 0.5f * (float)i / 3.0f;
      p.push_back({radius - bevel + bevel * std::cos(a), height - bevel + bevel * std::sin(a)});
    }
    Lathe(p, segments);
  } else {
    Lathe({{radius, 0}, {radius, height}}, segments);
  }
  xform = keep;
}

void Assembly::Tube(const std::vector<vec3> &path, float radius, int segments, bool caps, float endRadius) {
  const int count = (int)path.size();
  if (count < 2)
    return;
  segments = std::max(std::min(segments, 5), (int)((float)segments * lod));
  if (endRadius < 0.0f)
    endRadius = radius;
  std::vector<vec3> tangent((size_t)count), side((size_t)count);
  std::vector<float> along(1, 0.0f);
  for (int i = 0; i < count; ++i) {
    tangent[(size_t)i] = Dir(path[(size_t)std::min(i + 1, count - 1)] - path[(size_t)std::max(i - 1, 0)]);
    if (i)
      along.push_back(along.back() + glm::length(path[(size_t)i] - path[(size_t)i - 1]));
  }
  side[0] = Dir(glm::cross(std::abs(tangent[0].y) < 0.9f ? vec3(0, 1, 0) : vec3(0, 0, 1), tangent[0]));
  for (int i = 1; i < count; ++i) // parallel transport: no twist
    side[(size_t)i] = Dir(side[(size_t)i - 1] - tangent[(size_t)i] * glm::dot(side[(size_t)i - 1], tangent[(size_t)i]), side[(size_t)i - 1]);
  const auto offset = [&](int i, int j) {
    const float a = 2.0f * kPi * (float)j / (float)segments;
    return side[(size_t)i] * std::cos(a) + glm::cross(tangent[(size_t)i], side[(size_t)i]) * std::sin(a);
  };
  const auto radiusAt = [&](int i) { return glm::mix(radius, endRadius, along[(size_t)i] / std::max(along.back(), 1e-6f)); };
  const float circumference = 2.0f * kPi * std::max(radius, endRadius);
  const int chart = NewChart({circumference, along.back()});
  Grid(chart, segments, count - 1, [&](int j, int i, Vertex &v) {
    v.normal = offset(i, j);
    v.pos = path[(size_t)i] + v.normal * radiusAt(i);
    v.st = {circumference * (float)j / (float)segments, along.back() - along[(size_t)i]};
  });
  if (!caps)
    return;
  for (const int i : {0, count - 1}) {
    if (radiusAt(i) < 1e-4f)
      continue;
    std::vector<vec3> outline;
    for (int j = 0; j < segments; ++j)
      outline.push_back(path[(size_t)i] + offset(i, j) * radiusAt(i));
    Disc(outline, i == 0 ? -tangent[0] : tangent[(size_t)i]);
  }
}

// ---- Extrusion --------------------------------------------------------------

void Assembly::Extrude(std::vector<vec2> outline, float z0, float z1, float bevel) {
  for (size_t i = 0; i < outline.size();) // repeated points
    if (outline.size() > 3 && glm::length(outline[i] - outline[(i + 1) % outline.size()]) < 1e-5f)
      outline.erase(outline.begin() + (long)i);
    else
      ++i;
  const int n = (int)outline.size();
  if (n < 3 || z1 - z0 < 1e-5f)
    return;
  float area = 0.0f;
  for (int i = 0; i < n; ++i)
    area += Cross(outline[(size_t)i], outline[(size_t)((i + 1) % n)]);
  if (area < 0.0f)
    std::reverse(outline.begin(), outline.end());
  const auto at = [&](int i) { return outline[(size_t)((i % n + n) % n)]; };
  const auto edgeNormal = [&](int i) { // of the edge i -> i+1
    const vec2 d = Dir(at(i + 1) - at(i));
    return vec2(d.y, -d.x);
  };
  bevel = std::min(bevel, (z1 - z0) * 0.45f);
  std::vector<vec2> inset;
  for (int i = 0; i < n; ++i) {
    const vec2 a = edgeNormal(i - 1), b = edgeNormal(i);
    const vec2 m = Dir(a + b);
    inset.push_back(at(i) - m * (bevel / std::max(0.35f, glm::dot(m, b))));
  }
  std::vector<float> along(1, 0.0f);
  for (int i = 1; i <= n; ++i)
    along.push_back(along.back() + glm::length(at(i) - at(i - 1)));
  const float arc = bevel * 1.414f, depth = z1 - z0 - 2.0f * bevel + 2.0f * arc;
  const int chart = NewChart({along.back(), depth});
  auto &edges = charts[(size_t)chart].edges;
  edges = {{{0, 0}, {along.back(), 0}}, {{0, depth}, {along.back(), depth}}};

  // Runs of edges that share smooth normals.
  std::vector<bool> corner((size_t)n);
  for (int i = 0; i < n; ++i) {
    const vec2 a = edgeNormal(i - 1), b = edgeNormal(i);
    const float turn = std::atan2(Cross(a, b), glm::dot(a, b));
    corner[(size_t)i] = std::abs(turn) > kCreaseAngle;
    if (turn > kRidgeAngle)
      edges.push_back({{along[(size_t)i], 0}, {along[(size_t)i], depth}});
  }
  for (int i = 0; i < n; ++i) {
    const vec2 flat = edgeNormal(i);
    const vec2 nA = corner[(size_t)i] ? flat : Dir(edgeNormal(i - 1) + flat);
    const vec2 nB = corner[(size_t)((i + 1) % n)] ? flat : Dir(flat + edgeNormal(i + 1));
    const int rows = bevel > 1e-5f ? 3 : 1;
    Grid(chart, 1, rows, [&](int k, int row, Vertex &v) {
      const int p = (i + k) % n;
      const vec2 normal = k ? nB : nA;
      const bool outer = rows == 1 || row == 1 || row == 2;
      const vec2 q = outer ? outline[(size_t)p] : inset[(size_t)p];
      const float z = rows == 1 ? (row ? z0 : z1) : (row == 0 ? z1 : row == 1 ? z1 - bevel : row == 2 ? z0 + bevel : z0);
      v.pos = vec3(q, z);
      v.normal = outer ? vec3(normal, 0) : vec3(0, 0, row == 0 ? 1 : -1);
      v.st = {along[(size_t)(i + k)], rows == 1 ? (row ? depth : 0.0f)
                                                : (row == 0 ? 0.0f : row == 1 ? arc : row == 2 ? depth - arc : depth)};
    });
  }
  // Caps.
  const auto &face = bevel > 1e-5f ? inset : outline;
  vec2 lo = face[0], hi = face[0];
  for (const vec2 &p : face) {
    lo = glm::min(lo, p);
    hi = glm::max(hi, p);
  }
  const auto tris = Triangulate(face);
  for (const bool front : {true, false}) {
    const int cap = NewChart(hi - lo);
    const auto st = [&](const vec2 &p) { return vec2(front ? p.x - lo.x : hi.x - p.x, hi.y - p.y); };
    const uint32_t base = (uint32_t)Cur().verts.size();
    for (const vec2 &p : face)
      Put(vec3(p, front ? z1 : z0), vec3(0, 0, front ? 1 : -1), st(p));
    for (const auto &t : tris)
      Tri(base + (uint32_t)t[0], base + (uint32_t)t[1], base + (uint32_t)t[2], cap);
    for (int i = 0; i < n; ++i)
      charts[(size_t)cap].edges.push_back({st(face[(size_t)i]), st(face[(size_t)((i + 1) % n)])});
  }
}

// ---- Subdivision ------------------------------------------------------------

void Assembly::Subdivided(std::vector<vec3> points, std::vector<std::array<int, 4>> quads, int levels) {
  struct Face {
    std::array<int, 4> v;
    int source, i, j;
  };
  std::vector<Face> faces;
  const int sources = (int)quads.size();
  for (int q = 0; q < sources; ++q)
    faces.push_back({quads[(size_t)q], q, 0, 0});
  levels = std::clamp(levels, 0, 4);
  for (int level = 0; level < levels; ++level) { // Catmull-Clark
    std::vector<vec3> next(points.size(), vec3(0.0f));
    std::vector<vec3> faceSum(points.size(), vec3(0.0f)), edgeSum(points.size(), vec3(0.0f));
    std::vector<int> valence(points.size(), 0), edgeCount(points.size(), 0);
    struct Edge { vec3 faces{0.0f}; int count = 0, index = -1; };
    std::map<std::pair<int, int>, Edge> edges;
    std::vector<vec3> center;
    for (const Face &f : faces) {
      const vec3 c = (points[(size_t)f.v[0]] + points[(size_t)f.v[1]] + points[(size_t)f.v[2]] + points[(size_t)f.v[3]]) * 0.25f;
      center.push_back(c);
      for (int k = 0; k < 4; ++k) {
        const int a = f.v[(size_t)k], b = f.v[(size_t)((k + 1) % 4)];
        faceSum[(size_t)a] += c;
        ++valence[(size_t)a];
        Edge &e = edges[std::minmax(a, b)];
        e.faces += c;
        ++e.count;
      }
    }
    for (auto &[key, e] : edges) {
      const vec3 mid = (points[(size_t)key.first] + points[(size_t)key.second]) * 0.5f;
      for (const int v : {key.first, key.second}) {
        edgeSum[(size_t)v] += mid;
        ++edgeCount[(size_t)v];
      }
      e.index = (int)next.size();
      next.push_back(e.count == 2 ? (mid * 2.0f + e.faces) * 0.25f : mid);
    }
    for (size_t v = 0; v < points.size(); ++v) {
      const float n = (float)std::max(1, valence[v]);
      next[v] = (faceSum[v] / n + 2.0f * edgeSum[v] / (float)std::max(1, edgeCount[v]) + (n - 3.0f) * points[v]) / n;
    }
    std::vector<Face> split;
    for (size_t fi = 0; fi < faces.size(); ++fi) {
      const Face &f = faces[fi];
      const int c = (int)next.size();
      next.push_back(center[fi]);
      int e[4];
      for (int k = 0; k < 4; ++k)
        e[k] = edges[std::minmax(f.v[(size_t)k], f.v[(size_t)((k + 1) % 4)])].index;
      const int i = f.i * 2, j = f.j * 2;
      split.push_back({{f.v[0], e[0], c, e[3]}, f.source, i, j});
      split.push_back({{e[0], f.v[1], e[1], c}, f.source, i + 1, j});
      split.push_back({{c, e[1], f.v[2], e[2]}, f.source, i + 1, j + 1});
      split.push_back({{e[3], c, e[2], f.v[3]}, f.source, i, j + 1});
    }
    points.swap(next);
    faces.swap(split);
  }
  std::vector<vec3> normals(points.size(), vec3(0.0f));
  for (const Face &f : faces) {
    const vec3 n = glm::cross(points[(size_t)f.v[2]] - points[(size_t)f.v[0]], points[(size_t)f.v[3]] - points[(size_t)f.v[1]]);
    for (const int v : f.v)
      normals[(size_t)v] += n;
  }
  const int side = 1 << levels;
  std::vector<std::vector<int>> grids((size_t)sources, std::vector<int>((size_t)((side + 1) * (side + 1)), 0));
  for (const Face &f : faces) {
    auto &g = grids[(size_t)f.source];
    const auto slot = [&](int i, int j) -> int & { return g[(size_t)(j * (side + 1) + i)]; };
    slot(f.i, f.j) = f.v[0];
    slot(f.i + 1, f.j) = f.v[1];
    slot(f.i + 1, f.j + 1) = f.v[2];
    slot(f.i, f.j + 1) = f.v[3];
  }
  for (const auto &g : grids) {
    const auto p = [&](int i, int j) { return points[(size_t)g[(size_t)(j * (side + 1) + i)]]; };
    vec2 size(0.0f);
    for (int k = 0; k < side; ++k)
      size += vec2(glm::length(p(k + 1, side / 2) - p(k, side / 2)), glm::length(p(side / 2, k + 1) - p(side / 2, k)));
    const int chart = NewChart(size);
    Grid(chart, side, side, [&](int i, int j, Vertex &v) {
      v.pos = p(i, j);
      v.normal = Dir(normals[(size_t)g[(size_t)(j * (side + 1) + i)]]);
      v.st = size * vec2((float)i, (float)j) / (float)side;
    });
  }
}

void Assembly::Cushion(const vec3 &lo, const vec3 &hi, float puff, int levels) {
  // 4 x 2 x 4 cage whose outer rows are pinched towards the seam.
  const vec3 mid = (lo + hi) * 0.5f, half = (hi - lo) * 0.5f;
  const float at[4] = {-1.0f, -0.62f, 0.62f, 1.0f};
  std::vector<vec3> points;
  for (int y = 0; y < 2; ++y)
    for (int z = 0; z < 4; ++z)
      for (int x = 0; x < 4; ++x) {
        const bool rimX = x == 0 || x == 3, rimZ = z == 0 || z == 3;
        const float pinch = (rimX ? 0.5f : 0.0f) + (rimZ ? 0.5f : 0.0f);
        const float h = glm::mix(1.0f + 0.35f * puff, 1.0f - 0.75f * puff, std::min(1.0f, pinch * 1.3f));
        const float grow = rimX && rimZ ? 1.04f : 1.0f; // corners stick out a little
        points.push_back(mid + half * vec3(at[x] * grow, (y ? 1.0f : -1.0f) * h, at[z] * grow));
      }
  const auto id = [](int x, int y, int z) { return y * 16 + z * 4 + x; };
  std::vector<std::array<int, 4>> quads;
  for (int b = 0; b < 3; ++b)
    for (int a = 0; a < 3; ++a) {
      quads.push_back({id(a, 1, b), id(a + 1, 1, b), id(a + 1, 1, b + 1), id(a, 1, b + 1)});
      quads.push_back({id(a, 0, b + 1), id(a + 1, 0, b + 1), id(a + 1, 0, b), id(a, 0, b)});
    }
  for (int a = 0; a < 3; ++a) {
    quads.push_back({id(a, 1, 3), id(a + 1, 1, 3), id(a + 1, 0, 3), id(a, 0, 3)});
    quads.push_back({id(a + 1, 1, 0), id(a, 1, 0), id(a, 0, 0), id(a + 1, 0, 0)});
    quads.push_back({id(3, 1, a + 1), id(3, 1, a), id(3, 0, a), id(3, 0, a + 1)});
    quads.push_back({id(0, 1, a), id(0, 1, a + 1), id(0, 0, a + 1), id(0, 0, a)});
  }
  // The winding convention of Subdivided only matters for normals: flip them
  // outwards by making every quad face away from the middle.
  for (auto &q : quads) {
    const vec3 n = glm::cross(points[(size_t)q[2]] - points[(size_t)q[0]], points[(size_t)q[3]] - points[(size_t)q[1]]);
    const vec3 c = (points[(size_t)q[0]] + points[(size_t)q[2]]) * 0.5f - mid;
    if (glm::dot(n, c) < 0.0f)
      std::swap(q[1], q[3]);
  }
  Subdivided(std::move(points), std::move(quads), std::min(levels, 3));
}

void Assembly::Blob(const vec3 &center, const vec3 &radii, float roughness, uint32_t seed, int detail) {
  detail = std::max(std::min(detail, 4), (int)((float)detail * lod));
  const auto surface = [&](const vec3 &dir) {
    const float n = Fbm(dir * 1.9f + vec3(3.1f), 3, seed) - 0.5f;
    const float fine = Noise(dir * 5.5f + vec3(7.3f), seed + 17u) - 0.5f;
    return center + dir * radii * (1.0f + roughness * (1.5f * n + 0.35f * fine));
  };
  static const vec3 axes[6][3] = {{{0, 0, 1}, {1, 0, 0}, {0, -1, 0}},  {{0, 0, -1}, {-1, 0, 0}, {0, -1, 0}},
                                  {{1, 0, 0}, {0, 0, -1}, {0, -1, 0}}, {{-1, 0, 0}, {0, 0, 1}, {0, -1, 0}},
                                  {{0, 1, 0}, {1, 0, 0}, {0, 0, 1}},   {{0, -1, 0}, {1, 0, 0}, {0, 0, -1}}};
  for (const auto &a : axes) {
    const vec2 size = vec2(glm::dot(glm::abs(a[1]), radii), glm::dot(glm::abs(a[2]), radii)) * (kPi * 0.5f);
    const int chart = NewChart(size);
    const auto dirAt = [&](float u, float v) { // equal-angle cube sphere
      return glm::normalize(a[0] + a[1] * std::tan((u - 0.5f) * kPi * 0.5f) + a[2] * std::tan((v - 0.5f) * kPi * 0.5f));
    };
    Grid(chart, detail, detail, [&](int i, int j, Vertex &v) {
      const vec3 d = dirAt((float)i / (float)detail, (float)j / (float)detail);
      const vec3 s = Dir(std::abs(d.y) < 0.9f ? glm::cross(vec3(0, 1, 0), d) : glm::cross(vec3(1, 0, 0), d));
      const vec3 t = glm::cross(d, s);
      const float e = 0.06f;
      v.pos = surface(d);
      v.normal = Dir(glm::cross(surface(glm::normalize(d + s * e)) - surface(glm::normalize(d - s * e)),
                                surface(glm::normalize(d + t * e)) - surface(glm::normalize(d - t * e))), d);
      if (glm::dot(v.normal, d) < 0.0f)
        v.normal = -v.normal;
      v.st = size * vec2((float)i, (float)j) / (float)detail;
    });
  }
}

// ---- Queries ----------------------------------------------------------------

void Assembly::PartBounds(const Part &part, vec3 &lo, vec3 &hi) const {
  lo = vec3(std::numeric_limits<float>::max());
  hi = vec3(std::numeric_limits<float>::lowest());
  for (const Vertex &v : part.verts) {
    lo = glm::min(lo, v.pos);
    hi = glm::max(hi, v.pos);
  }
}

void Assembly::Bounds(vec3 &lo, vec3 &hi) const {
  lo = vec3(std::numeric_limits<float>::max());
  hi = vec3(std::numeric_limits<float>::lowest());
  const auto add = [&](const std::vector<Vertex> &verts) {
    for (const Vertex &v : verts) {
      lo = glm::min(lo, v.pos);
      hi = glm::max(hi, v.pos);
    }
  };
  for (const Part &p : parts)
    add(p.verts);
  for (const ImportedPart &p : imported)
    for (const auto &piece : p.pieces)
      add(piece.verts);
}

size_t Assembly::TriangleCount() const {
  size_t n = 0;
  for (const Part &p : parts)
    n += p.tris.size() / 3;
  for (const ImportedPart &p : imported)
    for (const auto &piece : p.pieces)
      n += piece.tris.size() / 3;
  return n;
}

namespace {
vec3 FaceDirection(const std::string &face) {
  if (face == "back") return {0, 0, -1};
  if (face == "left") return {-1, 0, 0};
  if (face == "right") return {1, 0, 0};
  if (face == "top") return {0, 1, 0};
  if (face == "bottom") return {0, -1, 0};
  return {0, 0, 1};
}
bool Wraps(const Chart &c) { return glm::length(c.facing) < 0.25f * c.area; }
} // namespace

int Assembly::FindChart(const std::string &part, const std::string &face) const {
  const vec3 dir = FaceDirection(face);
  const int wanted = part.empty() ? -1 : FindPart(part);
  if (!part.empty() && wanted < 0)
    return -1;
  int best = -1;
  float bestScore = 0.0f;
  for (size_t i = 0; i < charts.size(); ++i) {
    const Chart &c = charts[i];
    if (wanted >= 0 && c.part != wanted)
      continue;
    // A skin that goes all the way round shows a quarter of itself per side.
    const float score = Wraps(c) ? (std::abs(dir.y) > 0.5f ? 0.0f : c.area * 0.25f)
                                 : std::max(0.0f, glm::dot(c.facing, dir) - 0.35f * c.area);
    if (score > bestScore) {
      bestScore = score;
      best = (int)i;
    }
  }
  return best;
}

bool Assembly::AddDecal(const PropDecal &decal, uint32_t seed) {
  const int chart = FindChart(decal.part, decal.face);
  if (chart < 0)
    return false;
  PropDecal d = decal;
  if (Wraps(charts[(size_t)chart])) { // each side is a quarter of the way round
    const float side = decal.face == "left" ? 0.25f : decal.face == "right" ? 0.75f : decal.face == "back" ? 0.0f : 0.5f;
    d.u = side + (decal.u - 0.5f) * 0.25f;
    d.u -= std::floor(d.u);
  }
  AddDecalAt(chart, d, seed);
  return true;
}

void Assembly::AddDecalAt(int chart, const PropDecal &decal, uint32_t seed, vec2 box) {
  DecalPlacement d;
  d.decal = decal;
  d.box = box;
  d.seed = seed;
  d.chart = chart;
  d.center = charts[(size_t)chart].size * vec2(decal.u, decal.v);
  decals.push_back(std::move(d));
}

} // namespace ilmeee::envgen::detail
