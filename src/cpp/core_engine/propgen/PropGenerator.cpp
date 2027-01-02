// Parameters, presets and part overrides of the part-based props.
#include "PropInternal.hpp"

#include <core_engine/GltfModel.hpp>
#include <filesystem>
#include <fstream>
#include <limits>
#include <set>

namespace fs = std::filesystem;

namespace ilmeee::envgen {
using json = nlohmann::json;
using namespace detail;

bool PropSpec::Locked(const std::string &key) const {
  return std::find(locks.begin(), locks.end(), key) != locks.end();
}

const std::vector<PropTypeInfo> &PropTypes() { return LibraryTypes(); }

const PropTypeInfo *FindPropType(const std::string &type) {
  for (const PropTypeInfo &t : PropTypes())
    if (t.type == type)
      return &t;
  return nullptr;
}

const std::vector<std::string> &PropMaterialTypes() {
  static const std::vector<std::string> names = [] {
    std::vector<std::string> out;
    for (int i = 0; i <= (int)Mat::Dirt; ++i)
      out.emplace_back(MaterialName((Mat)i));
    return out;
  }();
  return names;
}

const std::vector<std::string> &PropDecalTypes() {
  static const std::vector<std::string> names = {"stain", "drip", "rust", "crack", "sticker", "label", "text", "image"};
  return names;
}

namespace {
const std::vector<std::string> kFaces = {"front", "back", "left", "right", "top", "bottom"};

bool Contains(const std::vector<std::string> &list, const std::string &v) {
  return std::find(list.begin(), list.end(), v) != list.end();
}
std::string Joined(const std::vector<std::string> &list) {
  std::string out;
  for (const std::string &s : list)
    out += (out.empty() ? "" : ", ") + s;
  return out;
}
const PropParamDef *FindParam(const PropTypeInfo &type, const std::string &key) {
  for (const PropParamDef &p : type.params)
    if (p.key == key)
      return &p;
  return nullptr;
}
double Rounded(double v) { return std::round(v * 10000.0) / 10000.0; }

// Returns the value in the schema's type, or null with an error.
json CheckedParam(const PropParamDef &p, const json &v, std::string &error) {
  const auto fail = [&](const std::string &need) {
    error = "'" + p.key + "' must be " + need;
    return json();
  };
  const auto number = [](float f) {
    std::string s = std::to_string(f);
    s.erase(s.find_last_not_of('0') + 1);
    if (!s.empty() && s.back() == '.')
      s.pop_back();
    return s;
  };
  if (p.type == "float" || p.type == "int") {
    const std::string range = number(p.min) + ".." + number(p.max);
    if (!v.is_number() || !std::isfinite(v.get<double>()))
      return fail("a number " + range);
    const double d = v.get<double>();
    if (d < (double)p.min - 1e-4 || d > (double)p.max + 1e-4)
      return fail("within " + range);
    if (p.type == "int") {
      if (std::abs(d - std::round(d)) > 1e-6)
        return fail("a whole number " + range);
      return (int)std::lround(d);
    }
    return Rounded(d);
  }
  if (p.type == "bool")
    return v.is_boolean() ? v : fail("true or false");
  // Also by the names of the first generator: wood_plank, metal_rust, ...
  if (Mat mat; p.type == "enum" && p.key == "material" && v.is_string() && ParseMaterial(v.get<std::string>(), mat) &&
               Contains(p.options, MaterialName(mat)))
    return MaterialName(mat);
  if (p.type == "enum")
    return v.is_string() && Contains(p.options, v.get<std::string>()) ? v : fail("one of: " + Joined(p.options));
  if (p.type == "color") {
    vec3 c;
    return v.is_string() && ParseColor(v.get<std::string>(), c) ? json(ColorToHex(c)) : fail("a colour like #A0522D");
  }
  return v.is_string() && v.get<std::string>().size() <= 600 ? v : fail("a text of at most 600 characters");
}
} // namespace

// ---- Parameters -------------------------------------------------------------

json ResolvePropParams(const std::string &type, const PropSpec &spec, uint32_t seed) {
  json out = json::object();
  const PropTypeInfo *info = FindPropType(type);
  if (!info)
    return out;
  for (const PropParamDef &p : info->params) {
    std::string ignored;
    if (const auto it = spec.params.find(p.key); it != spec.params.end()) {
      if (json v = CheckedParam(p, *it, ignored); !v.is_null()) {
        out[p.key] = std::move(v);
        continue;
      }
    }
    json center = p.def;
    bool chosen = false; // by a preset: then only numbers and colours vary
    if (const auto it = spec.base.find(p.key); it != spec.base.end())
      if (json v = CheckedParam(p, *it, ignored); !v.is_null()) {
        center = std::move(v);
        chosen = true;
      }
    const uint32_t h = Hash(Hash(seed, HashText(type)), HashText(p.key));
    const float roll = Unit(h) + Unit(Hash(h, 1)) - 1.0f; // -1..1, mostly small
    if (p.vary <= 0.0f) {
      out[p.key] = center;
    } else if (p.type == "float") {
      const float c = center.get<float>();
      out[p.key] = Rounded(std::clamp(c + c * p.vary * roll, p.min, p.max));
    } else if (p.type == "int") {
      const float c = center.get<float>();
      out[p.key] = (int)std::lround(std::clamp(c + c * p.vary * roll, p.min, p.max));
    } else if (p.type == "bool") {
      out[p.key] = !chosen && Unit(Hash(h, 2)) < p.vary * 0.5f ? !center.get<bool>() : center.get<bool>();
    } else if (p.type == "enum") {
      out[p.key] = !chosen && Unit(Hash(h, 2)) < p.vary ? json(p.options[Hash(h, 3) % p.options.size()]) : center;
    } else if (p.type == "color") {
      vec3 c(0.5f);
      ParseColor(center.get<std::string>(), c);
      const float hue = (Unit(Hash(h, 4)) * 2.0f - 1.0f) * p.vary * (p.vary > 0.3f ? 0.9f : 0.18f);
      out[p.key] = ColorToHex(ShiftColor(c, hue, (Unit(Hash(h, 5)) * 2.0f - 1.0f) * p.vary, roll * p.vary));
    } else {
      out[p.key] = center;
    }
  }
  return out;
}

std::vector<std::string> PropPartNames(const std::string &type, const PropSpec &spec, uint32_t seed) {
  Assembly a;
  std::vector<std::string> out;
  if (BuildProp(type, ResolvePropParams(type, spec, seed), seed, 0.0f, a))
    for (const Part &p : a.parts)
      out.push_back(p.name);
  return out;
}

void RandomizeProp(const std::string &type, PropSpec &spec, uint32_t &seed, uint32_t newSeed) {
  const PropTypeInfo *info = FindPropType(type);
  if (!info)
    return;
  const json current = ResolvePropParams(type, spec, seed);
  for (const PropParamDef &p : info->params) {
    if (spec.Locked(p.key))
      spec.params[p.key] = current.at(p.key); // pin what is on screen now
    else if (p.vary > 0.0f)
      spec.params.erase(p.key);
  }
  seed = newSeed;
}

// ---- JSON -------------------------------------------------------------------

namespace {
json Vec(const vec3 &v) { return {Rounded(v.x), Rounded(v.y), Rounded(v.z)}; }
json PartToJson(const PropPartOverride &o) {
  static const PropPartOverride def;
  json j = json::object();
  if (o.hidden) j["hidden"] = true;
  if (!o.mesh.empty()) j["mesh"] = o.mesh;
  if (!o.fit) j["fit"] = false;
  if (!o.texture.empty()) j["texture"] = o.texture;
  if (o.textureTile > 0.0f) j["textureTile"] = Rounded(o.textureTile);
  if (!o.material.empty()) j["material"] = o.material;
  if (!o.color.empty()) j["color"] = o.color;
  if (o.offset != def.offset) j["offset"] = Vec(o.offset);
  if (o.rotation != def.rotation) j["rotation"] = Vec(o.rotation);
  if (o.scale != def.scale) j["scale"] = Vec(o.scale);
  return j;
}
json DecalToJson(const PropDecal &d) {
  json j = {{"type", d.type}, {"face", d.face}, {"u", Rounded(d.u)}, {"v", Rounded(d.v)}, {"size", Rounded(d.size)}};
  if (!d.part.empty()) j["part"] = d.part;
  if (d.rotation != 0.0f) j["rotation"] = Rounded(d.rotation);
  if (d.opacity != 1.0f) j["opacity"] = Rounded(d.opacity);
  if (!d.color.empty()) j["color"] = d.color;
  if (!d.text.empty()) j["text"] = d.text;
  if (!d.image.empty()) j["image"] = d.image;
  return j;
}

// Reads one JSON object strictly: every key must be consumed.
struct Reader {
  const json &j;
  std::string where;
  std::string &error;
  std::set<std::string> seen;
  bool ok = true;
  Reader(const json &v, std::string w, std::string &e) : j(v), where(std::move(w)), error(e) {
    if (!j.is_object())
      Fail("must be an object");
  }
  void Fail(const std::string &what) {
    if (ok)
      error = where + " " + what;
    ok = false;
  }
  const json *Take(const char *key) {
    seen.insert(key);
    if (!ok || !j.contains(key))
      return nullptr;
    return &j.at(key);
  }
  void Num(const char *key, float &out, float lo, float hi) {
    if (const json *v = Take(key)) {
      if (!v->is_number() || v->get<double>() < (double)lo || v->get<double>() > (double)hi)
        Fail("'" + std::string(key) + "' is out of range or not a number");
      else
        out = v->get<float>();
    }
  }
  void Str(const char *key, std::string &out, size_t most = 1024) {
    if (const json *v = Take(key)) {
      if (v->is_null())
        out.clear();
      else if (!v->is_string() || v->get<std::string>().size() > most)
        Fail("'" + std::string(key) + "' must be a text");
      else
        out = v->get<std::string>();
    }
  }
  void Choice(const char *key, std::string &out, const std::vector<std::string> &options, bool empty) {
    Str(key, out);
    if (ok && !(empty && out.empty()) && !Contains(options, out))
      Fail("'" + std::string(key) + "' must be one of: " + Joined(options));
  }
  void Col(const char *key, std::string &out) {
    Str(key, out);
    vec3 c;
    if (ok && !out.empty() && !ParseColor(out, c))
      Fail("'" + std::string(key) + "' must be a colour like #A0522D");
  }
  void Bool(const char *key, bool &out) {
    if (const json *v = Take(key)) {
      if (!v->is_boolean())
        Fail("'" + std::string(key) + "' must be true or false");
      else
        out = v->get<bool>();
    }
  }
  void Vec3(const char *key, vec3 &out, float lo, float hi) {
    if (const json *v = Take(key)) {
      if (!v->is_array() || v->size() != 3)
        return Fail("'" + std::string(key) + "' must be [x, y, z]");
      for (size_t i = 0; i < 3; ++i) {
        if (!(*v)[i].is_number() || (*v)[i].get<double>() < (double)lo || (*v)[i].get<double>() > (double)hi)
          return Fail("'" + std::string(key) + "' must be three numbers in range");
        out[(int)i] = (*v)[i].get<float>();
      }
    }
  }
  bool Done() {
    if (ok)
      for (const auto &[key, value] : j.items())
        if (!seen.count(key)) {
          Fail("does not know '" + key + "'");
          break;
        }
    return ok;
  }
};
} // namespace

json PropSpecToJson(const PropSpec &spec) {
  json j = json::object();
  if (!spec.preset.empty()) j["preset"] = spec.preset;
  if (!spec.base.empty()) j["base"] = spec.base;
  if (!spec.params.empty()) j["params"] = spec.params;
  if (!spec.locks.empty()) j["locks"] = spec.locks;
  if (!spec.parts.empty()) {
    json parts = json::object();
    for (const auto &[name, o] : spec.parts)
      parts[name] = PartToJson(o);
    j["parts"] = std::move(parts);
  }
  if (!spec.decals.empty()) {
    json list = json::array();
    for (const PropDecal &d : spec.decals)
      list.push_back(DecalToJson(d));
    j["decals"] = std::move(list);
  }
  if (spec.textureSize > 0) j["textureSize"] = spec.textureSize;
  return j;
}

bool ApplyPropSpecPatch(const std::string &type, PropSpec &spec, const json &patch, std::string &error) {
  const PropTypeInfo *info = FindPropType(type);
  if (!info) {
    error = "Unknown prop type '" + type + "'";
    return false;
  }
  PropSpec next = spec;
  Reader r(patch, "The prop settings", error);
  r.Str("preset", next.preset, 120);
  for (const auto &[key, target] : {std::pair<const char *, json *>{"base", &next.base}, {"params", &next.params}})
    if (const json *v = r.Take(key)) {
      if (!v->is_object()) {
        error = std::string("'") + key + "' must be an object";
        return false;
      }
      for (const auto &[name, value] : v->items()) {
        const PropParamDef *p = FindParam(*info, name);
        if (!p) {
          std::vector<std::string> known;
          for (const PropParamDef &d : info->params)
            known.push_back(d.key);
          error = "A " + type + " has no parameter '" + name + "'. It has: " + Joined(known);
          return false;
        }
        if (value.is_null()) {
          target->erase(name);
          continue;
        }
        json checked = CheckedParam(*p, value, error);
        if (checked.is_null())
          return false;
        (*target)[name] = std::move(checked);
      }
    }
  if (const json *v = r.Take("locks")) {
    if (!v->is_array())
      r.Fail("'locks' must be a list of parameter names");
    next.locks.clear();
    for (const json &k : r.ok ? *v : json::array()) {
      if (!k.is_string() || !FindParam(*info, k.get<std::string>())) {
        r.Fail("cannot lock " + k.dump() + ": no such parameter");
        break;
      }
      if (!next.Locked(k.get<std::string>()))
        next.locks.push_back(k.get<std::string>());
    }
  }
  if (const json *v = r.Take("parts")) {
    if (!v->is_object())
      r.Fail("'parts' must be an object of part name -> settings");
    for (const auto &[name, value] : (r.ok ? *v : json::object()).items()) {
      if (value.is_null()) {
        next.parts.erase(name);
        continue;
      }
      PropPartOverride o;
      if (const auto it = next.parts.find(name); it != next.parts.end())
        o = it->second;
      Reader p(value, "Part '" + name + "'", error);
      p.Bool("hidden", o.hidden);
      p.Str("mesh", o.mesh);
      p.Bool("fit", o.fit);
      p.Str("texture", o.texture);
      p.Num("textureTile", o.textureTile, 0.0f, 100.0f);
      p.Choice("material", o.material, PropMaterialTypes(), true);
      p.Col("color", o.color);
      p.Vec3("offset", o.offset, -100.0f, 100.0f);
      p.Vec3("rotation", o.rotation, -3600.0f, 3600.0f);
      p.Vec3("scale", o.scale, 0.001f, 1000.0f);
      if (!p.Done())
        return false;
      if (!o.mesh.empty() && !gltf::IsGltfPath(o.mesh)) {
        error = "Part '" + name + "': the mesh must be a .gltf or .glb file";
        return false;
      }
      if (o == PropPartOverride{})
        next.parts.erase(name);
      else
        next.parts[name] = o;
    }
  }
  if (const json *v = r.Take("decals")) {
    if (!v->is_array() || v->size() > 64)
      r.Fail("'decals' must be a list of at most 64 decals");
    next.decals.clear();
    for (const json &item : r.ok ? *v : json::array()) {
      PropDecal d;
      Reader p(item, "A decal", error);
      p.Choice("type", d.type, PropDecalTypes(), false);
      p.Str("part", d.part, 80);
      p.Choice("face", d.face, kFaces, false);
      p.Num("u", d.u, 0.0f, 1.0f);
      p.Num("v", d.v, 0.0f, 1.0f);
      p.Num("size", d.size, 0.002f, 10.0f);
      p.Num("rotation", d.rotation, -360.0f, 360.0f);
      p.Num("opacity", d.opacity, 0.0f, 1.0f);
      p.Col("color", d.color);
      p.Str("text", d.text, 200);
      p.Str("image", d.image);
      if (!p.Done())
        return false;
      if (d.type == "image" && d.image.empty()) {
        error = "An image decal needs 'image', a PNG file";
        return false;
      }
      next.decals.push_back(std::move(d));
    }
  }
  if (const json *v = r.Take("textureSize")) {
    const int n = v->is_number_integer() ? v->get<int>() : -1;
    if (n != 0 && n != 256 && n != 512 && n != 1024 && n != 2048)
      r.Fail("'textureSize' must be 0 (automatic), 256, 512, 1024 or 2048");
    next.textureSize = n;
  }
  if (!r.Done())
    return false;
  spec = std::move(next);
  return true;
}

// ---- Presets ----------------------------------------------------------------

const std::vector<PropPreset> &BuiltinPropPresets() {
  static const std::vector<PropPreset> presets = [] {
    std::vector<PropPreset> out;
    const auto add = [&](const char *id, const char *label, const char *type, uint32_t seed, float wear, json base, const char *description) {
      PropPreset p;
      p.id = id;
      p.label = label;
      p.type = type;
      p.seed = seed;
      p.wear = wear;
      p.description = description;
      p.builtin = true;
      p.spec.preset = id;
      p.spec.base = std::move(base);
      out.push_back(std::move(p));
    };
    add("toilet_sekolah_bersih", "Toilet sekolah (bersih)", "toilet", 11, 0.06f, {{"lid", "missing"}, {"flush", "button"}, {"limescale", 0.1}, {"color", "#EBEAE5"}}, "School toilet, scrubbed.");
    add("toilet_sekolah_kotor", "Toilet sekolah (kotor)", "toilet", 12, 0.82f, {{"lid", "missing"}, {"flush", "lever"}, {"limescale", 0.95}, {"stains", 0.85}, {"color", "#DDD8C6"}, {"seat_color", "#CFC8B2"}}, "Neglected school toilet with limescale, drips and cracks.");
    add("toilet_jongkok", "Toilet jongkok", "toilet", 7, 0.45f, {{"style", "squat"}, {"limescale", 0.6}}, "Squat toilet.");
    add("wastafel_tua", "Wastafel tua", "sink", 5, 0.7f, {{"style", "wall"}, {"faucet", "two_taps"}, {"stains", 0.8}}, "Old wall-hung basin.");
    add("rak_buku_rapi", "Rak buku (rapi)", "bookshelf", 21, 0.10f, {{"tidiness", 0.96}, {"fill", 0.92}, {"sag", 0.1}, {"palette", "mixed"}}, "Well-kept bookcase.");
    add("rak_buku_berantakan", "Rak buku (berantakan)", "bookshelf", 22, 0.55f, {{"tidiness", 0.12}, {"fill", 0.66}, {"sag", 0.8}, {"palette", "textbook"}}, "Messy bookcase: leaning, lying and missing books.");
    add("rak_buku_antik", "Rak buku antik", "bookshelf", 23, 0.45f, {{"palette", "antique"}, {"crown", true}, {"cabinet_base", true}, {"material", "wood"}, {"color", "#4F3321"}}, "Dark library bookcase with leather volumes.");
    add("buku_tua", "Buku tua", "book", 31, 0.65f, {{"hardcover", true}, {"color", "#4A2A1B"}, {"page_color", "#CDB98D"}, {"thickness", 0.045}}, "Old leather-brown book.");
    add("tumpukan_buku_pelajaran", "Tumpukan buku pelajaran", "book_stack", 32, 0.25f, {{"palette", "textbook"}, {"count", 7}}, "Stack of school books.");
    add("meja_sekolah_coretan", "Meja sekolah (coretan)", "school_desk", 41, 0.55f, {{"graffiti", 6}, {"chair_offset", 0.7}}, "School desk covered in scribbles.");
    add("loker_sekolah", "Loker sekolah", "cabinet", 42, 0.30f, {{"doors", 3}, {"tiers", 2}, {"width", 1.05}, {"stickers", 3}, {"color", "#5E7F8E"}}, "School lockers.");
    add("loker_terbengkalai", "Loker terbengkalai", "cabinet", 43, 0.90f, {{"doors", 2}, {"tiers", 2}, {"open_doors", 2}, {"color", "#64736A"}, {"stains", 0.9}}, "Abandoned rusty lockers with open doors.");
    add("lemari_tua", "Lemari tua", "wardrobe", 51, 0.55f, {{"door_style", "panel"}, {"crown", true}, {"color", "#4E3220"}, {"handle", "knob"}}, "Dark old wardrobe.");
    add("lemari_cat_putih", "Lemari cat putih", "wardrobe", 52, 0.35f, {{"material", "painted_wood"}, {"color", "#CBC7B8"}, {"door_style", "louver"}}, "White painted wardrobe.");
    add("meja_makan_bulat", "Meja makan bulat", "table", 61, 0.20f, {{"top", "round"}, {"width", 1.1}, {"depth", 1.1}, {"legs", "turned"}}, "Round dining table.");
    add("ranjang_rumah_sakit", "Ranjang rumah sakit", "bed", 71, 0.65f, {{"frame", "metal"}, {"color", "#A9ADA4"}, {"sheet_color", "#BDB8A6"}, {"blanket", false}}, "Worn hospital bed.");
    add("drum_karat", "Drum karat", "barrel", 81, 0.85f, {{"style", "drum"}, {"color", "#4B6C7C"}, {"stains", 0.9}}, "Rusty steel drum.");
    add("peti_gudang", "Peti gudang", "crate", 82, 0.40f, {{"label", "FRAGILE"}, {"diagonal", true}}, "Shipping crate with stencil.");
    add("makam_tua", "Makam tua", "tombstone", 91, 0.75f, {{"moss", 0.7}, {"lean", 8.0}, {"style", "rounded"}}, "Mossy, crooked gravestone.");
    add("pohon_mati", "Pohon mati", "tree", 92, 0.50f, {{"style", "bare"}, {"crooked", 0.9}, {"branches", 9}}, "Dead crooked tree.");
    return out;
  }();
  return presets;
}

namespace {
bool ValidId(const std::string &id) {
  return !id.empty() && id.size() <= 80 && id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos;
}
std::string IdFrom(const std::string &name) {
  std::string out;
  for (const char ch : name) {
    const unsigned char c = (unsigned char)ch;
    if (std::isalnum(c) && c < 128)
      out += (char)std::tolower(c);
    else if (!out.empty() && out.back() != '_' && (c == ' ' || c == '_' || c == '-'))
      out += ch == '-' ? '-' : '_';
  }
  while (!out.empty() && (out.back() == '_' || out.back() == '-'))
    out.pop_back();
  return out.substr(0, 80);
}
bool ReadPreset(const fs::path &path, PropPreset &out, std::string &error) {
  std::ifstream in(path, std::ios::binary);
  const json j = json::parse(in, nullptr, false);
  if (!j.is_object() || !j.contains("type") || !j["type"].is_string()) {
    error = "not a prop preset";
    return false;
  }
  const std::string file = path.filename().string();
  out.id = file.substr(0, file.size() - std::string(kPropPresetSuffix).size());
  out.type = j["type"];
  out.label = j.contains("label") && j["label"].is_string() ? j["label"].get<std::string>() : out.id;
  out.description = j.contains("description") && j["description"].is_string() ? j["description"].get<std::string>() : "";
  out.seed = j.contains("seed") && j["seed"].is_number_unsigned() ? j["seed"].get<uint32_t>() : 1u;
  out.wear = j.contains("wear") && j["wear"].is_number() ? Saturate(j["wear"].get<float>()) : 0.2f;
  out.path = path.string();
  if (j.contains("prop") && !ApplyPropSpecPatch(out.type, out.spec, j["prop"], error))
    return false;
  if (!FindPropType(out.type)) {
    error = "unknown prop type '" + out.type + "'";
    return false;
  }
  out.spec.preset = out.id;
  return true;
}
} // namespace

std::vector<PropPreset> ListPropPresets(const std::string &projectRoot, std::vector<std::string> *warnings) {
  std::vector<PropPreset> out = BuiltinPropPresets();
  if (projectRoot.empty())
    return out;
  std::error_code ec;
  std::vector<fs::path> files;
  for (fs::directory_iterator it(fs::path(projectRoot) / kPropPresetFolder, ec), end; !ec && it != end; it.increment(ec))
    if (it->path().filename().string().ends_with(kPropPresetSuffix))
      files.push_back(it->path());
  std::sort(files.begin(), files.end());
  for (const fs::path &f : files) {
    PropPreset p;
    std::string error;
    if (!ReadPreset(f, p, error)) {
      if (warnings)
        warnings->push_back(f.filename().string() + ": " + error);
      continue;
    }
    const auto same = std::find_if(out.begin(), out.end(), [&](const PropPreset &o) { return o.id == p.id; });
    if (same != out.end())
      *same = std::move(p);
    else
      out.push_back(std::move(p));
  }
  return out;
}

bool FindPropPreset(const std::string &projectRoot, const std::string &id, PropPreset &out) {
  for (PropPreset &p : ListPropPresets(projectRoot))
    if (p.id == id) {
      out = std::move(p);
      return true;
    }
  return false;
}

bool SavePropPreset(const std::string &projectRoot, PropPreset &preset, bool overwrite, std::string &error) {
  if (projectRoot.empty()) {
    error = "Presets are saved in a project; open one first";
    return false;
  }
  if (!FindPropType(preset.type)) {
    error = "Unknown prop type '" + preset.type + "'";
    return false;
  }
  if (preset.id.empty())
    preset.id = IdFrom(preset.label);
  if (!ValidId(preset.id)) {
    error = "A preset name needs letters or digits (a-z, 0-9, _ and -)";
    return false;
  }
  if (preset.label.empty())
    preset.label = preset.id;
  const fs::path dir = fs::path(projectRoot) / kPropPresetFolder, path = dir / (preset.id + kPropPresetSuffix);
  std::error_code ec;
  if (!overwrite && fs::exists(path, ec)) {
    error = "A preset named '" + preset.id + "' already exists";
    return false;
  }
  fs::create_directories(dir, ec);
  if (ec) {
    error = "Cannot create " + dir.string() + ": " + ec.message();
    return false;
  }
  PropSpec spec = preset.spec;
  spec.preset.clear();
  const json j = {{"format", "ilmeee-prop-preset"}, {"version", 1}, {"label", preset.label}, {"description", preset.description}, {"type", preset.type},
                  {"seed", preset.seed}, {"wear", Rounded(preset.wear)}, {"prop", PropSpecToJson(spec)}};
  const fs::path temp = path.string() + ".tmp";
  {
    std::ofstream file(temp, std::ios::binary | std::ios::trunc);
    file << j.dump(2) << '\n';
    if (!file.flush()) {
      error = "Cannot write " + temp.string();
      file.close();
      fs::remove(temp, ec);
      return false;
    }
  }
  fs::rename(temp, path, ec);
  if (ec) {
    error = "Cannot write " + path.string() + ": " + ec.message();
    std::error_code ignored;
    fs::remove(temp, ignored);
    return false;
  }
  preset.spec.preset = preset.id;
  preset.builtin = false;
  preset.path = path.string();
  return true;
}

void ApplyPropPreset(const PropPreset &preset, std::string &type, PropSpec &spec, uint32_t &seed, float &wear) {
  PropSpec next = preset.spec;
  next.preset = preset.id;
  if (type == preset.type) {
    const json now = ResolvePropParams(type, spec, seed);
    for (const std::string &key : spec.locks)
      if (now.contains(key)) {
        next.params[key] = now[key];
        if (!next.Locked(key))
          next.locks.push_back(key);
      }
    for (const auto &[name, part] : spec.parts)
      next.parts.emplace(name, part);
    if (next.decals.empty())
      next.decals = spec.decals;
    if (!next.textureSize)
      next.textureSize = spec.textureSize;
  }
  type = preset.type;
  spec = std::move(next);
  seed = preset.seed;
  wear = preset.wear;
}

json PropCatalogToJson(const std::string &projectRoot, const std::string &onlyType) {
  json types = json::array();
  for (const PropTypeInfo &t : PropTypes()) {
    if (!onlyType.empty() && t.type != onlyType)
      continue;
    json params = json::array();
    for (const PropParamDef &p : t.params) {
      json j = {{"key", p.key}, {"label", p.label}, {"group", p.group}, {"type", p.type}, {"default", p.def}, {"variesWithSeed", p.vary > 0.0f}};
      if (p.type == "float" || p.type == "int") {
        j["min"] = Rounded(p.min);
        j["max"] = Rounded(p.max);
      }
      if (!p.options.empty())
        j["options"] = p.options;
      if (!p.help.empty())
        j["help"] = p.help;
      params.push_back(std::move(j));
    }
    json entry = {{"type", t.type}, {"label", t.label}, {"category", t.category}, {"description", t.description}, {"params", std::move(params)}};
    if (!onlyType.empty())
      entry["parts"] = PropPartNames(t.type, {}, 1);
    types.push_back(std::move(entry));
  }
  json presets = json::array();
  std::vector<std::string> warnings;
  for (const PropPreset &p : ListPropPresets(projectRoot, &warnings))
    if (onlyType.empty() || p.type == onlyType)
      presets.push_back({{"id", p.id}, {"label", p.label}, {"type", p.type}, {"description", p.description}, {"wear", Rounded(p.wear)}, {"seed", p.seed}, {"builtin", p.builtin}});
  json out = {{"propTypes", std::move(types)}, {"presets", std::move(presets)}, {"partMaterials", PropMaterialTypes()}, {"decalTypes", PropDecalTypes()}, {"decalFaces", kFaces}};
  if (!warnings.empty())
    out["warnings"] = warnings;
  return out;
}

// ---- Overrides --------------------------------------------------------------

namespace detail {
namespace {
bool FindFile(const std::string &path, const std::string &projectRoot, std::string &out) {
  std::error_code ec;
  const fs::path p(path);
  for (const fs::path &c : p.is_absolute() ? std::vector<fs::path>{p} : std::vector<fs::path>{fs::path(projectRoot) / p})
    if (fs::is_regular_file(c, ec)) {
      out = fs::absolute(c, ec).lexically_normal().string();
      return true;
    }
  return false;
}

bool ImportPart(Assembly &a, Part &part, const PropPartOverride &o, const std::string &file, std::string &error) {
  gltf::Model model;
  if (!gltf::Load(file, model, error))
    return false;
  const vec3 from = model.boundsMin, size = glm::max(model.boundsMax - model.boundsMin, vec3(1e-5f));
  mat4 m(1.0f);
  if (o.fit && !part.verts.empty()) {
    vec3 lo, hi;
    a.PartBounds(part, lo, hi);
    const vec3 room = glm::max(hi - lo, vec3(1e-4f)), k = room / size;
    const float s = std::min({k.x, k.y, k.z});
    // Centred, standing where the old part stood.
    const vec3 at((lo.x + hi.x) * 0.5f, lo.y, (lo.z + hi.z) * 0.5f), pivot((model.boundsMin.x + model.boundsMax.x) * 0.5f, from.y, (model.boundsMin.z + model.boundsMax.z) * 0.5f);
    m = glm::translate(mat4(1.0f), at) * glm::scale(mat4(1.0f), vec3(s)) * glm::translate(mat4(1.0f), -pivot);
  }
  ImportedPart imported;
  imported.name = part.name;
  imported.meshPath = o.mesh;
  for (const gltf::Part &src : model.parts) {
    ImportedPart::Piece piece;
    piece.material = src.name;
    piece.texture = src.texturePath;
    piece.color = src.baseColor;
    piece.alphaCutoff = src.alphaCutoff;
    std::map<uint32_t, uint32_t> remap;
    for (uint32_t i = src.indexOffset; i < src.indexOffset + src.indexCount; ++i) {
      const auto [it, added] = remap.try_emplace(model.indices[i], (uint32_t)piece.verts.size());
      if (added) {
        const gltf::Vertex &v = model.vertices[model.indices[i]];
        piece.verts.push_back({vec3(m * glm::vec4(v.pos, 1.0f)), v.normal, v.uv});
      }
      piece.tris.push_back(it->second);
    }
    if (!piece.tris.empty())
      imported.pieces.push_back(std::move(piece));
  }
  part.verts.clear();
  part.tris.clear();
  part.triChart.clear();
  a.imported.push_back(std::move(imported));
  return true;
}

void MovePart(std::vector<Vertex> &verts, const mat4 &m, const glm::mat3 &n) {
  for (Vertex &v : verts) {
    v.pos = vec3(m * glm::vec4(v.pos, 1.0f));
    v.normal = glm::normalize(n * v.normal);
  }
}
} // namespace

bool AssembleProp(const std::string &type, const PropSpec &spec, uint32_t seed, float wear, const std::string &projectRoot, Assembly &a, std::string &error) {
  if (!BuildProp(type, ResolvePropParams(type, spec, seed), seed, wear, a)) {
    error = "Unknown prop type '" + type + "'";
    return false;
  }
  for (const auto &[name, o] : spec.parts) {
    const int index = a.FindPart(name);
    if (index < 0)
      continue; // this variation does not have the part (no lid, no drawer)
    Part &part = a.parts[(size_t)index];
    if (o.hidden) {
      part.verts.clear();
      part.tris.clear();
      part.triChart.clear();
      continue;
    }
    std::string texture;
    if (!o.texture.empty() && !FindFile(o.texture, projectRoot, texture)) {
      error = "Part '" + name + "': texture not found: " + o.texture;
      return false;
    }
    vec3 color;
    const bool tinted = ParseColor(o.color, color);
    Mat mat;
    const bool rematerial = ParseMaterial(o.material, mat);
    for (Chart &c : a.charts)
      if (c.part == index) {
        if (rematerial && c.surface.mat != mat) {
          c.surface.mat = mat;
          c.surface.accent = vec3(-1.0f);
          if (!tinted)
            c.surface.color = DefaultColor(mat);
        }
        if (tinted)
          c.surface.color = color;
      }
    vec3 lo, hi;
    a.PartBounds(part, lo, hi);
    if (!o.mesh.empty()) {
      std::string file;
      if (!FindFile(o.mesh, projectRoot, file)) {
        error = "Part '" + name + "': mesh not found: " + o.mesh;
        return false;
      }
      if (!ImportPart(a, part, o, file, error)) {
        error = "Part '" + name + "': " + error;
        return false;
      }
      for (auto &piece : a.imported.back().pieces) {
        if (!texture.empty())
          piece.texture = texture;
        if (tinted)
          piece.color = glm::vec4(color, piece.color.a);
      }
    } else {
      part.texture = texture;
      part.textureTile = o.textureTile;
    }
    if (o.offset != vec3(0.0f) || o.rotation != vec3(0.0f) || o.scale != vec3(1.0f)) {
      const vec3 pivot = lo.x <= hi.x ? (lo + hi) * 0.5f : vec3(0.0f);
      mat4 m = glm::translate(mat4(1.0f), pivot + o.offset);
      m = glm::rotate(m, glm::radians(o.rotation.y), vec3(0, 1, 0));
      m = glm::rotate(m, glm::radians(o.rotation.x), vec3(1, 0, 0));
      m = glm::rotate(m, glm::radians(o.rotation.z), vec3(0, 0, 1));
      m = glm::translate(glm::scale(m, o.scale), -pivot);
      const glm::mat3 n = glm::transpose(glm::inverse(glm::mat3(m)));
      if (!o.mesh.empty())
        for (auto &piece : a.imported.back().pieces)
          MovePart(piece.verts, m, n);
      else
        MovePart(part.verts, m, n);
    }
  }
  for (size_t i = 0; i < spec.decals.size(); ++i) {
    PropDecal d = spec.decals[i];
    if (d.type == "image" && !FindFile(d.image, projectRoot, d.image)) {
      error = "Decal image not found: " + d.image;
      return false;
    }
    a.AddDecal(d, Hash(seed, 900u + (uint32_t)i)); // parts come and go: no error
  }
  return true;
}
} // namespace detail

} // namespace ilmeee::envgen
