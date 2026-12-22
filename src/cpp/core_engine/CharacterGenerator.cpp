#include "../../../include/core_engine/CharacterGenerator.hpp"
#include "../../../include/core_engine/GltfModel.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>

// Private copy, like SoftwareRaster.cpp: not every target links another one.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb/stb_image_write.h>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace ilmeee::chargen {
namespace {

constexpr const char *kRecipeSuffix = ".ilmeeechar.json";

// ------------------------------------------------------------------ files
bool ReadFile(const fs::path &path, std::string &out) {
  std::ifstream f(path, std::ios::binary);
  if (!f)
    return false;
  out.assign(std::istreambuf_iterator<char>(f), {});
  return !f.bad();
}

// Through a temporary file, so a full disk never leaves a truncated asset.
// Identical content is not rewritten.
bool WriteFile(const fs::path &path, const std::string &bytes, std::string &error) {
  std::error_code ec;
  if (fs::is_regular_file(path, ec) && fs::file_size(path, ec) == bytes.size()) {
    std::string old;
    if (ReadFile(path, old) && old == bytes)
      return true;
  }
  fs::path temp = path;
  temp += ".tmp";
  {
    std::ofstream f(temp, std::ios::binary | std::ios::trunc);
    f.write(bytes.data(), (std::streamsize)bytes.size());
    f.close();
    if (!f) {
      fs::remove(temp, ec);
      error = "cannot write " + path.string();
      return false;
    }
  }
  fs::rename(temp, path, ec);
  if (ec) {
    error = "cannot write " + path.string() + ": " + ec.message();
    std::error_code ignored;
    fs::remove(temp, ignored);
    return false;
  }
  return true;
}

// ------------------------------------------------------------------ json
[[noreturn]] void Fail(const std::string &message) { throw std::runtime_error(message); }

std::string Str(const json &v, const std::string &what) {
  if (!v.is_string())
    Fail(what + " must be a string");
  return v.get<std::string>();
}

float Num(const json &v, const std::string &what) {
  if (!v.is_number() || !std::isfinite(v.get<double>()) || std::abs(v.get<double>()) > 1000.0)
    Fail(what + " must be a finite number");
  return (float)v.get<double>();
}

// Without the noise of a float printed as double.
double Tidy(float v) { return std::round((double)v * 1e5) / 1e5; }

// "#RRGGBB", from "#rrggbb", "rrggbb" or "#rgb".
std::string NormalizeColor(std::string text, const std::string &what) {
  const std::string original = text;
  if (!text.empty() && text[0] == '#')
    text.erase(0, 1);
  if (text.size() == 3)
    text = {text[0], text[0], text[1], text[1], text[2], text[2]};
  bool ok = text.size() == 6;
  for (char &c : text) {
    ok = ok && std::isxdigit((unsigned char)c);
    c = (char)std::toupper((unsigned char)c);
  }
  if (!ok)
    Fail("color " + what + " must be '#RRGGBB', got '" + original + "'");
  return "#" + text;
}

bool Contains(const std::vector<std::string> &list, const std::string &value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

std::string Join(const std::vector<std::string> &list) {
  std::string out;
  for (const std::string &s : list)
    out += (out.empty() ? "" : ", ") + s;
  return out;
}

void CheckOneOf(const std::vector<std::string> &list, const std::string &value,
                const std::string &what) {
  if (!Contains(list, value))
    Fail("unknown " + what + " '" + value + "' (use " + Join(list) + ")");
}

const std::vector<std::string> kEyeStyles = {"starry", "classic", "soft"};
const std::vector<std::string> kPatterns = {"solid", "plaid", "stripe", "gradient"};

void PatchDetail(CharacterRecipe &r, const std::string &key, const json &v) {
  const auto unit = [&] { return std::clamp(Num(v, key), 0.0f, 1.0f); };
  if (key == "blushIntensity") r.blushIntensity = unit();
  else if (key == "eyeliner") r.eyeliner = unit();
  else if (key == "freckles") r.freckles = unit();
  else if (key == "lipTint") r.lipTint = unit();
  else if (key == "eyeStyle") CheckOneOf(kEyeStyles, r.eyeStyle = Str(v, key), key);
  else if (key == "topPattern") CheckOneOf(kPatterns, r.topPattern = Str(v, key), key);
  else if (key == "bottomPattern") CheckOneOf(kPatterns, r.bottomPattern = Str(v, key), key);
  else Fail("unknown recipe field '" + key + "'");
}

const MorphSpec *FindMorph(const std::vector<MorphSpec> &specs, const std::string &id) {
  for (const MorphSpec &s : specs)
    if (s.id == id)
      return &s;
  return nullptr;
}

void PatchMorphs(std::map<std::string, float> &out, const json &v, const std::string &what,
                 const std::vector<MorphSpec> *specs) {
  if (!v.is_object())
    Fail(what + " must be an object");
  for (const auto &[id, value] : v.items()) {
    float weight = Num(value, what + "." + id);
    if (specs) {
      const MorphSpec *spec = FindMorph(*specs, id);
      if (!spec)
        Fail("unknown morph '" + id + "' in " + what);
      weight = std::clamp(weight, spec->minVal, spec->maxVal);
    }
    out[id] = weight;
  }
}

// Throws on any invalid field.
void Patch(CharacterRecipe &r, const json &p, const CharacterCatalog *catalog) {
  if (!p.is_object())
    Fail("a character recipe must be a JSON object");
  const auto get = [&](const char *a, const char *b) -> const json * {
    auto it = p.find(a);
    if (it == p.end())
      it = p.find(b);
    return it == p.end() ? nullptr : &*it;
  };
  if (const json *v = get("templateId", "template"))
    r.templateId = Str(*v, "templateId");
  const CharacterTemplate *tpl = nullptr;
  if (catalog && !(tpl = catalog->FindTemplate(r.templateId)))
    Fail("unknown character template '" + r.templateId + "'");
  if (const json *v = get("presetId", "preset")) {
    const std::string id = Str(*v, "presetId");
    if (tpl) {
      const CharacterPreset *preset = tpl->FindPreset(id);
      if (!preset)
        Fail("unknown preset '" + id + "'");
      const std::string name = r.name;
      r = preset->recipe;
      r.name = name;
    }
    r.presetId = id;
  }
  for (const auto &[key, v] : p.items()) {
    if (key == "templateId" || key == "template" || key == "presetId" || key == "preset" ||
        key == "version")
      continue;
    if (key == "name") {
      r.name = Str(v, key);
      if (r.name.empty())
        Fail("name must not be empty");
    } else if (key == "bodyMorphs" || key == "body") {
      PatchMorphs(r.bodyMorphs, v, key, tpl ? &tpl->bodyMorphs : nullptr);
    } else if (key == "faceMorphs" || key == "face") {
      PatchMorphs(r.faceMorphs, v, key, tpl ? &tpl->faceMorphs : nullptr);
    } else if (key == "parts") {
      if (!v.is_object())
        Fail("parts must be an object");
      for (const auto &[slot, part] : v.items()) {
        CheckOneOf(PartSlots(), slot, "part slot");
        const std::string id = Str(part, "parts." + slot);
        if (tpl && !tpl->FindPart(slot, id))
          Fail("unknown part '" + id + "' for slot " + slot);
        r.parts[slot] = id;
      }
    } else if (key == "colors") {
      if (!v.is_object())
        Fail("colors must be an object");
      for (const auto &[id, color] : v.items()) {
        CheckOneOf(ColorIds(), id, "color");
        r.colors[id] = NormalizeColor(Str(color, "colors." + id), id);
      }
    } else if (key == "details") {
      if (!v.is_object())
        Fail("details must be an object");
      for (const auto &[id, detail] : v.items())
        PatchDetail(r, id, detail);
    } else {
      PatchDetail(r, key, v);
    }
  }
}

// ------------------------------------------------------------------ catalog
// Paths in a manifest stay inside the template folder.
std::string SafeRelPath(const std::string &text) {
  const fs::path p(text);
  if (p.is_absolute() || p.has_root_name() ||
      std::any_of(p.begin(), p.end(), [](const fs::path &c) { return c == ".."; }))
    Fail("path '" + text + "' leaves the template folder");
  return text;
}

std::vector<MorphSpec> ReadMorphs(const json &list) {
  std::vector<MorphSpec> out;
  for (const json &m : list) {
    MorphSpec s;
    s.id = m.at("id").get<std::string>();
    s.label = m.value("label", s.id);
    s.minVal = m.value("min", -1.0f);
    s.maxVal = m.value("max", 1.0f);
    s.defaultVal = m.value("default", 0.0f);
    if (!(s.minVal <= s.maxVal))
      Fail("morph " + s.id + " has an empty range");
    out.push_back(std::move(s));
  }
  return out;
}

CharacterTemplate ReadTemplate(const fs::path &dir) {
  std::string text;
  if (!ReadFile(dir / "manifest.json", text))
    Fail("cannot read manifest.json");
  const json m = json::parse(text);
  CharacterTemplate t;
  t.id = m.at("id").get<std::string>();
  t.name = m.value("name", t.id);
  t.rootDir = dir.string();
  t.baseMeshPath = (dir / SafeRelPath(m.at("baseMesh").get<std::string>())).string();
  t.defaultHeightMeters = m.value("defaultHeightMeters", t.defaultHeightMeters);
  t.bones = m.at("bones").get<std::vector<std::string>>();
  t.expressions = m.value("expressions", std::vector<std::string>{});
  t.eyeStyles = m.value("eyeStyles", kEyeStyles);
  t.patterns = m.value("patterns", kPatterns);
  t.faceMorphs = ReadMorphs(m.at("faceMorphs"));
  t.bodyMorphs = ReadMorphs(m.at("bodyMorphs"));
  for (const auto &[slot, options] : m.at("parts").items())
    for (const json &o : options) {
      PartOption part;
      part.id = o.at("id").get<std::string>();
      part.label = o.value("label", part.id);
      part.relPath = SafeRelPath(o.value("path", ""));
      t.partsBySlot[slot].push_back(std::move(part));
    }
  for (const json &p : m.at("presets")) {
    CharacterPreset preset;
    preset.id = p.at("id").get<std::string>();
    preset.label = p.value("label", preset.id);
    preset.description = p.value("description", "");
    preset.recipe.templateId = t.id;
    preset.recipe.presetId = preset.id;
    preset.recipe.name = preset.label;
    json look = json::object();
    for (const char *key : {"body", "face", "parts", "colors", "details"})
      if (p.contains(key))
        look[key] = p[key];
    Patch(preset.recipe, look, nullptr);
    t.presets.push_back(std::move(preset));
  }
  if (t.presets.empty())
    Fail("no presets");
  return t;
}

// ------------------------------------------------------------------ painting
using Color = glm::vec3; // sRGB, 0..1
constexpr float kPi = 3.14159265f;

float Smooth(float a, float b, float x) {
  const float t = std::clamp((x - a) / (b - a), 0.0f, 1.0f);
  return t * t * (3.0f - 2.0f * t);
}
float Fade(float a, float b, float x) { return 1.0f - Smooth(a, b, x); } // 1 below a, 0 above b
float Gauss(float x, float c, float s) { return std::exp(-(x - c) * (x - c) / (s * s)); }
void Blend(Color &c, const Color &over, float alpha) {
  c = glm::mix(c, over, std::clamp(alpha, 0.0f, 1.0f));
}
float Luma(const Color &c) { return glm::dot(c, Color(0.299f, 0.587f, 0.114f)); }

Color Hex(const std::string &text) {
  const unsigned v = (unsigned)std::stoul(text.substr(1), nullptr, 16);
  return Color((float)(v >> 16 & 255), (float)(v >> 8 & 255), (float)(v & 255)) / 255.0f;
}

float Hash(int x, int y) {
  uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return (float)((h ^ (h >> 16)) & 0xffffff) / (float)0xffffff;
}
// Smooth 1D noise, `period` cells over x = 0..1 and seamless there.
float Noise(float x, int period, int seed) {
  const float f = (x - std::floor(x)) * (float)period;
  const int i = (int)f;
  const float t = f - (float)i;
  return glm::mix(Hash(i % period, seed), Hash((i + 1) % period, seed), t * t * (3 - 2 * t));
}
float SegmentDistance(glm::vec2 p, glm::vec2 a, glm::vec2 b) {
  const glm::vec2 ab = b - a;
  return glm::length(p - a - ab * std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f));
}
// Normalized radius in an ellipse: 1 on its outline.
float Ellipse(float u, float v, float cu, float cv, float ru, float rv) {
  return std::hypot((u - cu) / ru, (v - cv) / rv);
}
float Disc(float r, float soft) { return Fade(1.0f - soft, 1.0f + soft, r); }

template <typename Shader> std::string PaintPng(int size, const Shader &shader) {
  std::vector<unsigned char> rgb((size_t)size * size * 3);
  unsigned char *out = rgb.data();
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      const Color c = glm::clamp(shader(((float)x + 0.5f) / (float)size,
                                        ((float)y + 0.5f) / (float)size),
                                 Color(0.0f), Color(1.0f));
      for (int k = 0; k < 3; ++k)
        *out++ = (unsigned char)(c[k] * 255.0f + 0.5f);
    }
  std::string png;
  stbi_write_png_to_func(
      [](void *ctx, void *data, int n) { ((std::string *)ctx)->append((const char *)data, (size_t)n); },
      &png, size, size, 3, rgb.data(), size * 3);
  return png;
}

