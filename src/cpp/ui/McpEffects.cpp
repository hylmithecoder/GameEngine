// MCP tools for the named settings (SceneParams.hpp): the audio mixer and a
// generic read / fade of anything scripts can fade.
#include "../../../include/core_engine/net/McpServer.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include <cmath>

namespace {
using json = ilmeee::net::json;

json Error(const std::string &message) { return {{"error", message}}; }

json ToJson(const ilmeee::ParamValue &p, bool isBool) {
  if (p.count == 1)
    return isBool ? json(p.v[0] != 0.0f) : json(p.v[0]);
  json out = json::array();
  for (int c = 0; c < p.count; ++c)
    out.push_back(p.v[(size_t)c]);
  return out;
}

// {"pitch": 1, ...} of every setting `visit` walks.
template <class Visit> json ValuesJson(Visit &&visit) {
  json out = json::object();
  visit([&](std::string_view name, const auto &field, auto...) {
    using T = std::remove_cvref_t<decltype(field)>;
    if constexpr (std::is_same_v<T, std::string>)
      out[std::string(name)] = field;
    else
      out[std::string(name)] =
          ToJson(ilmeee::params::ToValue(field), std::is_same_v<T, bool>);
  });
  return out;
}

bool Numbers(const json &value, std::array<float, 4> &out, int &count) {
  count = 0;
  if (value.is_boolean()) {
    out[0] = value.get<bool>() ? 1.0f : 0.0f;
    count = 1;
    return true;
  }
  const auto add = [&](const json &n) {
    if (!n.is_number() || !std::isfinite(n.get<double>()) || count == 4)
      return false;
    out[(size_t)count++] = n.get<float>();
    return true;
  };
  if (value.is_number())
    return add(value);
  if (!value.is_array() || value.empty())
    return false;
  for (const auto &n : value)
    if (!add(n))
      return false;
  return true;
}

bool ReadFade(const json &args, float &duration, ilmeee::FaceEasing &easing,
              std::string &error) {
  duration = 0.0f;
  easing = ilmeee::FaceEasing::Linear;
  if (const auto it = args.find("duration"); it != args.end()) {
    if (!it->is_number() || !((duration = it->get<float>()) >= 0.0f) ||
        duration > 600.0f) {
      error = "duration must be 0..600 seconds";
      return false;
    }
  }
  if (const auto it = args.find("easing"); it != args.end()) {
    for (int k = 0; k < (int)std::size(ilmeee::kFaceEasingNames); ++k)
      if (it->is_string() && *it == ilmeee::kFaceEasingNames[k]) {
        easing = (ilmeee::FaceEasing)k;
        return true;
      }
    error = "easing must be linear, easeIn, easeOut or easeInOut";
    return false;
  }
  return true;
}

} // namespace

// Applies {name: value} pairs, all or nothing. While playing they fade and
// are undone on Stop; while stopped they change the scene at once.
std::string MainWindow::ApplyMcpSettings(uint64_t object,
                                         const std::string &prefix,
                                         const json &values, float duration,
                                         int easing) {
  struct Change {
    std::string name;
    std::array<float, 4> v{};
    int count = 0;
  };
  auto &fader = nativeScriptContext.fader;
  std::vector<Change> changes;
  for (const auto &[key, value] : values.items()) {
    Change c;
    c.name = prefix + key;
    ilmeee::ParamValue now;
    if (!fader.Get(*sceneRenderer, object, c.name, now))
      return "Unknown setting '" + c.name + "'";
    if (!Numbers(value, c.v, c.count))
      return "'" + c.name + "' must be a number, true/false or an array of numbers";
    if (c.count == 3 && now.count == 4) { // colour without alpha
      c.v[3] = now.v[3];
      c.count = 4;
    }
    if (c.count != now.count)
      return "'" + c.name + "' takes " + std::to_string(now.count) + " number(s)";
    for (int i = 0; i < c.count; ++i)
      if (c.v[(size_t)i] < now.min || c.v[(size_t)i] > now.max) {
        char range[96];
        std::snprintf(range, sizeof range, "%g..%g", now.min, now.max);
        return "'" + c.name + "' must be " + range;
      }
    if (object == 0 && c.name == "sun.direction" &&
        c.v[0] * c.v[0] + c.v[1] * c.v[1] + c.v[2] * c.v[2] <= 1e-10f)
      return "'sun.direction' must not be zero";
    changes.push_back(std::move(c));
  }
  const bool stopped = builder.IsStopped();
  for (const Change &c : changes)
    fader.Fade(*sceneRenderer, object, c.name, c.v.data(), c.count,
               stopped ? 0.0f : duration, (ilmeee::FaceEasing)easing);
  if (stopped) {
    fader.Forget();
    if (!changes.empty())
      RecordEditorHistory();
  }
  return {};
}

