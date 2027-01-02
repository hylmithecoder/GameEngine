// MCP tools for generated props: parameter lists, changing and randomizing a
// prop in the scene, presets. Creating one is generate_prop (McpTools.cpp).
#include "../../../include/core_engine/EnvironmentGenerator.hpp"
#include "../../../include/core_engine/net/McpServer.hpp"
#include "../../../include/ui/MainWindow.hpp"
#include "EnvironmentCreatorPanel.hpp"
#include <random>

using namespace ilmeee::envgen;

namespace {
using json = ilmeee::net::json;

json Error(const std::string &message) { return {{"error", message}}; }

std::string UnknownKey(const json &args, std::initializer_list<const char *> known) {
  if (args.is_object())
    for (const auto &[key, value] : args.items())
      if (std::none_of(known.begin(), known.end(), [&](const char *k) { return key == k; }))
        return key;
  return {};
}

bool ReadSeed(const json &args, uint32_t &seed, bool &given, std::string &error) {
  given = args.contains("seed");
  if (!given)
    return true;
  const json &v = args["seed"];
  if (!v.is_number_integer() || v.get<int64_t>() < 0 || v.get<int64_t>() > 0xFFFFFFFFll) {
    error = "seed must be a whole number, 0 or more";
    return false;
  }
  seed = (uint32_t)v.get<int64_t>();
  return true;
}

// Everything needed to change the prop again.
json Describe(const EnvironmentRecipe &r) {
  json out = {{"propType", r.propType}, {"seed", r.seed}, {"wear", r.wear}, {"recipeVersion", r.version}};
  if (r.version < 2) {
    out["note"] = "Made by the first generator (plain boxes, no parameters). set_prop_params with upgrade: true rebuilds it from detailed parts";
    return out;
  }
  const json spec = PropSpecToJson(r.prop);
  out["preset"] = r.prop.preset;
  out["params"] = ResolvePropParams(r.propType, r.prop, r.seed);
  out["setByHand"] = spec.value("params", json::object());
  out["locks"] = r.prop.locks;
  out["partNames"] = PropPartNames(r.propType, r.prop, r.seed);
  out["parts"] = spec.value("parts", json::object());
  out["decals"] = spec.value("decals", json::array());
  out["textureSize"] = r.prop.textureSize;
  return out;
}
} // namespace