struct Palette {
  std::map<std::string, Color> c;
  const Color &operator[](const char *id) const { return c.at(id); }
};

Color SkinShade(const Color &skin) { return skin * Color(0.88f, 0.73f, 0.72f); }

// The UV landmarks below come from scripts/build_anime_template.py.
std::string PaintFace(const CharacterRecipe &r, const Palette &pal) {
  const Color skin = pal["skin"], blush = pal["blush"], shade = SkinShade(skin);
  const Color warmDark = glm::mix(skin * Color(0.50f, 0.27f, 0.25f), pal["hairRoot"], 0.15f);
  const Color lash = glm::mix(Color(0.085f, 0.055f, 0.065f), pal["hairRoot"] * 0.45f, 0.35f);
  const Color brow = glm::mix(pal["hairRoot"] * 0.62f, warmDark, 0.18f);
  const Color lipLine = glm::mix(skin * Color(0.58f, 0.28f, 0.28f), blush * 0.55f, 0.35f);
  const Color lip = glm::mix(blush, Color(0.88f, 0.36f, 0.40f), 0.45f);
  const auto morph = [&](const char *id) { return r.faceMorphs.at(id); };
  const float browAngle = morph("brow_angle"), browThickness = morph("brow_thickness");
  const float liner = r.eyeliner, px = 1.0f / 1024.0f;

  return PaintPng(1024, [&](float u, float v) {
    // Swatches in the top strip.
    if (v < 0.115f) {
      if (u < 0.115f)
        return lash;
      if (u < 0.32f) { // mouth cavity: 0.12..0.30 x 0.01..0.10
        const float x = (u - 0.12f) / 0.18f, y = (v - 0.01f) / 0.09f;
        Color c = glm::mix(Color(0.25f, 0.06f, 0.10f), Color(0.47f, 0.13f, 0.18f),
                           Smooth(0.0f, 0.9f, y));
        const float tongue = Ellipse(x, y, 0.5f, 1.02f, 0.36f, 0.50f);
        Blend(c, glm::mix(Color(0.95f, 0.52f, 0.51f), Color(0.80f, 0.33f, 0.37f),
                          Smooth(0.3f, 1.0f, tongue)), Disc(tongue, 0.14f));
        Blend(c, Color(0.66f, 0.22f, 0.28f), 0.5f * Gauss(x, 0.5f, 0.035f) * Disc(tongue, 0.2f));
        return c;
      }
      if (u < 0.475f) { // ear: 0.34..0.46 x 0.01..0.10, concha in the centre
        const float q = Ellipse(u, v, 0.40f, 0.055f, 0.06f, 0.045f);
        Color c = skin;
        Blend(c, glm::mix(shade, blush, 0.45f), 0.75f * Fade(0.15f, 0.72f, q));
        Blend(c, warmDark, 0.22f * Fade(0.0f, 0.34f, q));
        return c;
      }
    }

    // Everything else is symmetric: x runs from the nose to the temple.
    const float x = 0.5f + std::abs(u - 0.5f);
    Color c = skin;
    // Soft cel shading: hair shadow, temples, jaw, under the chin.
    Blend(c, shade, 0.34f * Fade(0.205f, 0.285f, v + 0.10f * (x - 0.5f)));
    Blend(c, shade, 0.42f * Smooth(0.79f, 0.90f, x + 0.05f * Smooth(0.45f, 0.75f, v)));
    const float jaw = v + 0.42f * std::max(0.0f, x - 0.58f);
    Blend(c, shade, 0.30f * Smooth(0.865f, 0.915f, jaw));
    if (v > 0.90f) // the neck continues in the skin texture with the same tone
      Blend(c, shade, 0.62f * Smooth(0.900f, 0.925f, v) * glm::mix(1.0f, 0.55f, Smooth(0.93f, 0.985f, v)));
    // Light on the forehead and the chin.
    Blend(c, Color(1.0f, 0.985f, 0.965f), 0.20f * Gauss(x, 0.5f, 0.11f) * Gauss(v, 0.30f, 0.055f));
    Blend(c, Color(1.0f, 0.985f, 0.965f), 0.16f * Gauss(x, 0.5f, 0.05f) * Gauss(v, 0.855f, 0.022f));

    // Cheeks.
    const float cheek = Ellipse(x, v, 0.7334f, 0.6470f, 0.088f, 0.046f);
    Blend(c, blush, r.blushIntensity * 0.95f * std::exp(-cheek * cheek * 1.35f));
    for (int k = -1; k <= 1; ++k) {
      const float cu = 0.7334f + 0.021f * (float)k, cv = 0.6470f - 0.002f * (float)k;
      const float d = SegmentDistance({x, v}, {cu - 0.0055f, cv + 0.0125f}, {cu + 0.0055f, cv - 0.0125f});
      Blend(c, glm::mix(blush, blush * Color(0.86f, 0.42f, 0.46f), 0.6f),
            r.blushIntensity * 1.1f * Fade(0.0010f, 0.0010f + 2 * px, d));
      const float shine = SegmentDistance({x, v}, {cu + 0.0015f, cv + 0.0115f}, {cu + 0.0105f, cv - 0.0095f});
      Blend(c, Color(1.0f, 0.97f, 0.95f), r.blushIntensity * 0.55f * Fade(0.0004f, 0.0004f + 2 * px, shine));
    }
    if (r.freckles > 0.0f) { // one candidate per cell, over the nose and upper cheeks
      const float cell = 0.0145f;
      const int cx = (int)(u / cell), cy = (int)(v / cell);
      const float area = Fade(0.12f, 0.27f, x - 0.5f) * Gauss(v, 0.622f, 0.040f);
      for (int j = cy - 1; j <= cy + 1; ++j)
        for (int i = cx - 1; i <= cx + 1; ++i) {
          if (Hash(i, j) > 0.62f)
            continue;
          const glm::vec2 p((i + 0.2f + 0.6f * Hash(i, j + 911)) * cell,
                            (j + 0.2f + 0.6f * Hash(i, j + 577)) * cell);
          const float radius = 0.0012f + 0.0014f * Hash(i, j + 313);
          Blend(c, skin * Color(0.72f, 0.48f, 0.38f),
                r.freckles * 0.75f * area * Fade(radius, radius + 1.5f * px, glm::length(glm::vec2(u, v) - p)));
        }
    }

    // Eye: superellipse outline of the opening; q = 1 on the lid edge.
    const float ex = x - 0.67095f, ey = v - 0.4879f;
    const float ry = ey < 0 ? 0.0817f : 0.0795f;
    const float q = std::pow(std::pow(std::abs(ex) / 0.10225f, 2.0f / 0.86f) +
                             std::pow(std::abs(ey) / ry, 2.0f / 0.84f), 0.425f);
    Blend(c, shade, 0.38f * Fade(1.0f, 1.42f, q) * Fade(-0.04f, 0.05f, ey)); // socket
    const float outer = Smooth(-0.09f, 0.09f, ex);
    if (ey < 0.02f) {
      const float width = (0.020f + 0.075f * liner) * glm::mix(0.55f, 1.25f, outer);
      const float upper = Fade(-0.030f, 0.020f, ey);
      Blend(c, warmDark, (0.30f + 0.35f * liner) * upper * Fade(1.0f, 1.0f + 2.4f * width, q));
      Blend(c, lash, (0.55f + 0.45f * liner) * upper * Fade(1.0f + 0.55f * width, 1.0f + width, q));
    }
    if (ey > 0.0f) { // lower lid, stronger towards the outer corner
      const float a = Smooth(0.020f, 0.060f, ey) * glm::mix(0.35f, 0.85f, outer);
      Blend(c, glm::mix(warmDark, blush, 0.35f), a * (0.45f + 0.3f * liner) * Fade(1.012f, 1.050f, q));
    }
    const float ct = (x - 0.6720f) / 0.082f; // crease arc
    if (std::abs(ct) < 1.0f) {
      const float d = std::abs(v - (0.3800f + 0.030f * ct * ct));
      Blend(c, warmDark, 0.50f * (1 - ct * ct * ct * ct) * Fade(0.0010f, 0.0036f, d));
    }

    // Eyebrow: parabola through its three landmarks, blunt inside, tapered outside.
    const float bt = (x - 0.5785f) / (0.7781f - 0.5785f);
    if (bt > -0.05f && bt < 1.05f) {
      const float a = 0.5785f, m = 0.6600f, b = 0.7781f;
      const float curve = 0.3288f * (x - m) * (x - b) / ((a - m) * (a - b)) +
                          0.3116f * (x - a) * (x - b) / ((m - a) * (m - b)) +
                          0.3331f * (x - a) * (x - m) / ((b - a) * (b - m));
      const float centre = curve - 0.016f * browAngle * (bt - 0.45f) * 2.0f;
      const float width = 0.0082f * (1.0f + 0.55f * browThickness) *
                          std::sqrt(Smooth(-0.03f, 0.16f, bt)) * (1.0f - 0.88f * Smooth(0.35f, 1.0f, bt));
      const float ends = Smooth(-0.02f, 0.01f, bt) * Fade(0.985f, 1.01f, bt);
      Blend(c, brow, 0.94f * ends * Fade(width - px, width + 1.5f * px, std::abs(v - centre)));
    }

    // Nose: a wedge of shadow on one side only, and a glint.
    const float nose = Ellipse(u + 0.35f * (v - 0.6384f), v, 0.5055f, 0.6410f, 0.0095f, 0.0062f);
    Blend(c, glm::mix(shade, warmDark, 0.45f), 0.70f * Fade(0.45f, 1.15f, nose));
    Blend(c, shade, 0.22f * Gauss(u, 0.516f, 0.010f) * Gauss(v, 0.612f, 0.028f));
    Blend(c, Color(1.0f, 0.99f, 0.97f), 0.62f * Fade(0.35f, 1.0f, Ellipse(u, v, 0.4965f, 0.6200f, 0.0052f, 0.0058f)));

    // Lips: tint, line with a slight upward curve, gloss.
    const float mt = (x - 0.5f) / 0.0662f;
    if (mt < 1.25f) {
      const float line = 0.7652f - 0.0069f * std::min(1.6f, mt * mt);
      const float half = std::sqrt(std::max(0.0f, 1.0f - mt * mt));
      const float up = (line - v) / (0.0150f * half + 1e-4f), low = (v - line) / (0.0235f * half + 1e-4f);
      if (v < line)
        Blend(c, glm::mix(lip, warmDark, 0.18f), r.lipTint * 0.70f * Fade(0.35f, 1.0f, up));
      else
        Blend(c, lip, r.lipTint * 0.80f * Fade(0.30f, 1.0f, low));
      const float width = 0.0023f * (1.0f - 0.72f * std::min(1.0f, mt * mt)) + 0.0002f;
      Blend(c, lipLine, 0.90f * Fade(0.985f, 1.03f, mt) * Fade(width, width + 1.8f * px, std::abs(v - line)));
      Blend(c, shade, 0.42f * Fade(0.4f, 1.0f, Ellipse(x, v, 0.5f, 0.7960f, 0.030f, 0.0055f)));
      Blend(c, Color(1.0f, 0.985f, 0.975f), (0.18f + 0.55f * r.lipTint) *
            Fade(0.35f, 1.0f, Ellipse(u, v, 0.493f, 0.7775f, 0.0150f, 0.0034f)));
    }
    return c;
  });
}

