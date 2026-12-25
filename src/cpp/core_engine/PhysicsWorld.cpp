// Collision shapes, contact generation and the step solver. No renderer
// or ImGui dependency, so TestPhysics links it alone.
#include "../../../include/core_engine/Physics.hpp"
#include "../../../include/core_engine/MeshRemap.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace ilmeee {
namespace {
constexpr float kPi = 3.14159265358979f;
// Contacts closer than this count as touching (grounded, triggers stay on).
constexpr float kSkin = 0.02f;
// Overlap left after correction so resting bodies keep their contact.
constexpr float kSlop = 0.002f;
constexpr int kIterations = 4;

bool Finite(float v) { return std::isfinite(v); }
bool Finite(const glm::vec3 &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool IsRound(const PhysicsShape &s) {
  return s.shape == ColliderShape::Sphere || s.shape == ColliderShape::Capsule;
}
bool IsMesh(const PhysicsShape &s) {
  return s.shape == ColliderShape::Mesh && s.mesh && !s.mesh->Empty();
}

void Segment(const PhysicsShape &s, glm::vec3 &a, glm::vec3 &b) {
  const glm::vec3 half = s.axes[1] * s.halfSegment;
  a = s.center - half;
  b = s.center + half;
}

// Closest points between segments p1-q1 and p2-q2 (Ericson, RTCD 5.1.9).
void ClosestSegmentSegment(const glm::vec3 &p1, const glm::vec3 &q1,
                           const glm::vec3 &p2, const glm::vec3 &q2,
                           glm::vec3 &c1, glm::vec3 &c2) {
  const glm::vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
  const float a = glm::dot(d1, d1), e = glm::dot(d2, d2), f = glm::dot(d2, r);
  float s = 0.0f, t = 0.0f;
  if (a <= 1e-12f && e <= 1e-12f) {
    c1 = p1;
    c2 = p2;
    return;
  }
  if (a <= 1e-12f) {
    t = std::clamp(f / e, 0.0f, 1.0f);
  } else {
    const float c = glm::dot(d1, r);
    if (e <= 1e-12f) {
      s = std::clamp(-c / a, 0.0f, 1.0f);
    } else {
      const float b = glm::dot(d1, d2), denom = a * e - b * b;
      s = denom > 1e-12f ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f)
                         : 0.0f;
      t = (b * s + f) / e;
      if (t < 0.0f) {
        t = 0.0f;
        s = std::clamp(-c / a, 0.0f, 1.0f);
      } else if (t > 1.0f) {
        t = 1.0f;
        s = std::clamp((b - c) / a, 0.0f, 1.0f);
      }
    }
  }
  c1 = p1 + d1 * s;
  c2 = p2 + d2 * t;
}

// Any unit vector perpendicular-ish fallback when centers coincide.
glm::vec3 FallbackNormal() { return glm::vec3(0.0f, 1.0f, 0.0f); }

bool RoundRound(const PhysicsShape &a, const PhysicsShape &b, Contact &out,
                float margin) {
  glm::vec3 a0, a1, b0, b1, pa, pb;
  Segment(a, a0, a1);
  Segment(b, b0, b1);
  ClosestSegmentSegment(a0, a1, b0, b1, pa, pb);
  const glm::vec3 d = pb - pa;
  const float dist = glm::length(d);
  const float depth = a.radius + b.radius - dist;
  if (depth <= -margin) return false;
  out.normal = dist > 1e-6f ? d / dist : FallbackNormal();
  out.depth = depth;
  return true;
}

// Normal points from the box to the round shape.
bool BoxRound(const PhysicsShape &box, const PhysicsShape &round,
              Contact &out, float margin) {
  const glm::mat3 toLocal = glm::transpose(box.axes);
  glm::vec3 s0, s1;
  Segment(round, s0, s1);
  const glm::vec3 a = toLocal * (s0 - box.center);
  const glm::vec3 b = toLocal * (s1 - box.center);
  const glm::vec3 h = box.halfExtents;
  const glm::vec3 ab = b - a;
  const float len2 = glm::dot(ab, ab);
  const auto closestT = [&](const glm::vec3 &q) {
    return len2 > 1e-12f ? std::clamp(glm::dot(q - a, ab) / len2, 0.0f, 1.0f)
                         : 0.0f;
  };
  // Alternate between the closest box point and the closest segment point;
  // both sets are convex, so this settles on the closest pair.
  float t = closestT(glm::vec3(0.0f));
  for (int it = 0; it < 8; ++it) {
    const glm::vec3 q = glm::clamp(a + ab * t, -h, h);
    const float next = closestT(q);
    const bool settled = std::fabs(next - t) < 1e-6f;
    t = next;
    if (settled) break;
  }
  const glm::vec3 p = a + ab * t;
  const glm::vec3 q = glm::clamp(p, -h, h);
  const glm::vec3 d = p - q;
  const float dist = glm::length(d);
  if (dist > 1e-6f) {
    const float depth = round.radius - dist;
    if (depth <= -margin) return false;
    out.normal = box.axes * (d / dist);
    out.depth = depth;
    return true;
  }
  // The core segment reaches inside the box: push out along the box face
  // that needs the least travel for the whole swept shape.
  float best = std::numeric_limits<float>::max();
  glm::vec3 normal(0.0f, 1.0f, 0.0f);
  for (int k = 0; k < 3; ++k) {
    const float lo = std::min(a[k], b[k]) - round.radius;
    const float hi = std::max(a[k], b[k]) + round.radius;
    const float pushPos = h[k] - lo, pushNeg = hi + h[k];
    glm::vec3 axis(0.0f);
    if (pushPos < best) {
      best = pushPos;
      axis[k] = 1.0f;
      normal = axis;
    }
    if (pushNeg < best) {
      best = pushNeg;
      axis[k] = -1.0f;
      normal = axis;
    }
  }
  out.normal = box.axes * normal;
  out.depth = best;
  return true;
}

// Separating axis test over the 15 box/box axes.
bool BoxBox(const PhysicsShape &a, const PhysicsShape &b, Contact &out,
            float margin) {
  const glm::vec3 d = b.center - a.center;
  float bestScore = std::numeric_limits<float>::max();
  bool found = false;
  const auto test = [&](glm::vec3 axis, bool edge) {
    const float len = glm::length(axis);
    if (len < 1e-5f) return true; // parallel edges: covered by face axes
    axis /= len;
    float ra = 0.0f, rb = 0.0f;
    for (int i = 0; i < 3; ++i) {
      ra += a.halfExtents[i] * std::fabs(glm::dot(a.axes[i], axis));
      rb += b.halfExtents[i] * std::fabs(glm::dot(b.axes[i], axis));
    }
    const float dist = glm::dot(d, axis);
    const float overlap = ra + rb - std::fabs(dist);
    if (overlap <= -margin) return false;
    // Prefer face normals on near ties: edge normals make boxes slide off
    // each other's corners.
    const float score = overlap + (edge ? 1e-3f : 0.0f);
    if (score < bestScore) {
      bestScore = score;
      out.depth = overlap;
      out.normal = dist < 0.0f ? -axis : axis;
      found = true;
    }
    return true;
  };
  for (int i = 0; i < 3; ++i)
    if (!test(a.axes[i], false) || !test(b.axes[i], false)) return false;
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      if (!test(glm::cross(a.axes[i], b.axes[j]), true)) return false;
  return found;
}

// Closest point on triangle abc to p (Ericson, RTCD 5.1.5).
glm::vec3 ClosestPointTriangle(const glm::vec3 &p, const glm::vec3 &a,
                               const glm::vec3 &b, const glm::vec3 &c) {
  const glm::vec3 ab = b - a, ac = c - a, ap = p - a;
  const float d1 = glm::dot(ab, ap), d2 = glm::dot(ac, ap);
  if (d1 <= 0.0f && d2 <= 0.0f) return a;
  const glm::vec3 bp = p - b;
  const float d3 = glm::dot(ab, bp), d4 = glm::dot(ac, bp);
  if (d3 >= 0.0f && d4 <= d3) return b;
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return a + ab * (d1 / (d1 - d3));
  const glm::vec3 cp = p - c;
  const float d5 = glm::dot(ab, cp), d6 = glm::dot(ac, cp);
  if (d6 >= 0.0f && d5 <= d6) return c;
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return a + ac * (d2 / (d2 - d6));
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
    return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
  const float denom = 1.0f / (va + vb + vc);
  return a + ab * (vb * denom) + ac * (vc * denom);
}

// Sphere/capsule against one (two-sided) triangle; normal points from the
// triangle to the round shape.
bool TriangleRound(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c,
                   const PhysicsShape &round, Contact &out, float margin) {
  glm::vec3 s0, s1;
  Segment(round, s0, s1);
  glm::vec3 n = glm::cross(b - a, c - a);
  const float nLen = glm::length(n);
  if (nLen < 1e-12f) return false; // degenerate
  n /= nLen;
  // Closest pair between the core segment and the triangle.
  float best = std::numeric_limits<float>::max();
  glm::vec3 onSeg = s0, onTri = a;
  const auto consider = [&](const glm::vec3 &ps, const glm::vec3 &pt) {
    const glm::vec3 d = ps - pt;
    const float d2 = glm::dot(d, d);
    if (d2 < best) {
      best = d2;
      onSeg = ps;
      onTri = pt;
    }
  };
  consider(s0, ClosestPointTriangle(s0, a, b, c));
  if (glm::dot(s1 - s0, s1 - s0) > 1e-12f) {
    consider(s1, ClosestPointTriangle(s1, a, b, c));
    const glm::vec3 edges[3][2] = {{a, b}, {b, c}, {c, a}};
    for (const auto &e : edges) {
      glm::vec3 ps, pt;
      ClosestSegmentSegment(s0, s1, e[0], e[1], ps, pt);
      consider(ps, pt);
    }
    // The segment pierces the triangle.
    const float da = glm::dot(s0 - a, n), db = glm::dot(s1 - a, n);
    if ((da > 0.0f) != (db > 0.0f) && std::fabs(da - db) > 1e-12f) {
      const glm::vec3 hit = s0 + (s1 - s0) * (da / (da - db));
      if (glm::dot(ClosestPointTriangle(hit, a, b, c) - hit,
                   ClosestPointTriangle(hit, a, b, c) - hit) < 1e-10f)
        consider(hit, hit);
    }
  }
  const float dist = std::sqrt(best);
  if (dist > 1e-5f) {
    const float depth = round.radius - dist;
    if (depth <= -margin) return false;
    out.normal = (onSeg - onTri) / dist;
    out.depth = depth;
    return true;
  }
  // Core inside the surface: push out along the face normal, toward the
  // side the shape's center is on, far enough to clear both ends.
  if (glm::dot(round.center - a, n) < 0.0f) n = -n;
  const float lowest = std::min(glm::dot(s0 - a, n), glm::dot(s1 - a, n));
  out.normal = n;
  out.depth = round.radius - lowest;
  return true;
}

// Box against one triangle (SAT over 13 axes); normal from triangle to box.
bool TriangleBox(const glm::vec3 &a, const glm::vec3 &b, const glm::vec3 &c,
                 const PhysicsShape &box, Contact &out, float margin) {
  const glm::vec3 v[3] = {a - box.center, b - box.center, c - box.center};
  const glm::vec3 faceN = glm::cross(b - a, c - a);
  if (glm::dot(faceN, faceN) < 1e-20f) return false;
  float bestScore = std::numeric_limits<float>::max();
  bool found = false;
  const auto test = [&](glm::vec3 axis, float bias) {
    const float len = glm::length(axis);
    if (len < 1e-6f) return true;
    axis /= len;
    float r = 0.0f;
    for (int i = 0; i < 3; ++i)
      r += box.halfExtents[i] * std::fabs(glm::dot(box.axes[i], axis));
    const float p0 = glm::dot(v[0], axis), p1 = glm::dot(v[1], axis),
                p2 = glm::dot(v[2], axis);
    const float tmin = std::min({p0, p1, p2}), tmax = std::max({p0, p1, p2});
    if (tmin - r >= margin || -r - tmax >= margin) return false;
    // Move the box along +axis (past tmax) or -axis (below tmin).
    const float pushPos = tmax + r, pushNeg = r - tmin;
    const float depth = std::min(pushPos, pushNeg);
    const float score = depth + bias;
    if (score < bestScore) {
      bestScore = score;
      out.depth = depth;
      out.normal = pushPos < pushNeg ? axis : -axis;
      found = true;
    }
    return true;
  };
  // Face normal first and preferred on ties: floors stay flat.
  if (!test(faceN, 0.0f)) return false;
  for (int i = 0; i < 3; ++i)
    if (!test(box.axes[i], 1e-3f)) return false;
  const glm::vec3 edges[3] = {b - a, c - b, a - c};
  for (int i = 0; i < 3; ++i)
    for (int j = 0; j < 3; ++j)
      if (!test(glm::cross(box.axes[i], edges[j]), 2e-3f)) return false;
  return found;
}

float Weight(const PhysicsBody &self, const PhysicsBody &other);
} // namespace

