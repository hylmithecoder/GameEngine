#include "../../../include/core_engine/CharacterFaceShape.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <stdexcept>
#include <tuple>

using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {

std::string Lower(std::string s) {
  for (char &c : s)
    c = (char)std::tolower((unsigned char)c);
  return s;
}

bool HasAny(const std::string &s, std::initializer_list<const char *> words) {
  return std::any_of(words.begin(), words.end(),
                     [&](const char *w) { return s.find(w) != std::string::npos; });
}

// Parts whose name scores highest (> 0).
template <typename F>
std::vector<size_t> BestParts(const PreviewMesh &mesh, F score) {
  std::vector<size_t> out;
  int best = 1;
  for (size_t p = 0; p < mesh.partNames.size() && p < mesh.parts.size(); ++p) {
    const int s = score(Lower(mesh.partNames[p]));
    if (s < best)
      continue;
    if (s > best)
      out.clear();
    best = s;
    out.push_back(p);
  }
  return out;
}

int FaceScore(const std::string &n) {
  if (HasAny(n, {"mouth", "brow", "lash", "line", "eye", "hair", "teeth", "tongue", "shadow"}))
    return 0;
  if (n == "face" || n == "顔")
    return 3;
  const bool face = HasAny(n, {"face", "head", "顔"});
  return face && HasAny(n, {"skin", "肌"}) ? 3 : face ? 2 : 0;
}

int EyeScore(const std::string &n) {
  if (HasAny(n, {"brow", "lash", "line", "white", "highlight", "extra", "shadow", "白目", "目影"}))
    return 0;
  return HasAny(n, {"iris", "pupil", "瞳"}) ? 2 : HasAny(n, {"eye", "目"}) ? 1 : 0;
}

// Borders of a surface: edges only one triangle has, grouped where they touch.
using Edge = std::pair<glm::vec3, glm::vec3>;
std::vector<std::vector<Edge>> OpenEdges(const std::vector<glm::vec3> &corners, const std::vector<uint32_t> &ids) {
  std::map<std::tuple<int, int, int>, uint32_t> spots;
  std::vector<uint32_t> spot(corners.size());
  for (size_t i = 0; i < corners.size(); ++i) {
    const glm::ivec3 k = glm::round(corners[i] * 1e5f);
    spot[i] = spots.try_emplace({k.x, k.y, k.z}, (uint32_t)spots.size()).first->second;
  }
  const std::vector<uint32_t> &id = ids.empty() ? spot : ids; // what counts as the same point
  std::map<std::pair<uint32_t, uint32_t>, std::pair<int, size_t>> uses; // -> count, first corner
  for (size_t t = 0; t + 2 < corners.size(); t += 3)
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t a = id[t + k], b = id[t + (k + 1) % 3];
      if (a != b)
        ++uses.try_emplace(std::minmax(a, b), 0, t + k).first->second.first;
    }
  std::vector<uint32_t> parent(spots.size());
  std::iota(parent.begin(), parent.end(), 0u);
  const auto root = [&](uint32_t x) {
    while (parent[x] != x)
      x = parent[x] = parent[parent[x]];
    return x;
  };
  const auto next = [](size_t c) { return c % 3 == 2 ? c - 2 : c + 1; };
  for (const auto &[edge, use] : uses)
    if (use.first == 1)
      parent[root(spot[use.second])] = root(spot[next(use.second)]);
  std::map<uint32_t, std::vector<Edge>> groups;
  for (const auto &[edge, use] : uses)
    if (use.first == 1)
      groups[root(spot[use.second])].push_back({corners[use.second], corners[next(use.second)]});
  std::vector<std::vector<Edge>> out;
  for (auto &[r, edges] : groups)
    out.push_back(std::move(edges));
  return out;
}