std::string PaintEyes(const CharacterRecipe &r, const Palette &pal) {
  const Color primary = pal["eyePrimary"], secondary = pal["eyeSecondary"];
  const Color limbal = glm::mix(primary * 0.30f, Color(0.06f, 0.04f, 0.09f), 0.35f);
  const Color white(1.0f);
  const float cx = 0.50f, cy = 0.52f, rx = 0.29f, ry = 0.33f;
  const auto star = [](float u, float v, float cu, float cv, float size) {
    const float d = std::sqrt(std::abs(u - cu) / size) + std::sqrt(std::abs(v - cv) / size);
    return Fade(0.88f, 1.06f, d);
  };
  return PaintPng(512, [&](float u, float v) {
    Color c(0.985f, 0.985f, 0.995f);
    Blend(c, Color(0.80f, 0.82f, 0.90f), 0.55f * Smooth(0.30f, 0.52f, std::abs(u - 0.5f)));
    const float q = Ellipse(u, v, cx, cy, rx, ry);
    if (q < 1.05f) {
      const float t = (v - (cy - ry)) / (2.0f * ry), angle = std::atan2(v - cy, u - cx);
      Color iris = primary * 0.36f;
      Blend(iris, primary, Smooth(0.05f, 0.50f, t));
      Blend(iris, secondary, 0.85f * Smooth(0.48f, 0.98f, t));
      // Fibers run from the pupil to the rim.
      const float a = angle / (2 * kPi) + 0.5f;
      const float fiber = 0.6f * Noise(a, 72, 5) + 0.4f * Noise(a, 160, 9);
      iris *= 1.0f + 0.30f * (fiber - 0.5f) * Smooth(0.25f, 0.55f, q);
      // Luminous crescent in the lower half.
      const float glow = Fade(0.10f, 0.32f, std::abs(q - 0.66f)) * Smooth(0.15f, 0.95f, std::sin(angle));
      Blend(iris, glm::mix(secondary, white, 0.38f), 0.72f * glow);
      Blend(iris, limbal, 0.92f * Smooth(0.82f, 0.95f, q));
      const float pupil = Ellipse(u, v, cx, cy - 0.005f, 0.105f, 0.140f);
      Blend(iris, primary * 0.30f, 0.60f * Fade(0.9f, 1.5f, pupil));
      Blend(iris, limbal * 0.55f, Disc(pupil, 0.07f));
      Blend(c, iris, Fade(0.985f, 1.010f, q));
    }
    // Cast shadow of the upper lid, over the white and the iris.
    const float lid = v - 0.05f * (u - 0.5f) * (u - 0.5f) * 4.0f;
    c *= glm::mix(Color(1.0f), Color(0.66f, 0.68f, 0.80f), 0.80f * Fade(0.20f, 0.33f, lid));

    if (r.eyeStyle == "classic") {
      Blend(c, white, Disc(Ellipse(u, v, 0.395f, 0.370f, 0.078f, 0.092f), 0.05f));
      Blend(c, white, 0.92f * Disc(Ellipse(u, v, 0.612f, 0.672f, 0.034f, 0.038f), 0.09f));
    } else if (r.eyeStyle == "soft") {
      Blend(c, white, 0.88f * Disc(Ellipse(u, v, 0.410f, 0.385f, 0.100f, 0.095f), 0.45f));
      Blend(c, glm::mix(white, secondary, 0.25f), 0.70f * Disc(Ellipse(u, v, 0.590f, 0.680f, 0.080f, 0.056f), 0.55f));
    } else {
      Blend(c, white, Disc(Ellipse(u, v, 0.392f, 0.372f, 0.086f, 0.102f), 0.05f));
      const float crescent = Disc(Ellipse(u, v, 0.585f, 0.655f, 0.092f, 0.098f), 0.06f) *
                             (1.0f - Disc(Ellipse(u, v, 0.560f, 0.628f, 0.092f, 0.098f), 0.06f));
      Blend(c, white, 0.95f * crescent);
      Blend(c, white, star(u, v, 0.622f, 0.415f, 0.062f));
      Blend(c, white, 0.95f * star(u, v, 0.395f, 0.640f, 0.044f));
      Blend(c, white, 0.90f * star(u, v, 0.500f, 0.742f, 0.030f));
    }
    return c;
  });
}