bool CollideMesh(const PhysicsShape &mesh, const PhysicsShape &shape,
                 Contact &out, float margin,
                 const std::function<bool(const Contact &)> &accept) {
  if (!IsMesh(mesh) || IsMesh(shape)) return false;
  glm::vec3 lo, hi;
  ShapeBounds(shape, lo, hi);
  lo -= glm::vec3(margin);
  hi += glm::vec3(margin);
  bool found = false;
  mesh.mesh->Query(lo, hi, [&](const glm::vec3 &a, const glm::vec3 &b,
                               const glm::vec3 &c) {
    Contact cc;
    const bool hit = IsRound(shape) ? TriangleRound(a, b, c, shape, cc, margin)
                                    : TriangleBox(a, b, c, shape, cc, margin);
    if (hit && (!found || cc.depth > out.depth) && (!accept || accept(cc))) {
      out = cc;
      found = true;
    }
  });
  return found;
}

namespace {
float Weight(const PhysicsBody &self, const PhysicsBody &other) {
  switch (self.type) {
  case BodyType::Static:
  case BodyType::Kinematic:
    return 0.0f;
  case BodyType::Character:
    return other.type == BodyType::Dynamic ? 0.0f : 1.0f;
  case BodyType::Dynamic:
    return self.inverseMass;
  }
  return 0.0f;
}

bool Moves(const PhysicsBody &b) {
  return b.type == BodyType::Character || b.type == BodyType::Dynamic;
}

void Move(PhysicsBody &b, const glm::vec3 &delta) {
  b.shape.center += delta;
  b.displacement += delta;
}
} // namespace

