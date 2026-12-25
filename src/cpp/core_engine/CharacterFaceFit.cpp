#include "../../../include/core_engine/CharacterFaceFit.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {

float Smooth(float a, float b, float x) { return glm::smoothstep(a, b, x); }
float Gauss(float x, float c, float s) { return std::exp(-(x - c) * (x - c) / (s * s)); }

float At(const std::vector<float> &curve, float level) {
  const float at = glm::clamp((level - FaceShape::kLowest) / FaceFit::kStep, 0.0f, (float)(FaceFit::kKnots - 1));
  const int i = std::min((int)at, FaceFit::kKnots - 2);
  return glm::mix(curve[(size_t)i], curve[(size_t)i + 1], at - (float)i);
}

// Slider at 1 -> change in face heights (about 0.1 m).
struct Contour {
  const char *id;
  float (*width)(float level), (*profile)(float level);
};
constexpr auto kNone = [](float) { return 0.0f; };
const Contour kContours[] = {
    {"temple_width", [](float l) { return 0.10f * Smooth(0.75f, 1.25f, l); }, kNone},
    {"cheekbone_width", [](float l) { return 0.08f * Gauss(l, 0.75f, 0.30f); }, kNone},
    {"chin_sharpness", [](float l) { return -0.11f * Gauss(l, 0.07f, 0.11f); }, kNone},
    {"mouth_forward", kNone, [](float l) { return 0.07f * Gauss(l, 0.42f, 0.16f); }},
    {"chin_forward", kNone, [](float l) { return 0.08f * Gauss(l, 0.04f, 0.14f); }}};

// Sliders for lids and lips.
constexpr const char *kDetails[] = {"eye_width", "eye_open", "eye_lid_flat", "mouth_height", "mouth_smile"};
// Tunable default face proportion ratios (non-destructive; 0 = original base mesh).
constexpr const char *kProportions[] = {
    "midface_compression", "lower_third_height", "buccal_cheek_fullness",
    "chin_roundness",      "chin_tuck",          "nose_height",
    "nose_upturn",         "eye_aspect",         "brow_height"};
float Slider(const std::map<std::string, float> &morphs, const char *id) {
  const auto it = morphs.find(id);
  return it == morphs.end() ? 0.0f : it->second;
}

// A lid at u = 0 (inner corner) .. 1 (outer).
float Lid(const std::vector<float> &lid, float u) {
  const float at = glm::clamp(u, 0.0f, 1.0f) * (float)(FaceShape::kLid - 1);
  const int i = std::min((int)at, FaceShape::kLid - 2);
  return glm::mix(lid[(size_t)i], lid[(size_t)i + 1], at - (float)i);
}

} // namespace

json FaceFitToJson(const FaceFit &fit) {
  const auto tidy = [](float v) { return std::round((double)v * 1e5) / 1e5; };
  json out = {{"width", json::array()}, {"profile", json::array()}, {"eyes", tidy(fit.eyes)}};
  for (float v : fit.width)
    out["width"].push_back(tidy(v));
  for (float v : fit.profile)
    out["profile"].push_back(tidy(v));
  if (!fit.jaw.empty()) {
    out["jaw"] = json::array();
    for (float v : fit.jaw)
      out["jaw"].push_back(tidy(v));
  }
  if (fit.HasUnder())
    out["under"] = tidy(fit.under);
  if (!fit.lidTop.empty()) {
    json top = json::array(), bottom = json::array();
    for (float v : fit.lidTop)
      top.push_back(tidy(v));
    for (float v : fit.lidBottom)
      bottom.push_back(tidy(v));
    out["eyeShape"] = {{"inner", tidy(fit.inner)}, {"outer", tidy(fit.outer)}, {"top", top}, {"bottom", bottom}};
  }
  if (fit.mouthHalf != 0.0f || fit.mouthY != 0.0f || fit.mouthCorner != 0.0f)
    out["mouth"] = {{"half", tidy(fit.mouthHalf)}, {"height", tidy(fit.mouthY)}, {"corner", tidy(fit.mouthCorner)}};
  return out;
}

FaceFit FaceFitFromJson(const json &j) {
  FaceFit fit;
  if (j.is_null())
    return fit;
  const auto number = [](const json &v) {
    const float f = v.is_number() ? v.get<float>() : NAN;
    if (!(std::abs(f) <= FaceFit::kMost))
      throw std::runtime_error("faceFit has an invalid value");
    return f;
  };
  const auto list = [&](const json &from, const char *key, int size) {
    std::vector<float> out;
    if (!from.is_object() || !from.contains(key) || !from[key].is_array() || from[key].size() != (size_t)size)
      throw std::runtime_error(std::string("faceFit needs ") + key + " with " + std::to_string(size) + " values");
    for (const json &v : from[key])
      out.push_back(number(v));
    return out;
  };
  fit.width = list(j, "width", FaceFit::kKnots);
  fit.profile = list(j, "profile", FaceFit::kKnots);
  fit.eyes = number(j.value("eyes", json(0.0)));
  if (j.contains("jaw"))
    fit.jaw = list(j, "jaw", FaceShape::kJaw);
  if (j.contains("under"))
    fit.under = number(j["under"]);
  if (j.contains("eyeShape")) {
    const json &e = j["eyeShape"];
    fit.lidTop = list(e, "top", FaceShape::kLid);
    fit.lidBottom = list(e, "bottom", FaceShape::kLid);
    fit.inner = number(e.value("inner", json(0.0)));
    fit.outer = number(e.value("outer", json(0.0)));
  }
  if (j.contains("mouth")) {
    const json &m = j["mouth"];
    if (!m.is_object())
      throw std::runtime_error("faceFit mouth must be an object");
    fit.mouthHalf = number(m.value("half", json(0.0)));
    fit.mouthY = number(m.value("height", json(0.0)));
    fit.mouthCorner = number(m.value("corner", json(0.0)));
  }
  return fit;
}

bool HasContour(const std::map<std::string, float> &faceMorphs) {
  return Slider(faceMorphs, "jaw_rise") != 0.0f || std::any_of(std::begin(kContours), std::end(kContours), [&](const Contour &c) {
    const auto it = faceMorphs.find(c.id);
    return it != faceMorphs.end() && it->second != 0.0f;
  });
}

bool HasDetail(const FaceFit &fit, const std::map<std::string, float> &faceMorphs) {
  return !fit.lidTop.empty() || fit.mouthHalf != 0.0f || fit.mouthY != 0.0f || fit.mouthCorner != 0.0f ||
         std::any_of(std::begin(kDetails), std::end(kDetails),
                     [&](const char *id) { return Slider(faceMorphs, id) != 0.0f; });
}