std::string PaintHair(const Palette &pal) {
  const Color root = pal["hairRoot"], tip = pal["hairTip"];
  const Color shine = glm::mix(glm::mix(root, tip, 0.6f), Color(1.0f, 0.985f, 0.97f), 0.62f);
  return PaintPng(512, [&](float u, float v) { // seamless in u: back hair repeats it
    const float w = u + 0.004f * std::sin(2 * kPi * (1.3f * v + u));
    const float wide = Noise(w, 26, 21), fine = Noise(w, 90, 22);
    const float wave = 0.5f + 0.5f * std::sin(2 * kPi * (11.0f * w) + 3.0f * wide);
    const float strand = 0.45f * wide + 0.35f * fine + 0.20f * wave;
    Color c = glm::mix(root, tip, Smooth(0.04f, 0.96f, v + 0.14f * (wide - 0.5f)));
    c *= 0.82f + 0.36f * strand;
    c *= 1.0f - 0.24f * Fade(0.10f, 0.24f, fine);          // gaps between strands
    c += Color(0.05f) * Smooth(0.78f, 0.95f, fine);        // fine light strands
    c *= 1.0f - 0.16f * Fade(0.0f, 0.14f, v);              // roots
    c *= 1.0f - 0.20f * Smooth(0.80f, 1.0f, v);            // tips
    // Angel ring: a curved band broken up by the strands.
    const float centre = 0.340f + 0.022f * std::cos(4 * kPi * u) + 0.026f * (wide - 0.5f);
    const float half = 0.030f + 0.034f * fine;
    const float d = (v - centre) / half;
    Blend(c, shine, (0.45f + 0.45f * strand) * Fade(0.55f, 1.0f, std::abs(d)));
    Blend(c, shine, 0.22f * Gauss(v, centre, 0.075f));
    return c;
  });
}

// Islands: torso 0.02..0.48 (front centre 0.25), arm 0.52..0.72, leg 0.76..0.98.
std::string PaintSkin(const Palette &pal) {
  const Color skin = pal["skin"], shade = SkinShade(skin), blush = pal["blush"];
  return PaintPng(512, [&](float u, float v) {
    Color c = skin;
    if (u < 0.50f) {
      const float x = std::abs(u - 0.25f) / 0.23f; // 0 front, 0.5 side, 1 back
      Blend(c, shade, 0.34f * Fade(0.10f, 0.19f, v));                    // neck, as in the face
      Blend(c, shade, 0.26f * Fade(0.03f, 0.30f, x) * Gauss(v, 0.196f, 0.016f)); // collar
      Blend(c, shade, 0.24f * Fade(0.20f, 0.42f, x) * Gauss(v, 0.445f, 0.030f)); // under the bust
      Blend(c, shade, 0.26f * Gauss(x, 0.5f, 0.12f) * Smooth(0.25f, 0.45f, v));  // flanks
      Blend(c, shade, 0.14f * Gauss(x, 1.0f, 0.08f) * Smooth(0.20f, 0.35f, v));  // spine
    } else if (u < 0.74f) {
      const float a = 2 * kPi * (u - 0.52f) / 0.20f; // 0 front, 90 deg top
      Blend(c, shade, 0.26f * Smooth(0.2f, 1.0f, -std::sin(a)) * Fade(0.88f, 0.94f, v));
      Blend(c, shade, 0.20f * Gauss(v, 0.35f, 0.022f));
      Blend(c, blush, 0.10f * Gauss(v, 0.37f, 0.045f) + 0.16f * Smooth(0.955f, 0.995f, v));
    } else {
      const float a = 2 * kPi * (u - 0.76f) / 0.22f; // 0 front, 270 deg inner side
      Blend(c, shade, 0.26f * Smooth(0.2f, 1.0f, -std::sin(a)) * Fade(0.55f, 0.70f, v));
      Blend(c, shade, 0.20f * Gauss(v, 0.335f, 0.018f));
      Blend(c, blush, 0.12f * Smooth(0.2f, 1.0f, std::cos(a)) * Gauss(v, 0.300f, 0.035f));
      Blend(c, blush, 0.12f * Smooth(0.90f, 0.98f, v));
    }
    return c;
  });
}

// Darker towards black for light colors, lighter for near-black ones, so that
// tone-on-tone details stay visible.
Color Tone(const Color &c, float amount) {
  return Luma(c) < 0.16f ? glm::mix(c, Color(0.62f, 0.64f, 0.72f), amount * 0.55f) : c * (1.0f - amount);
}

float Weave(float u, float v) {
  const int x = (int)(u * 512.0f), y = (int)(v * 512.0f);
  return 1.0f + 0.030f * (((x / 2 + y / 2) & 1) ? 0.5f : -0.5f) + 0.045f * (Hash(x, y) - 0.5f);
}

// `cu` x `cv` pattern repeats over the texture.
Color Fabric(const std::string &pattern, const Color &main, const Color &second, float u, float v,
             float cu, float cv) {
  const auto cell = [](float x) { return x - std::floor(x); };
  const auto line = [&](float x, float centre, float half, float cells) {
    const float soft = cells / 512.0f;
    return Fade(half - soft, half + soft, std::abs(cell(x) - centre));
  };
  Color c = main;
  if (pattern == "plaid") {
    const float x = u * cu, y = v * cv;
    const Color band = Tone(main, 0.30f);
    Blend(c, band, 0.62f * line(x, 0.5f, 0.21f, cu));
    Blend(c, band, 0.62f * line(y, 0.5f, 0.21f, cv));
    Blend(c, second, 0.72f * std::max(line(x, 0.5f, 0.035f, cu), line(y, 0.5f, 0.035f, cv)));
    const float thin = std::max(std::max(line(x, 0.13f, 0.020f, cu), line(x, 0.87f, 0.020f, cu)),
                                std::max(line(y, 0.13f, 0.020f, cv), line(y, 0.87f, 0.020f, cv)));
    Blend(c, second, 0.38f * thin);
  } else if (pattern == "stripe") {
    Blend(c, second, 0.85f * line(u * cu, 0.5f, 0.10f, cu));
    Blend(c, Tone(main, 0.28f), 0.60f * line(u * cu, 0.24f, 0.035f, cu));
  } else if (pattern == "gradient") {
    Blend(c, second, 0.62f * Smooth(0.25f, 1.0f, v));
  }
  return c;
}

// Islands of a body_cage garment: torso 0..0.60 (front centre 0.30), sleeve
// 0.63..0.80, trouser leg 0.83..1, all with v = 0 at the top and the hem at
// 0.9; plain details (cuffs, pockets, bands) in the strip below 0.915.
std::string PaintGarment(const std::string &pattern, const Color &main, const Color &second,
                         bool skirt) {
  return PaintPng(512, [&](float u, float v) {
    Color c;
    float ao = 1.0f;
    if (skirt) { // waistband 0.01..0.08, sixteen pleats below, hem at 0.98
      if (v < 0.09f) {
        c = Tone(main, 0.10f);
        ao -= 0.18f * Smooth(0.055f, 0.085f, v);
      } else {
        c = Fabric(pattern, main, second, u, v, 16.0f, 7.0f);
        ao -= 0.22f * Fade(0.10f, 0.24f, v);
        const float pleat = u * 16.0f - std::floor(u * 16.0f);
        ao -= 0.20f * Smooth(0.62f, 0.95f, pleat) * Smooth(0.10f, 0.35f, v);
        ao -= 0.16f * Fade(0.0020f, 0.0045f, std::abs(v - 0.950f)); // hem stitching
        ao -= 0.10f * Smooth(0.955f, 0.985f, v);
      }
    } else if (v > 0.910f) {
      c = pattern == "gradient" ? Fabric(pattern, main, second, u, 0.90f, 1, 1) : main;
      c = Tone(c, 0.07f);
      ao -= 0.14f * Smooth(0.970f, 0.992f, v);
      ao -= 0.10f * Fade(0.0010f, 0.0030f, std::abs(v - 0.930f));
    } else {
      c = Fabric(pattern, main, second, u, v, 18.0f, 8.0f);
      const float ripple = 0.5f + 0.5f * std::sin(2 * kPi * (v * 21.0f + 1.4f * std::sin(u * 26.0f)));
      if (u < 0.615f) {
        const float x = std::abs(u - 0.30f) / 0.30f; // 0 front, 0.5 side, 1 back
        ao -= 0.14f * Gauss(x, 0.5f, 0.10f);
        ao -= 0.10f * Fade(0.02f, 0.10f, v);
        ao -= 0.13f * ripple * Gauss(v, 0.60f, 0.09f) * Smooth(0.10f, 0.45f, x);
        ao -= 0.05f * Fade(0.0015f, 0.0040f, std::abs(x - 0.5f)); // side seam
      } else if (u < 0.815f) {
        const float a = 2 * kPi * (u - 0.63f) / 0.17f;
        ao -= 0.17f * Smooth(0.1f, 1.0f, -std::sin(a));
        ao -= 0.13f * ripple * (Gauss(v, 0.46f, 0.08f) + 0.7f * Gauss(v, 0.82f, 0.06f));
      } else {
        const float a = 2 * kPi * (u - 0.83f) / 0.17f;
        ao -= 0.17f * Smooth(0.1f, 1.0f, -std::sin(a));
        ao -= 0.13f * ripple * (Gauss(v, 0.52f, 0.06f) + 0.8f * Gauss(v, 0.84f, 0.05f) + 0.6f * Fade(0.02f, 0.12f, v));
      }
      ao -= 0.13f * Smooth(0.855f, 0.900f, v);
      ao -= 0.12f * Fade(0.0012f, 0.0032f, std::abs(v - 0.868f)); // hem stitching
    }
    return c * ao * Weave(u, v);
  });
}