struct Box {
  glm::vec2 lo{INFINITY}, hi{-INFINITY};
};
Box Bounds(const std::vector<Edge> &edges) {
  Box b;
  for (const auto &[p, q] : edges) {
    b.lo = glm::min(b.lo, glm::min(glm::vec2(p), glm::vec2(q)));
    b.hi = glm::max(b.hi, glm::max(glm::vec2(p), glm::vec2(q)));
  }
  return b;
}
// Lowest and highest point of a border at x.
glm::vec2 Span(const std::vector<Edge> &edges, float x) {
  glm::vec2 out(INFINITY, -INFINITY);
  for (const auto &[a, b] : edges)
    if ((a.x <= x) != (b.x <= x)) {
      const float y = glm::mix(a.y, b.y, (x - a.x) / (b.x - a.x));
      out = {std::min(out.x, y), std::max(out.y, y)};
    }
  return out;
}

// `face`: corners seen from the front, x from the middle of the face.
void MeasureDetails(const std::vector<glm::vec3> &face, const std::vector<uint32_t> &ids, FaceShape &out) {
  const std::vector<std::vector<Edge>> open = OpenEdges(face, {});
  const float apart = out.eyeDistance;
  std::vector<float> top((size_t)FaceShape::kLid, 0.0f), bottom = top;
  float inner = 0.0f, outer = 0.0f;
  int found = 0;
  for (const float side : {1.0f, -1.0f}) {
    const std::vector<Edge> *hole = nullptr;
    float smallest = INFINITY;
    for (const auto &edges : open) {
      const Box b = Bounds(edges);
      const glm::vec2 size = b.hi - b.lo, eye(side * apart * 0.5f, out.eyeY);
      if (size.x < 0.25f * apart || size.x > 0.95f * apart || size.y < 0.1f * apart || size.y > 0.9f * apart ||
          glm::any(glm::lessThan(eye, b.lo)) || glm::any(glm::greaterThan(eye, b.hi)))
        continue;
      const glm::vec2 span = Span(edges, eye.x); // a lash is above the eye, the hole around it
      if (span.x < eye.y && span.y > eye.y && size.x * size.y < smallest) {
        smallest = size.x * size.y;
        hole = &edges;
      }
    }
    if (!hole)
      return;
    const Box b = Bounds(*hole);
    const float from = side > 0 ? b.lo.x : b.hi.x, to = side > 0 ? b.hi.x : b.lo.x;
    inner += std::abs(from) * 0.5f;
    outer += std::abs(to) * 0.5f;
    for (int i = 0; i < FaceShape::kLid; ++i) {
      const float u = glm::clamp((float)i / (float)(FaceShape::kLid - 1), 0.015f, 0.985f);
      const glm::vec2 span = Span(*hole, glm::mix(from, to, u));
      if (!std::isfinite(span.x))
        return;
      top[(size_t)i] += (span.y - out.eyeY) * 0.5f;
      bottom[(size_t)i] += (span.x - out.eyeY) * 0.5f;
    }
    ++found;
  }
  if (found == 2) {
    out.eyeInner = inner;
    out.eyeOuter = outer;
    out.lidTop = top;
    out.lidBottom = bottom;
  }

  // The mouth is a flat slit below the nose: open edges, or (lips that lie on
  // each other) edges that only the vertex numbers tell apart.
  for (int pass = 0; pass < (ids.empty() ? 1 : 2) && !out.HasMouth(); ++pass)
    for (const auto &edges : pass ? OpenEdges(face, ids) : open) {
      const Box b = Bounds(edges);
      const glm::vec2 size = b.hi - b.lo, middle = (b.lo + b.hi) * 0.5f;
      if (std::abs(middle.x) > 0.05f * apart || size.x < 0.12f * apart || size.x > 0.9f * apart ||
          size.y > 0.35f * size.x || middle.y < out.Y(0.12f) || middle.y > out.Y(std::min(out.noseLevel, 0.62f)) ||
          size.x < 2.0f * out.mouthHalf)
        continue;
      const glm::vec2 at = Span(edges, 0.0f), left = Span(edges, b.lo.x + 0.03f * size.x),
                      right = Span(edges, b.hi.x - 0.03f * size.x);
      if (!std::isfinite(at.x + left.x + right.x))
        continue;
      out.mouthHalf = size.x * 0.5f;
      out.mouthY = (at.x + at.y) * 0.5f - out.chinY;
      out.mouthCorner = (left.x + left.y + right.x + right.y) * 0.25f - out.chinY - out.mouthY;
    }
}