void FitColliderToBounds(ColliderComponent &collider, const glm::vec3 &min,
                         const glm::vec3 &max) {
  if (!Finite(min) || !Finite(max) || glm::any(glm::lessThan(max, min)))
    return;
  glm::vec3 center = (min + max) * 0.5f;
  glm::vec3 size = max - min;
  // A plane has no thickness; give it some below its surface so objects
  // falling fast still land on the top face.
  constexpr float kThin = 0.1f;
  for (int k = 0; k < 3; ++k) {
    if (size[k] >= 0.01f) continue;
    size[k] = kThin;
    if (k == 1) center.y = max.y - kThin * 0.5f;
  }
  collider.center = center;
  collider.size = size;
  switch (collider.shape) {
  case ColliderShape::Box:
  case ColliderShape::Mesh: // center/size: the box used without triangles
    break;
  case ColliderShape::Sphere:
    collider.radius = 0.5f * std::max({size.x, size.y, size.z});
    break;
  case ColliderShape::Capsule:
    collider.radius = 0.5f * std::max(size.x, size.z);
    collider.height = std::max(size.y, 2.0f * collider.radius);
    break;
  }
}

bool LooksUpright(const glm::vec3 &min, const glm::vec3 &max) {
  if (!Finite(min) || !Finite(max)) return false;
  const glm::vec3 size = max - min;
  return size.y > 0.01f && size.y > 1.2f * size.z && size.y > 0.6f * size.x;
}