// Atlas of anime_template_clothes.py: shirt, collar, tie, trim, lining, cord.
constexpr float kTieRect[4] = {0.51f, 0.26f, 0.99f, 0.49f};

std::string PaintTopAccent(const Palette &pal) {
  const Color second = pal["topSecondary"], tie = pal["accessory"], lining = Tone(pal["topPrimary"], 0.34f);
  return PaintPng(512, [&](float u, float v) {
    Color c;
    float ao = 1.0f;
    if (v < 0.50f && u < 0.50f) { // shirt front, centre at 0.25
      c = second;
      ao -= 0.12f * Smooth(0.10f, 0.24f, std::abs(u - 0.25f));
      ao -= 0.16f * Fade(0.0010f, 0.0035f, std::abs(u - 0.272f));
      ao -= 0.10f * Fade(0.02f, 0.12f, v);
    } else if (v < 0.25f) {
      c = second;
      ao -= 0.12f * Smooth(0.17f, 0.24f, v);
      ao -= 0.10f * Fade(0.0010f, 0.0032f, std::abs(v - 0.205f));
    } else if (v < 0.50f) {
      c = tie;
      const float t = (v - 0.26f) / 0.23f;
      ao -= 0.18f * Fade(0.0f, 0.35f, t);
      c = glm::mix(c, glm::mix(c, Color(1.0f), 0.30f), 0.6f * Gauss(t, 0.62f, 0.16f));
    } else if (v < 0.75f) {
      c = Tone(second, 0.05f);
      const float t = (v - 0.51f) / 0.23f;
      ao -= 0.13f * Smooth(0.30f, 0.50f, std::abs(t - 0.5f));
    } else if (u < 0.50f) {
      c = lining;
      ao -= 0.18f * Fade(0.77f, 0.90f, v);
    } else {
      c = glm::mix(second, Color(0.93f, 0.90f, 0.84f), 0.35f);
      ao -= 0.10f * (0.5f + 0.5f * std::sin(2 * kPi * (u + v) * 40.0f));
    }
    return c * ao * Weave(u, v);
  });
}

// Upper 0..0.70 (u = 0 instep, v = shaft to toe), sole 0.72..1 x 0..0.5,
// straps 0.72..1 x 0.5..0.7.
std::string PaintShoes(const Palette &pal) {
  const Color main = pal["shoes"], sole = Luma(main) > 0.60f ? Tone(main, 0.16f) : Tone(main, 0.30f);
  return PaintPng(512, [&](float u, float v) {
    Color c = main;
    float ao = 1.0f;
    if (u < 0.71f) {
      const float a = std::cos(2 * kPi * u / 0.70f); // 1 instep, -1 sole side
      ao -= 0.24f * Smooth(0.2f, 1.0f, -a);
      ao -= 0.22f * Fade(0.0f, 0.10f, v);
      ao -= 0.14f * Fade(0.0018f, 0.0042f, std::abs(v - 0.80f)) * Smooth(-0.4f, 0.0f, a);
      Blend(c, Color(1.0f), 0.24f * Smooth(0.45f, 1.0f, a) * Gauss(v, 0.90f, 0.045f)); // toe
    } else if (v < 0.50f) {
      c = sole;
      ao -= 0.12f * Fade(0.0020f, 0.0050f, std::abs(v - 0.16f));
    } else {
      c = Tone(main, 0.18f);
    }
    ao += 0.035f * (Hash((int)(u * 256), (int)(v * 256)) - 0.5f);
    return c * ao;
  });
}

std::string PaintAccessory(const std::string &part, const Palette &pal) {
  const Color main = pal["accessory"];
  const bool ears = part == "cat_ears", hard = part == "glasses" || part == "headphones";
  // Fur ears look best in the hair's own hue; the recess (u > 0.5) is pink.
  const Color inner = glm::mix(pal["blush"], Color(1.0f, 0.90f, 0.88f), 0.35f);
  return PaintPng(512, [&](float u, float v) {
    Color c = main;
    float ao = 1.0f;
    if (ears) {
      const float x = std::abs(u - 0.77f);
      Blend(c, inner, Fade(0.13f, 0.19f, x) * Fade(0.78f, 0.95f, v));
      ao -= 0.16f * Fade(0.0f, 0.25f, v);
      ao += 0.16f * (Noise(u, 90, 31) - 0.5f);
      return c * ao;
    }
    Blend(c, Color(1.0f), (hard ? 0.30f : 0.14f) * Gauss(std::fmod(u + 0.25f, 1.0f), 0.5f, 0.10f));
    ao -= 0.16f * Smooth(0.35f, 0.50f, std::abs(v - 0.5f));
    if (!hard) {
      ao -= 0.10f * (0.5f + 0.5f * std::sin(2 * kPi * (6.0f * u + 0.3f * std::sin(9.0f * v))));
      ao *= Weave(u, v);
    }
    return c * ao;
  });
}

// ------------------------------------------------------------------ morphs
enum class Limb { Body, Head, Arm, Leg };

// Which morph rule a bone follows (HEAD_SET / ARM_SET / LEG_SET of the
// template builder; shoulders, spine and skirt count as body).
Limb LimbOf(const std::string &bone) {
  if (bone == "Head" || bone == "LeftEye" || bone == "RightEye" || bone.rfind("Hair_", 0) == 0)
    return Limb::Head;
  for (const char *side : {"Left", "Right"})
    if (bone.rfind(side, 0) == 0) {
      const std::string rest = bone.substr(std::strlen(side));
      if (rest == "Arm" || rest == "ForeArm" || rest == "Hand") return Limb::Arm;
      if (rest == "UpLeg" || rest == "Leg" || rest == "Foot") return Limb::Leg;
    }
  return Limb::Body;
}

// Displacement of the four eye morphs at a base-space point (eye_affine in the
// template builder). Needed for the eye joints and to rescale the blink.
constexpr float kChin = 1.370f, kEyeX = 0.0365f, kEyeY = 0.0970f;
glm::vec3 EyeMorph(const glm::vec3 &p, const std::map<std::string, float> &face) {
  if (p.z < 0.015f)
    return glm::vec3(0.0f);
  const float x = std::abs(p.x) - kEyeX, y = p.y - kChin - kEyeY;
  const float k = Fade(1.0f, 1.75f, std::hypot(x / 0.0290f, y / 0.0285f)) *
                  Smooth(0.0005f, 0.0070f, std::abs(p.x));
  const auto w = [&](const char *id) {
    const auto it = face.find(id);
    return it == face.end() ? 0.0f : it->second;
  };
  const float slant = std::sin(glm::radians(9.0f)) * w("eye_slant");
  const float dx = 0.13f * x * w("eye_size") - 0.6f * slant * y + 0.0038f * w("eye_spacing");
  const float dy = 0.19f * y * w("eye_size") + slant * x + 0.0060f * w("eye_height");
  return {(p.x < 0 ? -dx : dx) * k, dy * k, 0.0f};
}

// The template's body morph fields evaluated for a vertex that follows one
// bone only, at the joint itself: joints move with the mesh around them.
class JointMorpher {
public:
  explicit JointMorpher(const std::vector<SkeletonBone> &bones) {
    const auto at = [&](const char *name) {
      for (const SkeletonBone &b : bones)
        if (b.name == name)
          return b.bindPosition;
      Fail(std::string("the base mesh has no bone ") + name);
    };
    head_ = at("Head");
    hip_ = at("LeftUpLeg").y;
    arm_ = at("LeftArm");
    armDir_ = glm::normalize(at("LeftHand") - arm_);
  }

