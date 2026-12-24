#include "../../../include/core_engine/CharacterFaceShape.hpp"

#include <algorithm>
#include <cmath>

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
  const raster::View view = raster::MakeView(frontYaw, 0.0f);
  const auto corners = [&](const std::vector<size_t> &parts) {
    std::vector<glm::vec3> points;
    for (size_t p : parts)
      for (size_t i = mesh.parts[p].first; i < (size_t)mesh.parts[p].first + mesh.parts[p].count; ++i) {
        const glm::vec3 &v = mesh.positions[i];
        points.push_back({glm::dot(v, view.right), v.y, glm::dot(v, view.toCamera)});
      }
    return points;
  };
  std::vector<glm::vec3> face = corners(faceParts);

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
  const glm::vec2 right = (lo[0] + hi[0]) * 0.5f, left = (lo[1] + hi[1]) * 0.5f;
  out.eyeY = (left.y + right.y) * 0.5f;
  out.eyeDistance = left.x - right.x;
  middle = (left.x + right.x) * 0.5f;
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
  return true;
}

json FaceShapeToJson(const FaceShape &s) {
  if (!s.Valid())
    return nullptr;
  return {{"eyeY", s.eyeY},           {"chinY", s.chinY}, {"eyeZ", s.eyeZ}, {"eyeDistance", s.eyeDistance},
          {"noseLevel", s.noseLevel}, {"halfWidth", s.halfWidth}, {"profile", s.profile}};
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
  const auto list = [&](const char *key) {
    std::vector<float> out;
    for (const json &v : j.value(key, json::array()))
      out.push_back(number(v));
    ok &= out.size() == (size_t)FaceShape::kLevels;
    return out;
  };
  s.eyeY = number(j.value("eyeY", json()));
  s.chinY = number(j.value("chinY", json()));
  s.eyeZ = number(j.value("eyeZ", json()));
  s.eyeDistance = number(j.value("eyeDistance", json()));
  s.noseLevel = number(j.value("noseLevel", json()));
  s.halfWidth = list("halfWidth");
  s.profile = list("profile");
  return ok && s.Height() > 1e-5f ? s : FaceShape{};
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
  return {{"unit", "mm"},
          {"rows", std::move(rows)},
          {"eyeFromMiddle", pair(ref.eyeDistance * scale * 0.5f, character.eyeDistance * 0.5f)},
          {"noseTipAboveChin", pair(ref.noseLevel * ref.Height() * scale,
                                    character.noseLevel * character.Height())},
          {"meanDifference", {{"front", std::round(error.x * 10.0f) / 10.0},
                              {"profile", std::round(error.y * 10.0f) / 10.0}}}};
}

} // namespace ilmeee::chargen