void FitCapsuleToCharacter(ColliderComponent &collider,
                           const std::vector<glm::vec3> &points) {
  if (collider.shape != ColliderShape::Capsule) return;
  glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
  for (const glm::vec3 &p : points) {
    if (!Finite(p)) continue;
    lo = glm::min(lo, p);
    hi = glm::max(hi, p);
  }
  const float height = hi.y - lo.y;
  if (!(height > 1e-4f)) return;
  // Arms fill at most a third of the slices (T-pose: one or two; A-pose:
  // shoulder to hip), so the median slice is torso or legs.
  constexpr int kSlices = 24;
  struct Slice {
    glm::vec2 lo{std::numeric_limits<float>::max()};
    glm::vec2 hi{-std::numeric_limits<float>::max()};
  };
  std::array<Slice, kSlices> slices;
  for (const glm::vec3 &p : points) {
    if (!Finite(p)) continue;
    const int k = std::clamp((int)((p.y - lo.y) / height * kSlices), 0, kSlices - 1);
    slices[k].lo = glm::min(slices[k].lo, glm::vec2(p.x, p.z));
    slices[k].hi = glm::max(slices[k].hi, glm::vec2(p.x, p.z));
  }
  const auto median = [](std::vector<float> &v) {
    std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end());
    return v[v.size() / 2];
  };
  glm::vec2 center(0.0f), half(0.0f);
  for (int axis = 0; axis < 2; ++axis) {
    std::vector<float> centers, halves;
    for (const Slice &s : slices) {
      if (s.hi[axis] < s.lo[axis]) continue; // no vertices at this height
      centers.push_back((s.lo[axis] + s.hi[axis]) * 0.5f);
      halves.push_back((s.hi[axis] - s.lo[axis]) * 0.5f);
    }
    center[axis] = median(centers);
    half[axis] = median(halves);
  }
  // Low-poly rigs can leave few vertices per slice: stay person-shaped.
  collider.radius =
      std::clamp(std::max(half.x, half.y), 0.1f * height, 0.25f * height);
  collider.height = height;
  collider.center = glm::vec3(center.x, (lo.y + hi.y) * 0.5f, center.y);
}