bool HasProportion(const std::map<std::string, float> &faceMorphs) {
  return std::any_of(std::begin(kProportions), std::end(kProportions),
                     [&](const char *id) { return Slider(faceMorphs, id) != 0.0f; });
}

Curve::Curve(std::vector<glm::vec2> keys) : keys_(std::move(keys)) {
  std::vector<float> d;
  for (size_t i = 1; i < keys_.size(); ++i)
    d.push_back((keys_[i].y - keys_[i - 1].y) / (keys_[i].x - keys_[i - 1].x));
  for (size_t i = 0; i < keys_.size(); ++i)
    slope_.push_back(i == 0 ? d.front() : i == d.size() ? d.back()
                     : d[i - 1] * d[i] <= 0.0f ? 0.0f : 2.0f * d[i - 1] * d[i] / (d[i - 1] + d[i]));
}

float Curve::operator()(float x) const {
  x = glm::clamp(x, keys_.front().x, keys_.back().x);
  size_t i = 0;
  while (i + 2 < keys_.size() && x > keys_[i + 1].x)
    ++i;
  const float h = keys_[i + 1].x - keys_[i].x, t = (x - keys_[i].x) / h;
  return ((2 * t - 3) * t * t + 1) * keys_[i].y + ((t - 2) * t + 1) * t * h * slope_[i] +
         (3 - 2 * t) * t * t * keys_[i + 1].y + (t - 1) * t * t * h * slope_[i + 1];
}

HeadCurves HeadCurvesFromJson(const json &j) {
  const auto fail = [] { throw std::runtime_error("the template's head has an invalid value"); };
  const auto numbers = [&](const json &from, size_t count) {
    std::vector<float> v;
    if (!from.is_array() || (count && from.size() != count))
      fail();
    for (const json &x : from) {
      if (!x.is_number() || !std::isfinite(x.get<float>()))
        fail();
      v.push_back(x.get<float>());
    }
    return v;
  };
  const auto curve = [&](const char *id) {
    std::vector<glm::vec2> keys;
    if (!j.contains(id) || !j[id].is_array() || j[id].size() < 3)
      fail();
    for (const json &k : j[id]) {
      const std::vector<float> v = numbers(k, 2);
      if (!keys.empty() && v[0] <= keys.back().x)
        fail();
      keys.push_back({v[0], v[1]});
    }
    return Curve(std::move(keys));
  };
  HeadCurves c;
  const auto skull = numbers(j.at("skull"), 5), tip = numbers(j.at("tip"), 2), jaw = numbers(j.at("jaw"), 3),
             bend = numbers(j.at("bend"), 2), rows = numbers(j.at("rows"), 3);
  c.eye = j.at("eye").get<float>();
  c.skullY = skull[0], c.skullRise = skull[1], c.skullX = skull[2], c.skullFront = skull[3], c.skullBack = skull[4];
  c.tipLevel = tip[0], c.tipWidth = tip[1];
  c.chinZ = jaw[0], c.jawY = jaw[1], c.jawBow = jaw[2];
  c.bend[0] = bend[0], c.bend[1] = bend[1];
  c.ball = rows[0], c.jawRow = rows[1], c.neckRow = rows[2];
  c.outline = curve("outline"), c.behind = curve("behind"), c.front = curve("front"), c.back = curve("back");
  c.power = curve("power");
  if (!j.at("neck").is_array() || j["neck"].size() < 2)
    fail();
  for (const json &ring : j["neck"])
    c.neck.push_back(numbers(ring, 6));
  if (!(c.eye > 0.0f) || !(c.jawY > 0.0f) || !(c.skullY > c.jawY) || !(c.ball > 0.0f) || !(c.jawRow > c.ball) ||
      !(c.neckRow > c.jawRow) || !(c.tipLevel > 0.0f) || !(c.chinZ > 0.0f))
    fail();
  c.Prepare();
  return c;
}

namespace {
constexpr float kHalfPi = 1.57079632679f;
float Pow(float x, float e) { return std::copysign(std::pow(std::abs(x), e), x); }
} // namespace

float HeadCurves::Outline(float y) const {
  const float level = y / eye;
  if (level < tipLevel)
    return eye * tipWidth * std::pow(std::max(level, 0.0f) / tipLevel, 0.60f);
  return eye * outline(level);
}

float HeadCurves::JawZ(float y) const {
  return chinZ * (1.0f - std::pow(glm::clamp(Outline(y) / Outline(jawY), 0.0f, 1.0f), jawBow));
}

HeadCurves::Section HeadCurves::At(float y) const {
  Section s{Outline(y), front(y), back(y), power(y)};
  if (y < jawY) { // so wide that it reaches the jaw line where that is as deep as it should
    y = std::max(y, 1e-6f);
    s.half = Outline(y) / std::pow(std::max(1.0f - std::pow(JawZ(y) / front(y), s.power), 1e-6f), 1.0f / s.power);
  }
  return s;
}

void HeadCurves::Prepare() {
  constexpr int kSteps = 400;
  jaw = {{0.0f, 0.0f}};
  for (int i = 1; i <= kSteps; ++i) {
    const float f = (float)i / (float)kSteps, y = jawY * f * f;
    const Section s = At(y);
    const float angle = std::atan2(std::pow(Outline(y) / s.half, s.power * 0.5f), std::pow(JawZ(y) / s.front, s.power * 0.5f));
    jaw.push_back({std::max(angle, jaw.back().x), y});
  }
}

float HeadCurves::JawHeight(float angle) const {
  angle = std::min(std::abs(angle), 2.0f * kHalfPi);
  if (angle >= kHalfPi)
    return behind(glm::degrees(angle));
  const auto above = std::upper_bound(jaw.begin() + 1, jaw.end() - 1, angle, [](float a, const glm::vec2 &k) { return a < k.x; });
  const glm::vec2 a = *(above - 1), b = *above;
  return glm::mix(a.y, b.y, glm::clamp((angle - a.x) / std::max(b.x - a.x, 1e-9f), 0.0f, 1.0f));
}

glm::vec3 HeadCurves::Shell(float angle, float y) const {
  const Section q = At(y);
  const float s = std::sin(angle), c = std::cos(angle);
  float x = q.half * Pow(s, 2.0f / q.power);
  if (c < 0.0f) // behind the jaw
    x *= 1.0f - 0.22f * (1.0f - Smooth(0.045f, 0.085f, y)) * std::pow(std::sin(2.0f * std::abs(angle)), 2.0f);
  return {x, y, (c >= 0.0f ? q.front : q.back) * Pow(c, 2.0f / q.power)};
}