  glm::vec3 Offset(const std::string &bone, const glm::vec3 &p, const CharacterRecipe &r) const {
    const Limb limb = LimbOf(bone);
    glm::vec3 d(0.0f);
    for (const auto &[id, weight] : r.bodyMorphs)
      if (weight != 0.0f)
        d += weight * Morph(id, limb, p);
    if (bone == "LeftEye" || bone == "RightEye")
      d += EyeMorph(p, r.faceMorphs);
    return d;
  }

private:
  glm::vec3 Morph(const std::string &id, Limb limb, const glm::vec3 &p) const {
    const float ax = std::abs(p.x), side = p.x < 0 ? -1.0f : 1.0f, y = p.y;
    if (id == "height")
      return limb == Limb::Head
                 ? glm::vec3(0.03f * p.x, 0.10f * head_.y + 0.03f * (y - head_.y),
                             0.06f * head_.z + 0.03f * (p.z - head_.z))
                 : glm::vec3(0.06f * p.x, 0.10f * y, 0.06f * p.z);
    if (id == "head_scale")
      return limb == Limb::Head ? 0.13f * (p - head_) : glm::vec3(0.0f);
    if (id == "limb_length") {
      glm::vec3 d(0.0f, 0.09f * (limb == Limb::Leg ? std::min(y, hip_) : hip_), 0.0f);
      if (limb == Limb::Arm) {
        const float s = 0.08f * std::max(0.0f, glm::dot(glm::vec3(ax, y, p.z) - arm_, armDir_));
        d += glm::vec3(side * armDir_.x * s, armDir_.y * s, 0.0f);
      }
      return d;
    }
    if (id == "shoulder_width") {
      const float k = limb == Limb::Head  ? 0.0f
                      : limb == Limb::Arm ? 1.0f
                                          : Smooth(0.025f, 0.125f, ax) * Smooth(1.10f, 1.23f, y);
      return {side * 0.019f * k, 0.0f, 0.0f};
    }
    const bool torso = limb == Limb::Body;
    if (id == "chest_size") {
      if (!torso || p.z < 0.01f)
        return glm::vec3(0.0f);
      const float k = Gauss(ax, 0.060f, 0.042f) * Gauss(y, 1.172f, 0.046f) * Smooth(0.01f, 0.06f, p.z);
      return {side * 0.004f * k * Smooth(0.0f, 0.03f, ax), -0.004f * k, 0.024f * k};
    }
    if (id == "waist_width") {
      const float k = torso ? 0.15f * Gauss(y, 1.045f, 0.062f) : 0.0f;
      return {p.x * k, 0.0f, p.z * k * 0.6f};
    }
    if (id == "hip_width") {
      const float g = Gauss(y, 0.905f, 0.085f);
      if (limb == Limb::Leg)
        return {0.009f * std::clamp(p.x / 0.06f, -1.0f, 1.0f) *
                    (1.0f + 0.6f * Gauss(y, 0.86f, 0.08f) * Smooth(0.06f, 0.14f, ax)), 0.0f, 0.0f};
      const float s = torso ? (y > 0.905f ? 0.10f * g : glm::mix(0.065f, 0.10f, g)) : 0.0f;
      return {p.x * s, 0.0f, p.z * s * 0.7f};
    }
    if (id == "build_blend") {
      if (torso) {
        const float k = 0.070f * Smooth(1.08f, 1.22f, y) * Fade(1.29f, 1.33f, y) +
                        0.10f * Gauss(y, 1.045f, 0.05f) - 0.030f * Gauss(y, 0.90f, 0.06f) +
                        0.15f * Gauss(y, 1.345f, 0.035f);
        return {p.x * k, 0.0f, p.z * k};
      }
      // Limbs grow around their axis, on which the joints lie.
      if (limb == Limb::Arm)
        return {side * 0.010f, 0.0f, 0.0f};
      return glm::vec3(0.0f);
    }
    return glm::vec3(0.0f);
  }

  glm::vec3 head_{0.0f}, arm_{0.0f}, armDir_{0.0f};
  float hip_ = 0.0f;
};

// ------------------------------------------------------------------ mesh
struct Expression {
  std::vector<glm::vec3> positions, normals;
};
struct Surface { // one output material
  const char *material;
  const char *texture; // file suffix
  bool doubleSided;
  std::vector<gltf::Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<Expression> expressions; // aligned with the template's list
};

std::vector<Surface> MakeSurfaces() {
  std::vector<Surface> out;
  const auto add = [&](const char *material, const char *texture, bool doubleSided) {
    out.push_back({material, texture, doubleSided, {}, {}, {}});
  };
  add("Face", "face", false);
  add("Eyes", "eyes", false);
  add("Skin", "skin", false);
  add("Hair", "hair", true);
  add("Top", "top", true);
  add("TopAccent", "top_accent", true);
  add("Bottom", "bottom", true);
  add("Shoes", "shoes", false);
  add("Accessory", "accessory", true);
  return out;
}

float MorphWeight(const CharacterRecipe &r, const std::string &id) {
  if (const auto it = r.bodyMorphs.find(id); it != r.bodyMorphs.end())
    return it->second;
  const auto it = r.faceMorphs.find(id);
  return it == r.faceMorphs.end() ? 0.0f : it->second;
}

// Morphs `model` and appends its parts to the matching surfaces, with joints
// renumbered for `skeleton`.
void AddModel(const gltf::Model &model, const std::string &file, const std::string &slot,
              const CharacterRecipe &recipe, const std::vector<std::string> &expressions,
              const std::vector<SkeletonBone> &skeleton, std::vector<Surface> &surfaces) {
  if (!model.hasSkin)
    Fail(file + " has no skin");
  std::vector<int> bones;
  for (const SkeletonBone &b : model.skeleton) {
    const auto it = std::find_if(skeleton.begin(), skeleton.end(),
                                 [&](const SkeletonBone &s) { return s.name == b.name; });
    if (it == skeleton.end())
      Fail(file + " uses bone '" + b.name + "', which the base mesh does not have");
    bones.push_back((int)(it - skeleton.begin()));
  }

  std::vector<glm::vec3> positions(model.vertices.size()), normals(model.vertices.size());
  for (size_t i = 0; i < model.vertices.size(); ++i) {
    positions[i] = model.vertices[i].pos;
    normals[i] = model.vertices[i].normal;
  }
  for (const gltf::MorphTarget &t : model.morphTargets) {
    const float w = MorphWeight(recipe, t.name);
    if (w == 0.0f)
      continue;
    for (size_t i = 0; i < positions.size(); ++i) {
      positions[i] += w * t.positionDeltas[i];
      normals[i] += w * t.normalDeltas[i];
    }
  }
  std::vector<const gltf::MorphTarget *> targets;
  for (const std::string &name : expressions) {
    const auto it = std::find_if(model.morphTargets.begin(), model.morphTargets.end(),
                                 [&](const gltf::MorphTarget &t) { return t.name == name; });
    targets.push_back(it == model.morphTargets.end() ? nullptr : &*it);
  }
  // Expressions were sculpted on the neutral head: they grow with it.
  const float headScale = 1.0f + 0.13f * MorphWeight(recipe, "head_scale") + 0.03f * MorphWeight(recipe, "height");

  constexpr uint32_t kUnused = ~0u;
  std::vector<uint32_t> remap(model.vertices.size());
  for (const gltf::Part &part : model.parts) {
    const auto it = std::find_if(surfaces.begin(), surfaces.end(),
                                 [&](const Surface &s) { return part.name == s.material; });
    if (it == surfaces.end())
      Fail(file + " has unknown material '" + part.name + "'");
    Surface &s = *it;
    s.expressions.resize(expressions.size());
    std::fill(remap.begin(), remap.end(), kUnused);
    for (uint32_t k = part.indexOffset; k < part.indexOffset + part.indexCount; ++k) {
      const uint32_t i = model.indices[k];
      if (remap[i] == kUnused) {
        remap[i] = (uint32_t)s.vertices.size();
        gltf::Vertex v = model.vertices[i];
        const glm::vec3 base = v.pos;
        v.pos = positions[i];
        const float len = glm::length(normals[i]);
        if (len > 1e-6f)
          v.normal = normals[i] / len;
        // Hair ties span the whole atlas: keep them on the ribbon swatch.
        if (slot == "hairAccent" && part.name == "TopAccent")
          v.uv = {glm::mix(kTieRect[0], kTieRect[2], v.uv.x), glm::mix(kTieRect[1], kTieRect[3], v.uv.y)};
        for (int j = 0; j < 4; ++j)
          v.joints[j] = v.weights[j] > 0.0f ? bones[(size_t)v.joints[j]] : 0;
        s.vertices.push_back(v);
        for (size_t e = 0; e < targets.size(); ++e) {
          glm::vec3 dp(0.0f), dn(0.0f);
          if (targets[e]) {
            dp = targets[e]->positionDeltas[i];
            dn = targets[e]->normalDeltas[i];
          }
          if (dp != glm::vec3(0.0f)) {
            // The lid has to travel across the reshaped eye.
            if (expressions[e] == "blink")
              dp += EyeMorph(base + dp, recipe.faceMorphs) - EyeMorph(base, recipe.faceMorphs);
            dp *= headScale;
          }
          s.expressions[e].positions.push_back(dp);
          s.expressions[e].normals.push_back(dn);
        }
      }
      s.indices.push_back(remap[i]);
    }
  }
}

// ------------------------------------------------------------------ glTF
class GltfWriter {
public:
  json accessors = json::array(), views = json::array();
  std::string bin;

  template <typename T>
  int Add(const std::vector<T> &data, int component, const char *type, int target,
          size_t count = 0) {
    json a = {{"bufferView", (int)views.size()}, {"componentType", component},
              {"count", count ? count : data.size()}, {"type", type}};
    json view = {{"buffer", 0}, {"byteOffset", bin.size()}, {"byteLength", data.size() * sizeof(T)}};
    if (target)
      view["target"] = target;
    views.push_back(std::move(view));
    bin.append((const char *)data.data(), data.size() * sizeof(T));
    bin.resize((bin.size() + 3) / 4 * 4, '\0');
    accessors.push_back(std::move(a));
    return (int)accessors.size() - 1;
  }

  int AddPositions(const std::vector<glm::vec3> &data) {
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(-lo);
    for (const glm::vec3 &p : data) {
      lo = glm::min(lo, p);
      hi = glm::max(hi, p);
    }
    const int a = Add(data, 5126, "VEC3", 34962);
    accessors[(size_t)a]["min"] = {lo.x, lo.y, lo.z};
    accessors[(size_t)a]["max"] = {hi.x, hi.y, hi.z};
    return a;
  }

  // An accessor without a buffer view reads as zeros and takes no space.
  int AddZeros(size_t count) {
    accessors.push_back({{"componentType", 5126}, {"count", count}, {"type", "VEC3"},
                         {"min", {0.0, 0.0, 0.0}}, {"max", {0.0, 0.0, 0.0}}});
    return (int)accessors.size() - 1;
  }
};