double Tenth(float metres) { return std::round((double)metres * 1e4) / 10.0; } // mm

} // namespace

float FaceShape::At(const std::vector<float> &values, float level) {
  const float at = glm::clamp((level - kLowest) / kStep, 0.0f, (float)(values.size() - 1));
  const size_t i = std::min((size_t)at, values.size() - 2);
  return glm::mix(values[i], values[i + 1], at - (float)i);
}

bool MeasureFace(const PreviewMesh &mesh, float frontYaw, FaceShape &out, std::string &why) {
  out = {};
  const std::vector<size_t> faceParts = BestParts(mesh, FaceScore), eyeParts = BestParts(mesh, EyeScore);
  if (faceParts.empty() || eyeParts.empty()) {
    why = faceParts.empty() ? "no material of the model is named like a face"
                            : "no material of the model is named like eyes";
    return false;
  }
  const float yaw = glm::radians(frontYaw);
  const glm::vec3 right(std::cos(yaw), 0.0f, -std::sin(yaw)), forward(std::sin(yaw), 0.0f, std::cos(yaw));
  const auto corners = [&](const std::vector<size_t> &parts) {
    std::vector<glm::vec3> points;
    for (size_t p : parts)
      for (size_t i = mesh.parts[p].first; i < (size_t)mesh.parts[p].first + mesh.parts[p].count; ++i) {
        const glm::vec3 &v = mesh.positions[i];
        points.push_back({glm::dot(v, right), v.y, glm::dot(v, forward)});
      }
    return points;
  };
  std::vector<glm::vec3> face = corners(faceParts);
  std::vector<uint32_t> ids;
  if (mesh.vertices.size() == mesh.positions.size())
    for (size_t p : faceParts)
      ids.insert(ids.end(), mesh.vertices.begin() + mesh.parts[p].first,
                 mesh.vertices.begin() + mesh.parts[p].first + mesh.parts[p].count);

  // Eyes: the middle of the box around each one.
  glm::vec2 lo[2] = {glm::vec2(INFINITY), glm::vec2(INFINITY)}, hi[2] = {-lo[0], -lo[1]};
  float middle = 0.0f;
  const std::vector<glm::vec3> eyes = corners(eyeParts);
  for (const glm::vec3 &p : eyes)
    middle += p.x / (float)eyes.size();
  for (const glm::vec3 &p : eyes) {
    const int side = p.x > middle;
    lo[side] = glm::min(lo[side], glm::vec2(p));
    hi[side] = glm::max(hi[side], glm::vec2(p));
  }
  const glm::vec2 eyeR = (lo[0] + hi[0]) * 0.5f, eyeL = (lo[1] + hi[1]) * 0.5f;
  out.eyeY = (eyeL.y + eyeR.y) * 0.5f;
  out.eyeDistance = eyeL.x - eyeR.x;
  middle = (eyeL.x + eyeR.x) * 0.5f;
  if (!(out.eyeDistance > 1e-4f)) {
    why = "the eyes of the model could not be told apart";
    return false;
  }
  for (glm::vec3 &p : face)
    p.x -= middle;

  // Calls f(a, b) with the pieces of the outline where the plane cuts the face.
  const auto slice = [&](int axis, float at, const auto &f) {
    for (size_t t = 0; t + 2 < face.size(); t += 3) {
      glm::vec3 hit[3];
      int n = 0;
      for (int k = 0; k < 3; ++k) {
        const glm::vec3 &a = face[t + k], &b = face[t + (k + 1) % 3];
        if ((a[axis] <= at) != (b[axis] <= at))
          hit[n++] = glm::mix(a, b, (at - a[axis]) / (b[axis] - a[axis]));
      }
      if (n == 2)
        f(hit[0], hit[1]);
    }
  };

  // The chin is where the middle line turns under: furthest down and forward.
  // The neck, which some head meshes include, lies well behind it.
  const float eyes2 = out.eyeDistance;
  float front = -INFINITY;
  slice(0, 0.0f, [&](const glm::vec3 &a, const glm::vec3 &b) {
    for (const glm::vec3 &p : {a, b})
      if (std::abs(p.y - out.eyeY) < 1.5f * eyes2)
        front = std::max(front, p.z);
  });
  float turn = -INFINITY;
  slice(0, 0.0f, [&](const glm::vec3 &a, const glm::vec3 &b) {
    for (const glm::vec3 &p : {a, b})
      if (p.y < out.eyeY - 0.3f * eyes2 && p.z > front - 0.6f * eyes2 && p.z - p.y > turn) {
        turn = p.z - p.y;
        out.chinY = p.y;
      }
  });
  if (!std::isfinite(front) || !std::isfinite(turn) || out.Height() < 0.5f * eyes2) {
    why = "the chin of the model could not be found";
    return false;
  }

  // Ears start about one face height behind the front; the neck, about half of
  // one, but only matters below the jaw.
  const auto cut = [&](float level) {
    return front - glm::mix(0.4f, 1.05f, glm::clamp(level / 0.2f, 0.0f, 1.0f)) * out.Height();
  };
  float tip = -INFINITY;
  for (int i = 0; i < FaceShape::kLevels; ++i) {
    const float level = FaceShape::Level(i);
    const float back = cut(level);
    float width = 0.0f, z = -INFINITY;
    slice(1, out.Y(level), [&](glm::vec3 a, glm::vec3 b) {
      if (a.z < b.z)
        std::swap(a, b);
      if (a.z <= back)
        return;
      if (b.z < back)
        b = glm::mix(a, b, (a.z - back) / (a.z - b.z));
      width = std::max({width, std::abs(a.x), std::abs(b.x)});
      if ((a.x <= 0.0f) != (b.x <= 0.0f))
        z = std::max(z, glm::mix(a.z, b.z, a.x / (a.x - b.x)));
    });
    out.halfWidth.push_back(width);
    out.profile.push_back(std::isfinite(z) ? z : back);
    if (level > 0.3f && level < 0.95f && z > tip) {
      tip = z;
      out.noseLevel = level;
    }
  }
  out.eyeZ = FaceShape::At(out.profile, 1.0f);
  for (float &z : out.profile)
    z -= out.eyeZ;
  MeasureDetails(face, ids, out);

  // The jaw line: cuts across the head, one behind the other. The ears stick
  // out further than the face, a neck is narrower than the jaw.
  const float size = out.Height(), most = FaceShape::At(out.halfWidth, 1.0f);
  for (int i = 0; i < FaceShape::kJaw; ++i) {
    std::vector<std::pair<glm::vec3, glm::vec3>> cutline;
    float width = 0.0f, low = INFINITY;
    slice(2, out.eyeZ - FaceShape::JawDepth(i) * size, [&](glm::vec3 a, glm::vec3 b) {
      a.x = std::abs(a.x), b.x = std::abs(b.x);
      cutline.push_back({a, b});
      for (const glm::vec3 &p : {a, b})
        if (p.y > out.Y(0.0f) && p.y < out.eyeY)
          width = std::max(width, p.x);
    });
    const float x = 0.6f * std::min(width, most);
    for (const auto &[a, b] : cutline)
      if ((a.x <= x) != (b.x <= x))
        if (const float y = glm::mix(a.y, b.y, (x - a.x) / (b.x - a.x)); y > out.Y(-0.1f))
          low = std::min(low, y);
    const float height = low - out.chinY;
    if (std::isfinite(height) && height < 0.8f * size)
      out.jaw.push_back(height);
    else if (!out.jaw.empty())
      out.jaw.push_back(out.jaw.back()); // the mesh ends before the ear
    else
      break;
  }
  if (!out.HasJaw())
    out.jaw.clear();
  std::vector<std::pair<glm::vec3, glm::vec3>> middleLine;
  slice(0, 1e-5f, [&](const glm::vec3 &a, const glm::vec3 &b) { middleLine.push_back({a, b}); });
  for (int i = 0; i < FaceShape::kUnder; ++i) {
    const float z = out.eyeZ - FaceShape::UnderDepth(i) * size;
    float low = INFINITY; // of the skin, not of a tongue or teeth above it
    for (const auto &[a, b] : middleLine)
      if ((a.z <= z) != (b.z <= z))
        low = std::min(low, glm::mix(a.y, b.y, (z - a.z) / (b.z - a.z)));
    if (!(std::abs(low - out.chinY) < 0.3f * size))
      break;
    out.under.push_back(low - out.chinY);
  }
  if (!out.HasUnder())
    out.under.clear();
  return true;
}