glm::vec3 HeadCurves::Neck(float angle, size_t ring) const {
  const float s = std::sin(angle), c = std::cos(angle);
  const std::vector<float> &n = neck[ring];
  return {n[3] * s, n[1] + ((c >= 0.0f ? n[0] : n[2]) - n[1]) * c * c, (c >= 0.0f ? n[4] : n[5]) * c};
}

glm::vec3 HeadCurves::Row(glm::vec2 at) const {
  const auto [angle, row] = std::pair(at.x, at.y);
  if (row <= ball) {
    const float phi = std::max(row, 0.01f) / ball * kHalfPi, r = std::sin(phi), s = std::sin(angle), c = std::cos(angle);
    return {skullX * r * s, skullY + skullRise * std::cos(phi), (c >= 0.0f ? skullFront : skullBack) * r * c};
  }
  if (row <= jawRow)
    return Shell(angle, glm::mix(skullY, JawHeight(angle), (row - ball) / (jawRow - ball)));
  if (row <= neckRow)
    return glm::mix(Shell(angle, JawHeight(angle)), Neck(angle, 0), (row - jawRow) / (neckRow - jawRow));
  const size_t ring = std::min((size_t)(row - neckRow), neck.size() - 2);
  return glm::mix(Neck(angle, ring), Neck(angle, ring + 1), row - neckRow - (float)ring);
}

glm::vec3 HeadCurves::Point(glm::vec2 at) const {
  if (at.y <= bend[0] || at.y >= bend[1])
    return Row(at);
  const float f = (at.y - bend[0]) / (bend[1] - bend[0]);
  return (1 - f) * (1 - f) * Row({at.x, bend[0]}) + 2 * f * (1 - f) * Row({at.x, neckRow}) + f * f * Row({at.x, bend[1]});
}

HeadField::HeadField(const HeadCurves &curves, const FaceShape &now, const FaceFit &fit,
                     const std::map<std::string, float> &faceMorphs)
    : now_(now), was_(curves), is_(curves), unit_(now.Height() / curves.eye) {
  const FaceField bent(now, fit, faceMorphs); // sums the fit and the sliders up
  eyes_ = fit.eyes;
  const auto smooth = [](const std::vector<float> &v) {
    std::vector<glm::vec2> keys;
    for (int i = 0; i < FaceFit::kKnots; ++i)
      keys.push_back({FaceFit::Level(i), v[(size_t)i]});
    return Curve(std::move(keys));
  };
  const Curve width = smooth(bent.Width()), broad = smooth(bent.Broad());
  fine_ = smooth(bent.Fine());

  // The outline bulges outwards everywhere: the hull over the wanted widths.
  std::vector<glm::vec2> hull = {{0.0f, 0.0f}};
  const float last = was_.outline.Keys().back().x;
  for (int i = 0;; ++i) {
    const float level = std::min(was_.tipLevel + 0.05f * (float)i, last);
    const glm::vec2 p(level, std::max(was_.outline(level) + width(level), 0.02f));
    while (hull.size() > 1) {
      const glm::vec2 a = hull[hull.size() - 2], b = hull.back();
      if ((b.y - a.y) * (p.x - a.x) > (p.y - a.y) * (b.x - a.x))
        break;
      hull.pop_back();
    }
    hull.push_back(p);
    if (level >= last)
      break;
  }
  const auto along = [&](float level) {
    size_t i = 1;
    while (i + 1 < hull.size() && hull[i].x < level)
      ++i;
    return glm::mix(hull[i - 1].y, hull[i].y, (level - hull[i - 1].x) / (hull[i].x - hull[i - 1].x));
  };
  std::vector<glm::vec2> keys;
  for (const glm::vec2 &k : was_.outline.Keys())
    keys.push_back({k.x, along(k.x)});
  is_.outline = Curve(keys);
  is_.tipWidth = keys.front().y;
  is_.skullX = was_.skullX * keys.back().y / was_.outline.Keys().back().y;

  keys.clear();
  for (const glm::vec2 &k : was_.front.Keys())
    keys.push_back({k.x, k.y + broad(k.x / was_.eye) * was_.eye * (1.0f - Smooth(1.2f, 1.6f, k.x / was_.eye))});
  is_.front = Curve(keys);
  is_.chinZ = keys.front().y;

  float rise = 0.08f * Slider(faceMorphs, "jaw_rise");
  for (float v : fit.jaw)
    rise += v / (float)fit.jaw.size();
  is_.jawY = glm::clamp(was_.jawY + rise * was_.eye, 0.028f, 0.062f);
  rise = is_.jawY - was_.jawY;
  keys.clear();
  for (const glm::vec2 &k : was_.behind.Keys())
    keys.push_back({k.x, k.y + rise * (1.0f - 0.8f * Smooth(100.0f, 165.0f, k.x))});
  is_.behind = Curve(keys);
  if (fit.HasUnder())
    is_.neck[0][0] = glm::clamp(fit.under * was_.eye, -0.004f, 0.015f);
  is_.Prepare();
}

glm::vec3 HeadField::Offset(const glm::vec3 &p, glm::vec2 at) const {
  glm::vec3 d = is_.Point(at) - was_.Point(at);
  const float ax = std::abs(p.x) / unit_, y = (p.y - now_.chinY) / unit_, z = (p.z - now_.eyeZ) / unit_;
  const float below = Smooth(was_.jawRow, was_.neckRow, at.y), front = Smooth(-0.09f, -0.03f, z);
  d.z += fine_(y / was_.eye) * was_.eye * Gauss(ax, 0.0f, 0.016f) * front * (1.0f - below);
  if (eyes_ != 0.0f) {
    const float outer = now_.eyeDistance * 0.5f / unit_ + 0.019f, rim = std::max(was_.Outline(was_.eye), outer + 0.02f);
    d.x += (p.x < 0.0f ? -1.0f : 1.0f) * eyes_ * was_.eye * Smooth(0.002f, 0.015f, ax) * (1.0f - Smooth(outer, rim, ax)) *
           (1.0f - Smooth(0.022f, 0.055f, std::abs(y - was_.eye))) * Smooth(-0.08f, -0.04f, z);
  }
  return d * unit_;
}