bool AllZero(const std::vector<glm::vec3> &v) {
  return std::all_of(v.begin(), v.end(), [](const glm::vec3 &d) { return d == glm::vec3(0.0f); });
}

std::string BuildGltf(const std::string &stem, const std::string &name,
                      const std::vector<Surface> &surfaces,
                      const std::vector<std::string> &expressions,
                      const std::vector<SkeletonBone> &skeleton, std::string &bin) {
  GltfWriter w;
  json primitives = json::array(), materials = json::array(), textures = json::array(),
       images = json::array();
  for (const Surface &s : surfaces) {
    if (s.indices.empty())
      continue;
    const size_t n = s.vertices.size();
    std::vector<glm::vec3> pos(n), nrm(n);
    std::vector<glm::vec2> uv(n);
    std::vector<uint16_t> joints(n * 4);
    std::vector<glm::vec4> weights(n);
    for (size_t i = 0; i < n; ++i) {
      const gltf::Vertex &v = s.vertices[i];
      pos[i] = v.pos;
      nrm[i] = v.normal;
      uv[i] = v.uv;
      weights[i] = v.weights;
      for (int j = 0; j < 4; ++j)
        joints[i * 4 + (size_t)j] = (uint16_t)v.joints[j];
    }
    json attributes = {{"POSITION", w.AddPositions(pos)},
                       {"NORMAL", w.Add(nrm, 5126, "VEC3", 34962)},
                       {"TEXCOORD_0", w.Add(uv, 5126, "VEC2", 34962)},
                       {"JOINTS_0", w.Add(joints, 5123, "VEC4", 34962, n)},
                       {"WEIGHTS_0", w.Add(weights, 5126, "VEC4", 34962)}};
    json targets = json::array(); // same list on every primitive, as glTF requires
    int zeros = -1;
    for (const Expression &e : s.expressions) {
      if (AllZero(e.positions) && AllZero(e.normals)) {
        if (zeros < 0)
          zeros = w.AddZeros(n);
        targets.push_back({{"POSITION", zeros}, {"NORMAL", zeros}});
      } else {
        const int p = w.AddPositions(e.positions);
        targets.push_back({{"POSITION", p}, {"NORMAL", w.Add(e.normals, 5126, "VEC3", 34962)}});
      }
    }
    int indices;
    if (n <= 65535)
      indices = w.Add(std::vector<uint16_t>(s.indices.begin(), s.indices.end()), 5123, "SCALAR", 34963);
    else
      indices = w.Add(s.indices, 5125, "SCALAR", 34963);
    const int m = (int)materials.size();
    json primitive = {{"attributes", std::move(attributes)}, {"indices", indices}, {"material", m}, {"mode", 4}};
    if (!targets.empty())
      primitive["targets"] = std::move(targets);
    primitives.push_back(std::move(primitive));
    images.push_back({{"uri", stem + "_" + s.texture + ".png"}, {"mimeType", "image/png"}});
    textures.push_back({{"sampler", 0}, {"source", m}});
    materials.push_back({{"name", s.material},
                         {"doubleSided", s.doubleSided},
                         {"pbrMetallicRoughness",
                          {{"baseColorTexture", {{"index", m}}}, {"metallicFactor", 0.0}, {"roughnessFactor", 0.85}}}});
  }

  // Node 0 is the mesh, node i + 1 is bone i.
  json nodes = json::array({{{"name", name}, {"mesh", 0}, {"skin", 0}}});
  json roots = json::array({0}), joints = json::array();
  std::vector<glm::mat4> inverseBind;
  for (size_t i = 0; i < skeleton.size(); ++i) {
    const SkeletonBone &b = skeleton[i];
    const glm::vec3 local = b.bindPosition - (b.parent < 0 ? glm::vec3(0.0f) : skeleton[(size_t)b.parent].bindPosition);
    json node = {{"name", b.name}, {"translation", {local.x, local.y, local.z}}};
    json children = json::array();
    for (size_t c = 0; c < skeleton.size(); ++c)
      if (skeleton[c].parent == (int)i)
        children.push_back(c + 1);
    if (!children.empty())
      node["children"] = std::move(children);
    nodes.push_back(std::move(node));
    joints.push_back(i + 1);
    if (b.parent < 0)
      roots.push_back(i + 1);
    glm::mat4 inverse(1.0f);
    inverse[3] = glm::vec4(-b.bindPosition, 1.0f);
    inverseBind.push_back(inverse);
  }
  const int ibm = w.Add(inverseBind, 5126, "MAT4", 0);
  json mesh = {{"name", name}, {"primitives", std::move(primitives)}};
  if (!expressions.empty()) {
    mesh["weights"] = std::vector<float>(expressions.size(), 0.0f);
    mesh["extras"] = {{"targetNames", expressions}};
  }
  const json root = {
      {"asset", {{"version", "2.0"}, {"generator", "IlmeeeEngine CharacterGenerator"}}},
      {"scene", 0},
      {"scenes", json::array({{{"nodes", std::move(roots)}}})},
      {"nodes", std::move(nodes)},
      {"meshes", json::array({std::move(mesh)})},
      {"skins", json::array({{{"name", "Armature"}, {"joints", std::move(joints)}, {"inverseBindMatrices", ibm}}})},
      {"materials", std::move(materials)},
      {"textures", std::move(textures)},
      {"images", std::move(images)},
      {"samplers", json::array({{{"magFilter", 9729}, {"minFilter", 9987}, {"wrapS", 10497}, {"wrapT", 10497}}})},
      {"accessors", std::move(w.accessors)},
      {"bufferViews", std::move(w.views)},
      {"buffers", json::array({{{"uri", stem + ".bin"}, {"byteLength", w.bin.size()}}})}};
  bin = std::move(w.bin);
  return root.dump(1, ' ', false, json::error_handler_t::replace);
}

gltf::Model LoadModel(const std::string &path) {
  gltf::Model model;
  std::string why;
  if (!gltf::Load(path, model, why))
    Fail("cannot load " + path + ": " + why);
  return model;
}

// Fills what the recipe leaves open from its preset and validates the rest.
CharacterRecipe Resolve(const CharacterRecipe &recipe, const CharacterCatalog &catalog) {
  const CharacterTemplate *tpl = catalog.FindTemplate(recipe.templateId);
  if (!tpl)
    Fail("unknown character template '" + recipe.templateId + "'");
  const CharacterPreset *preset = tpl->FindPreset(recipe.presetId);
  if (!preset)
    Fail("unknown preset '" + recipe.presetId + "'");
  CharacterRecipe r = recipe;
  r.bodyMorphs = preset->recipe.bodyMorphs;
  r.faceMorphs = preset->recipe.faceMorphs;
  r.parts = preset->recipe.parts;
  r.colors = preset->recipe.colors;
  json patch = RecipeToJson(recipe);
  patch.erase("presetId"); // already seeded
  Patch(r, patch, &catalog);
  for (const MorphSpec &m : tpl->bodyMorphs)
    r.bodyMorphs.emplace(m.id, m.defaultVal);
  for (const MorphSpec &m : tpl->faceMorphs)
    r.faceMorphs.emplace(m.id, m.defaultVal);
  for (const char *id : {"brow_angle", "brow_thickness"})
    r.faceMorphs.emplace(id, 0.0f);
  for (const std::string &id : ColorIds())
    if (!r.colors.count(id))
      Fail("no color for " + id);
  for (const std::string &slot : PartSlots())
    if (!r.parts.count(slot))
      Fail("no part for slot " + slot);
  return r;
}

void Bake(const CharacterRecipe &input, const CharacterCatalog &catalog, const fs::path &dir,
          BakeResult &result) {
  const CharacterRecipe recipe = Resolve(input, catalog);
  const CharacterTemplate &tpl = *catalog.FindTemplate(recipe.templateId);

  // Geometry.
  std::vector<Surface> surfaces = MakeSurfaces();
  const gltf::Model base = LoadModel(tpl.baseMeshPath);
  std::vector<SkeletonBone> skeleton = base.skeleton;
  AddModel(base, tpl.baseMeshPath, "", recipe, tpl.expressions, skeleton, surfaces);
  for (const std::string &slot : PartSlots()) {
    const PartOption *part = tpl.FindPart(slot, recipe.parts.at(slot));
    if (part->relPath.empty())
      continue;
    const std::string path = (fs::path(tpl.rootDir) / part->relPath).string();
    AddModel(LoadModel(path), path, slot, recipe, tpl.expressions, skeleton, surfaces);
  }
  const JointMorpher morpher(skeleton);
  for (SkeletonBone &b : skeleton)
    b.bindPosition += morpher.Offset(b.name, b.bindPosition, recipe);

  // Feet on the ground.
  float ground = std::numeric_limits<float>::max();
  for (const Surface &s : surfaces)
    for (const gltf::Vertex &v : s.vertices)
      ground = std::min(ground, v.pos.y);
  if (!std::isfinite(ground))
    Fail("the morphed mesh is not finite");
  for (Surface &s : surfaces)
    for (gltf::Vertex &v : s.vertices)
      v.pos.y -= ground;
  for (SkeletonBone &b : skeleton)
    b.bindPosition.y -= ground;

  BakeResult out;
  out.boneCount = skeleton.size();
  for (const Surface &s : surfaces) {
    out.vertexCount += s.vertices.size();
    out.triangleCount += s.indices.size() / 3;
  }

  // Textures: every file, also for an empty slot, so the set never varies.
  Palette pal;
  for (const auto &[id, hex] : recipe.colors)
    pal.c[id] = Hex(hex);
  const std::string stem = CharacterFileStem(recipe.name);
  std::error_code ec;
  fs::create_directories(dir, ec);
  if (!fs::is_directory(dir, ec))
    Fail("cannot create folder " + dir.string());
  const auto write = [&](const std::string &file, const std::string &bytes) {
    std::string why;
    if (!WriteFile(dir / file, bytes, why))
      Fail(why);
    out.generatedFiles.push_back((dir / file).string());
  };
  const auto png = [&](const char *name, const std::string &bytes) {
    if (bytes.empty())
      Fail(std::string("cannot encode texture ") + name);
    write(stem + "_" + name + ".png", bytes);
  };
  const Color second = pal["topSecondary"];
  png("face", PaintFace(recipe, pal));
  png("eyes", PaintEyes(recipe, pal));
  png("hair", PaintHair(pal));
  png("skin", PaintSkin(pal));
  png("top", PaintGarment(recipe.topPattern, pal["topPrimary"], second, false));
  png("top_accent", PaintTopAccent(pal));
  png("bottom", PaintGarment(recipe.bottomPattern, pal["bottomPrimary"], second,
                             recipe.parts.at("bottom").find("skirt") != std::string::npos));
  png("shoes", PaintShoes(pal));
  png("accessory", PaintAccessory(recipe.parts.at("accessory"), pal));

  // The .gltf comes after everything it refers to.
  std::string bin;
  const std::string text = BuildGltf(stem, recipe.name, surfaces, tpl.expressions, skeleton, bin);
  write(stem + ".bin", bin);
  write(stem + ".gltf", text);
  out.gltfPath = out.generatedFiles.back();
  write(stem + kRecipeSuffix, RecipeToJson(recipe).dump(2, ' ', false, json::error_handler_t::replace) + "\n");
  out.recipePath = out.generatedFiles.back();
  result = std::move(out);
}

} // namespace