json FaceShapeToJson(const FaceShape &s) {
  if (!s.Valid())
    return nullptr;
  json out = {{"eyeY", s.eyeY},           {"chinY", s.chinY}, {"eyeZ", s.eyeZ}, {"eyeDistance", s.eyeDistance},
              {"noseLevel", s.noseLevel}, {"halfWidth", s.halfWidth}, {"profile", s.profile}};
  if (s.HasEyes())
    out["eyes"] = {{"inner", s.eyeInner}, {"outer", s.eyeOuter}, {"top", s.lidTop}, {"bottom", s.lidBottom}};
  if (s.HasJaw())
    out["jaw"] = s.jaw;
  if (s.HasUnder())
    out["under"] = s.under;
  if (s.HasMouth())
    out["mouth"] = {{"half", s.mouthHalf}, {"height", s.mouthY}, {"corner", s.mouthCorner}};
  return out;
}

FaceShape FaceShapeFromJson(const json &j) {
  FaceShape s;
  if (!j.is_object())
    return s;
  bool ok = true;
  const auto number = [&](const json &v) {
    const float f = v.is_number() ? v.get<float>() : NAN;
    ok &= std::isfinite(f) && std::abs(f) < 1e4f;
    return f;
  };
  const auto list = [&](const char *key, const json &from, int size) {
    std::vector<float> out;
    for (const json &v : from.value(key, json::array()))
      out.push_back(number(v));
    ok &= out.size() == (size_t)size;
    return out;
  };
  s.eyeY = number(j.value("eyeY", json()));
  s.chinY = number(j.value("chinY", json()));
  s.eyeZ = number(j.value("eyeZ", json()));
  s.eyeDistance = number(j.value("eyeDistance", json()));
  s.noseLevel = number(j.value("noseLevel", json()));
  s.halfWidth = list("halfWidth", j, FaceShape::kLevels);
  s.profile = list("profile", j, FaceShape::kLevels);
  if (j.contains("eyes") && j["eyes"].is_object()) { // not in references from before
    const json &e = j["eyes"];
    s.eyeInner = number(e.value("inner", json()));
    s.eyeOuter = number(e.value("outer", json()));
    s.lidTop = list("top", e, FaceShape::kLid);
    s.lidBottom = list("bottom", e, FaceShape::kLid);
  }
  if (j.contains("jaw"))
    s.jaw = list("jaw", j, FaceShape::kJaw);
  if (j.contains("under"))
    s.under = list("under", j, FaceShape::kUnder);
  if (j.contains("mouth") && j["mouth"].is_object()) {
    const json &m = j["mouth"];
    s.mouthHalf = number(m.value("half", json()));
    s.mouthY = number(m.value("height", json()));
    s.mouthCorner = number(m.value("corner", json()));
  }
  return ok && s.Height() > 1e-5f ? s : FaceShape{};
}