glm::vec3 HeadField::Around(const glm::vec3 &p) const {
  const float y = glm::clamp((p.y - now_.chinY) / unit_, 0.75f * was_.eye, was_.skullY);
  const float wider = is_.Outline(y) / was_.Outline(y) - 1.0f, z = (p.z - now_.eyeZ) / unit_;
  return {p.x * wider, 0.0f, (is_.front(y) - was_.front(y)) * unit_ * Smooth(-0.09f, -0.03f, z)};
}

FaceField::FaceField(const FaceShape &now, const FaceFit &fit, const std::map<std::string, float> &faceMorphs)
    : now_(now), eyes_(fit.eyes) {
  const std::vector<float> zero((size_t)FaceFit::kKnots, 0.0f);
  width_ = fit.Empty() ? zero : fit.width;
  const std::vector<float> &profile = fit.Empty() ? zero : fit.profile;
  // Nose and lips are narrow, the rest of the profile spans the whole front.
  broad_ = fine_ = zero;
  for (int i = 0; i < FaceFit::kKnots; ++i) {
    float sum = 0.0f, total = 0.0f;
    for (int k = 0; k < FaceFit::kKnots; ++k) {
      const float w = Gauss((float)k, (float)i, 3.0f);
      sum += w * profile[(size_t)k];
      total += w;
    }
    broad_[(size_t)i] = sum / total;
    fine_[(size_t)i] = profile[(size_t)i] - sum / total;
  }
  for (const Contour &c : kContours)
    if (const auto it = faceMorphs.find(c.id); it != faceMorphs.end())
      for (int i = 0; i < FaceFit::kKnots; ++i) {
        width_[(size_t)i] += it->second * c.width(FaceFit::Level(i));
        broad_[(size_t)i] += it->second * c.profile(FaceFit::Level(i));
      }
  const float rise = Slider(faceMorphs, "jaw_rise");
  if (now_.HasJaw() && (!fit.jaw.empty() || rise != 0.0f))
    for (int i = 0; i < FaceShape::kJaw; ++i)
      jaw_.push_back((fit.jaw.empty() ? 0.0f : fit.jaw[(size_t)i]) +
                     0.12f * rise * Smooth(0.3f, 1.0f, FaceShape::JawDepth(i)));
}

glm::vec3 FaceField::Offset(const glm::vec3 &p) const {
  const float size = now_.Height(), unit = size / 0.097f; // lengths below: metres on the plain template
  const float level = (p.y - now_.chinY) / size;
  // The neck stays; the skull above the forehead follows less and less.
  const float reach = Smooth(-0.25f, 0.0f, level) * (1.0f - Smooth(1.4f, 2.4f, level));
  if (reach <= 0.0f)
    return glm::vec3(0.0f);
  const float ax = std::abs(p.x), side = p.x < 0.0f ? -1.0f : 1.0f, z = (p.z - now_.eyeZ) / unit;
  const float across = ax / unit; // the neck: a column of about 38 mm radius under the skull
  const float column = std::sqrt(std::max(0.0f, 0.0405f * 0.0405f - (z + 0.090f) * (z + 0.090f))) * unit;
  const float throat = glm::mix(Smooth(0.042f, 0.058f, std::hypot(across, z + 0.090f)), 1.0f, Smooth(0.05f, 0.35f, level));

  // Outline: grows from the middle outwards. Eyes and nose keep their shape.
  const float half = std::max(FaceShape::At(now_.halfWidth, glm::clamp(level, 0.03f, 1.3f)), 0.012f * unit);
  const float t = std::min(ax / half, 1.0f);
  const float spread = glm::mix(t, Smooth(0.60f, 1.0f, t), Smooth(0.35f, 0.70f, level)) *
                       (1.0f - Smooth(0.0f, 0.040f * unit, ax - half));
  const float wider = std::max(At(width_, level) * size, -0.6f * half);
  float dx = wider * spread * Smooth(-0.19f, -0.10f, z);

  const float outer = now_.eyeDistance * 0.5f + 0.019f * unit;
  const float rim = std::max(FaceShape::At(now_.halfWidth, 1.0f), outer + 0.02f * unit);
  dx += eyes_ * size * Smooth(0.002f * unit, 0.015f * unit, ax) * (1.0f - Smooth(outer, rim, ax)) *
        (1.0f - Smooth(0.022f * unit, 0.055f * unit, std::abs(p.y - now_.eyeY))) * Smooth(-0.08f, -0.04f, z);

  const float dz = size * Smooth(-0.09f, -0.03f, z) *
                   (At(broad_, level) * (1.0f - Smooth(0.010f, 0.075f, across)) +
                    At(fine_, level) * Gauss(across, 0.0f, 0.016f));
  dx *= reach;
  if (dx > 0.0f) {
    dx *= throat;
  } else if (dx < 0.0f) { // a slimmer jaw lies down on the neck, never inside it
    const float soft = 0.003f * unit, past = ax + dx - column;
    const float kept = past >= soft ? past : past <= -soft ? 0.0f : (past + soft) * (past + soft) / (4.0f * soft);
    const float onNeck = ax <= column ? 0.0f : std::min(0.0f, column + kept - ax);
    dx = glm::mix(onNeck, dx, Smooth(0.20f, 0.45f, level));
  }
  float dy = 0.0f;
  if (!jaw_.empty()) {
    const float back = (now_.eyeZ - p.z) / size, neck = std::hypot(across, z + 0.090f);
    const auto along = [&](const std::vector<float> &v, float first) { // one value every 0.1
      const float at = glm::clamp((back - first) / 0.1f, 0.0f, (float)(v.size() - 1));
      const size_t i = std::min((size_t)at, v.size() - 2);
      return glm::mix(v[i], v[i + 1], at - (float)i);
    };
    const float line = along(now_.jaw, FaceShape::JawDepth(0)) / size;
    dy = size * reach * along(jaw_, FaceShape::JawDepth(0)) * Smooth(0.18f, 0.45f, back) *
         (1.0f - Smooth(1.1f, 1.7f, back)) * Smooth(0.039f, 0.050f, neck) * Smooth(0.005f, 0.030f, across) *
         (1.0f - Smooth(line, line + 0.42f, level)) * (1.0f - Smooth(0.0f, 0.020f * unit, ax - half));
  }
  return glm::vec3(side * dx, dy, dz * reach * throat);
}

namespace {
constexpr int kDepthX = 34, kDepthY = 56; // cells from the middle out, chin to forehead
constexpr float kDepthCell = 0.0025f;     // on the plain template
} // namespace