PhysicsShape MakeWorldShape(const ColliderComponent &collider,
                            const glm::mat4 &objectToWorld) {
  PhysicsShape s;
  // A Mesh collider's triangles are attached by the caller (MakeMeshShape);
  // on its own it is the box fitted around the mesh.
  s.shape = collider.shape == ColliderShape::Mesh ? ColliderShape::Box
                                                  : collider.shape;
  glm::vec3 scale(1.0f);
  for (int i = 0; i < 3; ++i) {
    const glm::vec3 column(objectToWorld[i]);
    scale[i] = glm::length(column);
    s.axes[i] = scale[i] > 1e-6f ? column / scale[i] : glm::vec3(0.0f);
    if (scale[i] <= 1e-6f) s.axes[i][i] = 1.0f;
  }
  s.center = glm::vec3(objectToWorld * glm::vec4(collider.center, 1.0f));
  switch (collider.shape) {
  case ColliderShape::Box:
  case ColliderShape::Mesh:
    s.halfExtents = glm::abs(collider.size) * 0.5f * scale;
    break;
  case ColliderShape::Sphere:
    s.radius = collider.radius * std::max({scale.x, scale.y, scale.z});
    break;
  case ColliderShape::Capsule:
    s.radius = collider.radius * std::max(scale.x, scale.z);
    s.halfSegment =
        std::max(0.0f, collider.height * 0.5f * scale.y - s.radius);
    break;
  }
  return s;
}

PhysicsShape MakeMeshShape(const TriangleMeshCollider &mesh) {
  PhysicsShape s;
  s.shape = ColliderShape::Mesh;
  s.mesh = &mesh;
  s.center = (mesh.Min() + mesh.Max()) * 0.5f;
  s.halfExtents = (mesh.Max() - mesh.Min()) * 0.5f;
  return s;
}

void TriangleMeshCollider::Build(const std::vector<glm::vec3> &positions,
                                 const std::vector<uint32_t> &indices,
                                 const glm::mat4 &objectToWorld) {
  triangles_.clear();
  order_.clear();
  nodes_.clear();
  builtFor = objectToWorld;
  source = positions.data();
  sourceVertices = positions.size();
  sourceIndices = indices.size();
  std::vector<glm::vec3> world(positions.size());
  for (size_t i = 0; i < positions.size(); ++i)
    world[i] = glm::vec3(objectToWorld * glm::vec4(positions[i], 1.0f));
  std::vector<glm::vec3> centroids;
  triangles_.reserve(indices.size());
  for (size_t i = 0; i + 2 < indices.size(); i += 3) {
    const uint32_t ia = indices[i], ib = indices[i + 1], ic = indices[i + 2];
    if (ia >= world.size() || ib >= world.size() || ic >= world.size())
      continue;
    const glm::vec3 &a = world[ia], &b = world[ib], &c = world[ic];
    if (!Finite(a) || !Finite(b) || !Finite(c)) continue;
    const glm::vec3 n = glm::cross(b - a, c - a);
    if (glm::dot(n, n) < 1e-20f) continue; // degenerate
    triangles_.push_back(a);
    triangles_.push_back(b);
    triangles_.push_back(c);
    centroids.push_back((a + b + c) / 3.0f);
  }
  const uint32_t count = static_cast<uint32_t>(centroids.size());
  order_.resize(count);
  for (uint32_t i = 0; i < count; ++i) order_[i] = i;
  if (count == 0) {
    min_ = max_ = glm::vec3(0.0f);
    return;
  }
  nodes_.reserve(2 * (count / 4 + 1));
  BuildNode(0, count, centroids);
  min_ = nodes_[0].lo;
  max_ = nodes_[0].hi;
}