FaceShape TowardsShape(const FaceShape &shape, const FaceShape &goal, float strength) {
  FaceShape out = shape;
  const float scale = shape.Height() / goal.Height();
  const auto move = [&](float &v, float to) { v += strength * (to * scale - v); };
  for (size_t i = 0; i < out.halfWidth.size(); ++i) {
    move(out.halfWidth[i], goal.halfWidth[i]);
    move(out.profile[i], goal.profile[i]);
  }
  move(out.eyeDistance, goal.eyeDistance);
  if (goal.HasJaw() && shape.HasJaw())
    for (size_t i = 0; i < out.jaw.size(); ++i)
      move(out.jaw[i], goal.jaw[i]);
  if (goal.HasUnder() && shape.HasUnder())
    for (size_t i = 0; i < out.under.size(); ++i)
      move(out.under[i], goal.under[i]);
  if (goal.HasEyes() && shape.HasEyes()) {
    move(out.eyeInner, goal.eyeInner);
    move(out.eyeOuter, goal.eyeOuter);
    for (size_t i = 0; i < out.lidTop.size(); ++i) {
      move(out.lidTop[i], goal.lidTop[i]);
      move(out.lidBottom[i], goal.lidBottom[i]);
    }
  }
  if (goal.HasMouth() && shape.HasMouth()) {
    move(out.mouthHalf, goal.mouthHalf);
    move(out.mouthY, goal.mouthY);
    move(out.mouthCorner, goal.mouthCorner);
  }
  return out;
}