DetailField::DetailField(const FaceShape &now, const FaceFit &fit, const std::map<std::string, float> &faceMorphs,
                         const std::vector<glm::vec3> &skin)
    : now_(now) {
  const float size = now_.Height(), unit = size / 0.097f;
  if (now_.HasEyes()) {
    const float wide = Slider(faceMorphs, "eye_width"), open = Slider(faceMorphs, "eye_open"),
                flat = Slider(faceMorphs, "eye_lid_flat");
    inner_ = (fit.inner - 0.020f * wide) * size;
    outer_ = (fit.outer + 0.050f * wide) * size;
    float mean = 0.0f;
    for (int i = 1; i + 1 < FaceShape::kLid; ++i)
      mean += now_.lidTop[(size_t)i] / (float)(FaceShape::kLid - 2);
    for (int i = 0; i < FaceShape::kLid; ++i) {
      const float u = (float)i / (float)(FaceShape::kLid - 1), arch = std::sqrt(std::max(0.0f, std::sin(u * 3.14159265f)));
      top_.push_back((fit.lidTop.empty() ? 0.0f : fit.lidTop[(size_t)i] * size) + 0.045f * open * arch * size +
                     0.7f * flat * arch * (mean - now_.lidTop[(size_t)i]));
      bottom_.push_back((fit.lidBottom.empty() ? 0.0f : fit.lidBottom[(size_t)i] * size) - 0.030f * open * arch * size);
    }
    // Never past the bridge of the nose, never closed.
    inner_ = std::max(inner_, 0.008f * unit - now_.eyeInner);
    outer_ = std::max(outer_, now_.eyeInner + inner_ + 0.015f * unit - now_.eyeOuter);
    // The visible eye is an ellipse a little larger than the plain opening.
    const float middle = now_.eyeDistance * 0.5f;
    const auto reach = [&](bool after) {
      float most = 0.0f;
      for (int i = 0; i < FaceShape::kLid; ++i) {
        const size_t k = (size_t)i;
        if (after && top_[k] + now_.lidTop[k] < bottom_[k] + now_.lidBottom[k]) // keep at least closed
          top_[k] = bottom_[k] + now_.lidBottom[k] - now_.lidTop[k];
        const float x = glm::mix(now_.eyeInner + after * inner_, now_.eyeOuter + after * outer_,
                                 (float)i / (float)(FaceShape::kLid - 1)) - middle;
        for (const float y : {now_.lidTop[k] + after * top_[k], now_.lidBottom[k] + after * bottom_[k]})
          most = std::max(most, std::hypot(x / 0.0250f, y / 0.0225f) / unit);
      }
      return most;
    };
    const float before = reach(false);
    eyeScale_ = glm::clamp(reach(true) / std::max(before, 0.97f), 1.0f, 1.5f);
    const auto highest = [&](bool after) {
      float y = -INFINITY;
      for (size_t i = 0; i < top_.size(); ++i)
        y = std::max(y, now_.lidTop[i] + after * top_[i]);
      return y;
    };
    lidDrop_ = highest(false) - highest(true);
  }
  if (now_.HasMouth()) {
    half_ = std::max(fit.mouthHalf * size, -0.6f * now_.mouthHalf);
    height_ = (fit.mouthY + 0.060f * Slider(faceMorphs, "mouth_height")) * size;
    corner_ = (fit.mouthCorner + 0.035f * Slider(faceMorphs, "mouth_smile")) * size;
  }

  // How deep the skin lies, so that a corner moved outwards also goes back.
  cell_ = kDepthCell * unit;
  const auto at = [](int x, int y) { return (size_t)(y * kDepthX + x); };
  std::vector<float> seen((size_t)(kDepthX * kDepthY), -INFINITY);
  for (size_t t = 0; t + 2 < skin.size(); t += 3) {
    const glm::vec3 *v = &skin[t];
    const glm::vec2 a(v[0].x, v[0].y), b(v[1].x, v[1].y), c(v[2].x, v[2].y);
    const glm::vec2 lo = glm::min(a, glm::min(b, c)), hi = glm::max(a, glm::max(b, c));
    const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::abs(area) < 1e-12f)
      continue;
    const int x0 = std::max(0, (int)std::ceil(lo.x / cell_)), x1 = std::min(kDepthX - 1, (int)std::floor(hi.x / cell_));
    const int y0 = std::max(0, (int)std::ceil((lo.y - now_.chinY) / cell_)),
              y1 = std::min(kDepthY - 1, (int)std::floor((hi.y - now_.chinY) / cell_));
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x) {
        const glm::vec2 p((float)x * cell_, now_.chinY + (float)y * cell_);
        const float u = ((p.x - a.x) * (c.y - a.y) - (p.y - a.y) * (c.x - a.x)) / area,
                    w = ((b.x - a.x) * (p.y - a.y) - (b.y - a.y) * (p.x - a.x)) / area;
        if (u >= -1e-4f && w >= -1e-4f && u + w <= 1.0001f)
          seen[at(x, y)] = std::max(seen[at(x, y)], v[0].z + u * (v[1].z - v[0].z) + w * (v[2].z - v[0].z));
      }
  }
  // Across the opening of the eye, and beyond the outline: from the neighbours.
  const glm::vec2 lo(now_.eyeInner - 0.002f * unit, -0.024f * unit), hi(now_.eyeOuter + 0.002f * unit, 0.024f * unit);
  float mean = 0.0f, count = 0.0f;
  std::vector<bool> open(seen.size());
  for (int y = 0; y < kDepthY; ++y)
    for (int x = 0; x < kDepthX; ++x) {
      const float px = (float)x * cell_, py = now_.chinY + (float)y * cell_ - now_.eyeY;
      open[at(x, y)] = !std::isfinite(seen[at(x, y)]) ||
                       (now_.HasEyes() && px > lo.x && px < hi.x && py > lo.y && py < hi.y);
      if (!open[at(x, y)])
        mean += seen[at(x, y)], count += 1.0f;
    }
  for (size_t i = 0; i < seen.size(); ++i)
    if (open[i])
      seen[i] = count > 0.0f ? mean / count : 0.0f;
  for (int round = 0; round < 400; ++round)
    for (int y = 0; y < kDepthY; ++y)
      for (int x = 0; x < kDepthX; ++x)
        if (open[at(x, y)])
          seen[at(x, y)] = 0.25f * (seen[at(x ? x - 1 : 1, y)] + seen[at(std::min(x + 1, kDepthX - 1), y)] +
                                    seen[at(x, std::max(y - 1, 0))] + seen[at(x, std::min(y + 1, kDepthY - 1))]);
  depth_ = std::move(seen);
}