int32_t TriangleMeshCollider::BuildNode(uint32_t first, uint32_t count,
                                        const std::vector<glm::vec3> &centroids) {
  constexpr uint32_t kLeafSize = 8;
  const int32_t index = static_cast<int32_t>(nodes_.size());
  nodes_.push_back({});
  glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
  glm::vec3 clo = lo, chi = hi;
  for (uint32_t k = first; k < first + count; ++k) {
    const uint32_t t = order_[k];
    for (int v = 0; v < 3; ++v) {
      lo = glm::min(lo, triangles_[t * 3 + v]);
      hi = glm::max(hi, triangles_[t * 3 + v]);
    }
    clo = glm::min(clo, centroids[t]);
    chi = glm::max(chi, centroids[t]);
  }
  nodes_[index].lo = lo;
  nodes_[index].hi = hi;
  const glm::vec3 spread = chi - clo;
  if (count <= kLeafSize || glm::max(spread.x, glm::max(spread.y, spread.z)) <= 1e-6f) {
    nodes_[index].first = first;
    nodes_[index].count = count;
    return index;
  }
  const int axis = spread.x >= spread.y && spread.x >= spread.z ? 0
                   : spread.y >= spread.z                       ? 1
                                                                : 2;
  const uint32_t half = count / 2;
  std::nth_element(order_.begin() + first, order_.begin() + first + half,
                   order_.begin() + first + count,
                   [&](uint32_t x, uint32_t y) {
                     return centroids[x][axis] < centroids[y][axis];
                   });
  const int32_t left = BuildNode(first, half, centroids);
  const int32_t right = BuildNode(first + half, count - half, centroids);
  nodes_[index].left = left;
  nodes_[index].right = right;
  return index;
}

void TriangleMeshCollider::Query(
    const glm::vec3 &lo, const glm::vec3 &hi,
    const std::function<void(const glm::vec3 &, const glm::vec3 &,
                             const glm::vec3 &)> &fn) const {
  if (nodes_.empty()) return;
  int32_t stack[64];
  int top = 0;
  stack[top++] = 0;
  while (top > 0) {
    const Node &node = nodes_[stack[--top]];
    if (glm::any(glm::lessThan(node.hi, lo)) ||
        glm::any(glm::lessThan(hi, node.lo)))
      continue;
    if (node.left < 0) {
      for (uint32_t k = node.first; k < node.first + node.count; ++k) {
        const uint32_t t = order_[k];
        fn(triangles_[t * 3], triangles_[t * 3 + 1], triangles_[t * 3 + 2]);
      }
      continue;
    }
    if (top + 2 > 64) continue; // depth is ~log2(n/8); never happens
    stack[top++] = node.left;
    stack[top++] = node.right;
  }
}

void ShapeBounds(const PhysicsShape &shape, glm::vec3 &min, glm::vec3 &max) {
  if (!IsRound(shape)) {
    glm::vec3 extent(0.0f);
    for (int i = 0; i < 3; ++i)
      extent += glm::abs(shape.axes[i]) * shape.halfExtents[i];
    min = shape.center - extent;
    max = shape.center + extent;
    return;
  }
  glm::vec3 a, b;
  Segment(shape, a, b);
  min = glm::min(a, b) - glm::vec3(shape.radius);
  max = glm::max(a, b) + glm::vec3(shape.radius);
}