FaceShape FaceShapeFromSketch(const json &j) {
  // Monotone cubic through the points (Fritsch-Carlson): no overshoot.
  const auto curve = [&](const char *key, int count, float (*place)(int)) {
    std::vector<glm::vec2> p;
    for (const json &v : j.at(key))
      p.push_back({v.at(0).get<float>(), v.at(1).get<float>()});
    if (p.size() < 2)
      throw std::runtime_error(std::string(key) + " needs at least two points");
    std::vector<float> slope(p.size() - 1), tangent(p.size());
    for (size_t i = 0; i + 1 < p.size(); ++i) {
      if (!(p[i + 1].x > p[i].x))
        throw std::runtime_error(std::string(key) + " must go up in level");
      slope[i] = (p[i + 1].y - p[i].y) / (p[i + 1].x - p[i].x);
    }
    for (size_t i = 0; i < p.size(); ++i) {
      const float a = slope[i ? i - 1 : 0], b = slope[std::min(i, slope.size() - 1)];
      tangent[i] = a * b <= 0.0f ? 0.0f : 2.0f * a * b / (a + b);
    }
    std::vector<float> out;
    for (int k = 0; k < count; ++k) {
      const float x = glm::clamp(place(k), p.front().x, p.back().x);
      size_t i = 0;
      while (i + 2 < p.size() && x > p[i + 1].x)
        ++i;
      const float h = p[i + 1].x - p[i].x, t = (x - p[i].x) / h, t2 = t * t, t3 = t2 * t;
      out.push_back((2 * t3 - 3 * t2 + 1) * p[i].y + (t3 - 2 * t2 + t) * h * tangent[i] +
                    (3 * t2 - 2 * t3) * p[i + 1].y + (t3 - t2) * h * tangent[i + 1]);
    }
    return out;
  };
  FaceShape s;
  s.eyeY = 1.0f; // one face height tall
  s.halfWidth = curve("width", FaceShape::kLevels, FaceShape::Level);
  s.profile = curve("profile", FaceShape::kLevels, FaceShape::Level);
  s.jaw = curve("jaw", FaceShape::kJaw, FaceShape::JawDepth);
  s.under = curve("under", FaceShape::kUnder, FaceShape::UnderDepth);
  for (int i = 0; i < FaceShape::kLevels; ++i)
    if (FaceShape::Level(i) < -0.001f)
      s.halfWidth[(size_t)i] = 0.0f; // the neck is not part of it
  for (int i = 0; i < FaceShape::kLevels; ++i)
    if (FaceShape::Level(i) > 0.3f && FaceShape::Level(i) < 0.95f &&
        (s.noseLevel == 0.0f || s.profile[(size_t)i] > FaceShape::At(s.profile, s.noseLevel)))
      s.noseLevel = FaceShape::Level(i);
  const json &e = j.at("eyes"), &m = j.at("mouth");
  s.eyeDistance = 2.0f * e.at("middle").get<float>();
  s.eyeInner = e.at("inner").get<float>();
  s.eyeOuter = e.at("outer").get<float>();
  s.lidTop = e.at("top").get<std::vector<float>>();
  s.lidBottom = e.at("bottom").get<std::vector<float>>();
  s.mouthHalf = m.at("half").get<float>();
  s.mouthY = m.at("height").get<float>();
  s.mouthCorner = m.at("corner").get<float>();
  if (!s.HasEyes())
    throw std::runtime_error("eyes need 9 values for top and bottom");
  return s;
}