float DetailField::Depth(float x, float y) const {
  const float u = glm::clamp(std::abs(x) / cell_, 0.0f, (float)kDepthX - 1.001f),
              v = glm::clamp((y - now_.chinY) / cell_, 0.0f, (float)kDepthY - 1.001f);
  const int i = (int)u, j = (int)v;
  const auto at = [&](int a, int b) { return depth_[(size_t)(b * kDepthX + a)]; };
  return glm::mix(glm::mix(at(i, j), at(i + 1, j), u - (float)i), glm::mix(at(i, j + 1), at(i + 1, j + 1), u - (float)i),
                  v - (float)j);
}

// `move`: x outwards, y up; the point stays as far from the skin as it is.
glm::vec3 DetailField::Along(const glm::vec3 &p, glm::vec2 move) const {
  if (move == glm::vec2(0.0f))
    return glm::vec3(0.0f);
  const float x = std::abs(p.x), deep = Depth(x + move.x, p.y + move.y) - Depth(x, p.y);
  return {p.x < 0.0f ? -move.x : move.x, move.y, deep};
}

glm::vec3 DetailField::Offset(const glm::vec3 &p, float lips) const {
  const float unit = now_.Height() / 0.097f, x = std::abs(p.x);
  const float front = Smooth(-0.075f, -0.045f, (p.z - now_.eyeZ) / unit);
  if (front <= 0.0f)
    return glm::vec3(0.0f);
  glm::vec2 move(0.0f);
  if (now_.HasEyes()) {
    const float a = now_.eyeInner, b = now_.eyeOuter, y = p.y - now_.eyeY, u = (x - a) / (b - a);
    const float top = Lid(now_.lidTop, u), bottom = Lid(now_.lidBottom, u);
    const float above = Smooth(0.0f, 0.024f * unit, y - top), below = Smooth(0.0f, 0.024f * unit, bottom - y);
    const float near = (1.0f - above) * (1.0f - below);
    const float inside = Smooth(0.15f * a, a, x), outside = 1.0f - Smooth(0.0f, 0.024f * unit, x - b);
    move.x += glm::mix(inner_, outer_, glm::clamp(u, 0.0f, 1.0f)) * inside * outside * near;
    const float between = top - bottom > 1e-5f ? glm::clamp((y - bottom) / (top - bottom), 0.0f, 1.0f) : 0.5f;
    move.y += glm::mix(Lid(bottom_, u), Lid(top_, u), between) * inside * outside * near;
  }
  if (now_.HasMouth() && lips > 0.0f) {
    const glm::vec2 eyes = move;
    move = glm::vec2(0.0f);
    const float w = now_.mouthHalf, dy = p.y - now_.chinY - now_.mouthY, t = x / w, past = std::max(0.0f, x - w);
    const float tall = 1.0f - Smooth(0.006f * unit, 0.024f * unit, std::abs(dy));
    move.x += half_ * std::min(t, 1.0f) * (1.0f - Smooth(0.0f, 0.028f * unit, past)) * tall;
    move.y += height_ * (1.0f - Smooth(0.004f * unit, 0.026f * unit, std::abs(dy))) *
              (1.0f - Smooth(0.0f, 0.030f * unit, past));
    move.y += corner_ * std::min(t * t, 1.0f) * (1.0f - Smooth(0.0f, 0.016f * unit, past)) *
              (1.0f - Smooth(0.003f * unit, 0.018f * unit, std::abs(dy)));
    move = eyes + move * lips;
  }
  return Along(p, move * front);
}

glm::vec3 DetailField::EyeOffset(const glm::vec3 &p) const {
  const glm::vec2 from(now_.eyeDistance * 0.5f, now_.eyeY);
  return Along(p, (glm::vec2(std::abs(p.x), p.y) - from) * (eyeScale_ - 1.0f));
}

FaceProportionField::FaceProportionField(const FaceShape &now, const std::map<std::string, float> &faceMorphs,
                                         const HeadCurves *head)
    : now_(now),
      midface_(Slider(faceMorphs, "midface_compression")),
      lowerThird_(Slider(faceMorphs, "lower_third_height")),
      buccal_(Slider(faceMorphs, "buccal_cheek_fullness")),
      chinRound_(Slider(faceMorphs, "chin_roundness")),
      chinTuck_(Slider(faceMorphs, "chin_tuck")),
      noseHeight_(Slider(faceMorphs, "nose_height")),
      noseUpturn_(Slider(faceMorphs, "nose_upturn")),
      eyeAspect_(Slider(faceMorphs, "eye_aspect")),
      browHeight_(Slider(faceMorphs, "brow_height")) {
  if (head && head->Valid()) {
    hasHead_ = true;
    jawRow_ = head->jawRow;
    neckRow_ = head->neckRow;
  }
}