bool Collide(const PhysicsShape &a, const PhysicsShape &b, Contact &out,
             float margin) {
  const bool meshA = IsMesh(a), meshB = IsMesh(b);
  if (meshA && meshB) return false; // two meshes never move against each other
  if (meshA) return CollideMesh(a, b, out, margin);
  if (meshB) {
    if (!CollideMesh(b, a, out, margin)) return false;
    out.normal = -out.normal;
    return true;
  }
  if (IsRound(a) && IsRound(b)) return RoundRound(a, b, out, margin);
  if (!IsRound(a) && !IsRound(b)) return BoxBox(a, b, out, margin);
  if (!IsRound(a)) return BoxRound(a, b, out, margin);
  if (!BoxRound(b, a, out, margin)) return false;
  out.normal = -out.normal;
  return true;
}

void AppendShapeWireframe(const PhysicsShape &shape,
                          std::vector<glm::vec3> &lines) {
  const glm::vec3 x = shape.axes[0], y = shape.axes[1], z = shape.axes[2];
  if (IsMesh(shape)) {
    constexpr size_t kMaxWireTriangles = 6000;
    if (shape.mesh->TriangleCount() <= kMaxWireTriangles) {
      shape.mesh->Query(shape.mesh->Min(), shape.mesh->Max(),
                        [&](const glm::vec3 &a, const glm::vec3 &b,
                            const glm::vec3 &c) {
                          lines.insert(lines.end(), {a, b, b, c, c, a});
                        });
      return;
    }
  }
  if (!IsRound(shape)) {
    const glm::vec3 h = shape.halfExtents;
    glm::vec3 corner[8];
    for (int i = 0; i < 8; ++i)
      corner[i] = shape.center + x * ((i & 1) ? h.x : -h.x) +
                  y * ((i & 2) ? h.y : -h.y) + z * ((i & 4) ? h.z : -h.z);
    for (int i = 0; i < 8; ++i)
      for (int bit = 1; bit < 8; bit <<= 1)
        if (!(i & bit)) {
          lines.push_back(corner[i]);
          lines.push_back(corner[i | bit]);
        }
    return;
  }
  constexpr int kSegments = 24;
  // Arc of radius r around `c` in the plane (u, v), from angle a0 to a1.
  const auto arc = [&](const glm::vec3 &c, const glm::vec3 &u,
                       const glm::vec3 &v, float a0, float a1) {
    const int n = std::max(2, (int)std::ceil(kSegments * (a1 - a0) / (2 * kPi)));
    for (int i = 0; i < n; ++i) {
      const float t0 = a0 + (a1 - a0) * i / n, t1 = a0 + (a1 - a0) * (i + 1) / n;
      lines.push_back(c + (u * std::cos(t0) + v * std::sin(t0)) * shape.radius);
      lines.push_back(c + (u * std::cos(t1) + v * std::sin(t1)) * shape.radius);
    }
  };
  if (shape.shape == ColliderShape::Sphere) {
    arc(shape.center, x, y, 0, 2 * kPi);
    arc(shape.center, y, z, 0, 2 * kPi);
    arc(shape.center, z, x, 0, 2 * kPi);
    return;
  }
  glm::vec3 bottom, top;
  Segment(shape, bottom, top);
  arc(top, x, z, 0, 2 * kPi);
  arc(bottom, x, z, 0, 2 * kPi);
  arc(top, x, y, 0, kPi);
  arc(top, z, y, 0, kPi);
  arc(bottom, x, y, kPi, 2 * kPi);
  arc(bottom, z, y, kPi, 2 * kPi);
  for (const glm::vec3 &side : {x, -x, z, -z}) {
    lines.push_back(bottom + side * shape.radius);
    lines.push_back(top + side * shape.radius);
  }
}