// -------------------------------------------------------------------- public
const std::vector<std::string> &PartSlots() {
  static const std::vector<std::string> slots = {"hairFront", "hairBack", "hairAccent", "top",
                                                 "bottom", "shoes", "accessory"};
  return slots;
}

const std::vector<std::string> &ColorIds() {
  static const std::vector<std::string> ids = {
      "skin", "blush", "eyePrimary", "eyeSecondary", "hairRoot", "hairTip",
      "topPrimary", "topSecondary", "bottomPrimary", "shoes", "accessory"};
  return ids;
}

const CharacterPreset *CharacterTemplate::FindPreset(const std::string &wanted) const {
  for (const CharacterPreset &p : presets)
    if (p.id == wanted)
      return &p;
  return nullptr;
}

const PartOption *CharacterTemplate::FindPart(const std::string &slot, const std::string &wanted) const {
  if (const auto it = partsBySlot.find(slot); it != partsBySlot.end())
    for (const PartOption &p : it->second)
      if (p.id == wanted)
        return &p;
  return nullptr;
}

const CharacterTemplate *CharacterCatalog::FindTemplate(const std::string &id) const {
  for (const CharacterTemplate &t : templates)
    if (t.id == id)
      return &t;
  return nullptr;
}

json RecipeToJson(const CharacterRecipe &r) {
  const auto morphs = [](const std::map<std::string, float> &m) {
    json out = json::object();
    for (const auto &[id, v] : m)
      out[id] = Tidy(v);
    return out;
  };
  return {{"version", 1},
          {"templateId", r.templateId},
          {"presetId", r.presetId},
          {"name", r.name},
          {"bodyMorphs", morphs(r.bodyMorphs)},
          {"faceMorphs", morphs(r.faceMorphs)},
          {"parts", json(r.parts)},
          {"colors", json(r.colors)},
          {"details",
           {{"eyeStyle", r.eyeStyle},
            {"blushIntensity", Tidy(r.blushIntensity)},
            {"eyeliner", Tidy(r.eyeliner)},
            {"freckles", Tidy(r.freckles)},
            {"lipTint", Tidy(r.lipTint)},
            {"topPattern", r.topPattern},
            {"bottomPattern", r.bottomPattern}}}};
}

bool RecipeFromJson(const json &j, CharacterRecipe &recipe, std::string *error) {
  CharacterRecipe r;
  std::string why;
  if (!ApplyCharacterRecipePatch(r, j, why)) {
    if (error)
      *error = why;
    return false;
  }
  recipe = std::move(r);
  return true;
}

bool LoadCharacterRecipe(const std::string &path, CharacterRecipe &recipe, std::string &error) {
  std::string text;
  if (!ReadFile(path, text)) {
    error = "cannot read " + path;
    return false;
  }
  const json j = json::parse(text, nullptr, false);
  if (j.is_discarded()) {
    error = path + " is not valid JSON";
    return false;
  }
  return RecipeFromJson(j, recipe, &error);
}

bool SaveCharacterRecipe(const std::string &path, const CharacterRecipe &recipe, std::string &error) {
  return WriteFile(path, RecipeToJson(recipe).dump(2, ' ', false, json::error_handler_t::replace) + "\n", error);
}

bool ApplyCharacterRecipePatch(CharacterRecipe &recipe, const json &patch, std::string &error) {
  return ApplyCharacterRecipePatch(recipe, patch, nullptr, error);
}

bool ApplyCharacterRecipePatch(CharacterRecipe &recipe, const json &patch,
                               const CharacterCatalog *catalog, std::string &error) {
  try {
    CharacterRecipe r = recipe;
    Patch(r, patch, catalog);
    recipe = std::move(r);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

bool LoadCharacterCatalog(const std::string &templatesRoot, CharacterCatalog &out, std::string &error) {
  CharacterCatalog catalog;
  std::error_code ec;
  std::vector<fs::path> dirs;
  for (fs::directory_iterator it(templatesRoot, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code ignored;
    if (fs::is_regular_file(it->path() / "manifest.json", ignored))
      dirs.push_back(it->path());
  }
  if (ec) {
    error = "cannot read character templates in '" + templatesRoot + "': " + ec.message();
    return false;
  }
  std::sort(dirs.begin(), dirs.end());
  for (const fs::path &dir : dirs) {
    try {
      CharacterTemplate t = ReadTemplate(dir);
      if (catalog.FindTemplate(t.id))
        Fail("duplicate template id '" + t.id + "'");
      catalog.templates.push_back(std::move(t));
    } catch (const std::exception &e) {
      catalog.warnings.push_back(dir.string() + ": " + e.what());
    }
  }
  if (catalog.templates.empty()) {
    error = "no usable character template in '" + templatesRoot + "'";
    for (const std::string &w : catalog.warnings)
      error += "; " + w;
    return false;
  }
  out = std::move(catalog);
  return true;
}

std::string DefaultTemplatesRoot() {
  const fs::path rel = fs::path("assets") / "character_templates", exe = ExecutableDir();
  for (const fs::path &dir : {fs::path(), exe, exe / "..", exe / ".." / "Resources", exe / ".." / ".."}) {
    std::error_code ec;
    if (fs::is_directory(dir / rel, ec))
      return (dir / rel).lexically_normal().string();
  }
  return {};
}

json CatalogToJson(const CharacterCatalog &catalog) {
  const auto morphs = [](const std::vector<MorphSpec> &list) {
    json out = json::array();
    for (const MorphSpec &m : list)
      out.push_back({{"id", m.id}, {"label", m.label}, {"min", Tidy(m.minVal)},
                     {"max", Tidy(m.maxVal)}, {"default", Tidy(m.defaultVal)}});
    return out;
  };
  json templates = json::array();
  for (const CharacterTemplate &t : catalog.templates) {
    json parts = json::object(), presets = json::array();
    for (const auto &[slot, options] : t.partsBySlot)
      for (const PartOption &p : options)
        parts[slot].push_back({{"id", p.id}, {"label", p.label}});
    for (const CharacterPreset &p : t.presets)
      presets.push_back({{"id", p.id}, {"label", p.label}, {"description", p.description},
                         {"recipe", RecipeToJson(p.recipe)}});
    templates.push_back({{"id", t.id},
                         {"name", t.name},
                         {"defaultHeightMeters", Tidy(t.defaultHeightMeters)},
                         {"bones", t.bones},
                         {"expressions", t.expressions},
                         {"eyeStyles", t.eyeStyles},
                         {"patterns", t.patterns},
                         {"colors", ColorIds()},
                         {"faceMorphs", morphs(t.faceMorphs)},
                         {"bodyMorphs", morphs(t.bodyMorphs)},
                         {"parts", std::move(parts)},
                         {"presets", std::move(presets)}});
  }
  json out = {{"templates", std::move(templates)}};
  if (!catalog.warnings.empty())
    out["warnings"] = catalog.warnings;
  return out;
}

std::string FindCharacterRecipeForAsset(const std::string &modelPath) {
  if (modelPath.empty())
    return {};
  fs::path p(modelPath);
  p.replace_extension(kRecipeSuffix);
  std::error_code ec;
  return fs::is_regular_file(p, ec) ? p.string() : std::string();
}

std::string CharacterFileStem(const std::string &name) {
  std::string out;
  bool usable = false;
  for (const unsigned char c : name) {
    const bool plain = c < 128 && std::isalnum(c);
    usable = usable || plain;
    if (plain || c == '-' || c == '_')
      out += (char)c;
    else if (!out.empty() && out.back() != '_')
      out += '_';
  }
  while (!out.empty() && out.back() == '_')
    out.pop_back();
  return usable ? out.substr(0, 80) : "Character";
}

bool BakeCharacter(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                   const std::string &outputDir, BakeResult &outResult, std::string &error) {
  try {
    Bake(recipe, catalog, outputDir, outResult);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

} // namespace ilmeee::chargen