glm::vec3 FaceProportionField::Offset(const glm::vec3 &p, glm::vec2 at, bool isEyePatch) const {
  const float size = now_.Height();
  if (!(size > 1e-5f))
    return glm::vec3(0.0f);
  const float unit = size / 0.097f;
  const float level = (p.y - now_.chinY) / size;
  const float ax = std::abs(p.x);
  const float side = p.x < 0.0f ? -1.0f : 1.0f;
  const float zRel = (p.z - now_.eyeZ) / unit;

  // Strict neck seam protection: zero at and below neckRow so base neck & torso never move.
  float neckMask = 1.0f;
  if (!isEyePatch) {
    if (hasHead_ && at.y >= 0.0f)
      neckMask = 1.0f - Smooth(jawRow_ + 0.65f, neckRow_ - 0.06f, at.y);
    else
      neckMask = Smooth(-0.18f, 0.0f, level);
  }
  if (neckMask <= 0.0f)
    return glm::vec3(0.0f);

  // Protect outer cranium top & back so hair placement stays safe; full 1.0 across front face & eye corners.
  const float frontMask = isEyePatch ? 1.0f : Smooth(-0.072f, -0.022f, zRel);
  const float craniumMask = isEyePatch ? 1.0f : (1.0f - Smooth(1.48f, 1.72f, level));
  if (!isEyePatch && (zRel < -0.118f || level > 1.72f))
    return glm::vec3(0.0f);

  float dx = 0.0f, dy = 0.0f, dz = 0.0f;

  // 1. Midface compression: lowers eye band & compacts silhouette while keeping top cranium fixed.
  if (midface_ != 0.0f) {
    if (isEyePatch) {
      dy += -0.0125f * unit * midface_;
    } else {
      const float eyeBand = Smooth(0.42f, 0.80f, level) * (1.0f - Smooth(1.38f, 1.68f, level));
      dy += -0.0125f * unit * midface_ * eyeBand * frontMask * neckMask;
      // Gentle compact widening across front/mid face silhouette (zero at temples/cranium & neck).
      const float compactY = Smooth(0.14f, 0.42f, level) * (1.0f - Smooth(0.92f, 1.28f, level));
      const float compactZ = Smooth(-0.088f, -0.032f, zRel);
      dx += side * ax * (0.048f * midface_) * compactY * compactZ * neckMask;
    }
  }

  // 5a. Eye opening aspect (wider horizontal almond-round + slightly less tall vertical).
  // Applied identically to Face eye opening/rims/lashes and recessed Eyes patch for perfect sync.
  if (eyeAspect_ != 0.0f) {
    const float ex = ax - now_.eyeDistance * 0.5f;
    const float ey = p.y - now_.eyeY;
    const float r = std::hypot(ex / (0.0275f * unit), ey / (0.0255f * unit));
    const float region = isEyePatch
                             ? (1.0f - Smooth(1.05f, 1.80f, r))
                             : ((1.0f - Smooth(0.95f, 1.65f, r)) * Smooth(0.004f * unit, 0.014f * unit, ax) *
                                Smooth(-0.045f, -0.020f, zRel));
    if (region > 0.0f) {
      // Slightly wider toward outer corner, gently trimmed vertically.
      const float localDx = (0.14f * ex + 0.0014f * unit) * eyeAspect_ * region * neckMask;
      const float localDy = -0.12f * ey * eyeAspect_ * region * neckMask;
      // Follow cheek curvature backward slightly when outer corner widens so lashes never float.
      const float outerFollow = Smooth(0.0f, 0.024f * unit, ex);
      const float localDz = -0.24f * localDx * outerFollow;
      dx += side * localDx;
      dy += localDy;
      dz += localDz;
    }
  }

  if (isEyePatch)
    return glm::vec3(dx, dy, dz);

  // 1b. Lower third height (negative = shorter lower third; raises chin & raises mouth closer to nose).
  const float shorten = -lowerThird_;
  if (lowerThird_ != 0.0f) {
    // Gentle chin lift across the front & lower symphysis; tapers smoothly back so the throat stays clean.
    const float chinFront = Smooth(-0.072f, -0.012f, zRel);
    const float chinLift = (1.0f - Smooth(0.32f, 0.70f, level)) * chinFront * neckMask;
    dy += 0.0086f * unit * shorten * chinLift;

    // Gentle rear jaw angle elevation (strictly below ear/cranium & above neckRow) to stay proportional to shorter face.
    const float rearJaw = Smooth(-0.112f, -0.078f, zRel) * (1.0f - Smooth(-0.068f, -0.042f, zRel)) *
                          Smooth(0.032f, 0.052f, ax / unit) * (1.0f - Smooth(0.42f, 0.68f, level));
    dy += 0.0068f * unit * shorten * rearJaw * neckMask;

    // Extra mouth upward shift (lips + inner rim + mouth cavity move together, no clipping).
    const float mouthLv = now_.HasMouth() ? (now_.mouthY / size) : 0.33f;
    const float mouthZ = Smooth(-0.048f, -0.018f, zRel);
    const float mouthX = 1.0f - Smooth(0.020f, 0.048f, ax / unit);
    const float mouthY = Gauss(level, mouthLv, 0.16f);
    dy += 0.0095f * unit * shorten * mouthY * mouthX * mouthZ * neckMask;
  }

  // 2. Buccal cheek fullness: convex outward silhouette peaking at mouth/cheek height, tapering softly to small chin.
  if (buccal_ != 0.0f) {
    const float buccalY =
        Gauss(level, 0.39f, 0.21f) * Smooth(0.14f, 0.29f, level) * (1.0f - Smooth(0.72f, 1.00f, level));
    const float buccalSide = Smooth(0.016f, 0.038f, ax / unit);
    const float buccalOutZ = Smooth(-0.088f, -0.028f, zRel);
    dx += side * 0.0096f * unit * buccal_ * buccalY * buccalSide * buccalOutZ * neckMask;

    const float buccalPad = Gauss(ax / unit, 0.044f, 0.020f) * Smooth(0.020f, 0.036f, ax / unit) *
                            Smooth(-0.048f, -0.008f, zRel);
    dz += 0.0046f * unit * buccal_ * buccalY * buccalPad * neckMask;
  }

  // 4a. Chin tuck: pulls chin & lower symphysis slightly backward (-Z) in side profile.
  if (chinTuck_ != 0.0f) {
    const float tuckY = 1.0f - Smooth(0.06f, 0.28f, level);
    const float tuckX = 1.0f - Smooth(0.018f, 0.052f, ax / unit);
    const float tuckZ = Smooth(-0.050f, -0.008f, zRel);
    dz -= 0.0076f * unit * chinTuck_ * tuckY * tuckX * tuckZ * neckMask;
  }

  // 4b. Chin roundness: softens sharp V tip into a small rounded chin + smooths chin-to-neck underside without stepping.
  if (chinRound_ != 0.0f || lowerThird_ != 0.0f) {
    if (chinRound_ != 0.0f) {
      const float tipCenter = (1.0f - Smooth(0.0f, 0.09f, level)) *
                              (1.0f - Smooth(0.004f, 0.018f, ax / unit)) * Smooth(-0.035f, -0.005f, zRel);
      dy += 0.0008f * unit * chinRound_ * tipCenter * neckMask;

      const float tipFlank = Gauss(level, 0.07f, 0.06f) * Smooth(0.002f, 0.010f, ax / unit) *
                             (1.0f - Smooth(0.018f, 0.034f, ax / unit)) * Smooth(-0.055f, -0.008f, zRel);
      dx += side * 0.0018f * unit * chinRound_ * tipFlank * neckMask;
    }

    // Gentle, bump-free rounding strictly between jawRow and neckRow (0 at jawRow and 0 at neckRow).
    if (hasHead_ && at.y > jawRow_ && at.y < neckRow_) {
      const float u = glm::clamp((at.y - jawRow_) / std::max(neckRow_ - jawRow_, 1e-4f), 0.0f, 1.0f);
      const float underArc = std::sin(3.14159265f * u) * (1.0f - 0.30f * u) * Smooth(-0.088f, -0.022f, zRel);
      dy += (0.0044f * shorten + 0.0032f * chinRound_) * unit * underArc;
      dz -= 0.0020f * unit * chinRound_ * underArc;
    }
  }

  // 3a. Nose height: raises nose tip & base closer to lower eyelid line.
  const float noseLv = now_.noseLevel > 0.3f ? now_.noseLevel : 0.64f;
  if (noseHeight_ != 0.0f) {
    const float noseMask =
        Gauss(ax / unit, 0.0f, 0.015f) * Gauss(level, noseLv, 0.16f) * Smooth(-0.020f, 0.005f, zRel) * neckMask;
    dy += 0.0068f * unit * noseHeight_ * noseMask;
  }

  // 3b. Nose upturn: short gently concave bridge, minimal front ridge, petite softly upturned button tip.
  if (noseUpturn_ != 0.0f) {
    const float noseX = Gauss(ax / unit, 0.0f, 0.012f) * Smooth(-0.020f, 0.002f, zRel) * neckMask;
    // Gentle concave bridge scoop & reduced front bridge protrusion.
    dz -= 0.0026f * unit * noseUpturn_ * noseX * Gauss(level, 0.83f, 0.12f);
    // Petite soft upturned button tip (lifted smoothly, slightly pulled back so it never looks sharp/beaky).
    const float tipX = Gauss(ax / unit, 0.0f, 0.0095f) * Smooth(-0.015f, 0.004f, zRel) * neckMask;
    const float tipY = Gauss(level, noseLv + 0.03f, 0.095f);
    dy += 0.0024f * unit * noseUpturn_ * tipX * tipY;
    dz -= 0.0014f * unit * noseUpturn_ * tipX * tipY;
    // Slight tuck under the nose tip (columella) for subtle upturned button angle.
    dz -= 0.0015f * unit * noseUpturn_ * noseX * Gauss(level, noseLv - 0.08f, 0.085f);
  }

  // 5b. Brow height: shifts brow band vertically (negative = lower brows closer to upper lid).
  if (browHeight_ != 0.0f) {
    const float browY = Smooth(1.17f, 1.30f, level) * (1.0f - Smooth(1.48f, 1.66f, level));
    const float browX = 1.0f - Smooth(0.055f, 0.082f, ax / unit);
    const float browZ = Smooth(-0.045f, -0.010f, zRel);
    dy += 0.0135f * unit * browHeight_ * browY * browX * browZ * craniumMask;
  }

  return glm::vec3(dx, dy, dz);
}