void PhysicsWorld::Step(float dt) {
  triggers_.clear();
  collisions_.clear();
  if (!Finite(dt) || dt <= 0.0f) return;
  for (PhysicsBody &b : bodies) {
    b.displacement = glm::vec3(0.0f);
    b.grounded = false;
    if (b.type != BodyType::Dynamic) continue;
    b.velocity += b.gravity * dt;
    b.velocity /= 1.0f + std::max(0.0f, b.drag) * dt;
    if (!Finite(b.velocity)) b.velocity = glm::vec3(0.0f);
    Move(b, b.velocity * dt);
  }

  // Candidate pairs from bounds, padded for the solver's own pushes.
  const size_t n = bodies.size();
  std::vector<glm::vec3> lo(n), hi(n);
  for (size_t i = 0; i < n; ++i) {
    ShapeBounds(bodies[i].shape, lo[i], hi[i]);
    lo[i] -= glm::vec3(kSkin + 0.1f);
    hi[i] += glm::vec3(kSkin + 0.1f);
  }
  std::vector<std::pair<size_t, size_t>> solid, sensors;
  for (size_t i = 0; i < n; ++i) {
    const PhysicsBody &a = bodies[i];
    if (!a.hasCollider) continue;
    for (size_t j = i + 1; j < n; ++j) {
      const PhysicsBody &b = bodies[j];
      if (!b.hasCollider) continue;
      if (glm::any(glm::lessThan(hi[i], lo[j])) ||
          glm::any(glm::lessThan(hi[j], lo[i])))
        continue;
      if (ignorePair && ignorePair(a.owner, b.owner)) continue;
      if (a.trigger || b.trigger) {
        if (a.type != BodyType::Static || b.type != BodyType::Static)
          sensors.emplace_back(i, j);
      } else if (Moves(a) || Moves(b)) {
        solid.emplace_back(i, j);
      }
    }
  }

  for (int iteration = 0; iteration < kIterations; ++iteration) {
    for (const auto &[i, j] : solid) {
      PhysicsBody &a = bodies[i], &b = bodies[j];
      Contact c;
      if (!Collide(a.shape, b.shape, c, kSkin)) continue;
      if (std::find(collisions_.begin(), collisions_.end(),
                    std::pair<size_t, size_t>{a.owner, b.owner}) ==
          collisions_.end())
        collisions_.emplace_back(a.owner, b.owner);
      const glm::vec3 n = c.normal;
      // Something below holds the body up (normal points up into it).
      if (n.y > 0.5f && Moves(b)) b.grounded = true;
      if (-n.y > 0.5f && Moves(a)) a.grounded = true;
      if (c.depth <= 0.0f) continue;

      const float wa = Weight(a, b), wb = Weight(b, a);
      if (wa + wb <= 0.0f) continue;
      const float correction = std::max(0.0f, c.depth - kSlop) / (wa + wb);
      Move(a, -n * correction * wa);
      Move(b, n * correction * wb);

      const float ima = a.type == BodyType::Dynamic ? a.inverseMass : 0.0f;
      const float imb = b.type == BodyType::Dynamic ? b.inverseMass : 0.0f;
      if (ima + imb <= 0.0f) continue;
      const glm::vec3 relative = b.velocity - a.velocity;
      const float vn = glm::dot(relative, n);
      if (vn >= 0.0f) continue; // already separating
      // Slow contacts don't bounce, or resting bodies would jitter.
      const float e = -vn > 1.0f ? std::max(a.bounciness, b.bounciness) : 0.0f;
      const float jn = -(1.0f + e) * vn / (ima + imb);
      a.velocity -= n * jn * ima;
      b.velocity += n * jn * imb;

      // Coulomb friction against the sliding direction.
      const glm::vec3 rel = b.velocity - a.velocity;
      const glm::vec3 tangent = rel - n * glm::dot(rel, n);
      const float slide = glm::length(tangent);
      if (slide < 1e-6f) continue;
      const float mu = std::sqrt(a.friction * b.friction);
      const float jt = std::min(slide / (ima + imb), mu * jn);
      const glm::vec3 t = tangent / slide;
      a.velocity += t * jt * ima;
      b.velocity -= t * jt * imb;
    }
  }

  for (const auto &[i, j] : sensors) {
    const PhysicsBody &a = bodies[i], &b = bodies[j];
    Contact c;
    if (!Collide(a.shape, b.shape, c, 0.0f) || c.depth <= 0.0f) continue;
    if (a.trigger) triggers_.emplace_back(a.owner, b.owner);
    if (b.trigger) triggers_.emplace_back(b.owner, a.owner);
  }
}

void PhysicsWorld::RemapOwners(const std::vector<int> &remap) {
  RemapMeshPairs(triggers_, remap);
  RemapMeshPairs(collisions_, remap);
  // Bodies are rebuilt from the scene every step.
  bodies.clear();
}

} // namespace ilmeee
