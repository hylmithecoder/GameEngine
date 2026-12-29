#include "../../../include/core_engine/CharacterGenerator.hpp"
#include "../../../include/core_engine/CharacterFaceShape.hpp"
#include "../../../include/core_engine/GltfModel.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"

#include <algorithm>
#include <array>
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
const std::vector<std::string> kPupils = {"round", "slit"};
const std::vector<std::string> kPatterns = {"solid", "plaid", "stripe", "gradient"};

void PatchDetail(CharacterRecipe &r, const std::string &key, const json &v) {
  const auto unit = [&] { return std::clamp(Num(v, key), 0.0f, 1.0f); };
  if (key == "blushIntensity") r.blushIntensity = unit();
  else if (key == "eyeliner") r.eyeliner = unit();
  else if (key == "freckles") r.freckles = unit();
  else if (key == "lipTint") r.lipTint = unit();
  else if (key == "eyeStyle") CheckOneOf(kEyeStyles, r.eyeStyle = Str(v, key), key);
  else if (key == "pupil") CheckOneOf(kPupils, r.pupil = Str(v, key), key);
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
        if (Contains(OptionalColorIds(), id)) {
          if (color.is_null() || color == "") { // back to the usual color
            r.colors.erase(id);
            continue;
          }
        } else {
          CheckOneOf(ColorIds(), id, "color");
        }
        r.colors[id] = NormalizeColor(Str(color, "colors." + id), id);
      }
    } else if (key == "sculpt") {
      if (!v.is_array() || v.size() > kMaxSculptStrokes)
        Fail("sculpt must be a list of at most " + std::to_string(kMaxSculptStrokes) + " strokes");
      r.sculpt.clear();
      for (const json &stroke : v)
        r.sculpt.push_back(StrokeFromJson(stroke));
    } else if (key == "paint") {
      if (!v.is_array() || v.size() > kMaxPaintStrokes)
        Fail("paint must be a list of at most " + std::to_string(kMaxPaintStrokes) + " strokes");
      r.paint.clear();
      for (const json &stroke : v)
        r.paint.push_back(PaintFromJson(stroke));
    } else if (key == "faceFit") {
      r.faceFit = FaceFitFromJson(v);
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

// Optional: styles.json (written by hand) and presets.json, the styles already
// fitted to the presets by TestCharacterReference.
void ReadFaceStyles(const fs::path &dir, CharacterTemplate &t) {
  std::string text;
  if (!ReadFile(dir / "styles.json", text))
    return;
  const json m = json::parse(text);
  t.facePrinciples = m.value("principles", std::vector<std::string>{});
  for (const json &s : m.at("styles")) {
    FaceStyle style;
    style.id = s.at("id").get<std::string>();
    if (style.id.empty() || CharacterFileStem(style.id) != style.id) // also names its pictures
      Fail("face style id '" + style.id + "' may only have letters, digits, - and _");
    style.label = s.value("label", style.id);
    style.description = s.value("description", "");
    style.shape = FaceShapeFromSketch(s.at("shape"));
    PatchMorphs(style.face, s.value("face", json::object()), "face", &t.faceMorphs);
    if (s.contains("preview")) {
      style.parts = s["preview"].value("parts", style.parts);
      style.colors = s["preview"].value("colors", style.colors);
    }
    style.folder = dir.string();
    t.faceStyles.push_back(std::move(style));
  }
  const json styles = m.value("presets", json::object());
  for (CharacterPreset &p : t.presets)
    if (p.faceStyle = styles.value(p.id, ""); !p.faceStyle.empty() && !t.FindFaceStyle(p.faceStyle))
      Fail("unknown face style '" + p.faceStyle + "'");
  if (!ReadFile(dir / "presets.json", text))
    return;
  const json fits = json::parse(text);
  for (CharacterPreset &p : t.presets)
    if (fits.contains(p.id))
      p.recipe.faceFit = FaceFitFromJson(fits[p.id]);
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
  if (m.contains("head"))
    t.head = HeadCurvesFromJson(m["head"]);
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
  ReadFaceStyles(dir / "faces", t);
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
Color Saturate(const Color &c, float amount) {
  return glm::clamp(glm::mix(Color(Luma(c)), c, amount), Color(0.0f), Color(1.0f));
}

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
// Smooth 2D noise, `px` x `py` cells, seamless in both directions. Very unequal
// periods give streaks: hair strands, threads, folds.
float Noise2(float x, float y, int px, int py, int seed) {
  const float fx = (x - std::floor(x)) * (float)px, fy = (y - std::floor(y)) * (float)py;
  const int i = (int)fx, j = (int)fy;
  float tx = fx - (float)i, ty = fy - (float)j;
  tx *= tx * (3 - 2 * tx);
  ty *= ty * (3 - 2 * ty);
  const auto at = [&](int a, int b) { return Hash(a % px + 1009 * seed, b % py); };
  return glm::mix(glm::mix(at(i, j), at(i + 1, j), tx), glm::mix(at(i, j + 1), at(i + 1, j + 1), tx), ty);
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

template <typename Shader> Image Paint(int size, const Shader &shader) {
  Image image{size, size, std::vector<unsigned char>((size_t)size * size * 3)};
  unsigned char *out = image.rgb.data();
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x) {
      const Color c = glm::clamp(shader(((float)x + 0.5f) / (float)size,
                                        ((float)y + 0.5f) / (float)size),
                                 Color(0.0f), Color(1.0f));
      for (int k = 0; k < 3; ++k)
        *out++ = (unsigned char)(c[k] * 255.0f + 0.5f);
    }
  return image;
}

std::string EncodePng(const Image &image) {
  std::string png;
  stbi_write_png_to_func(
      [](void *ctx, void *data, int n) { ((std::string *)ctx)->append((const char *)data, (size_t)n); },
      &png, image.width, image.height, 3, image.rgb.data(), image.width * 3);
  return png;
}

struct Palette {
  std::map<std::string, Color> c;
  const Color &operator[](const char *id) const { return c.at(id); }
  Color Or(const char *id, const Color &usual) const { return c.count(id) ? c.at(id) : usual; }
};

Color SkinShade(const Color &skin) { return skin * Color(0.88f, 0.73f, 0.72f); }

// The UV landmarks below come from scripts/build_anime_template.py.
Image PaintFace(const CharacterRecipe &r, const Palette &pal, int size) {
  const Color skin = pal["skin"], blush = pal["blush"], shade = SkinShade(skin);
  const Color warmWhite(1.0f, 0.985f, 0.965f);
  const Color warmShade = glm::mix(shade, skin * Color(0.97f, 0.79f, 0.70f), 0.45f);
  const Color warmDark = glm::mix(skin * Color(0.50f, 0.27f, 0.25f), pal["hairRoot"], 0.15f);
  const Color crease = glm::mix(skin * Color(0.66f, 0.42f, 0.36f), pal["hairRoot"], 0.08f);
  const Color lash = pal.Or("eyelash", glm::mix(Color(0.105f, 0.060f, 0.064f), pal["hairRoot"] * 0.45f, 0.35f));
  const Color brow = pal.Or("eyebrow", glm::mix(pal["hairRoot"] * 0.68f, warmDark, 0.28f));
  const Color peach = skin * Color(0.97f, 0.76f, 0.66f);
  const Color lip = glm::mix(blush, Color(0.93f, 0.42f, 0.40f), 0.50f);
  const Color lipLine = glm::mix(skin * Color(0.72f, 0.38f, 0.36f), lip * 0.72f, 0.40f);
  const auto morph = [&](const char *id) { return r.faceMorphs.at(id); };
  const float browAngle = morph("brow_angle"), browThickness = morph("brow_thickness");
  const float liner = r.eyeliner, px = 1.0f / 1024.0f;

  return Paint(size, [&](float u, float v) {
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
    // Warm ambient tint: hairline, temples, jaw. It ends above the lower edge,
    // where the neck has to meet the tone of the skin texture.
    const float head = Fade(0.925f, 0.980f, v);
    Blend(c, warmShade, 0.34f * Fade(0.165f, 0.315f, v + 0.10f * (x - 0.5f)));
    Blend(c, warmShade, 0.40f * head * Smooth(0.745f, 0.925f, x + 0.05f * Smooth(0.45f, 0.75f, v)));
    const float jaw = v + 0.42f * std::max(0.0f, x - 0.58f);
    Blend(c, warmShade, 0.28f * head * Smooth(0.845f, 0.925f, jaw));
    if (v > 0.88f)
      Blend(c, shade, 0.56f * Smooth(0.892f, 0.930f, v) * glm::mix(1.0f, 0.607f, Smooth(0.93f, 0.985f, v)));
    // Light on the forehead and the chin.
    Blend(c, warmWhite, 0.20f * Gauss(x, 0.5f, 0.12f) * Gauss(v, 0.31f, 0.060f));
    Blend(c, warmWhite, 0.14f * Gauss(x, 0.5f, 0.05f) * Gauss(v, 0.855f, 0.024f));

    // Cheeks: an airy radial blush and three barely visible diagonal strokes.
    const float cheek = Ellipse(x, v, 0.7334f, 0.6450f, 0.100f, 0.054f);
    Blend(c, blush, r.blushIntensity * 0.66f * std::exp(-cheek * cheek * 1.25f));
    for (int k = -1; k <= 1; ++k) {
      const float cu = 0.7334f + 0.020f * (float)k, cv = 0.6455f - 0.002f * (float)k;
      const glm::vec2 a(cu - 0.0055f, cv + 0.0115f), b(cu + 0.0055f, cv - 0.0115f);
      const float along = glm::dot(glm::vec2(x, v) - a, b - a) / glm::dot(b - a, b - a);
      Blend(c, glm::mix(blush, blush * Color(0.92f, 0.58f, 0.60f), 0.6f),
            r.blushIntensity * 0.50f * Gauss(along, 0.5f, 0.45f) *
                Fade(0.0004f, 0.0004f + 3.0f * px, SegmentDistance({x, v}, a, b)));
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
    const float ex = x - 0.6695f, ey = v - 0.4879f;
    const float ry = ey < 0 ? 0.0688f : 0.0714f;
    const float q = std::pow(std::pow(std::abs(ex) / 0.10225f, 2.0f / 0.86f) +
                             std::pow(std::abs(ey) / ry, 2.0f / 0.84f), 0.425f);
    Blend(c, warmShade, 0.40f * Fade(1.0f, 1.48f, q) * Fade(-0.04f, 0.06f, ey)); // socket
    const float outer = Smooth(-0.09f, 0.09f, ex);
    if (ey < 0.02f) {
      const float width = (0.020f + 0.075f * liner) * glm::mix(0.50f, 1.25f, outer);
      const float upper = Fade(-0.034f, 0.020f, ey);
      Blend(c, crease, (0.30f + 0.30f * liner) * upper * Fade(1.0f, 1.0f + 3.2f * width, q));
      Blend(c, lash, (0.55f + 0.45f * liner) * upper * Fade(1.0f + 0.35f * width, 1.0f + 1.15f * width, q));
    }
    if (ey > 0.0f) { // lower lid, stronger towards the outer corner
      const float a = Smooth(0.020f, 0.060f, ey) * glm::mix(0.22f, 0.80f, outer);
      Blend(c, glm::mix(crease, blush, 0.30f), a * (0.45f + 0.3f * liner) * Fade(1.005f, 1.060f, q));
    }
    const float ct = (x - 0.6720f) / 0.084f; // double eyelid: thins out at both ends
    if (std::abs(ct) < 1.0f) {
      const float body = 1.0f - ct * ct;
      const float d = std::abs(v - (0.3940f + 0.028f * ct * ct));
      Blend(c, crease, 0.62f * std::pow(body, 0.8f) * Fade(0.0014f * body, 0.0014f * body + 2.6f * px, d));
      Blend(c, warmShade, 0.22f * body * Gauss(v, 0.4000f + 0.028f * ct * ct, 0.010f)); // soft fold below
    }

    // Eyebrow: parabola through its three landmarks, soft inside, tapered outside.
    const float bt = (x - 0.5785f) / (0.7781f - 0.5785f);
    if (bt > -0.06f && bt < 1.05f) {
      const float a = 0.5785f, m = 0.6600f, b = 0.7781f;
      const float curve = 0.3390f * (x - m) * (x - b) / ((a - m) * (a - b)) +
                          0.3230f * (x - a) * (x - b) / ((m - a) * (m - b)) +
                          0.3420f * (x - a) * (x - m) / ((b - a) * (b - m));
      const float centre = curve - 0.016f * browAngle * (bt - 0.45f) * 2.0f;
      const float width = 0.0088f * (1.0f + 0.55f * browThickness) *
                          std::sqrt(Smooth(-0.06f, 0.20f, bt)) * (1.0f - 0.90f * Smooth(0.32f, 1.0f, bt));
      const float ends = glm::mix(0.52f, 1.0f, Smooth(0.0f, 0.26f, bt)) * Smooth(-0.05f, 0.04f, bt) *
                         Fade(0.93f, 1.02f, bt);
      const float hairs = 0.88f + 0.12f * Noise(x + 0.9f * (v - centre), 190, 41); // slanted strokes
      const float feather = px * glm::mix(3.6f, 2.0f, Smooth(0.0f, 0.35f, bt));
      Blend(c, brow, 0.92f * ends * hairs *
                         Fade(std::max(0.0f, width - feather), width + feather, std::abs(v - centre)));
    }

    // Nose: a breath of peach on one side of the tip, a hint of light on the other.
    const float nose = Ellipse(u, v, 0.5105f, 0.6370f, 0.0125f, 0.0090f);
    Blend(c, peach, 0.42f * std::exp(-nose * nose));
    Blend(c, peach, 0.16f * Gauss(u, 0.5165f, 0.0100f) * Gauss(v, 0.605f, 0.030f));
    Blend(c, warmWhite, 0.16f * Gauss(u, 0.4985f, 0.0055f) * Gauss(v, 0.580f, 0.034f));
    Blend(c, warmWhite, 0.55f * std::exp(-std::pow(Ellipse(u, v, 0.4970f, 0.6225f, 0.0040f, 0.0048f), 2.0f)));

    // Lips: coral gathered in the middle, a thin rose line, a small gloss.
    const float mt = (x - 0.5f) / 0.0662f;
    if (mt < 1.6f) {
      const float line = 0.7652f - 0.0069f * std::min(1.6f, mt * mt) - 0.0022f * Smooth(0.75f, 1.15f, mt);
      const float tint = (0.10f + 0.85f * r.lipTint) * std::exp(-mt * mt * 2.1f);
      Blend(c, lip, tint * (v < line ? 0.62f * Gauss(v, line, 0.0085f) : 0.95f * Gauss(v, line + 0.003f, 0.0145f)));
      const float width = 0.0015f * (1.0f - 0.65f * std::min(1.0f, mt * mt));
      const float weight = glm::mix(0.78f, 0.46f, Smooth(0.15f, 0.95f, mt)) * Fade(0.90f, 1.10f, mt);
      Blend(c, lipLine, weight * Fade(width, width + 2.6f * px, std::abs(v - line)));
      Blend(c, peach, 0.40f * std::exp(-std::pow(Ellipse(x, v, 0.5700f, 0.7560f, 0.0075f, 0.0060f), 2.0f))); // corner
      Blend(c, warmShade, 0.34f * std::exp(-std::pow(Ellipse(x, v, 0.5f, 0.7960f, 0.026f, 0.0060f), 2.0f)));
      Blend(c, warmWhite, (0.20f + 0.60f * r.lipTint) *
            std::exp(-std::pow(Ellipse(u, v, 0.4950f, 0.7755f, 0.0085f, 0.0020f), 2.0f)));
    }
    return c;
  });
}

// How the eye surface was fitted to the opening of the lids.
struct EyeLook {
  float scale = 1.0f, iris = 1.0f;
  float lidDrop = 0.0f; // in texture heights of the plain eye
};
Image PaintEye(const CharacterRecipe &r, const Color &primary, const Color &secondary, const EyeLook &look) {
  const Color rich = Saturate(primary, 1.15f), white(1.0f);
  const Color limbal = glm::mix(rich * 0.34f, Color(0.10f, 0.06f, 0.14f), 0.25f);
  // The top of the iris sits under the lid, so no white shows above it.
  const float cx = 0.50f, cy = 0.505f, rx = 0.305f, ry = 0.350f;
  const auto star = [](float u, float v, float cu, float cv, float size) {
    const float d = std::sqrt(std::abs(u - cu) / size) + std::sqrt(std::abs(v - cv) / size);
    return Fade(0.86f, 1.08f, d);
  };
  return Paint(512, [&](float u, float v) {
    const float side = std::abs(u - 0.5f);
    float lidU = u, lidV = v; // on the plain eye, with its lid in the usual place
    if (look.scale != 1.0f || look.iris != 1.0f || look.lidDrop != 0.0f) {
      lidU = 0.5f + (u - 0.5f) * look.scale;
      v = 0.5f + (v - 0.5f) * look.scale;
      lidV = v - look.lidDrop;
      u = cx + (lidU - cx) / look.iris;
      v = cy + (v - cy) / look.iris;
    }
    Color c(0.982f, 0.978f, 0.985f);
    Blend(c, Color(0.80f, 0.80f, 0.89f), 0.55f * Smooth(0.24f, 0.52f, side));      // round eyeball
    Blend(c, Color(0.93f, 0.78f, 0.79f), 0.28f * Smooth(0.38f, 0.50f, side));      // warm corners
    const float q = Ellipse(u, v, cx, cy, rx, ry);
    Blend(c, glm::mix(Color(0.72f, 0.72f, 0.84f), primary, 0.25f), 0.30f * Fade(0.98f, 1.16f, q));
    if (q < 1.05f) {
      const float t = (v - (cy - ry)) / (2.0f * ry), angle = std::atan2(v - cy, u - cx);
      const float low = Smooth(-0.10f, 0.95f, std::sin(angle)); // 1 at the bottom
      Color iris = rich * 0.34f;
      Blend(iris, rich, Smooth(0.10f, 0.52f, t));
      Blend(iris, secondary, 0.80f * Smooth(0.50f, 0.95f, t));
      // Silky fibers from the pupil to the rim.
      const float a = angle / (2 * kPi) + 0.5f;
      const float fiber = 0.40f * Noise(a, 58, 5) + 0.35f * Noise(a, 132, 9) + 0.25f * Noise(a, 230, 13);
      const float ring = Smooth(0.30f, 0.52f, q) * Fade(0.80f, 0.97f, q);
      iris *= 1.0f + 0.34f * (fiber - 0.5f) * ring;
      Blend(iris, glm::mix(secondary, white, 0.20f),
            0.34f * Smooth(0.58f, 0.86f, fiber) * ring * glm::mix(0.35f, 1.0f, low));
      // Light gathering in the lower half, like through a gem.
      Blend(iris, glm::mix(secondary, white, 0.42f), 0.66f * low * low * Gauss(q, 0.68f, 0.17f));
      Blend(iris, limbal, 0.86f * Smooth(0.80f, 0.98f, q));
      Blend(iris, glm::mix(rich, secondary, 0.65f), 0.34f * Gauss(q, 0.835f, 0.045f) * glm::mix(0.30f, 1.0f, low));
      float pupil = Ellipse(u, v, cx, cy - 0.002f, 0.098f, 0.132f);
      if (r.pupil == "slit") { // a lens with pointed ends, like a cat's
        const float along = (v - cy) / 0.200f, body = 1.0f - along * along;
        pupil = body > 0.02f ? std::abs(u - cx) / (0.052f * body) : 9.0f;
      }
      Blend(iris, rich * 0.34f, 0.62f * Fade(0.85f, 1.45f, pupil));
      Blend(iris, glm::mix(rich, secondary, 0.55f), 0.36f * Gauss(pupil, 1.42f, 0.20f) * glm::mix(0.35f, 1.0f, low));
      Blend(iris, limbal * 0.42f, Disc(pupil, 0.10f));
      Blend(c, iris, Fade(0.975f, 1.015f, q));
    }
    // Cast shadow of the upper lid over the white and the iris: a soft grade
    // with a slightly denser core right below the lashes.
    const float lid = lidV - 0.20f * (lidU - 0.5f) * (lidU - 0.5f);
    c *= glm::mix(Color(1.0f), Color(0.66f, 0.63f, 0.78f), 0.88f * Fade(0.13f, 0.40f, lid));
    c *= glm::mix(Color(1.0f), Color(0.74f, 0.69f, 0.76f), 0.70f * Fade(0.12f, 0.27f, lid));

    // Catchlights sit on the cornea, above the shadow.
    const float crescent = Disc(Ellipse(u, v, 0.590f, 0.640f, 0.108f, 0.118f), 0.24f) *
                           (1.0f - Disc(Ellipse(u, v, 0.560f, 0.605f, 0.108f, 0.118f), 0.24f));
    const Color glow = glm::mix(secondary, white, 0.68f);
    if (r.eyeStyle == "classic") {
      Blend(c, glow, 0.55f * crescent);
      Blend(c, white, 0.98f * Disc(Ellipse(u, v, 0.405f, 0.372f, 0.058f, 0.072f), 0.06f));
      Blend(c, white, 0.88f * Disc(Ellipse(u, v, 0.606f, 0.634f, 0.021f, 0.025f), 0.14f));
    } else if (r.eyeStyle == "soft") {
      Blend(c, glow, 0.60f * crescent);
      Blend(c, white, 0.30f * Fade(0.6f, 1.6f, Ellipse(u, v, 0.412f, 0.380f, 0.070f, 0.074f)));
      Blend(c, white, 0.96f * Disc(Ellipse(u, v, 0.412f, 0.380f, 0.060f, 0.066f), 0.22f));
      Blend(c, white, 0.62f * Disc(Ellipse(u, v, 0.604f, 0.640f, 0.026f, 0.026f), 0.36f));
    } else {
      Blend(c, glow, 0.62f * crescent);
      Blend(c, white, 0.98f * Disc(Ellipse(u, v, 0.402f, 0.372f, 0.056f, 0.070f), 0.06f));
      Blend(c, white, 0.80f * Disc(Ellipse(u, v, 0.452f, 0.462f, 0.013f, 0.016f), 0.16f));
      Blend(c, white, 0.96f * star(u, v, 0.622f, 0.420f, 0.050f));
      Blend(c, white, 0.90f * star(u, v, 0.398f, 0.640f, 0.034f));
      Blend(c, white, 0.85f * star(u, v, 0.512f, 0.738f, 0.026f));
    }
    return c;
  });
}

// The character's left eye; with a color of its own, the right one beside it.
bool TwoEyeColors(const Palette &pal) { return pal.c.count("eyePrimaryRight") || pal.c.count("eyeSecondaryRight"); }
Image PaintEyes(const CharacterRecipe &r, const Palette &pal, const EyeLook &look) {
  const Image left = PaintEye(r, pal["eyePrimary"], pal["eyeSecondary"], look);
  if (!TwoEyeColors(pal))
    return left;
  const Image right = PaintEye(r, pal.Or("eyePrimaryRight", pal["eyePrimary"]),
                               pal.Or("eyeSecondaryRight", pal["eyeSecondary"]), look);
  const size_t row = (size_t)left.width * 3;
  Image both{left.width * 2, left.height, {}};
  for (int y = 0; y < left.height; ++y)
    for (const Image *eye : {&left, &right})
      both.rgb.insert(both.rgb.end(), eye->rgb.begin() + (long)((size_t)y * row),
                      eye->rgb.begin() + (long)((size_t)(y + 1) * row));
  return both;
}

Image PaintHair(const Palette &pal) {
  const Color root = pal["hairRoot"], tip = pal["hairTip"], warmWhite(1.0f, 0.975f, 0.945f);
  const Color mid = glm::mix(root, tip, 0.55f) * 1.08f + Color(0.012f);
  const Color ends = tip * Color(1.13f, 1.07f, 1.02f) + Color(0.022f, 0.014f, 0.006f);
  const Color light = glm::mix(tip, warmWhite, 0.30f);
  const Color groove = glm::mix(root, tip, 0.25f) * Color(0.70f, 0.66f, 0.74f);
  return Paint(512, [&](float u, float v) { // seamless in u: back hair repeats it
    const float w = u + 0.0045f * std::sin(2 * kPi * (1.1f * v + u)) + 0.002f * std::sin(2 * kPi * (2.3f * v + 3.0f * u));
    // Strands at four scales; the finer ones also come and go along their length.
    const float lock = Noise(w, 11, 21), broad = Noise2(w, 0.5f * v, 27, 3, 22);
    const float fine = Noise2(w, 0.5f * v, 74, 5, 23), silk = Noise2(w, 0.5f * v, 150, 7, 24);
    const float strand = 0.30f * lock + 0.30f * broad + 0.25f * fine + 0.15f * silk;

    const float t = v + 0.10f * (lock - 0.5f) * Smooth(0.0f, 0.3f, v);
    Color c = root;
    Blend(c, mid, Smooth(0.05f, 0.50f, t));
    Blend(c, tip, Smooth(0.42f, 0.82f, t));
    Blend(c, ends, Smooth(0.76f, 1.0f, t));
    c *= 0.86f + 0.28f * strand;
    Blend(c, groove, 0.30f * Smooth(0.60f, 0.95f, 1.0f - broad));
    Blend(c, groove, 0.24f * Smooth(0.58f, 0.95f, 1.0f - fine));
    Blend(c, light, 0.15f * Smooth(0.55f, 0.95f, fine) + 0.10f * Smooth(0.60f, 0.95f, silk));
    c *= 1.0f - 0.20f * Fade(0.0f, 0.10f, v); // scalp

    // Angel ring: a wide tinted halo, then a thin shimmer carried by the strands.
    const float centre = 0.308f + 0.016f * std::cos(4 * kPi * u) + 0.010f * std::sin(6 * kPi * u + 1.0f) +
                         0.014f * (lock - 0.5f);
    Blend(c, glm::mix(tip, warmWhite, 0.50f), (0.20f + 0.10f * broad) * Gauss(v, centre, 0.066f));
    const float threads = Smooth(0.36f, 0.70f, 0.40f * broad + 0.35f * fine + 0.25f * silk);
    const float shimmer = Gauss(v, centre + 0.030f * (fine - 0.5f), 0.016f + 0.022f * broad);
    Blend(c, glm::mix(tip, warmWhite, 0.72f), 0.44f * threads * shimmer);
    return c;
  });
}

// Islands: torso 0.02..0.48 (front centre 0.25), arm 0.52..0.72, leg 0.76..0.98.
Image PaintSkin(const Palette &pal) {
  const Color skin = pal["skin"], shade = SkinShade(skin), blush = pal["blush"];
  return Paint(512, [&](float u, float v) {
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

// Woven cloth: crossing threads of uneven thickness, a fine tooth and a slow
// mottling that keeps large areas from looking like flat plastic.
float Weave(float u, float v) {
  const int x = (int)(u * 512.0f), y = (int)(v * 512.0f);
  return 1.0f + 0.026f * (((x / 2 + y / 2) & 1) ? 0.5f : -0.5f) + 0.034f * (Hash(x, y) - 0.5f) +
         0.028f * (Noise2(u, v, 170, 30, 51) - 0.5f) + 0.024f * (Noise2(u, v, 30, 170, 52) - 0.5f) +
         0.026f * (Noise2(u, v, 19, 19, 53) - 0.5f);
}

// `light` below 1 darkens with a cool, saturated shadow instead of plain grey.
Color Shaded(const Color &c, float light) {
  return light >= 1.0f ? c * light : c * (Color(1.0f) - (1.0f - light) * Color(1.02f, 1.07f, 0.88f));
}

// Soft folds hanging down: valleys darken, ridges catch a little light. `s`
// runs once around the garment, seamless.
float Drape(float s, float v, int folds, int seed) {
  const float n = Noise2(s + 0.012f * std::sin(2 * kPi * (1.3f * v + s)), 0.5f * v, folds, 3, seed);
  return 0.05f * Smooth(0.55f, 0.95f, n) - 0.17f * Smooth(0.50f, 0.98f, 1.0f - n);
}
// Bunched cloth at elbows, knees and the waist: short sideways creases.
float Creases(float s, float v, int seed) {
  const float n = Noise2(s, v + 0.018f * std::sin(2 * kPi * s) + 0.010f * std::sin(4 * kPi * s + 1.7f), 4, 23, seed);
  return 0.04f * Smooth(0.55f, 0.95f, n) - 0.17f * Smooth(0.48f, 0.95f, 1.0f - n);
}

// A dashed seam: `d` is the distance to it, `along` counts stitches.
float Stitch(float d, float along) {
  const float dash = std::abs(along - std::floor(along) - 0.5f);
  return Fade(0.0010f, 0.0034f, std::abs(d)) * Fade(0.24f, 0.42f, dash);
}

// Mixes dyes: complementary colors keep their chroma instead of turning to mud.
Color DyeMix(const Color &a, const Color &b, float t) {
  const Color c = glm::mix(a, b, t);
  const float want = glm::mix(glm::length(a - Color(Luma(a))), glm::length(b - Color(Luma(b))), t);
  const float have = glm::length(c - Color(Luma(c)));
  return Saturate(c, std::clamp(want / (have + 0.02f), 1.0f, 1.55f));
}

// `s` runs once around the garment island, which is `width` of the texture
// wide; the pattern repeats `cu` times over it and `cv` times over v.
Color Fabric(const std::string &pattern, const Color &main, const Color &second, float s, float v,
             float width, float cu, float cv) {
  const auto line = [](float x, float centre, float half, float soft) {
    return Fade(half - soft, half + soft, std::abs(x - std::floor(x) - centre));
  };
  const float su = 1.1f * cu / (512.0f * width), sv = 1.1f * cv / 512.0f;
  Color c = main;
  if (pattern == "plaid") {
    const Color deep = Saturate(Tone(main, 0.42f), 1.12f), accent = glm::mix(second, main, 0.20f);
    // Warp and weft are laid one after the other, so crossings get denser; the
    // twill lets the other thread through along diagonals.
    const int twill = ((int)(s * width * 512.0f) + (int)(v * 512.0f)) & 3;
    for (const bool weft : {false, true}) {
      const float t = weft ? v * cv : s * cu, soft = weft ? sv : su;
      const float over = ((twill < 2) == weft) ? 1.0f : 0.74f, w = weft ? 0.7f : 1.5f;
      Blend(c, deep, 0.50f * over * line(t, 0.5f, 0.23f, 0.035f + soft));
      Blend(c, accent, 0.46f * over * line(t, 0.5f, 0.026f * w, soft));
      Blend(c, accent, 0.20f * over * std::max(line(t, 0.36f, 0.012f * w, soft), line(t, 0.64f, 0.012f * w, soft)));
      Blend(c, deep, 0.36f * over * std::max(line(t, 0.08f, 0.022f, soft), line(t, 0.92f, 0.022f, soft)));
    }
  } else if (pattern == "stripe") {
    Blend(c, second, 0.78f * line(s * cu, 0.5f, 0.10f, su));
    Blend(c, Tone(main, 0.28f), 0.50f * line(s * cu, 0.24f, 0.035f, su));
  } else if (pattern == "gradient") { // brushed dye, uneven like watercolor
    const float t = v + 0.06f * (Noise2(s, v, 4, 4, 61) - 0.5f) + 0.025f * (Noise2(s, v, 11, 9, 62) - 0.5f);
    c = DyeMix(main, second, 0.66f * Smooth(0.16f, 1.06f, t));
  }
  return c;
}

// Islands of a body_cage garment: torso 0..0.60 (front centre 0.30), sleeve
// 0.63..0.80, trouser leg 0.83..1, all with v = 0 at the top and the hem at
// 0.9; plain details (cuffs, pockets, bands) in the strip below 0.915.
Image PaintGarment(const std::string &pattern, const Color &main, const Color &second,
                         bool skirt) {
  return Paint(512, [&](float u, float v) {
    Color c;
    float ao = 1.0f;
    if (skirt) { // waistband 0.01..0.08, sixteen pleats below, hem at 0.98
      if (v < 0.09f) {
        c = Tone(main, 0.10f);
        ao -= 0.20f * Smooth(0.050f, 0.088f, v) + 0.08f * Fade(0.008f, 0.030f, v);
        ao -= 0.11f * (Stitch(v - 0.022f, u * 84.0f) + Stitch(v - 0.066f, u * 84.0f));
      } else {
        c = Fabric(pattern, main, second, u, v, 1.0f, 16.0f, 5.0f);
        ao -= 0.24f * Fade(0.09f, 0.26f, v);
        const float p = u * 16.0f, pleat = p - std::floor(p), open = Smooth(0.10f, 0.40f, v);
        ao -= (0.27f + 0.08f * (Hash((int)p, 71) - 0.5f)) * Smooth(0.52f, 0.98f, pleat) * glm::mix(0.35f, 1.0f, open);
        ao += 0.06f * Gauss(pleat, 0.20f, 0.14f) * open;
        ao += 0.35f * Drape(u, v, 16, 72) * open;
        ao -= 0.11f * Stitch(v - 0.950f, u * 96.0f);
        ao -= 0.13f * Smooth(0.935f, 0.985f, v);
      }
    } else if (v > 0.910f) {
      c = pattern == "gradient" ? Fabric(pattern, main, second, u, 0.90f, 1, 1, 1) : main;
      c = Tone(c, 0.07f);
      ao -= 0.15f * Smooth(0.962f, 0.992f, v);
      ao -= 0.10f * Stitch(v - 0.930f, u * 90.0f);
    } else {
      if (u < 0.615f) {
        const float s = u / 0.60f, x = std::abs(u - 0.30f) / 0.30f; // x: 0 front, 0.5 side, 1 back
        c = Fabric(pattern, main, second, s, v, 0.60f, 11.0f, 8.0f);
        ao -= 0.13f * Gauss(x, 0.5f, 0.13f);
        ao -= 0.13f * Fade(0.01f, 0.11f, v);
        ao += Drape(s, v, 13, 73) * glm::mix(0.25f, 1.0f, Smooth(0.40f, 0.80f, v));
        ao += 0.75f * Creases(s, v, 74) * Gauss(v, 0.57f, 0.10f) * Smooth(0.10f, 0.45f, x);
        ao -= 0.05f * Fade(0.0015f, 0.0045f, std::abs(x - 0.5f)); // side seam
      } else if (u < 0.815f) {
        const float s = (u - 0.63f) / 0.17f;
        c = Fabric(pattern, main, second, s, v, 0.17f, 3.0f, 8.0f);
        ao -= 0.16f * Smooth(0.0f, 1.0f, -std::sin(2 * kPi * s));
        ao += 0.45f * Drape(s, v, 5, 75);
        ao += Creases(s, v, 76) * (Gauss(v, 0.46f, 0.10f) + 0.8f * Gauss(v, 0.80f, 0.07f));
      } else {
        const float s = (u - 0.83f) / 0.17f;
        c = Fabric(pattern, main, second, s, v, 0.17f, 3.0f, 8.0f);
        ao -= 0.16f * Smooth(0.0f, 1.0f, -std::sin(2 * kPi * s));
        ao += 0.60f * Drape(s, v, 5, 77);
        ao += Creases(s, v, 78) * (Gauss(v, 0.52f, 0.08f) + 0.8f * Gauss(v, 0.83f, 0.06f) + 0.6f * Fade(0.02f, 0.13f, v));
      }
      if (pattern == "gradient") // a thin tone-on-tone trim above the hem
        Blend(c, glm::mix(second, main, 0.30f), 0.42f * Fade(0.0022f, 0.0052f, std::abs(v - 0.842f)));
      ao -= 0.15f * Smooth(0.835f, 0.900f, v);
      ao -= 0.12f * Stitch(v - 0.868f, u * 90.0f);
    }
    return Shaded(c, ao) * Weave(u, v);
  });
}

// Atlas of anime_template_clothes.py: shirt, collar, tie, trim, lining, cord.
constexpr float kTieRect[4] = {0.51f, 0.26f, 0.99f, 0.49f};

Image PaintTopAccent(const Palette &pal) {
  const Color second = pal["topSecondary"], tie = pal["accessory"], lining = Tone(pal["topPrimary"], 0.34f);
  return Paint(512, [&](float u, float v) {
    Color c;
    float ao = 1.0f;
    if (v < 0.50f && u < 0.50f) { // shirt front, centre at 0.25
      c = second;
      ao -= 0.14f * Smooth(0.08f, 0.24f, std::abs(u - 0.25f));
      ao -= 0.11f * Fade(0.0010f, 0.0038f, std::abs(u - 0.272f)); // placket
      ao -= 0.09f * Stitch(u - 0.232f, v * 90.0f);
      ao -= 0.12f * Fade(0.01f, 0.13f, v);
      ao += 0.60f * Drape(2.0f * u, 2.0f * v, 9, 81);
    } else if (v < 0.25f) { // collar
      c = second;
      ao -= 0.13f * Smooth(0.16f, 0.245f, v) + 0.06f * Fade(0.0f, 0.05f, v);
      ao -= 0.11f * Stitch(v - 0.205f, u * 90.0f);
    } else if (v < 0.50f) { // tie: matte satin
      c = tie;
      const float t = (v - 0.26f) / 0.23f;
      ao -= 0.18f * Fade(0.0f, 0.38f, t) + 0.09f * Smooth(0.86f, 1.0f, t);
      Blend(c, glm::mix(tie, Color(1.0f, 0.97f, 0.94f), 0.35f), 0.32f * Gauss(t, 0.60f, 0.20f));
      ao += 0.45f * Drape(2.0f * u, 2.0f * v, 9, 82);
    } else if (v < 0.75f) { // trim
      c = Tone(second, 0.05f);
      const float t = (v - 0.51f) / 0.23f;
      ao -= 0.15f * Smooth(0.26f, 0.50f, std::abs(t - 0.5f));
      ao -= 0.09f * (Stitch(v - 0.545f, u * 90.0f) + Stitch(v - 0.705f, u * 90.0f));
    } else if (u < 0.50f) {
      c = lining;
      ao -= 0.18f * Fade(0.77f, 0.92f, v);
      ao += 0.50f * Drape(2.0f * u, 2.0f * v, 9, 83);
    } else { // cord
      c = glm::mix(second, Color(0.93f, 0.90f, 0.84f), 0.35f);
      ao -= 0.12f * (0.5f + 0.5f * std::sin(2 * kPi * (u + v) * 40.0f));
    }
    return Shaded(c, ao) * Weave(u, v);
  });
}

// Upper 0..0.70 (u = 0 instep, v = shaft to toe), sole 0.72..1 x 0..0.5,
// straps 0.72..1 x 0.5..0.7.
Image PaintShoes(const Palette &pal) {
  const Color main = pal["shoes"], sole = Luma(main) > 0.60f ? Tone(main, 0.16f) : Tone(main, 0.30f);
  return Paint(512, [&](float u, float v) {
    Color c = main;
    float ao = 1.0f;
    if (u < 0.71f) {
      const float s = u / 0.70f, a = std::cos(2 * kPi * s); // 1 instep, -1 sole side
      ao -= 0.25f * Smooth(0.1f, 1.0f, -a);
      ao -= 0.22f * Fade(0.0f, 0.11f, v);
      ao -= 0.12f * Stitch(v - 0.030f, u * 80.0f);
      ao -= 0.12f * Fade(0.0014f, 0.0044f, std::abs(v - 0.80f)) * Smooth(-0.4f, 0.0f, a); // toe cap
      ao -= 0.10f * Stitch(v - 0.815f, u * 80.0f) * Smooth(-0.4f, 0.0f, a);
      ao += 0.60f * Creases(s, v, 91) * (Gauss(v, 0.70f, 0.07f) + 0.5f * Gauss(v, 0.40f, 0.12f)); // worn-in folds
      Blend(c, Color(1.0f, 0.975f, 0.95f), 0.17f * Smooth(0.35f, 1.0f, a) * Gauss(v, 0.90f, 0.055f)); // toe
      Blend(c, Color(1.0f, 0.975f, 0.95f), 0.06f * Smooth(0.35f, 1.0f, a) * Gauss(v, 0.52f, 0.120f));
    } else if (v < 0.50f) {
      c = sole;
      ao -= 0.12f * Fade(0.0020f, 0.0050f, std::abs(v - 0.16f));
      ao -= 0.10f * Smooth(0.30f, 0.48f, v);
    } else {
      c = Tone(main, 0.18f);
    }
    ao += 0.040f * (Noise2(u, v, 128, 128, 92) - 0.5f) + 0.045f * (Noise2(u, v, 17, 17, 93) - 0.5f); // leather
    return Shaded(c, ao);
  });
}

Image PaintAccessory(const std::string &part, const Palette &pal) {
  const Color main = pal["accessory"];
  const bool ears = part == "cat_ears", fins = part == "fin_ears",
             hard = fins || part == "glasses" || part == "headphones";
  const Color light = pal["topSecondary"];
  // Fur ears look best in the hair's own hue; the recess (u > 0.5) is pink.
  const Color inner = glm::mix(pal["blush"], Color(1.0f, 0.90f, 0.88f), 0.35f);
  return Paint(512, [&](float u, float v) {
    Color c = main;
    float ao = 1.0f;
    if (ears) {
      const float x = std::abs(u - 0.77f);
      Blend(c, inner, Fade(0.12f, 0.20f, x) * Fade(0.76f, 0.96f, v));
      ao -= 0.16f * Fade(0.0f, 0.25f, v);
      ao += 0.13f * (Noise2(u, v, 90, 9, 31) - 0.5f) + 0.07f * (Noise2(u, v, 180, 16, 32) - 0.5f);
      return Shaded(c, ao);
    }
    if (fins) { // u runs around the band: a glowing strip along both faces, framed by a thin line
      const float across = std::abs(std::cos(u * 2.0f * kPi));
      Blend(c, light, 0.90f * Gauss(across, 0.56f, 0.055f));
      Blend(c, light, Fade(0.24f, 0.34f, across));
      Blend(c, Color(1.0f), 0.55f * Fade(0.02f, 0.20f, across));
      return c;
    }
    Blend(c, Color(1.0f, 0.985f, 0.97f), (hard ? 0.28f : 0.09f) * Gauss(std::fmod(u + 0.25f, 1.0f), 0.5f, 0.12f));
    ao -= (hard ? 0.16f : 0.20f) * Smooth(0.30f, 0.50f, std::abs(v - 0.5f));
    if (!hard) {
      ao += Drape(u, v, 9, 33);
      ao -= 0.09f * (Stitch(v - 0.045f, u * 90.0f) + Stitch(v - 0.955f, u * 90.0f));
      return Shaded(c, ao) * Weave(u, v);
    }
    return Shaded(c, ao);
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
constexpr float kChin = 1.370f, kEyeY = 0.0970f;
glm::vec3 EyeMorph(const glm::vec3 &p, const std::map<std::string, float> &face, float eyeX) {
  if (p.z < 0.015f)
    return glm::vec3(0.0f);
  const float x = std::abs(p.x) - eyeX, y = p.y - kChin - kEyeY;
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

// Distance of the eyes from the middle of the plain face.
float EyeX(const std::vector<SkeletonBone> &skeleton) {
  for (const SkeletonBone &b : skeleton)
    if (b.name == "LeftEye")
      return std::round(b.bindPosition.x * 1e4f) / 1e4f;
  return 0.0365f;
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
    eyeX_ = EyeX(bones);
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
      d += EyeMorph(p, r.faceMorphs, eyeX_);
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
  float hip_ = 0.0f, eyeX_ = 0.0f;
};

// ------------------------------------------------------------------ mesh
struct Expression {
  std::vector<glm::vec3> positions, normals;
};
struct Surface { // one output material
  const char *material;
  const char *texture; // file suffix
  bool doubleSided;
  double roughness;
  std::vector<gltf::Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<Expression> expressions; // aligned with the template's list
  std::vector<glm::vec3> neutral;      // positions before any morph
  std::vector<glm::vec2> head;         // place on the surface of HeadCurves; row -1 = none
};

std::vector<Surface> MakeSurfaces() {
  std::vector<Surface> out;
  const auto add = [&](const char *material, const char *texture, bool doubleSided, double roughness) {
    out.push_back({material, texture, doubleSided, roughness, {}, {}, {}, {}, {}});
  };
  add("Face", "face", false, 0.92);
  add("Eyes", "eyes", false, 0.45);
  add("Skin", "skin", false, 0.92);
  add("Hair", "hair", true, 0.88);
  add("Top", "top", true, 0.95);
  add("TopAccent", "top_accent", true, 0.92);
  add("Bottom", "bottom", true, 0.95);
  add("Shoes", "shoes", false, 0.45);
  add("Accessory", "accessory", true, 0.45);
  return out;
}

float MorphWeight(const CharacterRecipe &r, const std::string &id) {
  if (const auto it = r.bodyMorphs.find(id); it != r.bodyMorphs.end())
    return it->second;
  const auto it = r.faceMorphs.find(id);
  return it == r.faceMorphs.end() ? 0.0f : it->second;
}

// Opaque shorts worn under every skirt: the hip and thigh part of the slim
// pants (waist hidden by the skirt, hem above the skirt's), in the plain dark
// lining swatch of the TopAccent texture.
gltf::Model UnderSkirtShorts(const gltf::Model &pants) {
  constexpr float kHem = 0.645f, kWaist = 0.930f;
  constexpr glm::vec4 kLining{0.04f, 0.93f, 0.46f, 0.98f};
  gltf::Model out = pants;
  out.indices.clear();
  out.parts.clear();
  for (const gltf::Part &part : pants.parts) {
    if (part.name != "Bottom")
      continue;
    gltf::Part shorts = part;
    shorts.name = "TopAccent";
    shorts.indexOffset = (uint32_t)out.indices.size();
    for (uint32_t k = part.indexOffset; k + 2 < part.indexOffset + part.indexCount; k += 3) {
      const uint32_t *t = &pants.indices[k];
      if (std::all_of(t, t + 3, [&](uint32_t i) {
            const float y = pants.vertices[i].pos.y;
            return y > kHem && y < kWaist;
          }))
        out.indices.insert(out.indices.end(), t, t + 3);
    }
    shorts.indexCount = (uint32_t)out.indices.size() - shorts.indexOffset;
    out.parts.push_back(std::move(shorts));
  }
  for (gltf::Vertex &v : out.vertices) {
    const glm::vec2 uv = glm::clamp(v.uv, 0.0f, 1.0f);
    v.uv = {glm::mix(kLining.x, kLining.z, uv.x), glm::mix(kLining.y, kLining.w, uv.y)};
  }
  return out;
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
  const auto places = std::find_if(model.morphTargets.begin(), model.morphTargets.end(),
                                   [](const gltf::MorphTarget &t) { return t.name == "_head"; });
  const float eyeX = EyeX(model.skeleton);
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
        s.neutral.push_back(base);
        const glm::vec3 place = places == model.morphTargets.end() ? glm::vec3(0.0f) : places->positionDeltas[i];
        s.head.push_back(place.z > 0.5f ? glm::vec2(place) : glm::vec2(0.0f, -1.0f));
        for (size_t e = 0; e < targets.size(); ++e) {
          glm::vec3 dp(0.0f), dn(0.0f);
          if (targets[e]) {
            dp = targets[e]->positionDeltas[i];
            dn = targets[e]->normalDeltas[i];
          }
          if (dp != glm::vec3(0.0f)) {
            // The lid has to travel across the reshaped eye.
            if (expressions[e] == "blink")
              dp += EyeMorph(base + dp, recipe.faceMorphs, eyeX) - EyeMorph(base, recipe.faceMorphs, eyeX);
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
                          {{"baseColorTexture", {{"index", m}}}, {"metallicFactor", 0.0}, {"roughnessFactor", s.roughness}}}});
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

// Spots on the neutral base mesh; each is tied to the nearest vertex and
// follows it through the morphs.
struct SurfaceMark {
  const char *name;
  const char *material;
  glm::vec3 at;
};
constexpr SurfaceMark kSurfaceMarks[] = {
    {"head_top", "Face", {0.0f, 1.615f, -0.010f}},  {"forehead", "Face", {0.0f, 1.525f, 0.086f}},
    {"brow_l", "Face", {0.036f, 1.500f, 0.080f}},   {"eye_l", "Eyes", {0.0365f, 1.467f, 0.074f}},
    {"nose_bridge", "Face", {0.0f, 1.460f, 0.089f}}, {"nose_tip", "Face", {0.0f, 1.432f, 0.099f}},
    {"cheek_l", "Face", {0.048f, 1.425f, 0.066f}},  {"mouth", "Face", {0.0f, 1.4025f, 0.088f}},
    {"mouth_corner_l", "Face", {0.016f, 1.4035f, 0.084f}},
    {"chin", "Face", {0.0f, 1.378f, 0.084f}},       {"jaw_l", "Face", {0.060f, 1.400f, 0.020f}},
    {"ear_l", "Face", {0.092f, 1.4675f, -0.022f}},
    {"chest_l", "Skin", {0.060f, 1.172f, 0.100f}},  {"belly", "Skin", {0.0f, 1.000f, 0.090f}},
    {"waist_l", "Skin", {0.110f, 1.045f, 0.0f}},    {"hip_l", "Skin", {0.150f, 0.905f, 0.0f}},
    {"buttock_l", "Skin", {0.070f, 0.880f, -0.110f}}, {"back", "Skin", {0.0f, 1.180f, -0.090f}}};
// Inside the limbs, between two joints: natural centers for thickness.
struct LimbMark {
  const char *name, *from, *to;
  float t;
};
constexpr LimbMark kLimbMarks[] = {
    {"neck", "Neck", "Head", 0.5f},
    {"shoulder_l", "LeftArm", "LeftForeArm", 0.0f}, {"upper_arm_l", "LeftArm", "LeftForeArm", 0.5f},
    {"elbow_l", "LeftForeArm", "LeftHand", 0.0f},   {"forearm_l", "LeftForeArm", "LeftHand", 0.5f},
    {"hand_l", "LeftForeArm", "LeftHand", 1.0f},    {"thigh_l", "LeftUpLeg", "LeftLeg", 0.5f},
    {"knee_l", "LeftLeg", "LeftFoot", 0.0f},        {"calf_l", "LeftLeg", "LeftFoot", 0.4f},
    {"foot_l", "LeftLeg", "LeftFoot", 1.0f}};

struct Geometry {
  std::vector<Surface> surfaces;
  std::vector<SkeletonBone> skeleton;
  Landmarks landmarks;
  SculptReport sculpt;
  EyeLook eyes;
};

// The bare face as it is now; `skin` gets the triangles of the face.
FaceShape MeasureSurfaces(const std::vector<Surface> &surfaces, std::vector<glm::vec3> *skin = nullptr) {
  PreviewMesh mesh;
  for (const Surface &s : surfaces) {
    const std::string name = s.material;
    if (name != "Face" && name != "Eyes")
      continue;
    raster::Part part;
    part.first = (uint32_t)mesh.positions.size();
    part.count = (uint32_t)s.indices.size();
    for (uint32_t i : s.indices) {
      mesh.positions.push_back(s.vertices[i].pos);
      mesh.vertices.push_back(i);
      if (skin && name == "Face")
        skin->push_back(s.vertices[i].pos);
    }
    mesh.parts.push_back(part);
    mesh.partNames.push_back(name);
  }
  FaceShape shape;
  std::string why;
  if (!MeasureFace(mesh, 0.0f, shape, why))
    Fail("the face cannot be measured: " + why);
  return shape;
}

// The rows of the head from the edge of the jaw (0) to the top of the neck (3)
// and one below it, each once around. Empty for another kind of head.
constexpr float kChinRows[] = {0.9267f, 0.9369f, 0.9471f, 0.9556f, 0.9675f};

std::array<std::vector<uint32_t>, 5> ChinRows(const Surface &face) {
  std::array<std::vector<uint32_t>, 5> rows;
  for (uint32_t i = 0; i < face.vertices.size(); ++i)
    for (int k = 0; k < 5; ++k)
      if (std::abs(face.vertices[i].uv.y - kChinRows[k]) < 0.0012f)
        rows[k].push_back(i);
  for (auto &row : rows) {
    std::sort(row.begin(), row.end(), [&](uint32_t a, uint32_t b) { return face.vertices[a].uv.x < face.vertices[b].uv.x; });
    if (row.size() != rows[0].size())
      return {};
  }
  return rows;
}

// The columns there are narrow and uneven: without this the shade under the
// chin has a frayed edge.
void SmoothChinNormals(Surface &face) {
  for (const auto &row : ChinRows(face)) {
    for (int pass = 0; pass < 4; ++pass) {
      std::vector<glm::vec3> n;
      for (uint32_t i : row)
        n.push_back(face.vertices[i].normal);
      for (size_t i = 1; i + 1 < row.size(); ++i)
        if (const glm::vec3 sum = n[i - 1] + 2.0f * n[i] + n[i + 1]; glm::length(sum) > 1e-3f)
          face.vertices[row[i]].normal = glm::normalize(sum);
    }
  }
}

// Pulls the skin under the chin straight between the edge of the jaw and the
// top of the neck, which moves up to `under`. The rows of the mesh there are
// known by their texture height (face_uv in build_anime_template.py). The neck
// takes its width back from `before` the face was fitted: it has to cover the
// neck of the body.
std::vector<std::pair<glm::vec3, glm::vec3>> StraightChin(const Surface &face, const std::vector<glm::vec3> &before,
                                                          const FaceShape &now, float under) {
  constexpr float kAlong[] = {0.0f, 0.353f, 0.706f, 1.0f};
  const std::array<std::vector<uint32_t>, 5> rows = ChinRows(face);
  if (rows[0].empty())
    return {};
  std::vector<std::pair<glm::vec3, glm::vec3>> out; // from, by
  const float size = now.Height(), unit = size / 0.097f;
  // The jaw as seen from the front: its height at a distance from the middle.
  std::vector<glm::vec2> jaw;
  for (uint32_t i : rows[0])
    if (const glm::vec3 &p = face.vertices[i].pos; p.x > -1e-5f && face.neutral[i].z > now.eyeZ - 1.05f * size)
      jaw.push_back({p.x, p.y});
  std::sort(jaw.begin(), jaw.end(), [](const glm::vec2 &a, const glm::vec2 &b) { return a.x < b.x; });
  // It only rises from the chin, and ever steeper: no dents beside the tip.
  std::vector<glm::vec2> convex;
  for (glm::vec2 p : jaw) {
    if (!convex.empty())
      p.y = std::max(p.y, convex.back().y);
    while (convex.size() > 1) {
      const glm::vec2 a = convex[convex.size() - 2], b = convex.back();
      if ((b.y - a.y) * (p.x - a.x) <= (p.y - a.y) * (b.x - a.x))
        break;
      convex.pop_back();
    }
    convex.push_back(p);
  }
  for (glm::vec2 &p : jaw) {
    size_t i = 1;
    while (i + 1 < convex.size() && convex[i].x < p.x)
      ++i;
    if (convex.size() > 1)
      p.y = std::max(p.y - 0.0015f * unit, glm::mix(convex[i - 1].y, convex[i].y,
                                                   (p.x - convex[i - 1].x) / std::max(convex[i].x - convex[i - 1].x, 1e-6f)));
  }
  const auto jawAt = [&](float x) {
    for (size_t i = 1; i < jaw.size(); ++i)
      if (x < jaw[i].x)
        return glm::mix(jaw[i - 1].y, jaw[i].y, glm::clamp((x - jaw[i - 1].x) / std::max(jaw[i].x - jaw[i - 1].x, 1e-6f), 0.0f, 1.0f));
    return jaw.empty() ? now.chinY : jaw.back().y;
  };
  // Nor does the skin above the edge hang below it (0.80: not the ears or the mouth).
  for (size_t i = 0; i < face.vertices.size(); ++i) {
    const glm::vec3 &p = face.vertices[i].pos;
    const float v = face.vertices[i].uv.y, y = jawAt(std::abs(p.x));
    if (v > 0.80f && v < kChinRows[0] - 0.0012f && p.y < y && face.neutral[i].z > now.eyeZ - 1.05f * size)
      out.push_back({p, glm::vec3(0.0f, y - p.y, 0.0f)});
  }
  for (size_t i = 0; i < rows[0].size(); ++i) {
    const auto at = [&](int k) { return face.vertices[rows[k][i]].pos; };
    glm::vec3 edge = at(0);
    if (face.neutral[rows[0][i]].z > now.eyeZ - 1.05f * size) {
      edge.y = jawAt(std::abs(edge.x));
      out.push_back({at(0), edge - at(0)});
    }
    const glm::vec3 &was = before[rows[3][i]], &below = before[rows[4][i]];
    glm::vec3 neck(was.x, at(3).y, was.z);
    // In front never lower than the jaw, or it shows below the face. At the
    // sides it stays low, so that the jaw runs into the neck without a step.
    const float front = Smooth(-0.004f * unit, 0.016f * unit, neck.z);
    const float high = std::max(now.chinY + under * size, jawAt(std::abs(neck.x)) + 0.002f * unit);
    neck.y = glm::mix(neck.y, high, front);
    for (int k = 1; k < 4; ++k)
      out.push_back({at(k), glm::mix(edge, neck, kAlong[k]) - at(k)});
    out.push_back({at(4), glm::vec3(below.x, at(4).y + 0.5f * (neck.y - at(3).y), below.z) - at(4)});
  }
  return out;
}

// bare: without clothes, hair and accessories.
Geometry BuildGeometry(const CharacterRecipe &recipe, const CharacterTemplate &tpl, bool bare = false) {
  Geometry g;
  std::vector<Surface> &surfaces = g.surfaces;
  std::vector<SkeletonBone> &skeleton = g.skeleton;
  surfaces = MakeSurfaces();
  const gltf::Model base = LoadModel(tpl.baseMeshPath);
  skeleton = base.skeleton;
  AddModel(base, tpl.baseMeshPath, "", recipe, tpl.expressions, skeleton, surfaces);
  std::vector<std::pair<const Surface *, size_t>> marks;
  for (const SurfaceMark &m : kSurfaceMarks) {
    const Surface *surface = nullptr;
    size_t best = 0;
    for (const Surface &s : surfaces)
      if (std::string(s.material) == m.material)
        surface = &s;
    glm::vec3 at = m.at;
    if (const std::string name = m.name; name == "eye_l" || name == "brow_l")
      at.x += EyeX(skeleton) - 0.0365f;
    if (!surface || surface->neutral.empty())
      Fail(std::string("the base mesh has no ") + m.material);
    for (size_t i = 1; i < surface->neutral.size(); ++i)
      if (glm::distance(surface->neutral[i], at) < glm::distance(surface->neutral[best], at))
        best = i;
    marks.push_back({surface, best});
  }
  for (const std::string &slot : PartSlots()) {
    const PartOption *part = tpl.FindPart(slot, recipe.parts.at(slot));
    if (bare || part->relPath.empty())
      continue;
    const std::string path = (fs::path(tpl.rootDir) / part->relPath).string();
    AddModel(LoadModel(path), path, slot, recipe, tpl.expressions, skeleton, surfaces);
    if (slot == "bottom" && part->id.find("skirt") != std::string::npos)
      if (const PartOption *pants = tpl.FindPart(slot, "slim_pants")) {
        const std::string under = (fs::path(tpl.rootDir) / pants->relPath).string();
        AddModel(UnderSkirtShorts(LoadModel(under)), under, slot, recipe, tpl.expressions,
                 skeleton, surfaces);
      }
  }
  const JointMorpher morpher(skeleton);
  for (SkeletonBone &b : skeleton)
    b.bindPosition += morpher.Offset(b.name, b.bindPosition, recipe);

  // Feet on the ground.
  const auto toGround = [&] {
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
    for (auto &[name, at] : g.landmarks)
      at.y -= ground;
  };
  toGround();

  const auto mark = [&](const std::string &name, glm::vec3 at) {
    g.landmarks[name] = at;
    if (name.size() > 2 && name.ends_with("_l")) {
      at.x = -at.x;
      g.landmarks[name.substr(0, name.size() - 1) + "r"] = at;
    }
  };
  for (size_t i = 0; i < marks.size(); ++i) {
    glm::vec3 at = marks[i].first->vertices[marks[i].second].pos;
    if (kSurfaceMarks[i].at.x == 0.0f)
      at.x = 0.0f; // the nearest vertex may sit beside the middle
    mark(kSurfaceMarks[i].name, at);
  }
  const auto targets = [&] {
    std::vector<SculptTarget> out;
    for (Surface &s : surfaces) {
      if (s.vertices.empty())
        continue;
      SculptTarget t{s.texture, &s.vertices, &s.indices, {}};
      for (Expression &e : s.expressions)
        t.expressions.push_back(&e.positions);
      out.push_back(std::move(t));
    }
    return out;
  };
  const glm::vec3 eyeMark[2] = {g.landmarks["eye_l"], g.landmarks["eye_r"]};
  Surface *face = nullptr;
  for (Surface &s : surfaces)
    if (std::string(s.material) == "Face")
      face = &s;
  std::vector<glm::vec3> before;
  if (face && recipe.faceFit.HasUnder() && !tpl.head.Valid())
    for (const gltf::Vertex &v : face->vertices)
      before.push_back(v.pos);
  const bool contour = !recipe.faceFit.Empty() || HasContour(recipe.faceMorphs);
  const auto eyeBones = [&] {
    for (SkeletonBone &b : skeleton)
      if (b.name == "LeftEye" || b.name == "RightEye")
        b.bindPosition = g.landmarks[b.name == "LeftEye" ? "eye_l" : "eye_r"] +
                         (b.bindPosition - eyeMark[b.name != "LeftEye"]);
  };
  if (contour && tpl.head.Valid()) {
    const HeadField field(tpl.head, MeasureSurfaces(surfaces), recipe.faceFit, recipe.faceMorphs);
    std::map<std::array<float, 3>, glm::vec3> moves;
    for (const Surface &s : surfaces)
      for (size_t i = 0; i < s.vertices.size(); ++i)
        if (const glm::vec3 &p = s.vertices[i].pos; s.head[i].y >= 0.0f)
          moves[{p.x, p.y, p.z}] = field.Offset(p, s.head[i]);
    std::vector<SculptTarget> skin = targets(), around = skin;
    std::erase_if(skin, [](const SculptTarget &t) { return t.surface != "face" && t.surface != "eyes"; });
    std::erase_if(around, [](const SculptTarget &t) { return t.surface != "hair" && t.surface != "accessory"; });
    BendTargets(skin, [&](const glm::vec3 &p) {
      const auto it = moves.find({p.x, p.y, p.z});
      return it == moves.end() ? glm::vec3(0.0f) : it->second;
    }, 0.35f, false);
    BendTargets(around, [&](const glm::vec3 &p) { return field.Around(p); }, 0.35f);
    for (size_t i = 0; i < marks.size(); ++i) {
      glm::vec3 at = marks[i].first->vertices[marks[i].second].pos;
      if (kSurfaceMarks[i].at.x == 0.0f)
        at.x = 0.0f;
      mark(kSurfaceMarks[i].name, at);
    }
    eyeBones();
  } else if (contour) {
    const FaceField field(MeasureSurfaces(surfaces), recipe.faceFit, recipe.faceMorphs);
    std::vector<SculptTarget> head = targets();
    std::erase_if(head, [](const SculptTarget &t) {
      return t.surface != "face" && t.surface != "eyes" && t.surface != "hair" && t.surface != "accessory";
    });
    BendTargets(head, [&](const glm::vec3 &p) { return field.Offset(p); }, 0.35f);
    for (auto &[name, at] : g.landmarks)
      at += field.Offset(at);
    eyeBones();
  }
  if (const auto iris = recipe.faceMorphs.find("eye_iris"); iris != recipe.faceMorphs.end())
    g.eyes.iris = 1.0f + 0.25f * iris->second;
  if (!before.empty()) {
    const auto moves = StraightChin(*face, before, MeasureSurfaces(surfaces), recipe.faceFit.under);
    std::vector<SculptTarget> skin = targets();
    std::erase_if(skin, [](const SculptTarget &t) { return t.surface != "face"; });
    BendTargets(skin, [&](const glm::vec3 &p) {
      for (const auto &[from, by] : moves)
        if (from == p)
          return by;
      return glm::vec3(0.0f);
    }, 1.0f, false);
    SmoothChinNormals(*face);
  }
  if (HasDetail(recipe.faceFit, recipe.faceMorphs)) {
    std::vector<glm::vec3> skin;
    const FaceShape now = MeasureSurfaces(surfaces, &skin);
    const DetailField field(now, recipe.faceFit, recipe.faceMorphs, skin);
    std::vector<SculptTarget> face = targets(), eyes = face;
    std::erase_if(face, [](const SculptTarget &t) { return t.surface != "face"; });
    std::erase_if(eyes, [](const SculptTarget &t) { return t.surface != "eyes"; });
    std::map<std::array<float, 3>, float> lips; // the jaw line stays where it is
    if (tpl.head.Valid())
      for (const Surface &s : surfaces)
        for (size_t i = 0; i < s.vertices.size(); ++i)
          if (const glm::vec3 &p = s.vertices[i].pos; s.head[i].y > 0.0f)
            lips[{p.x, p.y, p.z}] = 1.0f - glm::smoothstep(tpl.head.jawRow - 0.9f, tpl.head.jawRow - 0.1f, s.head[i].y);
    BendTargets(face, [&](const glm::vec3 &p) {
      const auto it = lips.find({p.x, p.y, p.z});
      return field.Offset(p, it == lips.end() ? 1.0f : it->second);
    }, 0.35f);
    if (field.EyeScale() > 1.0f)
      BendTargets(eyes, [&](const glm::vec3 &p) { return field.EyeOffset(p); }, 0.35f);
    for (auto &[name, at] : g.landmarks)
      if (name.rfind("eye_", 0) != 0)
        at += field.Offset(at);
    g.eyes.scale = field.EyeScale();
    g.eyes.lidDrop = field.LidDrop() / (0.055f * now.Height() / 0.097f);
  }
  if (HasProportion(recipe.faceMorphs)) {
    const FaceShape now = MeasureSurfaces(surfaces);
    const FaceProportionField field(now, recipe.faceMorphs, tpl.head.Valid() ? &tpl.head : nullptr);
    const glm::vec3 eyeBefore[2] = {g.landmarks["eye_l"], g.landmarks["eye_r"]};
    std::map<std::array<float, 3>, glm::vec2> headAt;
    if (tpl.head.Valid())
      for (const Surface &s : surfaces)
        if (std::string(s.material) == "Face")
          for (size_t i = 0; i < s.vertices.size(); ++i)
            if (const glm::vec3 &p = s.vertices[i].pos; s.head[i].y >= 0.0f)
              headAt[{p.x, p.y, p.z}] = s.head[i];
    std::vector<SculptTarget> faceTargets = targets(), eyeTargets = faceTargets;
    std::erase_if(faceTargets, [](const SculptTarget &t) { return t.surface != "face"; });
    std::erase_if(eyeTargets, [](const SculptTarget &t) { return t.surface != "eyes"; });
    // turn = 0.0f preserves custom vertex normals unchanged; expressions = true keeps blink/smile/mouth_a synced.
    BendTargets(faceTargets, [&](const glm::vec3 &p) {
      const auto it = headAt.find({p.x, p.y, p.z});
      return field.Offset(p, it == headAt.end() ? glm::vec2(0.0f, -1.0f) : it->second, false);
    }, 0.0f, true);
    BendTargets(eyeTargets, [&](const glm::vec3 &p) {
      return field.Offset(p, {0.0f, -1.0f}, true);
    }, 0.0f, true);
    for (size_t i = 0; i < marks.size(); ++i) {
      const std::string mat = marks[i].first->material;
      if (mat != "Face" && mat != "Eyes")
        continue;
      glm::vec3 at = marks[i].first->vertices[marks[i].second].pos;
      if (kSurfaceMarks[i].at.x == 0.0f)
        at.x = 0.0f;
      mark(kSurfaceMarks[i].name, at);
    }
    for (SkeletonBone &b : skeleton)
      if (b.name == "LeftEye" || b.name == "RightEye") {
        const int side = b.name != "LeftEye";
        b.bindPosition += g.landmarks[side == 0 ? "eye_l" : "eye_r"] - eyeBefore[side];
      }
  }
  const auto joint = [&](const char *name) {
    for (const SkeletonBone &b : skeleton)
      if (b.name == name)
        return b.bindPosition;
    Fail(std::string("the base mesh has no bone ") + name);
  };
  for (const LimbMark &m : kLimbMarks)
    mark(m.name, glm::mix(joint(m.from), joint(m.to), m.t));

  if (!recipe.sculpt.empty()) {
    std::vector<SculptTarget> all = targets();
    g.sculpt = ApplySculpt(recipe.sculpt, g.landmarks, all, skeleton);
    for (Surface &s : surfaces) // subdivision adds vertices
      for (Expression &e : s.expressions)
        e.normals.resize(e.positions.size(), glm::vec3(0.0f));
    toGround();
  }
  return g;
}

void Bake(const CharacterRecipe &input, const CharacterCatalog &catalog, const fs::path &dir,
          BakeResult &result) {
  const CharacterRecipe recipe = Resolve(input, catalog);
  const CharacterTemplate &tpl = *catalog.FindTemplate(recipe.templateId);
  Geometry geometry = BuildGeometry(recipe, tpl);
  std::vector<Surface> &surfaces = geometry.surfaces;
  const std::vector<SkeletonBone> &skeleton = geometry.skeleton;

  BakeResult out;
  out.sculpt = std::move(geometry.sculpt);
  out.landmarks = std::move(geometry.landmarks);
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
  out.painted.assign(recipe.paint.size(), 0);
  const auto png = [&](const char *name, Image image) {
    for (const Surface &s : surfaces)
      if (std::string(s.texture) == name) {
        const std::vector<size_t> pixels =
            ApplyPaint(recipe.paint, name, s.vertices, s.indices, out.landmarks, image);
        for (size_t k = 0; k < pixels.size(); ++k)
          out.painted[k] += pixels[k];
      }
    const std::string bytes = EncodePng(image);
    if (bytes.empty())
      Fail(std::string("cannot encode texture ") + name);
    write(stem + "_" + name + ".png", bytes);
  };
  const Color second = pal["topSecondary"];
  if (TwoEyeColors(pal))
    for (Surface &s : surfaces)
      if (std::string(s.material) == "Eyes")
        for (gltf::Vertex &v : s.vertices)
          v.uv.x = v.uv.x * 0.5f + (v.pos.x < 0.0f ? 0.5f : 0.0f);
  const bool drawn = std::any_of(recipe.paint.begin(), recipe.paint.end(),
                                 [](const PaintStroke &p) { return p.surface == "face"; });
  png("face", PaintFace(recipe, pal, drawn ? 2048 : 1024)); // fine lines need more pixels
  png("eyes", PaintEyes(recipe, pal, geometry.eyes));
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

const std::vector<std::string> &OptionalColorIds() {
  static const std::vector<std::string> ids = {"eyePrimaryRight", "eyeSecondaryRight", "eyelash", "eyebrow"};
  return ids;
}

const CharacterPreset *CharacterTemplate::FindPreset(const std::string &wanted) const {
  for (const CharacterPreset &p : presets)
    if (p.id == wanted)
      return &p;
  return nullptr;
}

const FaceStyle *CharacterTemplate::FindFaceStyle(const std::string &id) const {
  for (const FaceStyle &s : faceStyles)
    if (s.id == id)
      return &s;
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

const CharacterTemplate *CharacterCatalog::DefaultTemplate() const {
  const CharacterTemplate *t = FindTemplate(kDefaultTemplateId);
  return t || templates.empty() ? t : &templates.front();
}

json RecipeToJson(const CharacterRecipe &r) {
  const auto morphs = [](const std::map<std::string, float> &m) {
    json out = json::object();
    for (const auto &[id, v] : m)
      out[id] = Tidy(v);
    return out;
  };
  json out = {{"version", 1},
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
            {"pupil", r.pupil},
            {"topPattern", r.topPattern},
            {"bottomPattern", r.bottomPattern}}}};
  if (!r.sculpt.empty()) {
    json strokes = json::array();
    for (const SculptStroke &s : r.sculpt)
      strokes.push_back(StrokeToJson(s));
    out["sculpt"] = std::move(strokes);
  }
  if (!r.faceFit.Empty())
    out["faceFit"] = FaceFitToJson(r.faceFit);
  for (const PaintStroke &s : r.paint)
    out["paint"].push_back(PaintToJson(s));
  return out;
}

bool RecipeFromJson(const json &j, CharacterRecipe &recipe, std::string *error) {
  CharacterRecipe r;
  r.templateId = "anime_v1";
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
    json parts = json::object(), presets = json::array(), styles = json::array();
    for (const FaceStyle &s : t.faceStyles)
      styles.push_back({{"id", s.id}, {"label", s.label}, {"description", s.description}});
    for (const auto &[slot, options] : t.partsBySlot)
      for (const PartOption &p : options)
        parts[slot].push_back({{"id", p.id}, {"label", p.label}});
    for (const CharacterPreset &p : t.presets) {
      json recipe = RecipeToJson(p.recipe);
      recipe.erase("faceFit"); // long lists of numbers; faceStyle says it
      presets.push_back({{"id", p.id}, {"label", p.label}, {"description", p.description},
                         {"faceStyle", p.faceStyle}, {"recipe", std::move(recipe)}});
    }
    templates.push_back({{"id", t.id},
                         {"name", t.name},
                         {"default", &t == catalog.DefaultTemplate()},
                         {"defaultHeightMeters", Tidy(t.defaultHeightMeters)},
                         {"bones", t.bones},
                         {"expressions", t.expressions},
                         {"eyeStyles", t.eyeStyles},
                         {"patterns", t.patterns},
                         {"pupils", kPupils},
                         {"colors", ColorIds()},
                         {"optionalColors", OptionalColorIds()},
                         {"faceMorphs", morphs(t.faceMorphs)},
                         {"bodyMorphs", morphs(t.bodyMorphs)},
                         {"faceStyles", std::move(styles)},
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

bool CharacterLandmarks(const CharacterRecipe &recipe, const CharacterCatalog &catalog,
                        Landmarks &out, std::string &error, SculptReport *report) {
  try {
    const CharacterRecipe r = Resolve(recipe, catalog);
    Geometry g = BuildGeometry(r, *catalog.FindTemplate(r.templateId));
    out = std::move(g.landmarks);
    if (report)
      *report = std::move(g.sculpt);
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

bool ApplyFaceStyle(CharacterRecipe &recipe, const CharacterCatalog &catalog, const std::string &id,
                    float strength, std::string &error) {
  const CharacterTemplate *tpl = catalog.FindTemplate(recipe.templateId);
  if (id.empty()) {
    recipe.faceFit = {};
    return true;
  }
  const FaceStyle *style = tpl ? tpl->FindFaceStyle(id) : nullptr;
  if (!style) {
    std::vector<std::string> known;
    if (tpl)
      for (const FaceStyle &s : tpl->faceStyles)
        known.push_back(s.id);
    error = "unknown face style '" + id + "' (use " + Join(known) + ")";
    return false;
  }
  CharacterRecipe r = recipe;
  for (const auto &[slider, value] : style->face)
    r.faceMorphs[slider] = value;
  if (!FitFaceToReference(r, catalog, style->shape, strength, error))
    return false;
  recipe = std::move(r);
  return true;
}

bool FitFaceToReference(CharacterRecipe &recipe, const CharacterCatalog &catalog, const FaceShape &reference,
                        float strength, std::string &error) {
  try {
    CharacterRecipe r = Resolve(recipe, catalog);
    const CharacterTemplate &tpl = *catalog.FindTemplate(r.templateId);
    r.faceFit = {};
    if (strength > 0.0f) {
      const auto measure = [&] { return MeasureSurfaces(BuildGeometry(r, tpl, true).surfaces); };
      FaceShape now = measure(), target = TowardsShape(now, reference, strength), best = now;
      const auto off = [&](const FaceShape &s) {
        const glm::vec2 e = FaceShapeError(target, s);
        return e.x + e.y + std::abs(target.eyeDistance - s.eyeDistance) * 200.0f + FaceDetailError(target, s) +
               JawError(target, s);
      };
      FaceFit found = r.faceFit;
      for (int round = 0; round < 12; ++round) {
        ImproveFit(r.faceFit, target, now, tpl.head.Valid());
        now = measure();
        if (off(now) < off(best)) {
          best = now;
          found = r.faceFit;
        }
      }
      r.faceFit = found;
    }
    recipe.faceFit = r.faceFit;
    return true;
  } catch (const std::exception &e) {
    error = e.what();
    return false;
  }
}

std::vector<std::string> SculptWarnings(const CharacterRecipe &recipe, const SculptReport &report,
                                        size_t first) {
  std::vector<std::string> out;
  const auto stroke = [](size_t k) { return "stroke " + std::to_string(k); };
  for (size_t k = first; k < report.touched.size(); ++k)
    if (report.touched[k] < 3)
      out.push_back(stroke(k) + " reached only " + std::to_string(report.touched[k]) +
                    " points: use a larger radius, subdivide or another center");
  for (size_t k = first; k < report.moved.size() && k < recipe.sculpt.size(); ++k) {
    const SculptStroke &s = recipe.sculpt[k];
    const float wanted = s.tool == "move" ? glm::length(s.value) : s.tool == "inflate" ? std::abs(s.amount) : 0.0f;
    if (report.touched[k] < 3 || wanted < 0.0005f || report.moved[k] >= 0.6f * wanted ||
        !s.only.empty() || !s.protect.empty())
      continue;
    char text[200];
    std::snprintf(text, sizeof text, " moved the surface only %.1f of %.1f mm: its center is off the surface or "
                  "the mesh is sparse there; use subdivide 1, a larger radius or pick", report.moved[k] * 1000.0f,
                  wanted * 1000.0f);
    out.push_back(stroke(k) + text);
  }
  std::map<size_t, std::string> blunted; // smooth stroke -> edges
  for (const auto &[smooth, edge] : report.blunted)
    if (smooth >= first)
      blunted[smooth] += (blunted[smooth].empty() ? "" : ", ") + std::to_string(edge) + " (" +
                         recipe.sculpt[edge].tool + ")";
  for (const auto &[smooth, edges] : blunted)
    out.push_back(stroke(smooth) + " (smooth) softens the sharp edges made by " + edges +
                  ": remove it, or keep it off them with protect");

  // Which way a stroke changes a spot, against the sliders that shape it.
  const auto slider = [&](const std::string &id) {
    const auto it = recipe.faceMorphs.find(id);
    return it == recipe.faceMorphs.end() ? 0.0f : it->second;
  };
  std::map<std::pair<std::string, std::string>, std::vector<size_t>> fights; // {effect, slider}
  const auto against = [&](size_t k, float way, const char *effect, const char *id) {
    if (way * slider(id) < 0.0f && std::abs(slider(id)) >= 0.05f)
      fights[{effect, id}].push_back(k);
  };
  for (size_t k = first; k < recipe.sculpt.size(); ++k) {
    const SculptStroke &s = recipe.sculpt[k];
    if (!StrokeTouchesSurface(s, "face"))
      continue;
    std::vector<std::string> anchors = {s.anchor};
    for (const SculptPoint &p : s.path)
      anchors.push_back(p.anchor);
    float cheek = 0.0f, jaw = 0.0f, chin = 0.0f; // + = wider, longer
    for (const std::string &a : anchors) {
      const float side = a.ends_with("_l") ? 1.0f : a.ends_with("_r") ? -1.0f : 0.0f;
      const float way = s.tool == "move" ? s.value.x * side
                        : s.tool == "inflate" ? s.amount
                        : s.tool == "scale" ? (s.value.x - 1.0f) * 0.02f
                                            : 0.0f;
      if (a.rfind("cheek", 0) == 0)
        cheek = way;
      if (a.rfind("jaw", 0) == 0)
        jaw = way;
      if (a == "chin" && s.tool == "move")
        chin = -s.value.y;
    }
    constexpr float kLeast = 0.0008f; // metres
    const char *wide = "the face wider", *slim = "the face slimmer";
    if (std::abs(cheek) > kLeast) {
      against(k, cheek, cheek > 0 ? wide : slim, "cheek_fullness");
      against(k, cheek, cheek > 0 ? wide : slim, "face_roundness");
    }
    if (std::abs(jaw) > kLeast)
      against(k, jaw, jaw > 0 ? wide : slim, "jaw_width");
    if (std::abs(chin) > kLeast)
      against(k, chin, chin > 0 ? "the chin longer" : "the chin shorter", "chin_length");
  }
  for (const auto &[what, strokes] : fights) {
    std::string list;
    for (size_t k : strokes)
      list += (list.empty() ? "" : ", ") + std::to_string(k);
    char value[16];
    std::snprintf(value, sizeof value, "%+.2f", slider(what.second));
    out.push_back((strokes.size() == 1 ? "stroke " + list + " makes " : "strokes " + list + " make ") +
                  what.first + " but the slider " + what.second + " is " + value +
                  ", which does the opposite: change it with edit_character first");
  }
  return out;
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