void ImproveFit(FaceFit &fit, const FaceShape &target, const FaceShape &now, bool curves) {
  if (fit.Empty())
    fit.width = fit.profile = std::vector<float>((size_t)FaceFit::kKnots, 0.0f);
  const float size = now.Height();
  const auto limit = [](float v) { return glm::clamp(v, -FaceFit::kMost, FaceFit::kMost); };
  std::vector<float> width = fit.width, profile = fit.profile;
  const float pGain = curves ? 0.48f : 1.0f;
  for (int i = 0; i < FaceFit::kKnots; ++i) {
    // The tip of the chin has no width to speak of: it follows the row above.
    const float level = std::max(FaceFit::Level(i), 0.05f);
    width[(size_t)i] += (FaceShape::At(target.halfWidth, level) - FaceShape::At(now.halfWidth, level)) / size;
    profile[(size_t)i] = limit(profile[(size_t)i] + pGain * (FaceShape::At(target.profile, level) -
                                                             FaceShape::At(now.profile, level)) / size);
  }
  for (int i = 0; i < FaceFit::kKnots; ++i) { // no wavy outlines or profile ringing
    fit.width[(size_t)i] = limit(curves ? width[(size_t)i] // smoothed by HeadField
                                        : 0.5f * width[(size_t)i] + 0.25f * width[(size_t)std::max(i - 1, 0)] +
                                              0.25f * width[(size_t)std::min(i + 1, FaceFit::kKnots - 1)]);
    const float s = curves ? 0.12f : 0.0f;
    fit.profile[(size_t)i] = limit((1.0f - 2.0f * s) * profile[(size_t)i] + s * profile[(size_t)std::max(i - 1, 0)] +
                                   s * profile[(size_t)std::min(i + 1, FaceFit::kKnots - 1)]);
  }
  fit.eyes = glm::clamp(fit.eyes + (target.eyeDistance - now.eyeDistance) * 0.5f / size, -0.12f, 0.12f);
  const auto step = [&](float &v, float wanted, float is) {
    v = glm::clamp(v + (wanted - is) / size, -0.2f, 0.2f);
  };
  if (target.HasJaw() && now.HasJaw()) {
    if (fit.jaw.empty())
      fit.jaw = std::vector<float>((size_t)FaceShape::kJaw, 0.0f);
    if (curves) { // one line: only its height
      float more = 0.0f;
      for (size_t i = 0; i < fit.jaw.size(); ++i)
        more += (target.jaw[i] - now.jaw[i]) / (float)fit.jaw.size();
      for (float &v : fit.jaw)
        step(v, more, 0.0f);
    }
    for (size_t i = 0; !curves && i < fit.jaw.size(); ++i) {
      step(fit.jaw[i], target.jaw[i], now.jaw[i]);
      fit.jaw[i] = std::max(fit.jaw[i], -0.06f); // further down it hangs below the chin
    }
  }
  if (target.HasUnder() && now.HasUnder()) {
    if (!fit.HasUnder())
      fit.under = now.under.back() / size;
    step(fit.under, target.under.back(), now.under.back());
  }
  if (target.HasEyes() && now.HasEyes()) {
    if (fit.lidTop.empty())
      fit.lidTop = fit.lidBottom = std::vector<float>((size_t)FaceShape::kLid, 0.0f);
    step(fit.inner, target.eyeInner, now.eyeInner);
    step(fit.outer, target.eyeOuter, now.eyeOuter);
    for (size_t i = 0; i < fit.lidTop.size(); ++i) {
      step(fit.lidTop[i], target.lidTop[i], now.lidTop[i]);
      step(fit.lidBottom[i], target.lidBottom[i], now.lidBottom[i]);
    }
  }
  if (target.HasMouth() && now.HasMouth()) {
    step(fit.mouthHalf, target.mouthHalf, now.mouthHalf);
    step(fit.mouthY, target.mouthY, now.mouthY);
    step(fit.mouthCorner, target.mouthCorner, now.mouthCorner);
  }
}

} // namespace ilmeee::chargen