float JawError(const FaceShape &ref, const FaceShape &character) {
  if (!ref.HasJaw() || !character.HasJaw())
    return 0.0f;
  float sum = 0.0f;
  for (size_t i = 0; i < ref.jaw.size(); ++i)
    sum += std::abs(ref.jaw[i] * character.Height() / ref.Height() - character.jaw[i]);
  float count = (float)FaceShape::kJaw;
  if (ref.HasUnder() && character.HasUnder())
    for (size_t i = 0; i < ref.under.size(); ++i, count += 1.0f)
      sum += std::abs(ref.under[i] * character.Height() / ref.Height() - character.under[i]);
  return sum / count * 1000.0f;
}

float FaceDetailError(const FaceShape &ref, const FaceShape &character) {
  const float scale = character.Height() / ref.Height();
  float sum = 0.0f, count = 0.0f;
  const auto add = [&](float r, float c) {
    sum += std::abs(r * scale - c);
    count += 1.0f;
  };
  if (ref.HasEyes() && character.HasEyes()) {
    add(ref.eyeInner, character.eyeInner);
    add(ref.eyeOuter, character.eyeOuter);
    for (size_t i = 0; i < ref.lidTop.size(); ++i) {
      add(ref.lidTop[i], character.lidTop[i]);
      add(ref.lidBottom[i], character.lidBottom[i]);
    }
  }
  if (ref.HasMouth() && character.HasMouth()) {
    add(ref.mouthHalf, character.mouthHalf);
    add(ref.mouthY, character.mouthY);
    add(ref.mouthCorner, character.mouthCorner);
  }
  return count > 0.0f ? sum / count * 1000.0f : 0.0f;
}

glm::vec2 FaceShapeError(const FaceShape &ref, const FaceShape &character) {
  const float scale = character.Height() / ref.Height();
  glm::vec2 sum(0.0f);
  float count = 0.0f;
  for (int i = 0; i < FaceShape::kLevels; ++i) {
    if (FaceShape::Level(i) < 0.049f || FaceShape::Level(i) > 1.301f)
      continue;
    sum += glm::abs(glm::vec2(ref.halfWidth[i] * scale - character.halfWidth[i],
                              ref.profile[i] * scale - character.profile[i]));
    count += 1.0f;
  }
  return sum / count * 1000.0f;
}

