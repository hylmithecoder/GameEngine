#include "../include/core_engine/ScriptApiDocs.hpp"
#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
using json = nlohmann::json;

static const json *FindByName(const json &arr, const std::string &name) {
  for (const auto &item : arr) {
    if (item.is_object() && item.value("name", "") == name)
      return &item;
  }
  return nullptr;
}

static bool HasMethodContaining(const json &typeObj, const std::string &sub) {
  if (!typeObj.contains("methods"))
    return false;
  for (const auto &m : typeObj["methods"]) {
    if (m.value("signature", "").find(sub) != std::string::npos)
      return true;
  }
  return false;
}

static bool HasFieldContaining(const json &typeObj, const std::string &sub) {
  if (!typeObj.contains("fields"))
    return false;
  for (const auto &f : typeObj["fields"]) {
    if (f.value("declaration", "").find(sub) != std::string::npos)
      return true;
  }
  return false;
}

int main() {
  const fs::path sdkInclude(ILMEEE_SCRIPT_INCLUDE);

  // 1. Real SDK discovery & full extraction.
  const auto headers = ilmeee::DiscoverScriptSdkHeaders(sdkInclude);
  assert(headers.size() >= 6);
  assert(headers.front() == "core_engine/core/Component.hpp");

  const json full = ilmeee::HandleScriptingApiTool(
      json::object(), sdkInclude, {"WASD XZ", "Platformer"});
  assert(!full.contains("error"));
  assert(full["apiVersion"].get<int>() >= 8);
  assert(full["entryHeader"] == "core_engine/core/Component.hpp");
  assert(full["headerCount"].get<size_t>() == headers.size());
  assert(full["movementScripts"].size() == 2);

  // Component & its lifecycle/utility methods.
  const json *comp = FindByName(full["types"], "Component");
  assert(comp != nullptr);
  assert(HasFieldContaining(*comp, "gameObject"));
  assert(HasMethodContaining(*comp, "Update(float deltaTime)"));
  assert(HasMethodContaining(*comp, "OnTriggerEnter("));
  assert(HasMethodContaining(*comp, "OnCollisionEnter("));
  assert(HasMethodContaining(*comp, "Instantiate("));
  assert(HasMethodContaining(*comp, "Destroy("));
  assert(HasMethodContaining(*comp, "StartCoroutine("));
  assert(HasMethodContaining(*comp, "IsKeyPressed("));

  // GameObject & typed SceneObjects + nested enums.
  const json *go = FindByName(full["types"], "GameObject");
  assert(go != nullptr);
  assert(HasMethodContaining(*go, "SetPosition("));
  assert(HasMethodContaining(*go, "As()"));

  const json *light = FindByName(full["types"], "LightGameObject");
  assert(light != nullptr);
  assert(light->contains("nestedEnums"));
  assert(FindByName((*light)["nestedEnums"], "Type") != nullptr);
  assert(HasMethodContaining(*light, "SetIntensity("));

  const json *phys = FindByName(full["types"], "PhysicsGameObject");
  assert(phys != nullptr);
  assert(HasMethodContaining(*phys, "AddImpulse("));
  assert(HasMethodContaining(*phys, "IsGrounded("));

  const json *collider = FindByName(full["types"], "ColliderGameObject");
  assert(collider != nullptr);
  assert(collider->contains("nestedEnums"));
  assert(FindByName((*collider)["nestedEnums"], "Shape") != nullptr);

  // Coroutines & ScriptableObject + macro.
  const json *coro = FindByName(full["types"], "Coroutine");
  assert(coro != nullptr);
  assert(FindByName(full["types"], "WaitForSeconds") != nullptr);
  const json *waitUntil = FindByName(full["types"], "WaitUntil");
  assert(waitUntil != nullptr);
  assert(HasFieldContaining(*waitUntil, "condition"));
  assert(!HasMethodContaining(*waitUntil, "condition"));
  assert((*waitUntil)["methods"].size() == 2);
  assert(FindByName(full["types"], "WaitWhile") != nullptr);

  const json *so = FindByName(full["types"], "ScriptableObject");
  assert(so != nullptr);
  assert(HasMethodContaining(*so, "OnLoad()"));
  const json *soMacro = FindByName(full["macros"], "ILMEEE_SCRIPTABLE_OBJECT");
  assert(soMacro != nullptr);
  assert(soMacro->value("signature", "") == "ILMEEE_SCRIPTABLE_OBJECT(Name)");

  // Top-level enums & Prop comments.
  const json *propEnum = FindByName(full["enums"], "Prop");
  assert(propEnum != nullptr);
  assert((*propEnum)["values"].size() >= 50);
  const json *audioPlaying = FindByName((*propEnum)["values"], "AudioPlaying");
  assert(audioPlaying != nullptr);
  assert(audioPlaying->value("doc", "").find("read-only") != std::string::npos);

  assert(FindByName(full["enums"], "ObjectKind") != nullptr);
  assert(FindByName(full["enums"], "Command") != nullptr);
  assert(FindByName(full["enums"], "ScriptValueType") != nullptr);

  // Inspector field types extracted from FieldType<T> + ScriptProperties::Field.
  assert(full.contains("inspectorFieldTypes"));
  auto hasInspectorType = [&](const std::string &t) {
    for (const auto &ft : full["inspectorFieldTypes"])
      if (ft.value("inspectorType", "") == t)
        return true;
    return false;
  };
  for (const char *t : {"Float", "Bool", "String", "Vec3", "Object", "Asset", "List"})
    assert(hasInspectorType(t));

  // Short-name aliases inside #ifdef ILMEEE_SCRIPT_BUILD.
  const json *audioAlias = FindByName(full["aliases"], "AudioGameObject");
  assert(audioAlias != nullptr);
  assert(audioAlias->value("scriptBuildOnly", false) == true);

  // 2. Filtering: symbol, header, query, summaryOnly, includeSource, errors.
  const json bySymbol =
      ilmeee::HandleScriptingApiTool({{"symbol", "PhysicsGameObject"}}, sdkInclude);
  assert(!bySymbol.contains("error"));
  assert(bySymbol["types"].size() == 1);
  assert(bySymbol["types"][0]["name"] == "PhysicsGameObject");

  const json byHeader = ilmeee::HandleScriptingApiTool(
      {{"header", "Coroutine.hpp"}, {"includeSource", true}}, sdkInclude);
  assert(!byHeader.contains("error"));
  assert(byHeader["headers"].size() == 1);
  assert(byHeader["sources"].size() == 1);
  assert(byHeader["sources"][0]["content"].get<std::string>().find("WaitForSeconds") !=
         std::string::npos);

  const json byQuery =
      ilmeee::HandleScriptingApiTool({{"query", "AddImpulse"}}, sdkInclude);
  assert(!byQuery.contains("error"));
  assert(byQuery["types"].size() == 1);
  assert(byQuery["types"][0]["name"] == "PhysicsGameObject");
  assert(byQuery["types"][0]["methods"].size() == 1);

  const json summary =
      ilmeee::HandleScriptingApiTool({{"summaryOnly", true}}, sdkInclude);
  assert(!summary.contains("error"));
  const json *compSummary = FindByName(summary["types"], "Component");
  assert(compSummary != nullptr);
  assert(!compSummary->contains("methods"));
  assert((*compSummary)["methodCount"].get<size_t>() >= 15);

  assert(ilmeee::HandleScriptingApiTool({{"bogus", 1}}, sdkInclude).contains("error"));
  assert(ilmeee::HandleScriptingApiTool({{"summaryOnly", "yes"}}, sdkInclude)
             .contains("error"));

  // 3. MCP Resources (list, read overview/full/header, path traversal rejected).
  const json resList = ilmeee::ListScriptingApiResources(sdkInclude);
  assert(resList.size() == headers.size() + 2);
  const json overviewRes = ilmeee::ReadScriptingApiResource(
      "ilmeee://scripting-api/overview", sdkInclude);
  assert(!overviewRes.contains("error"));
  assert(overviewRes["mimeType"] == "application/json");
  assert(json::parse(overviewRes["text"].get<std::string>())["apiVersion"] ==
         full["apiVersion"]);

  const json hdrRes = ilmeee::ReadScriptingApiResource(
      "ilmeee://scripting-api/header/core_engine/core/Component.hpp", sdkInclude);
  assert(!hdrRes.contains("error"));
  assert(hdrRes["mimeType"] == "text/x-c++hdr");
  assert(hdrRes["text"].get<std::string>().find("class Component") !=
         std::string::npos);

  const json traversal = ilmeee::ReadScriptingApiResource(
      "ilmeee://scripting-api/header/../../CMakeLists.txt", sdkInclude);
  assert(traversal.contains("error"));

  // 4. Non-hardcoded proof: add a brand-new header in a temporary SDK folder
  //    and confirm it is automatically discovered and parsed.
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const fs::path tmpSdk =
      fs::temp_directory_path() / ("ilmeee_sdk_docs_test_" + std::to_string(stamp));
  std::error_code ec;
  fs::create_directories(tmpSdk / "core_engine/script", ec);
  assert(!ec);
  {
    std::ofstream out(tmpSdk / "core_engine/script/ParticleGameObject.hpp");
    out << "#pragma once\n"
           "// Particle emitter scripting view.\n"
           "namespace ilmeee::script {\n"
           "inline constexpr uint32_t kApiVersion = 99;\n"
           "// Particle simulation space.\n"
           "enum class ParticleSpace { Local = 0, World = 1 };\n"
           "// Controls an attached particle emitter.\n"
           "class ParticleGameObject : public GameObject {\n"
           "public:\n"
           "  enum class BurstMode { Once, Loop };\n"
           "  // Starts emitting particles immediately.\n"
           "  bool EmitBurst(int count) const { (void)count; return true; }\n"
           "  float emissionRate = 10.0f; // particles per second\n"
           "private:\n"
           "  int secretInternal_ = 0;\n"
           "};\n"
           "} // namespace ilmeee::script\n"
           "#ifdef ILMEEE_SCRIPT_BUILD\n"
           "using ParticleGameObject = ilmeee::script::ParticleGameObject;\n"
           "#endif\n"
           "// Registers a custom particle callback.\n"
           "#define ILMEEE_PARTICLE_HOOK(Fn) void Fn()\n";
  }

  const json dyn = ilmeee::HandleScriptingApiTool(json::object(), tmpSdk);
  assert(!dyn.contains("error"));
  assert(dyn["apiVersion"] == 99);
  const json *part = FindByName(dyn["types"], "ParticleGameObject");
  assert(part != nullptr);
  assert(part->value("doc", "") == "Controls an attached particle emitter.");
  assert(HasMethodContaining(*part, "EmitBurst(int count) const"));
  assert(HasFieldContaining(*part, "emissionRate"));
  assert(!HasFieldContaining(*part, "secretInternal_"));
  assert(part->contains("nestedEnums"));
  assert(FindByName((*part)["nestedEnums"], "BurstMode") != nullptr);
  assert(FindByName(dyn["enums"], "ParticleSpace") != nullptr);
  assert(FindByName(dyn["macros"], "ILMEEE_PARTICLE_HOOK") != nullptr);
  assert(FindByName(dyn["aliases"], "ParticleGameObject") != nullptr);

  const json dynRes = ilmeee::ListScriptingApiResources(tmpSdk);
  bool foundNewHeaderRes = false;
  for (const auto &r : dynRes) {
    if (r.value("uri", "") ==
        "ilmeee://scripting-api/header/core_engine/script/ParticleGameObject.hpp")
      foundNewHeaderRes = true;
  }
  assert(foundNewHeaderRes);

  fs::remove_all(tmpSdk, ec);
  std::cout << "ScriptApiDocs dynamic extraction checks passed ("
            << full["types"].size() << " types, " << full["enums"].size()
            << " enums, " << full["headers"].size() << " headers)\n";
  return 0;
}