ilmeee::net::json MainWindow::HandleMcpEffectsTool(const std::string &name,
                                                   const json &args) {
  const auto unknown = [&](std::initializer_list<const char *> allowed) {
    for (const auto &[key, value] : args.items())
      if (std::none_of(allowed.begin(), allowed.end(),
                       [&](const char *k) { return key == k; }))
        return "Unknown argument '" + key + "'";
    return std::string();
  };
  float duration = 0.0f;
  auto easing = ilmeee::FaceEasing::Linear;
  std::string error;
  if (!ReadFade(args, duration, easing, error))
    return Error(error);
  const bool playing = !builder.IsStopped();
  const auto done = [&](json out) {
    out["playing"] = playing;
    if (playing)
      out["note"] = "Changed in the running game only; Stop restores it.";
    return out;
  };

  const auto mixer = [&]() -> json {
    const ilmeee::AudioMixSettings &mix = sceneRenderer->GetAudioMix();
    json buses = json::object();
    for (int b = 0; b < ilmeee::kAudioBusCount; ++b)
      buses[ilmeee::kAudioBusIds[b]] = ValuesJson([&](auto &&v) {
        ilmeee::AudioBusSettings::Fields(mix.bus[(size_t)b], v);
      });
    return {{"buses", std::move(buses)}};
  };
  if (name == "get_audio_mixer")
    return mixer();
  if (name == "set_audio_mixer") {
    if (!(error = unknown({"buses", "duration", "easing"})).empty())
      return Error(error);
    const auto buses = args.find("buses");
    if (buses == args.end() || !buses->is_object())
      return Error("buses must be an object, e.g. {\"music\": {\"pitch\": 0.6}}");
    json flat = json::object(); // checked as a whole before anything changes
    for (const auto &[bus, values] : buses->items()) {
      const int b = ilmeee::FindAudioBus(bus);
      if (b < 0 || !values.is_object())
        return Error("buses are master, music, sfx, voice and ambience, each an object");
      for (const auto &[key, value] : values.items())
        flat[std::string(ilmeee::kAudioBusIds[b]) + "." + key] = value;
    }
    if (!(error = ApplyMcpSettings(0, "audio.", flat, duration, (int)easing)).empty())
      return Error(error);
    return done(mixer());
  }

  const auto postJson = [&]() -> json {
    const ilmeee::PostProcessSettings &post = sceneRenderer->GetPostProcess();
    json out = ValuesJson([&](auto &&v) {
      ilmeee::PostProcessSettings::Fields(post, v);
    });
    out["active"] = post.Active();
    out["available"] = sceneRenderer->PostProcessAvailable();
    return out;
  };
  if (name == "get_post_process")
    return postJson();
  if (name == "set_post_process") {
    if (!(error = unknown({"preset", "enabled", "sceneView", "saturation",
                           "contrast", "brightness", "temperature", "tint",
                           "vignette", "vignetteSmoothness", "vignetteColor",
                           "grain", "grainSize", "chromaticAberration", "vhs",
                           "scanlines", "duration", "easing"}))
             .empty())
      return Error(error);
    json flat = json::object();
    if (const auto it = args.find("preset"); it != args.end()) {
      if (!it->is_string())
        return Error("preset must be none, cold_horror, vhs, nightmare or noir");
      ilmeee::PostProcessSettings presetValues = sceneRenderer->GetPostProcess();
      if (!ilmeee::ApplyPostProcessPreset(presetValues, it->get<std::string>()))
        return Error("preset must be none, cold_horror, vhs, nightmare or noir");
      flat = ValuesJson([&](auto &&v) {
        ilmeee::PostProcessSettings::Fields(presetValues, v);
      });
    }
    for (const auto &[key, value] : args.items())
      if (key != "preset" && key != "duration" && key != "easing")
        flat[key] = value;
    if (!(error = ApplyMcpSettings(0, "post.", flat, duration, (int)easing)).empty())
      return Error(error);
    return done(postJson());
  }

  const auto vec3Json = [](const glm::vec3 &v) {
    return json::array({v.x, v.y, v.z});
  };
  if (name == "set_scene_fog") {
    if (!(error = unknown({"enabled", "mode", "color", "density", "start",
                           "end", "heightFog", "heightDensity", "heightBase",
                           "heightFalloff", "duration", "easing"}))
             .empty())
      return Error(error);
    json flat = json::object();
    const auto &cur = sceneRenderer->GetFog();
    float start = cur.start, end = cur.end;
    for (const auto &[key, value] : args.items()) {
      if (key == "duration" || key == "easing")
        continue;
      if (key == "mode") {
        ilmeee::FogMode mode = cur.mode;
        if (!value.is_string() ||
            !ilmeee::ParseFogMode(value.get<std::string>(), mode))
          return Error("mode must be linear, exponential or exponential_squared");
        flat["mode"] = static_cast<int>(mode);
      } else {
        if (key == "start" && value.is_number())
          start = value.get<float>();
        if (key == "end" && value.is_number())
          end = value.get<float>();
        flat[key] = value;
      }
    }
    if ((args.contains("start") || args.contains("end")) && end <= start)
      return Error("end must be greater than start");
    if (!(error = ApplyMcpSettings(0, "fog.", flat, duration, (int)easing))
             .empty())
      return Error(error);
    const auto &fog = sceneRenderer->GetFog();
    return done({{"enabled", fog.enabled},
                 {"mode", ilmeee::FogModeId(fog.mode)},
                 {"color", vec3Json(fog.color)},
                 {"density", fog.density},
                 {"start", fog.start},
                 {"end", fog.end},
                 {"heightFog", fog.heightFog},
                 {"heightDensity", fog.heightDensity},
                 {"heightBase", fog.heightBase},
                 {"heightFalloff", fog.heightFalloff},
                 {"note", "start/end are used by mode linear, density by the "
                          "exponential modes. While enabled, the sky is drawn "
                          "in the fog color instead of backgroundColor."}});
  }

  if (name == "set_scene_environment") {
    if (!(error = unknown({"backgroundColor", "sunDirection", "sunColor",
                           "sunIntensity", "sunVisible", "gridVisible",
                           "nprPreset", "npr", "bloomPreset", "bloom",
                           "duration", "easing"}))
             .empty())
      return Error(error);
    json flat = json::object();
    if (const auto it = args.find("backgroundColor"); it != args.end())
      flat["background"] = *it;
    if (const auto it = args.find("sunDirection"); it != args.end())
      flat["sun.direction"] = *it;
    if (const auto it = args.find("sunColor"); it != args.end())
      flat["sun.color"] = *it;
    if (const auto it = args.find("sunIntensity"); it != args.end())
      flat["sun.intensity"] = *it;
    if (const auto it = args.find("nprPreset"); it != args.end()) {
      if (!it->is_string())
        return Error("nprPreset must be a string");
      const std::string preset = it->get<std::string>();
      ilmeee::NprSettings npr;
      npr.enabled = true;
      if (preset == "anime_cel") {
      } else if (preset == "soft_toon") {
        npr.bands = 3;
        npr.softness = 0.2f;
        npr.shadowColor = {0.70f, 0.68f, 0.78f};
        npr.rimWidth = 0.3f;
        npr.rimStrength = 0.35f;
        npr.specular = false;
        npr.outlineColor = {0.25f, 0.20f, 0.22f};
        npr.outlineWidth = 1.0f;
      } else if (preset == "comic_ink") {
        npr.softness = 0.0f;
        npr.shadowColor = {0.35f, 0.35f, 0.40f};
        npr.rim = false;
        npr.specularSize = 0.03f;
        npr.specularStrength = 0.8f;
        npr.outlineColor = {0.0f, 0.0f, 0.0f};
        npr.outlineWidth = 3.0f;
      } else {
        return Error("nprPreset must be anime_cel, soft_toon or comic_ink");
      }
      for (const auto &[k, v] : ValuesJson([&](auto &&vis) {
             ilmeee::NprSettings::Fields(npr, vis);
           }).items())
        flat["npr." + k] = v;
    }
    if (const auto it = args.find("npr"); it != args.end()) {
      if (!it->is_object())
        return Error("npr must be an object");
      for (const auto &[k, v] : it->items())
        flat["npr." + k] = v;
    }
    if (const auto it = args.find("bloomPreset"); it != args.end()) {
      if (!it->is_string())
        return Error("bloomPreset must be a string");
      const std::string preset = it->get<std::string>();
      ilmeee::BloomSettings bloom = sceneRenderer->GetBloom();
      if (preset == "off") {
        flat["bloom.enabled"] = false;
      } else if (!ilmeee::ApplyBloomPreset(bloom, preset)) {
        return Error("bloomPreset must be subtle, neon_night, dreamy or off");
      } else {
        for (const auto &[k, v] : ValuesJson([&](auto &&vis) {
               ilmeee::BloomSettings::Fields(bloom, vis);
             }).items())
          flat["bloom." + k] = v;
      }
    }
    if (const auto it = args.find("bloom"); it != args.end()) {
      if (!it->is_object())
        return Error("bloom must be an object");
      for (const auto &[k, v] : it->items())
        flat["bloom." + k] = v;
    }
    if (const auto it = args.find("sunVisible"); it != args.end()) {
      if (!it->is_boolean())
        return Error("sunVisible must be a boolean");
    }
    if (const auto it = args.find("gridVisible"); it != args.end()) {
      if (!it->is_boolean())
        return Error("gridVisible must be a boolean");
    }
    if (!(error = ApplyMcpSettings(0, "", flat, duration, (int)easing)).empty())
      return Error(error);
    bool viewToggle = false;
    if (const auto it = args.find("sunVisible"); it != args.end()) {
      sceneRenderer->SetSunVisible(it->get<bool>());
      viewToggle = true;
    }
    if (const auto it = args.find("gridVisible"); it != args.end()) {
      sceneRenderer->SetGrid3DVisible(it->get<bool>());
      viewToggle = true;
    }
    if (viewToggle && flat.empty() && !playing)
      RecordEditorHistory();
    const glm::vec4 bg = sceneRenderer->GetBackgroundColor();
    const auto &npr = sceneRenderer->GetNpr();
    const auto &bloom = sceneRenderer->GetBloom();
    return done({{"backgroundColor", json::array({bg.r, bg.g, bg.b, bg.a})},
                 {"bloom",
                  {{"enabled", bloom.enabled},
                   {"threshold", bloom.threshold},
                   {"softKnee", bloom.softKnee},
                   {"intensity", bloom.intensity},
                   {"radius", bloom.radius},
                   {"iterations", bloom.iterations},
                   {"tint", vec3Json(bloom.tint)},
                   {"sceneView", bloom.sceneView},
                   {"available", sceneRenderer->BloomAvailable()}}},
                 {"sunDirection", vec3Json(sceneRenderer->sunLight.direction)},
                 {"sunColor", vec3Json(sceneRenderer->sunLight.color)},
                 {"sunIntensity", sceneRenderer->sunLight.intensity},
                 {"sunVisible", sceneRenderer->IsSunVisible()},
                 {"gridVisible", sceneRenderer->IsGrid3DVisible()},
                 {"npr",
                  {{"enabled", npr.enabled},
                   {"bands", npr.bands},
                   {"softness", npr.softness},
                   {"shadowColor", vec3Json(npr.shadowColor)},
                   {"rim", npr.rim},
                   {"rimColor", vec3Json(npr.rimColor)},
                   {"rimWidth", npr.rimWidth},
                   {"rimStrength", npr.rimStrength},
                   {"specular", npr.specular},
                   {"specularSize", npr.specularSize},
                   {"specularStrength", npr.specularStrength},
                   {"outline", npr.outline},
                   {"outlineColor", vec3Json(npr.outlineColor)},
                   {"outlineWidth", npr.outlineWidth}}}});
  }

  // Generic: one object (index) or the scene.
  uint64_t object = 0;
  size_t mesh = 0;
  if (const auto it = args.find("index"); it != args.end()) {
    if (!it->is_number_integer() || it->get<int64_t>() < 0 ||
        (uint64_t)it->get<int64_t>() >= sceneRenderer->GetMesh3DCount())
      return Error("Invalid object index");
    mesh = (size_t)it->get<int64_t>();
    object = sceneRenderer->meshes3d[mesh].objectId;
  }
  if (name == "list_settings") {
    if (!(error = unknown({"index", "prefix"})).empty())
      return Error(error);
    std::string prefix;
    if (const auto it = args.find("prefix"); it != args.end()) {
      if (!it->is_string())
        return Error("prefix must be a string");
      prefix = it->get<std::string>();
    }
    json list = json::array();
    const auto add = [&](std::string_view n, const auto &field, auto... range) {
      const auto p = ilmeee::params::ToValue(field);
      if (!p.count || !n.starts_with(prefix))
        return;
      json row = {{"name", std::string(n)},
                  {"value", ToJson(p, std::is_same_v<std::remove_cvref_t<decltype(field)>, bool>)}};
      if constexpr (sizeof...(range) == 2)
        row["range"] = json::array({(float)range...});
      list.push_back(std::move(row));
    };
    if (object) {
      const auto &m = sceneRenderer->meshes3d[mesh];
      ilmeee::ParamFader::VisitObject(m, add);
    } else {
      const auto env = sceneRenderer->GetEnvironment();
      ilmeee::SceneEnvironment::Fields(env, add);
    }
    return {{"settings", std::move(list)}};
  }
  if (name == "fade_setting") {
    if (!(error = unknown({"index", "name", "value", "duration", "easing"})).empty())
      return Error(error);
    const auto setting = args.find("name");
    if (setting == args.end() || !setting->is_string() || !args.contains("value"))
      return Error("name and value are required; list_settings shows the names");
    const json one = {{setting->get<std::string>(), args["value"]}};
    if (!(error = ApplyMcpSettings(object, "", one, duration, (int)easing)).empty())
      return Error(error);
    return done({{"name", *setting}, {"target", args["value"]},
                 {"duration", playing ? duration : 0.0f}});
  }
  return Error("Unknown tool " + name);
}