json CompareFaceShapes(const FaceShape &ref, const FaceShape &character) {
  const float scale = character.Height() / ref.Height();
  const auto pair = [](float r, float c) {
    return json{{"reference", Tenth(r)}, {"character", Tenth(c)}, {"change", Tenth(r - c)}};
  };
  static const std::pair<const char *, float> kRows[] = {
      {"temples", 1.3f}, {"eyes", 1.0f},  {"cheeks", 0.8f}, {"nose", 0.6f},
      {"jaw", 0.45f},    {"mouth", 0.3f}, {"below mouth", 0.15f}, {"chin", 0.05f}};
  json rows = json::array();
  for (const auto &[name, level] : kRows) {
    json row = {{"at", name},
                {"y", std::round(character.Y(level) * 1e4) / 1e4},
                {"halfWidth", pair(FaceShape::At(ref.halfWidth, level) * scale,
                                   FaceShape::At(character.halfWidth, level))}};
    if (level != 1.0f) // the profile is measured from here
      row["profile"] = pair(FaceShape::At(ref.profile, level) * scale,
                            FaceShape::At(character.profile, level));
    rows.push_back(std::move(row));
  }
  const glm::vec2 error = FaceShapeError(ref, character);
  json out = {{"unit", "mm"},
          {"rows", std::move(rows)},
          {"eyeFromMiddle", pair(ref.eyeDistance * scale * 0.5f, character.eyeDistance * 0.5f)},
          {"noseTipAboveChin", pair(ref.noseLevel * ref.Height() * scale,
                                    character.noseLevel * character.Height())},
          {"meanDifference", {{"front", std::round(error.x * 10.0f) / 10.0},
                              {"profile", std::round(error.y * 10.0f) / 10.0}}}};
  if (ref.HasJaw() && character.HasJaw()) { // seen from the side, + = higher
    out["jawLine"] = {{"front", pair(ref.jaw[0] * scale, character.jaw[0])},
                      {"middle", pair(ref.jaw[3] * scale, character.jaw[3])},
                      {"belowEar", pair(ref.jaw[6] * scale, character.jaw[6])}};
    if (ref.HasUnder() && character.HasUnder())
      out["jawLine"]["underChin"] = pair(ref.under[2] * scale, character.under[2]);
    out["meanDifference"]["jawLine"] = std::round(JawError(ref, character) * 10.0f) / 10.0;
  }
  if (ref.HasEyes() && character.HasEyes()) {
    const auto lid = [&](const std::vector<float> &r, const std::vector<float> &c, size_t i) {
      return pair(r[i] * scale, c[i]);
    };
    const size_t end = (size_t)FaceShape::kLid - 1;
    out["eyes"] = {{"width", pair((ref.eyeOuter - ref.eyeInner) * scale, character.eyeOuter - character.eyeInner)},
                   {"innerCornerFromMiddle", pair(ref.eyeInner * scale, character.eyeInner)},
                   {"upperLidInner", lid(ref.lidTop, character.lidTop, end / 4)},
                   {"upperLidMiddle", lid(ref.lidTop, character.lidTop, end / 2)},
                   {"upperLidOuter", lid(ref.lidTop, character.lidTop, end * 3 / 4)},
                   {"lowerLidMiddle", lid(ref.lidBottom, character.lidBottom, end / 2)},
                   {"outerCorner", lid(ref.lidTop, character.lidTop, end)}};
  }
  if (ref.HasMouth() && character.HasMouth())
    out["mouth"] = {{"halfWidth", pair(ref.mouthHalf * scale, character.mouthHalf)},
                    {"aboveChin", pair(ref.mouthY * scale, character.mouthY)},
                    {"cornersRaised", pair(ref.mouthCorner * scale, character.mouthCorner)}};
  if (out.contains("eyes") || out.contains("mouth"))
    out["meanDifference"]["eyesAndMouth"] = std::round(FaceDetailError(ref, character) * 10.0f) / 10.0;
  return out;
}

} // namespace ilmeee::chargen