json MainWindow::HandleMcpPropTool(const std::string &name, const json &args) {
  const std::string &project = projectHandler.projectPath;
  std::string error;

  if (name == "list_prop_types") {
    if (const std::string bad = UnknownKey(args, {"type"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    std::string type;
    if (args.contains("type")) {
      if (!args["type"].is_string())
        return Error("type must be a string");
      type = args["type"].get<std::string>();
      if (!FindPropType(type))
        return Error("Unknown prop type '" + type + "' (call list_prop_types without type for the list)");
      return PropCatalogToJson(project, type);
    }
    // The full list of every parameter is long: names here, details per type.
    json out = PropCatalogToJson(project);
    for (json &t : out["propTypes"]) {
      json keys = json::array();
      for (const json &p : t["params"])
        keys.push_back(p["key"]);
      t["params"] = std::move(keys);
    }
    out["note"] = "Call again with type for ranges, options, defaults and part names";
    return out;
  }

  const auto &object = args.contains("index") ? args["index"] : json();
  if (!object.is_number_integer() || object.get<int64_t>() < 0 ||
      object.get<int64_t>() >= (int64_t)sceneRenderer->GetMesh3DCount())
    return Error("Invalid object index");
  const size_t i = object.get<size_t>();
  const std::string recipePath = FindEnvironmentRecipeForAsset(sceneRenderer->GetMesh3DPath(i));
  EnvironmentRecipe recipe;
  if (recipePath.empty())
    return Error("This object is not a generated prop (no .ilmeeeenv.json next to its model)");
  if (!LoadEnvironmentRecipe(recipePath, recipe, error))
    return Error(error);
  if (recipe.kind != "prop")
    return Error("This object is a generated " + recipe.kind + ", not a single prop: use edit_environment");

  if (name == "get_prop") {
    if (const std::string bad = UnknownKey(args, {"index"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    json out = Describe(recipe);
    out["index"] = i;
    out["name"] = sceneRenderer->GetMesh3DName(i);
    return out;
  }

  if (name == "save_prop_preset") {
    if (const std::string bad = UnknownKey(args, {"index", "name", "description", "overwrite"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    if (recipe.version < 2)
      return Error("This prop was made by the first generator and has no parameters to save; upgrade it with set_prop_params first");
    if (!args.contains("name") || !args["name"].is_string() || args["name"].get<std::string>().empty())
      return Error("name is required");
    if ((args.contains("description") && !args["description"].is_string()) ||
        (args.contains("overwrite") && !args["overwrite"].is_boolean()))
      return Error("Invalid argument type");
    PropPreset preset;
    preset.label = args["name"].get<std::string>();
    preset.description = args.value("description", std::string());
    preset.type = recipe.propType;
    preset.seed = recipe.seed;
    preset.wear = recipe.wear;
    preset.spec = recipe.prop;
    if (!SavePropPreset(project, preset, args.value("overwrite", false), error))
      return Error(error);
    projectHandler.rootAsset = projectHandler.BuildAssetTree(project);
    return {{"preset", preset.id}, {"type", preset.type}, {"path", ProjectMediaPath(project, preset.path)}};
  }

  // The rest changes the scene.
  if (SceneStructureLocked())
    return Error("Stop play mode before editing the scene");
  if (CollabLockedByOther(i))
    return Error("This object is being edited by someone else in the room");

  if (name == "set_prop_params") {
    if (const std::string bad = UnknownKey(args, {"index", "params", "wear", "seed", "locks", "parts", "decals", "textureSize", "upgrade"});
        !bad.empty())
      return Error("Unknown argument: " + bad);
    if (args.contains("upgrade") && !args["upgrade"].is_boolean())
      return Error("upgrade must be a boolean");
    if (args.value("upgrade", false))
      UpgradeEnvironmentRecipe(recipe);
    if (recipe.version < 2)
      return Error("This prop was made by the first generator and has no parameters. Pass upgrade: true to rebuild it from detailed parts "
                   "(it will look different), or use edit_environment to change the old recipe");
    json patch = json::object();
    for (const char *key : {"params", "locks", "parts", "decals", "textureSize"})
      if (args.contains(key))
        patch[key] = args[key];
    if (patch.empty() && !args.contains("wear") && !args.contains("seed") && !args.contains("upgrade"))
      return Error("Provide params, wear, seed, locks, parts, decals or textureSize");
    if (args.contains("wear")) {
      if (!args["wear"].is_number())
        return Error("wear must be a number from 0 to 1");
      recipe.wear = std::clamp(args["wear"].get<float>(), 0.0f, 1.0f);
    }
    if (!ApplyPropSpecPatch(recipe.propType, recipe.prop, patch, error))
      return Error(error + " (see list_prop_types)");
    // A lock keeps what is there now, also against the seed given along.
    const json now = ResolvePropParams(recipe.propType, recipe.prop, recipe.seed);
    for (const std::string &key : recipe.prop.locks)
      recipe.prop.params[key] = now[key];
    bool given = false;
    if (!ReadSeed(args, recipe.seed, given, error))
      return Error(error);
  } else if (name == "randomize_prop") {
    if (const std::string bad = UnknownKey(args, {"index", "seed", "keep"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    if (recipe.version < 2)
      return Error("This prop was made by the first generator; upgrade it with set_prop_params first");
    uint32_t seed = 0;
    bool given = false;
    if (!ReadSeed(args, seed, given, error))
      return Error(error);
    if (!given)
      seed = (uint32_t)(std::random_device{}() & 0x7FFFFFFFu);
    PropSpec spec = recipe.prop;
    if (args.contains("keep")) { // locked for this roll only
      json locks = spec.locks;
      if (!args["keep"].is_array())
        return Error("keep must be a list of parameter names");
      for (const json &k : args["keep"])
        locks.push_back(k);
      if (!ApplyPropSpecPatch(recipe.propType, spec, {{"locks", locks}}, error))
        return Error(error);
    }
    RandomizeProp(recipe.propType, spec, recipe.seed, seed);
    spec.locks = recipe.prop.locks;
    recipe.prop = std::move(spec);
  } else if (name == "apply_prop_preset") {
    if (const std::string bad = UnknownKey(args, {"index", "preset", "seed", "wear"}); !bad.empty())
      return Error("Unknown argument: " + bad);
    if (!args.contains("preset") || !args["preset"].is_string())
      return Error("preset is required");
    PropPreset preset;
    if (!FindPropPreset(project, args["preset"].get<std::string>(), preset))
      return Error("Unknown prop preset '" + args["preset"].get<std::string>() + "' (see list_prop_types)");
    recipe.version = 2;
    recipe.materials.clear();
    ApplyPropPreset(preset, recipe.propType, recipe.prop, recipe.seed, recipe.wear);
    bool given = false;
    if (!ReadSeed(args, recipe.seed, given, error))
      return Error(error);
    if (args.contains("wear")) {
      if (!args["wear"].is_number())
        return Error("wear must be a number from 0 to 1");
      recipe.wear = std::clamp(args["wear"].get<float>(), 0.0f, 1.0f);
    }
  } else {
    return Error("Unknown tool: " + name);
  }

  BakeResult baked;
  if (!EnvironmentCreatorPanel::Rebake(*this, i, recipe, baked, error))
    return Error(error);
  RecordEditorHistory();
  json out = Describe(recipe);
  out["index"] = i;
  out["name"] = sceneRenderer->GetMesh3DName(i);
  out["triangleCount"] = baked.triangleCount;
  out["size"] = {baked.boundsMax.x - baked.boundsMin.x, baked.boundsMax.y - baked.boundsMin.y, baked.boundsMax.z - baked.boundsMin.z};
  return out;
}
