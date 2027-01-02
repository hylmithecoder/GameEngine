#include "../../../../include/core_engine/net/McpServer.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <exception>
#include <ixwebsocket/IXGetFreePort.h>
#include <ixwebsocket/IXHttpServer.h>
#include <ixwebsocket/IXNetSystem.h>
#ifdef _WIN32
#include <winsock2.h> // AF_INET
#else
#include <sys/socket.h>
#endif
#include <utility>

namespace ilmeee::net {
namespace {
constexpr const char *kModern = "2026-07-28";
constexpr const char *kLegacy = "2025-11-25";
// Older revisions a client may still negotiate; our tool results fit them all.
constexpr const char *kLegacyVersions[] = {kLegacy, "2025-06-18",
                                           "2025-03-26"};
constexpr const char *kVersionKey = "io.modelcontextprotocol/protocolVersion";
constexpr const char *kCapabilitiesKey =
    "io.modelcontextprotocol/clientCapabilities";
constexpr const char *kServerInfoKey = "io.modelcontextprotocol/serverInfo";
constexpr size_t kMaxRequestBytes = 64 * 1024;

std::string Header(const ix::HttpRequest &request, const char *key) {
  auto it = request.headers.find(key);
  return it == request.headers.end() ? std::string() : it->second;
}

bool IsLegacyVersion(const std::string &version) {
  for (const char *known : kLegacyVersions)
    if (version == known)
      return true;
  return false;
}

std::string Lowercase(std::string text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](unsigned char c) { return (char)std::tolower(c); });
  return text;
}

bool TokenMatches(const std::string &actual, const std::string &expected) {
  // Compare the entire string even when the prefix differs.
  size_t difference = actual.size() ^ expected.size();
  for (size_t i = 0; i < std::max(actual.size(), expected.size()); ++i)
    difference |= (i < actual.size() ? (unsigned char)actual[i] : 0) ^
                  (i < expected.size() ? (unsigned char)expected[i] : 0);
  return difference == 0;
}

ix::HttpResponsePtr Response(int status, const std::string &body = {}) {
  ix::WebSocketHttpHeaders headers;
  headers["Content-Type"] = "application/json; charset=utf-8";
  headers["Cache-Control"] = "no-store";
  return std::make_shared<ix::HttpResponse>(
      status, status == 200 ? "OK" : "Error", ix::HttpErrorCode::Ok, headers,
      body);
}

json RpcError(const json &id, int code, const std::string &message,
              json data = nullptr) {
  json error = {{"code", code}, {"message", message}};
  if (!data.is_null())
    error["data"] = std::move(data);
  return {{"jsonrpc", "2.0"}, {"id", id}, {"error", std::move(error)}};
}

json RpcResult(const json &id, json result, bool modern) {
  if (modern) {
    result["resultType"] = "complete";
    result["_meta"][kServerInfoKey] = {{"name", "ilmeee-editor"},
                                       {"version", "1.0.0"}};
  }
  return {{"jsonrpc", "2.0"}, {"id", id}, {"result", std::move(result)}};
}

json ObjectSchema(json properties = json::object(),
                  json required = json::array()) {
  return {{"type", "object"},
          {"properties", std::move(properties)},
          {"required", std::move(required)},
          {"additionalProperties", false}};
}

json ToolList() {
  const json vec3 = {{"type", "array"},
                     {"items", {{"type", "number"}}},
                     {"minItems", 3},
                     {"maxItems", 3}};
  const json vec2 = {{"type", "array"},
                     {"items", {{"type", "number"}}},
                     {"minItems", 2},
                     {"maxItems", 2}};
  json tools = json::array(
      {{{"name", "get_project_info"},
        {"description", "Get the open editor project and scene status."},
        {"inputSchema", ObjectSchema()}},
       {{"name", "list_scene_objects"},
        {"description", "List 3D objects in the current scene. Indices may "
                        "change after structural edits."},
        {"inputSchema", ObjectSchema()}},
       {{"name", "get_object"},
        {"description", "Get a 3D scene object by its current index."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}}},
                      {"index"})}},
       {{"name", "create_object"},
        {"description",
         "Create a primitive, 3D model (.pmx/.fbx/.obj/.gltf/.glb/.vrm), audio source, video "
         "screen, light, camera, 3D text, or sprite (2D image) in the stopped editor scene; "
         "records Undo. For kind=\"model\", provide path (project-relative or "
         "external .pmx/.fbx/.obj/.gltf/.glb/.vrm file; see list_assets). For "
         "kind=\"audio_source\" or \"screen\", path optionally assigns the "
         "initial audio/video clip (local, external, or http(s):// stream URL). For "
         "kind=\"sprite\", path is the image file; 100 pixels = 1 unit, and in a 2D "
         "project z is the layer (higher = in front). Models are auto-fitted so "
         "their largest side is ~1.5 units (centered); pass normalize=false to "
         "keep the file's real size (1 file unit = 1 world unit). Relative paths "
         "are always resolved against the project folder."},
        {"inputSchema",
         ObjectSchema(
             {{"kind",
               {{"type", "string"},
                {"enum", {"cube", "sphere", "plane", "light", "camera",
                          "audio_source", "screen", "text_3d", "sprite",
                          "particles", "model"}}}},
              {"path",
               {{"type", "string"},
                {"description",
                 "Model file path (.pmx/.fbx/.obj/.gltf/.glb/.vrm) when kind=\"model\", "
                 "particle preset (dust|smoke|mist|ash) when kind=\"particles\", or "
                 "optional media clip path / http(s):// URL for audio_source "
                 "and screen, or image file for sprite."}}},
              {"name",
               {{"type", "string"},
                {"description", "Optional display name for the spawned object."}}},
              {"position", vec3},
              {"rotation", vec3},
              {"scale", vec3},
              {"normalize",
               {{"type", "boolean"},
                {"description",
                 "kind=\"model\" only: auto-fit to ~1.5 units (default true)."}}},
              {"parent", {{"type", "integer"}, {"minimum", 0}}}},
             {"kind"})}},
       {{"name", "list_assets"},
        {"description",
         "List asset files in the open project (models, audio, video, images, "
         "animations, controllers, scripts) so they can be spawned or bound "
         "into the scene."},
        {"inputSchema",
         ObjectSchema(
             {{"category",
               {{"type", "string"},
                {"enum", {"all", "model", "audio", "video", "image",
                          "animation", "expression", "script"}}}},
              {"contains",
               {{"type", "string"},
                {"description",
                 "Optional case-insensitive substring filter on the path."}}}})}},
       {{"name", "set_surface_texture"},
        {"description",
         "Bind an image texture (.png/.jpg/.jpeg/.bmp/.tga/.gif/.psd) to a "
         "surface (submesh) of a 3D scene object in the stopped editor, or "
         "pass texture=\"\" to clear it; records Undo."},
        {"inputSchema",
         ObjectSchema(
             {{"index", {{"type", "integer"}, {"minimum", 0}}},
              {"surface",
               {{"type", "integer"},
                {"minimum", 0},
                {"description", "Submesh index (see surfaces in get_object)."}}},
              {"texture",
               {{"type", "string"},
                {"description",
                 "Project-relative or external image path, or \"\" to clear."}}}},
             {"index", "surface", "texture"})}},
       {{"name", "set_transform"},
        {"description", "Set local position, Euler rotation in degrees, or "
                        "scale; records Undo."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}},
                       {"position", vec3},
                       {"rotation", vec3},
                       {"scale", vec3}},
                      {"index"})}},
       {{"name", "get_spring_bones"},
        {"description", "Get the spring bone (hair / breast / skirt physics) "
                        "component of a skinned object: chains, colliders and "
                        "how many bones it simulates."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}}},
                      {"index"})}},
       {{"name", "set_spring_bones"},
        {"description",
         "Add or edit spring bones on a skinned (PMX) object in the stopped "
         "editor; records Undo. auto=true detects hair, breast, skirt, ribbon "
         "and tail bones by name and adds head/chest/thigh colliders; the "
         "other fields then override. chains/colliders replace the lists. "
         "stiffness is 1/s (hair ~6, breast ~25), drag 0..1, gravity and wind "
         "in bone lengths per second. Simulates in Play mode."},
        {"inputSchema",
         ObjectSchema(
             {{"index", {{"type", "integer"}, {"minimum", 0}}},
              {"auto", {{"type", "boolean"}}},
              {"enabled", {{"type", "boolean"}}},
              {"wind", vec3},
              {"chains",
               {{"type", "array"},
                {"items",
                 ObjectSchema({{"rootBone", {{"type", "string"}}},
                               {"stiffness", {{"type", "number"}}},
                               {"drag", {{"type", "number"}}},
                               {"gravity", {{"type", "number"}}},
                               {"hitRadius", {{"type", "number"}}},
                               {"useColliders", {{"type", "boolean"}}}},
                              {"rootBone"})}}},
              {"colliders",
               {{"type", "array"},
                {"items",
                 ObjectSchema({{"bone", {{"type", "string"}}},
                               {"offset", vec3},
                               {"tailOffset", vec3},
                               {"radius", {{"type", "number"}}}},
                              {"bone", "radius"})}}}},
             {"index"})}},
       {{"name", "set_animation"},
        {"description",
         "Set the Animation component of a skinned (PMX) object in the "
         "stopped editor; records Undo. clip is a project-relative "
         ".ilmeeeanim (or .vmd) path, controller a .ilmeeecontroller path "
         "that takes precedence (\"\" clears). Setting clip clears the old "
         "controller unless controller is also provided. Assigning an asset "
         "enables animation unless enabled is explicitly set. Plays in Play mode; save_scene persists it."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}},
                       {"clip", {{"type", "string"}}},
                       {"controller", {{"type", "string"}}},
                       {"enabled", {{"type", "boolean"}}},
                       {"loop", {{"type", "boolean"}}},
                       {"speed", {{"type", "number"}, {"minimum", 0}, {"maximum", 4}}}},
                      {"index"})}},
       {{"name", "save_scene"},
        {"description",
         "Save the current stopped 3D scene to the active project."},
        {"inputSchema", ObjectSchema()}},
       {{"name", "list_ui_elements"},
        {"description", "List the game Canvas elements (Text, Image, Button, "
                        "Joystick) in draw order; later ones are on top. "
                        "Elements are addressed by their unique name."},
        {"inputSchema", ObjectSchema()}},
       {{"name", "set_ui_element"},
        {"description", "Edit a Canvas element in the stopped editor. "
                        "position/size are reference pixels [x, y]; image is "
                        "a project-relative path (Image picture or Button "
                        "sprite, \"\" clears); action \"Interact\" makes a "
                        "button talk to the nearest Dialog; anchor sets the "
                        "screen pin; color and background are [r,g,b,a] 0..1."},
        {"inputSchema",
         ObjectSchema({{"name", {{"type", "string"}}},
                       {"text", {{"type", "string"}}},
                       {"action", {{"type", "string"}}},
                       {"image", {{"type", "string"}}},
                       {"anchor",
                        {{"type", "string"},
                         {"enum", {"top_left", "top_right", "bottom_left",
                                   "bottom_right", "center", "top_center",
                                   "bottom_center", "center_left",
                                   "center_right", "stretch_top",
                                   "stretch_bottom", "stretch_center",
                                   "stretch_full", "stretch"}}}},
                       {"visible", {{"type", "boolean"}}},
                       {"position", vec2},
                       {"size", vec2},
                       {"fontSize", {{"type", "number"}, {"minimum", 1}}},
                       {"color",
                        {{"type", "array"},
                         {"items", {{"type", "number"}}},
                         {"minItems", 3},
                         {"maxItems", 4}}},
                       {"background",
                        {{"type", "array"},
                         {"items", {{"type", "number"}}},
                         {"minItems", 3},
                         {"maxItems", 4}}}},
                      {"name"})}},
       {{"name", "get_dialog"},
        {"description", "Get the Dialog component of a scene object: "
                        "trigger, UI links (box, text, speaker, prompt, "
                        "choices), lines and parsed line count; while playing "
                        "also talking state, active choices, label and flags."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}}},
                      {"index"})}},
       {{"name", "set_dialog"},
        {"description",
         "Add or edit the Dialog component of a scene object (stopped "
         "editor; records Undo). lines: one per line, \"Name: text\", "
         "\": narration\", \"# comment\", plus branching: \"@label\", "
         "\"? Choice -> @label\" (optional \"? [flag] ...\"), \"-> @label\" "
         "(or @end), \"!set flag\", \"!clear flag\", \"! event arg\". "
         "box/text/speaker/prompt take a Canvas element name (\"\" clears), "
         "choices takes up to 4 Button names. createUi adds missing Box/Text/"
         "Name, Talk button and 4 Choice buttons. enabled=false removes it."},
        {"inputSchema",
         ObjectSchema(
             {{"index", {{"type", "integer"}, {"minimum", 0}}},
              {"enabled", {{"type", "boolean"}}},
              {"trigger",
               {{"type", "string"},
                {"enum", {"interact", "on_start", "script_only"}}}},
              {"range", {{"type", "number"}, {"minimum", 0}}},
              {"lines", {{"type", "string"}}},
              {"file", {{"type", "string"}}},
              {"typingSpeed",
               {{"type", "number"},
                {"minimum", 0},
                {"description", "Characters per second, 0 = instant"}}},
              {"repeatable", {{"type", "boolean"}}},
              {"freezePlayer", {{"type", "boolean"}}},
              {"box", {{"type", "string"}}},
              {"text", {{"type", "string"}}},
              {"speaker", {{"type", "string"}}},
              {"prompt", {{"type", "string"}}},
              {"choices",
               {{"type", "array"},
                {"items", {{"type", "string"}}},
                {"maxItems", 4}}},
              {"createUi", {{"type", "boolean"}}}},
             {"index"})}},
       {{"name", "start_dialog"},
        {"description", "While the editor is playing, open the Dialog of a "
                        "scene object (for testing)."},
        {"inputSchema",
         ObjectSchema({{"index", {{"type", "integer"}, {"minimum", 0}}}},
                      {"index"})}},
       {{"name", "get_device_stats"},
        {"description",
         "Live performance of the game started with Build > Run (desktop, "
         "or an Android phone over adb): device/GPU info, battery and "
         "thermal state, latest frame stats, 10 s / 60 s summaries and the "
         "recent per-0.5 s samples."},
        {"inputSchema",
         ObjectSchema({{"samples",
                        {{"type", "integer"},
                         {"minimum", 0},
                         {"maximum", 600},
                         {"description",
                          "History samples to return (default 20)"}}}})}},
       {{"name", "get_editor_log"},
        {"description",
         "Editor Console > Output, newest last: script Log() calls and "
         "errors during Play in the editor, compiler output, engine "
         "messages. Use this while testing with set_play_mode."},
        {"inputSchema",
         ObjectSchema({{"lines",
                        {{"type", "integer"},
                         {"minimum", 1},
                         {"maximum", 2000},
                         {"description", "Lines to return (default 200)"}}},
                       {"contains",
                        {{"type", "string"},
                         {"description", "Only lines containing this text"}}},
                       {"scriptOnly",
                        {{"type", "boolean"},
                         {"description", "Only lines from scripts ([Script] / [Scripts])"}}},
                       {"errorsOnly",
                        {{"type", "boolean"},
                         {"description", "Only [ERROR]/[WARNING]/compiler error lines"}}}})}},
       {{"name", "get_game_log"},
        {"description",
         "Recent output of a game started with Build > Run or on a device "
         "(Android: its whole logcat, Info and above, plus crash reports), "
         "newest last. For Play inside the editor use get_editor_log."},
        {"inputSchema",
         ObjectSchema({{"lines",
                        {{"type", "integer"},
                         {"minimum", 1},
                         {"maximum", 2000},
                         {"description", "Lines to return (default 200)"}}},
                       {"contains",
                        {{"type", "string"},
                         {"description", "Only lines containing this text"}}},
                       {"errorsOnly",
                        {{"type", "boolean"},
                         {"description",
                          "Only logcat Error/Fatal lines and crash output"}}}})}}});

  const json index = {{"type", "integer"}, {"minimum", 0}};
  const json path = {{"type", "string"}, {"minLength", 1},
                     {"description", "Path relative to the active project; outputs must be .ilmeeeanim"}};
  const json bone = {{"type", "string"}, {"minLength", 1},
                     {"description", "Exact primary/alternate bone name, or @humanoid_role from get_skeleton"}};
  const json time = {{"type", "number"}, {"minimum", 0}, {"maximum", 600}};
  const json duration = {{"type", "number"}, {"exclusiveMinimum", 0}, {"maximum", 600}};
  const json fps = {{"type", "number"}, {"minimum", 1}, {"maximum", 240}};
  const json ops = {{"type", "array"}, {"maxItems", 2000},
    {"items", {{"oneOf", json::array({
      ObjectSchema({{"op", {{"const", "set_key"}}}, {"bone", bone}, {"time", time},
                    {"rotation", vec3}, {"translation", vec3}, {"scale", vec3},
                    {"ease", {{"enum", {"linear", "smooth", "ease_in", "ease_out"}}}}}, {"op", "bone", "time"}),
      ObjectSchema({{"op", {{"const", "delete_key"}}}, {"bone", bone},
                    {"time", {{"type", "number"}, {"minimum", 0}, {"maximum", 3600}}}}, {"op", "bone", "time"}),
      ObjectSchema({{"op", {{"const", "clear_track"}}}, {"bone", bone}}, {"op", "bone"}),
      ObjectSchema({{"op", {{"const", "add_rotation"}}}, {"bone", bone}, {"rotation", vec3},
                    {"from", {{"type", "number"}, {"minimum", 0}}},
                    {"to", {{"type", "number"}, {"minimum", 0}}}}, {"op", "bone", "rotation"}),
      ObjectSchema({{"op", {{"const", "mirror"}}}, {"bone", bone},
                    {"from", {{"enum", {"left", "right"}}}}}, {"op"}),
      ObjectSchema({{"op", {{"const", "scale_time"}}},
                    {"factor", {{"type", "number"}, {"minimum", 0.01}, {"maximum", 100}}}}, {"op", "factor"}),
      ObjectSchema({{"op", {{"const", "shift"}}}, {"bone", bone}, {"by", {{"type", "number"}}}}, {"op", "by"}),
      ObjectSchema({{"op", {{"const", "set_duration"}}}, {"duration", duration}, {"fps", fps}}, {"op", "duration"})
    })}}}};
  const auto add = [&](const char *name, const char *description, json schema) {
    tools.push_back({{"name", name}, {"description", description}, {"inputSchema", std::move(schema)}});
  };
  const json componentType = {{"type", "string"},
                              {"enum", {"movement", "physics", "collider", "audio_source", "video_player",
                                        "dialog", "particles", "animation", "spring_bones", "script"}}};
  add("list_components", "List the components attached to a scene object with their settings (script components include typed exposed fields), plus what can be added: addable types, registered movement scripts and project C++ scripts with compile status.",
      ObjectSchema({{"index", index}}, {"index"}));
  add("add_component", "Attach a component to a scene object in the stopped editor, or update it if already attached (only given properties change); records Undo, save_scene persists. properties per type: "
      "movement {movable, script (movement script name, default \"WASD XZ\"), speed, camera (camera object index, -1 = Game view), cameraStyle (none|third_person|first_person|side_scroller|top_down), distance, height, moveJoystick, lookJoystick (UI joystick names)}; "
      "physics {useGravity, isKinematic, mass, drag, gravityY} (auto-adds a fitted collider if none); "
      "collider {shape (box|sphere|capsule|mesh; mesh = the model's own polygons, exact for static/kinematic objects), center [x,y,z], size [x,y,z] (box), radius, height (capsule), isTrigger, friction 0..1, bounciness 0..1, fit (true = size to the mesh; new colliders fit by default)} - collider alone = static, + physics = dynamic/kinematic, + movement = character; "
      "audio_source {clip (project-relative, external path, or http(s):// stream URL), volume, loop, playOnStart, spatial, minDistance, maxDistance, bus (music|sfx|voice|ambience), pitch 0..4, lowPass Hz (20000 = off), highPass Hz (20 = off), reverb 0..1, reverbSize 0..1}; "
      "video_player {clip (project-relative, external path, or http(s):// stream URL; internet URLs are streamed directly and not transcoded on Android), loop, playOnStart, volume, unlit, surface}; "
      "particles {preset (dust|smoke|mist|ash), playing, prewarm, additive, rate 0..500, maxParticles 1..2048, lifetime 0.1..30, lifetimeVariance 0..0.9, boxSize [x,y,z], velocity [x,y,z], velocitySpread, gravity, turbulence, sizeStart, sizeEnd, colorStart [r,g,b,a], colorEnd [r,g,b,a], softness 0.05..1, spin}; "
      "script {source (.cpp path or class name, required; create/edit with create_script/edit_script), enabled, values {field: value}; GameObject fields take an object index, a UI element name or null}; "
      "dialog/animation/spring_bones take the same fields as set_dialog/set_animation/set_spring_bones (animation needs clip or controller; spring_bones defaults to auto setup).",
      ObjectSchema({{"index", index}, {"type", componentType},
                    {"properties", {{"type", "object"}}}}, {"index", "type"}));
  add("remove_component", "Remove a component from a scene object in the stopped editor; records Undo. For type script give script = source path or class name.",
      ObjectSchema({{"index", index}, {"type", componentType}, {"script", {{"type", "string"}}}},
                   {"index", "type"}));
  const json scriptName = {{"type", "string"}, {"minLength", 1}, {"maxLength", 128},
                           {"description", "C++ script class name (e.g. \"Door\") or project-relative path under assets/scripts/"}};
  add("list_scripts", "List C++ native scripts in assets/scripts/ with compile status (ready), compiler diagnostics, exposed Inspector fields (name, type, default value) and which scene objects attach each script.",
      ObjectSchema());
  add("get_compile_status", "Compile result of one C++ script (or all when name is omitted): ready, diagnostics, whether a compile is still running. Use after create_script/edit_script answered 'still running'.",
      ObjectSchema({{"name", scriptName}}));
  add("get_script", "Read the .hpp and .cpp source of a project C++ script in assets/scripts/, plus its compile status, diagnostics and exposed Inspector fields.",
      ObjectSchema({{"name", scriptName}}, {"name"}));
  add("get_scripting_api", "Dynamically inspect the engine's C++ Scripting SDK API directly from the live SDK headers (never hardcoded). Returns API version, discovered headers, classes/structs with public methods and fields, enums, macros, short-name aliases, Inspector field types, and registered movement scripts. Use summaryOnly=true for a compact index, symbol/header/query to filter, or includeSource=true for raw .hpp code. Also exposed as MCP resources under ilmeee://scripting-api/.",
      ObjectSchema({{"symbol", {{"type", "string"}, {"description", "Optional exact class, struct, enum, macro, or alias name (case-insensitive)"}}},
                    {"header", {{"type", "string"}, {"description", "Optional SDK header path or filename filter (e.g. Component.hpp or SceneObjects.hpp)"}}},
                    {"query", {{"type", "string"}, {"description", "Optional case-insensitive substring search across symbols, methods, fields, enums, and doc comments"}}},
                    {"summaryOnly", {{"type", "boolean"}, {"description", "Return a compact index without full method/field/enum lists (default false)"}}},
                    {"includeSource", {{"type", "boolean"}, {"description", "Include raw .hpp source text for matching SDK headers (default false)"}}}}));
  add("create_script", "Create a C++ Native Script (assets/scripts/<name>.hpp and .cpp) in the stopped editor, immediately compile and validate it, and optionally attach it to a scene object. Omit header and source to generate the default Component template; when supplying custom code, provide both header and source. Call get_scripting_api (or read ilmeee://scripting-api/overview) to inspect the live C++ Component/ScriptableObject SDK headers, methods, types, and Inspector fields. Existing files require overwrite=true.",
      ObjectSchema({{"name", scriptName},
                    {"header", {{"type", "string"}, {"description", "Contents for assets/scripts/<name>.hpp"}}},
                    {"source", {{"type", "string"}, {"description", "Contents for assets/scripts/<name>.cpp"}}},
                    {"overwrite", {{"type", "boolean"}}},
                    {"attachTo", {{"type", "integer"}, {"minimum", 0}, {"description", "Optional scene object index to attach the script to when compilation succeeds"}}}},
                   {"name"}));
  add("edit_script", "Update the .hpp and/or .cpp source of an existing C++ script in assets/scripts/ (stopped editor), immediately recompile and validate it, and return ready status, compiler diagnostics and exposed Inspector fields. Call get_scripting_api for the live C++ SDK reference.",
      ObjectSchema({{"name", scriptName},
                    {"header", {{"type", "string"}, {"description", "New contents for the .hpp file"}}},
                    {"source", {{"type", "string"}, {"description", "New contents for the .cpp file"}}}},
                   {"name"}));
  add("get_skeleton", "Inspect a skinned scene object's bones, humanoid roles, groups and available generated motion types. Use @role in authoring. Bind positions are model-space; keys use local Euler degrees. Paginated bones; roles/groups cover the full rig.",
      ObjectSchema({{"index", index}, {"group", {{"type", "string"}}}, {"contains", {{"type", "string"}}},
                    {"offset", {{"type", "integer"}, {"minimum", 0}, {"maximum", 100000}}},
                    {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}}}}, {"index"}));
  add("get_animation", "Read .ilmeeeanim or .vmd metadata and track counts. includeKeys=true returns paginated keys, optionally filtered by bone; rotation is Euler degrees, curves are incoming Bezier control points. Optional index resolves @roles and reports rig compatibility.",
      ObjectSchema({{"path", path}, {"index", index}, {"bone", bone}, {"includeKeys", {{"type", "boolean"}}},
                    {"offset", {{"type", "integer"}, {"minimum", 0}, {"maximum", 100000}}},
                    {"limit", {{"type", "integer"}, {"minimum", 1}, {"maximum", 1000}}}}, {"path"}));
  add("sample_animation", "Evaluate clip FK at time in seconds, clamped by default (loop=true wraps). Returns local bone transforms in Euler degrees; optional index adds model-space positions for the full rig, including unkeyed bones. Physics is not simulated. bone optionally selects a name or @role.",
      ObjectSchema({{"path", path}, {"index", index}, {"bone", bone},
                    {"time", {{"type", "number"}, {"minimum", 0}, {"maximum", 3600}}},
                    {"loop", {{"type", "boolean"}}}}, {"path", "time"}));
  add("create_animation", "Create and save an editable .ilmeeeanim clip (default duration 3 s, FPS 30). Optional ops add keys in the same atomic request; index validates bone names and resolves @roles. Existing outputs require overwrite=true. Stop Play first. File edits are outside scene Undo; assign separately with set_animation.",
      ObjectSchema({{"path", path}, {"index", index}, {"name", {{"type", "string"}}},
                    {"duration", duration}, {"fps", fps}, {"ops", ops},
                    {"overwrite", {{"type", "boolean"}}}}, {"path"}));
  add("edit_animation", "Atomically apply ops to a saved clip. Rotation is local Euler degrees; mirror reflects across YZ (default left to right), shift clamps negative key times to zero with last key winning. output optionally saves a copy or converts VMD to .ilmeeeanim; VMD input is preserved. Stop Play first; file edits are outside scene Undo.",
      ObjectSchema({{"path", path}, {"output", path}, {"index", index}, {"name", {{"type", "string"}}},
                    {"ops", ops}, {"overwrite", {{"type", "boolean"}}}}, {"path", "ops"}));
  add("generate_animation", "Generate and save a procedural humanoid clip for a skinned scene object using detected roles. duration defaults per type (0.2..60 s when supplied); intensity 0..3 defaults to 1. Optional ops refine the result before saving. Stop Play first. Assign with set_animation, then save_scene.",
      ObjectSchema({{"path", path}, {"index", index}, {"type", {{"type", "string"},
                    {"enum", {"idle", "breathe", "wave", "nod", "shake_head", "sway", "bow", "talk", "happy_bounce", "look_around"}}}},
                    {"duration", {{"type", "number"}, {"minimum", 0.2}, {"maximum", 60}}},
                    {"intensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 3}}},
                    {"name", {{"type", "string"}}}, {"ops", ops}, {"overwrite", {{"type", "boolean"}}}}, {"path", "index", "type"}));
  add("download_asset", "Download a 3D model (.pmx/.fbx/.obj/.gltf/.glb/.vrm), model archive (.zip/.tar.gz/.tgz/.tar.xz/.tar), texture, audio, video or animation asset from an http(s):// URL into the project's assets/ directory. Archives are safely extracted when extract=true (default) and scanned for 3D models and textures. Set spawn=true to immediately place the downloaded/extracted 3D model into the stopped editor scene.",
      ObjectSchema({{"url", {{"type", "string"}, {"minLength", 8}, {"description", "http:// or https:// URL of the asset or archive to download"}}},
                    {"destination", {{"type", "string"}, {"description", "Optional project-relative path under assets/ (file path or target directory)"}}},
                    {"extract", {{"type", "boolean"}, {"description", "Auto-extract .zip/.tar.gz/.tgz/.tar.xz/.tar archives (default true)"}}},
                    {"overwrite", {{"type", "boolean"}, {"description", "Overwrite existing destination file/folder (default false)"}}},
                    {"spawn", {{"type", "boolean"}, {"description", "Immediately spawn the downloaded/extracted 3D model into the scene"}}},
                    {"name", {{"type", "string"}, {"description", "Optional scene object name when spawn=true"}}},
                    {"position", vec3},
                    {"rotation", vec3},
                    {"scale", vec3},
                    {"parent", index}}, {"url"}));
  add("list_prefabs", "List every .ilmeeeprefab under assets/ (project-relative paths). Prefabs are reusable object subtrees: spawn them in the editor with instantiate_prefab, or at runtime from a script with Instantiate(prefabRef, position).",
      ObjectSchema());
  add("create_prefab", "Save a 3D scene object and all of its children (with their components and scripts) as a .ilmeeeprefab in the stopped editor. Default folder assets/prefabs; the file name comes from the object name and never overwrites. Object references to objects outside the subtree are kept by id and reported as warnings.",
      ObjectSchema({{"index", index},
                    {"folder", {{"type", "string"}, {"description", "Optional project-relative folder (default assets/prefabs)"}}}},
                   {"index"}));
  add("instantiate_prefab", "Spawn a copy of a .ilmeeeprefab into the stopped editor scene with fresh object ids (internal references between its objects follow the copy). Names are made unique; records Undo; call save_scene to keep it.",
      ObjectSchema({{"path", {{"type", "string"}, {"minLength", 1}, {"description", "Project-relative .ilmeeeprefab path (see list_prefabs)"}}},
                    {"position", vec3},
                    {"parent", {{"type", "integer"}, {"minimum", -1}, {"description", "Parent object index, or -1 for the scene root (default)"}}}},
                   {"path"}));
  add("delete_object", "Delete a 3D scene object and its child hierarchy in the stopped editor; records Undo. Refuses to delete the last camera in the scene.",
      ObjectSchema({{"index", index}}, {"index"}));
  add("set_object_properties", "Rename or reparent a 3D scene object, or edit type-specific properties for Light (lightType, color, intensity, range, spotAngle, gamma), Camera (projection, fov, orthoSize, near, far), and 3D Text (text, textSize, textColor, alignment). Any object: visible (hide/show the mesh; it still collides) and tint ([r,g,b] material colour multiplier, 1 = unchanged). Stopped editor; records Undo.",
      ObjectSchema({{"index", index},
                    {"name", {{"type", "string"}, {"minLength", 1}}},
                    {"parent", {{"type", "integer"}, {"minimum", -1}, {"description", "New parent object index, or -1 to unparent to root"}}},
                    {"keepWorld", {{"type", "boolean"}, {"description", "Preserve world transform when reparenting (default true)"}}},
                    {"lightType", {{"type", "string"}, {"enum", {"directional", "point", "spot"}}}},
                    {"color", vec3},
                    {"intensity", {{"type", "number"}, {"minimum", 0}}},
                    {"range", {{"type", "number"}, {"minimum", 0.1}}},
                    {"spotAngle", {{"type", "number"}, {"minimum", 1}, {"maximum", 89}}},
                    {"gamma", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 5}}},
                    {"projection", {{"type", "string"}, {"enum", {"perspective", "orthographic"}}}},
                    {"fov", {{"type", "number"}, {"minimum", 10}, {"maximum", 170}}},
                    {"orthoSize", {{"type", "number"}, {"minimum", 0.1}}},
                    {"near", {{"type", "number"}, {"minimum", 0.001}}},
                    {"far", {{"type", "number"}, {"minimum", 1}}},
                    {"text", {{"type", "string"}}},
                    {"textSize", {{"type", "number"}, {"minimum", 0.05}, {"maximum", 50}}},
                    {"textColor", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 4}}},
                    {"alignment", {{"type", "string"}, {"enum", {"left", "center", "right"}}}},
                    {"visible", {{"type", "boolean"}, {"description", "Show/hide the object (any kind)"}}},
                    {"tint", {{"type", "array"}, {"items", {{"type", "number"}, {"minimum", 0}, {"maximum", 8}}}, {"minItems", 3}, {"maxItems", 3}, {"description", "Material colour multiplier, [1,1,1] = unchanged"}}},
                    {"collision", {{"type", "boolean"}, {"description", "One-click solid collision for this object and its child parts (player, NPCs using MoveAndSlide and physics bodies stop at it). Shape is automatic: Mesh (own polygons) for models, Box for cubes/physics bodies, Capsule for Movement Script characters. Fine-tune with add_component type collider."}}}}, {"index"}));
  add("get_scene_environment", "Get the scene background color, directional sun light (direction, color, intensity, visible), 3D grid visibility, and Toon/NPR cel-shading settings.",
      ObjectSchema());
  const json fadeSeconds = {{"type", "number"}, {"minimum", 0}, {"maximum", 600}, {"description", "Seconds to glide there while playing; ignored while stopped"}};
  const json fadeEasing = {{"type", "string"}, {"enum", {"linear", "easeIn", "easeOut", "easeInOut"}}};
  add("set_scene_environment", "Configure the scene background color, directional sun light, 3D grid visibility, Toon/NPR cel-shading preset or parameters, and Bloom (glow around bright pixels; Game view/built game, plus Scene view when bloom.sceneView). Stopped: changes the scene immediately and records Undo (save_scene persists). Playing: fades continuous fields over duration seconds in the running game and restores them on Stop.",
      ObjectSchema({{"backgroundColor", {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 4}}},
                    {"sunDirection", vec3},
                    {"sunColor", vec3},
                    {"sunIntensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 20}}},
                    {"sunVisible", {{"type", "boolean"}}},
                    {"gridVisible", {{"type", "boolean"}}},
                    {"nprPreset", {{"type", "string"}, {"enum", {"anime_cel", "soft_toon", "comic_ink"}}}},
                    {"npr", ObjectSchema({{"enabled", {{"type", "boolean"}}},
                                          {"bands", {{"type", "integer"}, {"minimum", 2}, {"maximum", 5}}},
                                          {"softness", {{"type", "number"}, {"minimum", 0}, {"maximum", 0.5}}},
                                          {"shadowColor", vec3},
                                          {"rim", {{"type", "boolean"}}},
                                          {"rimColor", vec3},
                                          {"rimWidth", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                                          {"rimStrength", {{"type", "number"}, {"minimum", 0}, {"maximum", 2}}},
                                          {"specular", {{"type", "boolean"}}},
                                          {"specularSize", {{"type", "number"}, {"minimum", 0}, {"maximum", 0.5}}},
                                          {"specularStrength", {{"type", "number"}, {"minimum", 0}, {"maximum", 2}}},
                                          {"outline", {{"type", "boolean"}}},
                                          {"outlineColor", vec3},
                                          {"outlineWidth", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}}}})},
                    {"bloomPreset", {{"type", "string"}, {"enum", {"subtle", "neon_night", "dreamy", "off"}}}},
                    {"bloom", ObjectSchema({{"enabled", {{"type", "boolean"}}},
                                            {"threshold", {{"type", "number"}, {"minimum", 0}, {"maximum", 4}, {"description", "Brightness (0..1 per channel) where glow starts; lower = more glow"}}},
                                            {"softKnee", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
                                            {"intensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}}},
                                            {"radius", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 1}, {"description", "Spread of the glow"}}},
                                            {"iterations", {{"type", "integer"}, {"minimum", 1}, {"maximum", 8}}},
                                            {"tint", vec3},
                                            {"sceneView", {{"type", "boolean"}, {"description", "Also show bloom in the editor Scene view"}}}})},
                    {"duration", fadeSeconds}, {"easing", fadeEasing}}));
  add("get_scene_fog", "Get the scene fog settings: enabled, mode, color, density, start/end distance and the optional height (floor) fog.",
      ObjectSchema());
  add("set_scene_fog", "Change the scene fog; only the given fields change. Stopped: updates the scene immediately and records Undo (save_scene persists). Playing: fades continuous fields over duration seconds in the running game and restores them on Stop. Fog covers every mesh in the editor views and the built game, and the sky takes the fog color so the far end of the scene blends in.",
      ObjectSchema({{"enabled", {{"type", "boolean"}}},
                    {"mode", {{"type", "string"}, {"enum", {"linear", "exponential", "exponential_squared"}}, {"description", "linear uses start/end; the exponential modes use density"}}},
                    {"color", {{"type", "array"}, {"items", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}}, {"minItems", 3}, {"maxItems", 3}}},
                    {"density", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}, {"description", "Per world unit; 0.02 light, 0.05 medium, 0.15 dense"}}},
                    {"start", {{"type", "number"}, {"minimum", 0}, {"description", "Distance from the camera where linear fog begins"}}},
                    {"end", {{"type", "number"}, {"minimum", 0}, {"description", "Distance where linear fog is solid; must be greater than start"}}},
                    {"heightFog", {{"type", "boolean"}, {"description", "Extra layer that is thickest at the floor; works with every mode"}}},
                    {"heightDensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}, {"description", "Density at and below heightBase"}}},
                    {"heightBase", {{"type", "number"}, {"description", "World Y of the floor"}}},
                    {"heightFalloff", {{"type", "number"}, {"minimum", 0.01}, {"maximum", 20}, {"description", "How fast it thins out upward; higher = flatter layer"}}},
                    {"duration", fadeSeconds}, {"easing", fadeEasing}}));
  const auto range = [](double lo, double hi, const char *about) {
    return json{{"type", "number"}, {"minimum", lo}, {"maximum", hi}, {"description", about}};
  };
  const json bus = ObjectSchema({{"volume", range(0, 2, "1 = unchanged")},
                                 {"pitch", range(0, 4, "Speed and pitch: 0.5 = half speed, 0 = stopped")},
                                 {"lowPass", range(20, 20000, "Hz; 500 = underwater, 20000 = off")},
                                 {"highPass", range(20, 20000, "Hz; 1000 = telephone, 20 = off")},
                                 {"reverb", range(0, 1, "0 = dry")},
                                 {"reverbSize", range(0, 1, "0 small room, 1 cathedral")}});
  add("get_audio_mixer", "Get the scene's audio mixer: volume, pitch, low-pass, high-pass and reverb of the buses master, music, sfx, voice and ambience (live values while playing).",
      ObjectSchema());
  add("set_audio_mixer", "Change mixer buses; only the given fields change. Every audio_source plays on one bus (its bus property) and all buses go through master. Stopped: changes the scene and records Undo (save_scene persists). Playing: fades over duration seconds in the running game and is restored on Stop. Example, music sinking underwater: {\"buses\": {\"music\": {\"pitch\": 0.6, \"lowPass\": 500}}, \"duration\": 3}.",
      ObjectSchema({{"buses", ObjectSchema({{"master", bus}, {"music", bus}, {"sfx", bus}, {"voice", bus}, {"ambience", bus}})},
                    {"duration", fadeSeconds}, {"easing", fadeEasing}}, {"buses"}));
  add("get_post_process", "Get the scene's post-processing settings: saturation (desaturation), contrast, brightness, temperature, tint, vignette, film grain, chromatic aberration, VHS and scanlines (live values while playing).",
      ObjectSchema());
  add("set_post_process", "Change scene post-processing (desaturation, color grading, vignette, film grain, chromatic aberration, VHS, scanlines); only the given fields change. Optionally start from a preset (none, cold_horror, vhs, nightmare, noir). Stopped: changes the scene and records Undo (save_scene persists). Playing: fades over duration seconds in the running game and is restored on Stop.",
      ObjectSchema({{"preset", {{"type", "string"}, {"enum", {"none", "cold_horror", "vhs", "nightmare", "noir"}}}},
                    {"enabled", {{"type", "boolean"}, {"description", "False mutes all post-process effects without losing slider values"}}},
                    {"sceneView", {{"type", "boolean"}, {"description", "Also show post-processing in the editor Scene view"}}},
                    {"saturation", range(0, 2, "0 = grayscale, 1 = normal, 2 = vivid")},
                    {"contrast", range(0, 2, "1 = normal")},
                    {"brightness", range(-1, 1, "0 = normal")},
                    {"temperature", range(-1, 1, "-1 cold blue .. +1 warm amber")},
                    {"tint", vec3},
                    {"vignette", range(0, 1, "0 = off, 1 = heavy dark/tinted frame")},
                    {"vignetteSmoothness", range(0.05, 1, "Edge softness")},
                    {"vignetteColor", vec3},
                    {"grain", range(0, 1, "0 = off, animated film grain")},
                    {"grainSize", range(0.5, 4, "Pixel block size of film grain")},
                    {"chromaticAberration", range(0, 1, "Radial RGB lens split")},
                    {"vhs", range(0, 1, "Tape wobble, tracking bar, chroma bleed and static")},
                    {"scanlines", range(0, 1, "Horizontal CRT scanlines")},
                    {"duration", fadeSeconds}, {"easing", fadeEasing}}));
  add("list_settings", "List every setting scripts can read and fade by name, with its current value and range: scene-wide ones (audio.*, post.*, background, sun.*, bloom.*, npr.*, fog.*) or, with index, those of one object (audio.*).",
      ObjectSchema({{"index", index}, {"prefix", {{"type", "string"}, {"description", "Only names starting with this, e.g. \"fog.\""}}}}));
  add("fade_setting", "Set one setting from list_settings. Playing: fades there over duration seconds in the running game (restored on Stop), like SceneSettings().Fade in a script. Stopped: changes the scene at once and records Undo.",
      ObjectSchema({{"index", index}, {"name", {{"type", "string"}}},
                    {"value", {{"description", "number, true/false, or [r, g, b]"}}},
                    {"duration", fadeSeconds}, {"easing", fadeEasing}}, {"name", "value"}));
  const json rgba = {{"type", "array"}, {"items", {{"type", "number"}}}, {"minItems", 3}, {"maxItems", 4}};
  const json uiAnchor = {{"type", "string"}, {"enum", {"top_left", "top_right", "bottom_left", "bottom_right", "center", "top_center", "bottom_center", "center_left", "center_right", "stretch_top", "stretch_bottom", "stretch_center", "stretch_full", "stretch"}}};
  add("create_ui_element", "Create a Game UI Canvas element (text, image, button, or joystick) in the stopped editor, automatically enabling the Canvas if not yet created. Call save_scene to persist.",
      ObjectSchema({{"type", {{"type", "string"}, {"enum", {"text", "image", "button", "joystick"}}}},
                    {"name", {{"type", "string"}}},
                    {"text", {{"type", "string"}}},
                    {"action", {{"type", "string"}}},
                    {"image", {{"type", "string"}}},
                    {"anchor", uiAnchor},
                    {"position", vec2},
                    {"size", vec2},
                    {"fontSize", {{"type", "number"}, {"minimum", 1}}},
                    {"color", rgba},
                    {"background", rgba},
                    {"visible", {{"type", "boolean"}}}}, {"type"}));
  add("delete_ui_element", "Delete a Game UI Canvas element by name, or pass clearCanvas=true to remove the entire Canvas in the stopped editor. Call save_scene to persist.",
      ObjectSchema({{"name", {{"type", "string"}}},
                    {"clearCanvas", {{"type", "boolean"}}}}));
  add("create_animation_controller", "Create and save a .ilmeeecontroller locomotion state machine (Idle / Walk / Run clips with speed thresholds and blend duration) in the stopped editor, and optionally attach it to a skinned scene object.",
      ObjectSchema({{"path", {{"type", "string"}, {"minLength", 1}, {"description", "Project-relative output path (.ilmeeecontroller)"}}},
                    {"idle", {{"type", "string"}, {"description", "Project-relative .ilmeeeanim or .vmd clip for Idle"}}},
                    {"walk", {{"type", "string"}, {"description", "Project-relative .ilmeeeanim or .vmd clip for Walk"}}},
                    {"run", {{"type", "string"}, {"description", "Project-relative .ilmeeeanim or .vmd clip for Run"}}},
                    {"walkSpeed", {{"type", "number"}, {"minimum", 0.01}, {"maximum", 100}}},
                    {"runSpeed", {{"type", "number"}, {"minimum", 0.01}, {"maximum", 100}}},
                    {"idleThreshold", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}}},
                    {"transition", {{"type", "number"}, {"minimum", 0}, {"maximum", 5}}},
                    {"inPlace", {{"type", "boolean"}}},
                    {"rootBone", {{"type", "string"}}},
                    {"overwrite", {{"type", "boolean"}}},
                    {"attachTo", index}}, {"path"}));
  const json easing = {{"type", "string"}, {"enum", {"linear", "easeIn", "easeOut", "easeInOut"}}, {"description", "Default easeInOut"}};
  const json seconds = {{"type", "number"}, {"minimum", 0}, {"maximum", 60}, {"description", "Transition in seconds; 0 = at once"}};
  const json weights = {{"type", "object"}, {"additionalProperties", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}}, {"description", "Blend shape name -> weight 0..1"}};
  add("get_character_state", "Read a character's face and body: its blend shapes / morphs (name, English hint, face part, weight shown now), the expression presets and their weights, the current expression, the saved starting face, and what the body plays (clip, time, length, crossfade). Works stopped and in Play.",
      ObjectSchema({{"index", index},
                    {"nonZeroOnly", {{"type", "boolean"}, {"description", "List only blend shapes that are not 0"}}}}, {"index"}));
  add("set_blend_shapes", "Set or blend facial morphs of a character; others keep their weight. Use names from get_character_state. In Play it lasts until Stop. Stopped, it is a live preview in the viewport (look with spectate_world) unless save=true, which makes the resulting face the character's starting face (records Undo; save_scene persists it).",
      ObjectSchema({{"index", index}, {"weights", weights}, {"duration", seconds}, {"easing", easing},
                    {"reset", {{"type", "boolean"}, {"description", "First return every blend shape to the saved face"}}},
                    {"save", {{"type", "boolean"}, {"description", "Stopped editor only; ignores duration"}}}}, {"index"}));
  add("set_expression", "Blend a character's face to one of its expression presets, as CharacterGameObject::SetExpression does. \"\" returns to the saved face. Stopped, it is a live preview only.",
      ObjectSchema({{"index", index}, {"name", {{"type", "string"}}}, {"duration", seconds}, {"easing", easing}}, {"index", "name"}));
  add("edit_expression_presets", "Create, change or delete the expression presets of a character, saved in a project file (.ilmeeeexpressions) that scripts use through SetExpression(name). An object without a presets file gets assets/expressions/<model>.ilmeeeexpressions assigned (stopped editor, records Undo; then save_scene). The file edit itself is outside Undo.",
      ObjectSchema({{"index", index},
                    {"path", {{"type", "string"}, {"description", "Project-relative .ilmeeeexpressions to use instead; an existing file is assigned and edited"}}},
                    {"starter", {{"type", "boolean"}, {"description", "Add netral, senang, sedih, marah, takut, kaget where missing (models with the usual MMD morph names)"}}},
                    {"presets", {{"type", "array"}, {"items", ObjectSchema({{"name", {{"type", "string"}, {"minLength", 1}}}, {"weights", weights}}, {"name", "weights"})}, {"description", "Added, or replaced when the name exists"}}},
                    {"saveCurrentAs", {{"type", "string"}, {"description", "Save the face shown now under this name"}}},
                    {"remove", {{"type", "array"}, {"items", {{"type", "string"}}}}}}, {"index"}));
  add("play_character_animation", "Play, crossfade to or stop a clip on a character, over its Animation component and independent of its face. The component (Idle/Walk/Run controller or clip) takes over again after stop. In Play the object's scripts get OnAnimationFinished; stopped, it is a live preview in the viewport until stop.",
      ObjectSchema({{"index", index},
                    {"action", {{"type", "string"}, {"enum", {"play", "crossfade", "stop"}}}},
                    {"clip", {{"type", "string"}, {"description", "Name under assets/animations/ or project-relative .ilmeeeanim / .vmd"}}},
                    {"loop", {{"type", "boolean"}, {"description", "Default true"}}},
                    {"duration", {{"type", "number"}, {"minimum", 0}, {"maximum", 60}, {"description", "Blend time of crossfade and stop; default 0.25"}}},
                    {"speed", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}, {"description", "Playback speed factor; 1 = normal"}}}}, {"index", "action"}));
  add("set_play_mode", "Start, pause, resume, or stop Play mode in the editor so AI agents can test gameplay, physics, scripts, dialogs, and animations live.",
      ObjectSchema({{"state", {{"type", "string"}, {"enum", {"play", "pause", "stop"}}}}}, {"state"}));
  add("build_game", "Trigger a standalone desktop (Linux or Windows: the OS the editor runs on) or Android APK game build for the active project (stopped editor). Use get_game_log and get_device_stats to monitor when run=true.",
      ObjectSchema({{"target", {{"type", "string"}, {"enum", {"desktop", "linux", "windows", "android"}}}},
                    {"run", {{"type", "boolean"}, {"description", "Launch on desktop or connected Android device when build finishes (default false)"}}},
                    {"vr", {{"type", "boolean"}, {"description", "Desktop only: run the game in VR when the build finishes, in the simulated headset unless Windows > VR Preview says otherwise (implies run)"}}},
                    {"portable", {{"type", "boolean"}, {"description", "Bundle portable runtime libraries on Linux"}}},
                    {"includeUnusedAssets", {{"type", "boolean"}, {"description", "Package all project assets even if not referenced by scenes"}}},
                    {"androidMaxVideoHeight", {{"type", "integer"}, {"enum", {0, 720, 1080}}, {"description", "Max local video height on Android (0 = original); internet stream URLs are never transcoded"}}}}));
  add("get_collider_display",
      "Read how the editor's Scene view draws collider wireframes: show, selectedOnly, opacity, color, triggerColor.",
      ObjectSchema(json::object()));
  add("set_collider_display",
      "Show or hide collider wireframes in the editor's Scene view and change how they look. Display only: colliders, triggers and physics keep working, and the Game view never shows them. Remembered for this user across sessions, not stored in the scene. Only what is given changes.",
      ObjectSchema({{"show", {{"type", "boolean"}, {"description", "Draw collider wireframes (off by default)"}}},
                    {"selectedOnly", {{"type", "boolean"}, {"description", "Only the collider of the selected object"}}},
                    {"opacity", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"description", "Line opacity"}}},
                    {"color", {{"type", "string"}, {"description", "Solid colliders, #RRGGBB"}}},
                    {"triggerColor", {{"type", "string"}, {"description", "Triggers, #RRGGBB"}}}}));
  add("spectate_world",
      "Render a live visual snapshot (PNG, or multi-frame contact-sheet PNG + GIF when frames > 1) of the 3D world from the editor camera, game camera, a target object orbit, scene overview, or a custom spectator pose, and return visible/offscreen GameObject bounds plus live runtime states (animation, locomotion, physics, movement, dialog, audio/video, scripts, Canvas UI). Works in both Stopped and Play mode.",
      ObjectSchema(
          {{"view", {{"type", "string"}, {"enum", {"editor", "game", "target", "overview", "custom"}},
                     {"description", "Camera mode (defaults to \"target\" if target is given, \"custom\" if position is given, else \"editor\")"}}},
           {"target", index},
           {"position", vec3},
           {"lookAt", vec3},
           {"yaw", {{"type", "number"}, {"minimum", -360}, {"maximum", 360}}},
           {"pitch", {{"type", "number"}, {"minimum", -89}, {"maximum", 89}}},
           {"distance", {{"type", "number"}, {"minimum", 0.05}, {"maximum", 500}}},
           {"fov", {{"type", "number"}, {"minimum", 10}, {"maximum", 150}}},
           {"width", {{"type", "integer"}, {"minimum", 128}, {"maximum", 1280}}},
           {"height", {{"type", "integer"}, {"minimum", 128}, {"maximum", 720}}},
           {"overlays", {{"type", "boolean"}, {"description", "Show editor grid, sun, light/camera/audio markers, and collider wireframes when set_collider_display shows them (never in view \"game\")"}}},
           {"bloom", {{"type", "boolean"}, {"description", "Override bloom post-processing"}}},
           {"postProcess", {{"type", "boolean"}, {"description", "Override color/screen post-processing (desaturation, grading, vignette, grain, CA, VHS)"}}},
           {"drawBoxes", {{"type", "boolean"}, {"description", "Draw 2D bounding boxes and object indices onto the rendered image (default false)"}}},
           {"applyToEditorCamera", {{"type", "boolean"}, {"description", "Also move the editor Scene camera to this spectator pose (default false)"}}},
           {"savePath", {{"type", "string"}, {"minLength", 1}, {"description", "Optional project-relative .png path to save the still/contact-sheet image"}}},
           {"frames", {{"type", "integer"}, {"minimum", 1}, {"maximum", 16}, {"description", "1 = immediate still PNG (default); 2..16 = capture live frames over duration seconds into a contact-sheet PNG + animated GIF"}}},
           {"duration", {{"type", "number"}, {"minimum", 0.2}, {"maximum", 6.0}, {"description", "Live capture duration in seconds when frames > 1 (default 1.5)"}}},
           {"fps", {{"type", "number"}, {"minimum", 4}, {"maximum", 15}, {"description", "GIF playback frame rate when frames > 1"}}},
           {"gifPath", {{"type", "string"}, {"minLength", 1}, {"description", "Optional project-relative .gif path when frames > 1"}}},
           {"visionFormat", {{"type", "string"}, {"enum", {"sheet", "gif", "both"}},
                             {"description", "Multi-frame MCP image attachment: \"sheet\" (default PNG contact-sheet, compatible with all vision clients; GIF still written to gifPath), \"gif\", or \"both\""}}}}));
  add("preview_animation",
      "Render an offline visual preview (timestamped contact-sheet PNG + animated GIF) of a 3D PMX skeletal animation (.ilmeeeanim, .vmd, or .ilmeeecontroller) with optional 60 Hz spring bone physics so AI agents can visually inspect 3D motion without entering Play mode.",
      ObjectSchema(
          {{"index", index},
           {"path", {{"type", "string"}, {"minLength", 1}, {"description", "Optional project-relative .ilmeeeanim, .vmd, or .ilmeeecontroller (defaults to the object's assigned clip/controller)"}}},
           {"model", {{"type", "string"}, {"minLength", 1}, {"description", "Optional project-relative .pmx model path when index is omitted"}}},
           {"controllerState", {{"type", "string"}, {"enum", {"idle", "walk", "run"}},
                                {"description", "State to preview when inspecting a .ilmeeecontroller"}}},
           {"moveSpeed", {{"type", "number"}, {"minimum", 0}, {"maximum", 100}, {"description", "Simulated horizontal speed for .ilmeeecontroller preview"}}},
           {"start", {{"type", "number"}, {"minimum", 0}, {"maximum", 3600}}},
           {"duration", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 12}}},
           {"fps", {{"type", "number"}, {"minimum", 4}, {"maximum", 30}}},
           {"size", {{"type", "integer"}, {"minimum", 64}, {"maximum", 512}}},
           {"yaw", {{"type", "number"}, {"minimum", -360}, {"maximum", 360}}},
           {"pitch", {{"type", "number"}, {"minimum", -80}, {"maximum", 80}}},
           {"physics", {{"type", "boolean"}, {"description", "Simulate spring bones at 60 Hz when available (default true)"}}},
           {"sheetFrames", {{"type", "integer"}, {"minimum", 1}, {"maximum", 16}}},
           {"sheetColumns", {{"type", "integer"}, {"minimum", 1}, {"maximum", 8}}},
           {"gifPath", {{"type", "string"}, {"minLength", 1}, {"description", "Optional project-relative .gif output path (defaults under .ilmeee/previews/)"}}},
           {"visionFormat", {{"type", "string"}, {"enum", {"sheet", "gif", "both"}},
                             {"description", "MCP image attachment: \"sheet\" (default timestamped contact-sheet PNG, compatible with all vision clients; GIF still written to gifPath), \"gif\", or \"both\""}}}}));
  add("get_selection",
      "Get the currently selected 3D scene object (index, name, type, transform) and/or Game UI Canvas element in the editor viewport and Hierarchy.",
      ObjectSchema());
  add("select_object",
      "Select a 3D scene object in the Hierarchy and Inspector by index or exact name, or pass clear=true to clear selection. Optionally focus the editor Scene camera on it.",
      ObjectSchema({{"index", index},
                    {"name", {{"type", "string"}, {"minLength", 1}}},
                    {"clear", {{"type", "boolean"}}},
                    {"focusCamera", {{"type", "boolean"}, {"description", "Frame the editor Scene camera on the selected object (default false)"}}}}));
  add("duplicate_object",
      "Duplicate a 3D scene object (including its child subtree, components, and scripts) in the stopped editor with fresh object IDs and unique names; records Undo. Optionally place the duplicate at a given position or offset from the original.",
      ObjectSchema({{"index", index},
                    {"name", {{"type", "string"}, {"minLength", 1}, {"description", "Optional name for the duplicated root object"}}},
                    {"position", vec3},
                    {"offset", vec3},
                    {"parent", {{"type", "integer"}, {"minimum", -1}, {"description", "Parent object index, or -1 for root (defaults to original's parent)"}}}},
                   {"index"}));
  add("undo",
      "Undo the last editor scene edit using the editor session history (stopped editor only).",
      ObjectSchema());
  add("redo",
      "Redo the last undone editor scene edit using the editor session history (stopped editor only).",
      ObjectSchema());
  add("list_scenes",
      "List .ilmeeescene files in the open project (scenes/ and project tree) and report which scene is currently loaded.",
      ObjectSchema());
  add("load_scene",
      "Load a .ilmeeescene file from the open project into the stopped editor (replaces current scene state and resets undo session). Call save_scene first if you want to keep unsaved edits.",
      ObjectSchema({{"path", {{"type", "string"}, {"minLength", 1}, {"description", "Project-relative path (e.g. scenes/main.ilmeeescene) or scene name under scenes/"}}}},
                   {"path"}));
  add("create_scene",
      "Create scenes/<name>.ilmeeescene in the open project and open it: empty (camera and ground) or a copy of the open scene. Games change scenes with LoadScene(\"name\") in a script, a UI button action \"LoadScene:name\", or a cinematic's nextScene.",
      ObjectSchema({{"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 64}, {"description", "New scene name without folder or extension, e.g. level2"}}},
                    {"copyCurrent", {{"type", "boolean"}, {"description", "Copy the open scene, unsaved edits included (default false)"}}},
                    {"open", {{"type", "boolean"}, {"description", "Open it in the editor (default true; needs a saved current scene)"}}},
                    {"startScene", {{"type", "boolean"}, {"description", "Make it the scene the game starts in (default false)"}}}},
                   {"name"}));
  add("list_cinematics",
      "List the cinematics (cutscenes, cinematics/*.ilmeeecinematic) of the open project with their scene, duration and next scene.",
      ObjectSchema());
  add("get_cinematic",
      "Read one cinematic as JSON, in the format save_cinematic takes.",
      ObjectSchema({{"name", {{"type", "string"}, {"minLength", 1}, {"description", "Name under cinematics/ or project-relative path"}}}},
                   {"name"}));
  add("save_cinematic",
      "Create or replace a cinematic. Times in seconds, positions in world units, angles in degrees. Fields: duration, scene (default: the open one), playOnStart, skippable, lockPlayer, letterbox, hideUi, returnBlend, nextScene, nextFade; shots [{name, start, duration, from/to {position, target, fov, roll}, ease, blend, shake, track, follow}] (with track = an object name, target is an offset from it); objects [{object, keys [{time, position, rotation, scale, ease}]}] in parent-local values; animations [{time, object, clip, loop, speed}]; audio [{time, clip, volume}]; subtitles [{start, duration, speaker, text}]; fades [{start, duration, from, to, color}] (1 = covered); events [{time, message, argument}] sent to scripts' OnMessage. ease: linear, smooth, easeIn, easeOut, step.",
      ObjectSchema({{"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 128}, {"description", "Name without folder or extension, e.g. intro"}}},
                    {"cinematic", {{"type", "object"}, {"description", "The cinematic; fields left out keep their defaults"}}}},
                   {"name", "cinematic"}));
  const auto look = [](const char *values, const char *text) -> json {
    return {{"type", "object"}, {"additionalProperties", {{"type", values}}}, {"description", text}};
  };
  const json characterPreset = {{"type", "string"}, {"minLength", 1},
                                {"description", "Preset id, e.g. heroine_school, shonen_casual, mage_fantasy; applied before the other fields and replaces the whole look"}};
  const json characterBody = look("number", "Body morphs by id, usually -1..1 (0 = default), e.g. {\"height\": 0.3, \"waist_width\": -0.2}");
  const json characterFace = look("number", "Face morphs by id, usually -1..1 (0 = default), e.g. {\"eye_size\": 0.4, \"jaw_width\": -0.2, \"ear_elf\": 1}. Outline and profile: temple_width, cheekbone_width, chin_sharpness (+ = pointed), chin_forward, mouth_forward, jaw_rise (jaw line from the side, + = steeper). Eyes and mouth: eye_width, eye_open, eye_lid_flat (+ = flat upper lid, cool look), eye_iris (iris size), mouth_width, mouth_height, mouth_smile");
  const json characterStyle = {{"type", "string"}, {"description", "Built-in face from get_face_guide: soft, sharp, mature, youth, hero, child. Sets outline, profile, eyes and mouth in one go (replacing matchReference); sliders in face come on top. \"\" = back to the plain face"}};
  const json characterParts = look("string", "Slot -> part id. Slots: hairFront, hairBack, hairAccent, top, bottom, shoes, accessory; e.g. {\"hairBack\": \"long_flowing\", \"accessory\": \"glasses\"}");
  const json characterColors = look("string", "Color id -> \"#RRGGBB\". Ids: skin, blush, eyePrimary, eyeSecondary, hairRoot, hairTip, topPrimary, topSecondary, bottomPrimary, shoes, accessory. Optional: eyePrimaryRight, eyeSecondaryRight (different color for the character's right eye, which is on the left of the front picture), eyelash, eyebrow; \"\" removes an optional one");
  const json unit = {{"type", "number"}, {"minimum", 0}, {"maximum", 1}};
  const json pattern = {{"type", "string"}, {"enum", {"solid", "plaid", "stripe", "gradient"}}};
  const json characterDetails = ObjectSchema(
      {{"eyeStyle", {{"type", "string"}, {"enum", {"starry", "classic", "soft"}}}},
       {"pupil", {{"type", "string"}, {"enum", {"round", "slit"}}}},
       {"blushIntensity", unit}, {"eyeliner", unit}, {"freckles", unit}, {"lipTint", unit},
       {"topPattern", pattern}, {"bottomPattern", pattern}});
  add("list_character_catalog",
      "List what the 3D anime character generator offers: templates with their presets (full recipes), face/body morphs (id, min, max, default), part ids per slot (hair, outfit, shoes, accessory), color ids, eye styles and patterns. Call before generate_character or edit_character.",
      ObjectSchema({{"template", {{"type", "string"}, {"description", "Only this template id (default: all)"}}}}));
  add("get_face_guide",
      "Example pictures and rules for well-proportioned anime faces, to learn from before making an original character without a reference. Without style: a picture of all built-in faces (soft, sharp, mature, youth, hero, child) with the proportions of each in numbers. With style: front and side of the bare head with its proportions drawn in, and the same face with hair. Then use the closest one as faceStyle in generate_character or edit_character and vary it with a few sliders.",
      ObjectSchema({{"style", {{"type", "string"}, {"description", "One face in detail (default: overview of all)"}}}}));
  add("generate_character",
      "Generate a rigged 3D anime character in the stopped editor: starts from a preset, applies your overrides, bakes a skinned glTF into assets/characters/<name>/ and spawns it at real size (about 1.6 m) with its feet at position. Records Undo. Workflow: list_character_catalog (original character without a reference: also get_face_guide, and pass faceStyle) -> generate_character -> look at it with spectate_world (target = returned index; it faces +Z, so yaw 0 is the front and 180 the back at rotation 0; for a face close-up use position + lookAt at head height, about 1.45 m) -> refine with edit_character until it matches -> save_scene.",
      ObjectSchema({{"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 63}, {"description", "Object and file name (default \"Character\")"}}},
                    {"template", {{"type", "string"}, {"description", "Template id (default anime_v2: one clean jaw line in every face style; anime_v1 is the older head, kept for existing characters)"}}},
                    {"preset", characterPreset},
                    {"body", characterBody},
                    {"faceStyle", characterStyle},
                    {"face", characterFace},
                    {"parts", characterParts},
                    {"colors", characterColors},
                    {"details", characterDetails},
                    {"position", vec3},
                    {"rotation", vec3},
                    {"scale", vec3},
                    {"parent", index},
                    {"autoIdleAnimation", {{"type", "boolean"}, {"description", "Create and assign an idle clip (default true)"}}},
                    {"enableSpringBones", {{"type", "boolean"}, {"description", "Hair and skirt physics in Play mode (default true)"}}}}));
  add("get_character_recipe",
      "Get the full recipe (preset, body, face, parts, colors, details) of a generated character in the scene, plus its glTF and recipe paths and vertex/triangle/bone counts. Read it before making relative changes with edit_character.",
      ObjectSchema({{"index", index}}, {"index"}));
  add("edit_character",
      "Fine-tune a generated character in place (stopped editor): only the given fields change, the rest of its recipe is kept. Re-bakes the same files and reloads them, keeping transform, parent, scripts, components and animation; copies using the same files change too, and manually assigned surface textures are reset. Check the result with spectate_world and repeat. Undo does not restore the baked files: edit the values back instead.",
      ObjectSchema({{"index", index},
                    {"preset", characterPreset},
                    {"body", characterBody},
                    {"faceStyle", characterStyle},
                    {"face", characterFace},
                    {"parts", characterParts},
                    {"colors", characterColors},
                    {"details", characterDetails},
                    {"refreshSpringBones", {{"type", "boolean"}, {"description", "Set up hair/skirt physics again, replacing manual spring bone tuning (default false)"}}}},
                   {"index"}));
  const json referenceImage = {{"type", "string"}, {"description", "PNG or JPG path (project-relative or absolute)"}};
  add("set_character_reference",
      "Give a generated character a visual reference to follow: concept art images and/or a 3D model (.vrm/.glb/.gltf/.fbx/.pmx/.obj), which is rendered from the front, side, back, face and face profile. Returns each reference view next to the current character so you can see them, and faceShape numbers if the reference is a 3D model with a recognizable face (see compare_character_reference). They are stored in the character's reference/ folder; the 3D model itself is not copied. New views replace old ones, use clear when switching to another design. Does not change the character. Workflow: generate_character from the closest preset -> set_character_reference -> compare_character_reference -> edit_character for parts, colors and details -> sculpt_character with matchReference 1 to fit the face to a 3D reference -> sliders and strokes for what is left -> paint_character for tattoos and markings, then tell the user which features have no matching part.",
      ObjectSchema({{"index", index},
                    {"model", {{"type", "string"}, {"description", "3D model path (project-relative or absolute); fills every view"}}},
                    {"faceStyle", {{"type", "string"}, {"description", "Instead of a model: a built-in face from get_face_guide as reference for the face views, with numbers and overlay"}}},
                    {"frontYaw", {{"type", "number"}, {"minimum", -360}, {"maximum", 360}, {"description", "Turn the camera around the model in degrees if its front view shows the wrong side, e.g. 180 (default 0)"}}},
                    {"images", ObjectSchema({{"front", referenceImage}, {"side", referenceImage}, {"back", referenceImage}, {"face", referenceImage}, {"face_side", referenceImage}})},
                    {"faceCrop", {{"type", "array"}, {"items", unit}, {"minItems", 4}, {"maxItems", 4}, {"description", "[x, y, width, height] of the face in the front image, as fractions 0..1 from the top left; used as the face view"}}},
                    {"clear", {{"type", "boolean"}, {"description", "Forget the previous reference first (alone: just remove it)"}}}},
                   {"index"}));
  add("compare_character_reference",
      "Compare a generated character with its reference, in pictures and numbers. One picture per view: reference | character | overlay, cel shaded in rest pose at matching scale; use spectate_world for the final look. The overlay draws the outline of the reference in red over the character: the whole silhouette in body views, the bare face (no hair) in face and face_side. faceShape measures the bare meshes in mm, with the reference scaled to the same eye line and chin: for heights from temples to chin the y to work at, halfWidth (outline from the front, per side) and profile (how far the middle line stands forward of the eye line), each with reference, character and change = what to add (halfWidth: + is outwards, profile: + is forwards), plus eyeFromMiddle, noseTipAboveChin, eyes (opening and lids, relative to the eye line), mouth and meanDifference. The overlay also draws the lids and the mouth of the reference. Judge the face by these numbers, not by the impression of the picture. Overlay and faceShape need a 3D model or a faceStyle as reference. Read-only.",
      ObjectSchema({{"index", index},
                    {"overlay", {{"type", "boolean"}, {"description", "Add the overlay picture (default true)"}}},
                    {"hideHair", {{"type", "boolean"}, {"description", "Draw the character without hair and accessory, to see the jaw (default false)"}}},
                    {"views", {{"type", "array"}, {"items", {{"type", "string"}, {"enum", {"front", "side", "back", "face", "face_side"}}}}, {"description", "Only these views (default: all that have a reference)"}}}},
                   {"index"}));
  const json number = {{"type", "number"}};
  const json xyz = {{"type", "array"}, {"items", number}, {"minItems", 3}, {"maxItems", 3}};
  const json numberOrXyz = {{"oneOf", json::array({number, xyz})}};
  const json surfaceIds = {{"type", "array"}, {"items", {{"type", "string"}, {"enum", {"face", "eyes", "skin", "hair", "top", "top_accent", "bottom", "shoes", "accessory"}}}}};
  const auto area = [&](const std::string &what) {
    return json{{"type", "array"}, {"minItems", 1}, {"maxItems", 8}, {"items", {{"type", "object"}, {"required", {"radius"}}}},
                {"description", what + ". Each {anchor | position | pick, offset, radius}: full in the inner 40% of the radius, fading out to its edge; mirrored with the stroke"}};
  };
  json stroke = ObjectSchema(
      {{"tool", {{"type", "string"}, {"enum", {"move", "inflate", "scale", "rotate", "smooth", "pinch", "crease", "flatten"}}, {"description", "move: push by delta. inflate: grow (+) or carve (-) along the surface by amount metres. scale: resize around the center. rotate: turn amount degrees around axis. smooth: relax bumps, amount 0..1. pinch: gather the surface towards the center, or a line along axis, amount 0..1; sharpens a tip or ridge that is already there. crease: pull a sharp edge along a line, amount in metres: + raises a ridge (jaw line, nose bridge), - carves a groove (folds). flatten: press onto a plane, amount 0..1, optional normal"}}},
       {"anchor", {{"type", "string"}, {"description", "Landmark name as the brush center (see landmarks in the result), e.g. nose_tip, chin, jaw_l, cheek_l, eye_l, thigh_l"}}},
       {"pick", ObjectSchema({{"view", {{"type", "string"}, {"enum", {"front", "side", "back", "face", "face_side", "face_quarter", "closeup"}}}}, {"x", unit}, {"y", unit}}, {"view", "x", "y"})},
       {"position", xyz},
       {"offset", xyz},
       {"radius", numberOrXyz},
       {"delta", xyz},
       {"scale", numberOrXyz},
       {"axis", xyz},
       {"normal", xyz},
       {"amount", number},
       {"falloff", {{"type", "string"}, {"enum", {"smooth", "linear", "sharp", "constant"}}, {"description", "How strength fades from the center to the edge (default smooth; crease: sharp). sharp makes pointed shapes and allows moves up to 0.45 x radius, smooth 0.6, linear 0.9, constant 0.18"}}},
       {"path", {{"type", "array"}, {"minItems", 2}, {"maxItems", 16}, {"items", {{"oneOf", json::array({json{{"type", "string"}}, xyz, json{{"type", "object"}}})}}}, {"description", "Instead of anchor/pick/position: run the brush along a curve on the surface through these points, each a landmark name, [x, y, z] or {anchor | position | pick, offset}. E.g. [\"ear_l\", \"jaw_l\", \"chin\"] for the jaw line. Not for rotate and flatten"}}},
       {"subdivide", {{"type", "integer"}, {"minimum", 0}, {"maximum", 2}, {"description", "Refine the mesh under the brush first. Face points are about 5 mm apart, so use 1 or 2 for sharp edges with a radius below 0.02; once per area is enough"}}},
       {"mirror", {{"type", "boolean"}, {"description", "Do the same on the other side (default true)"}}},
       {"only", area("Mask: work only inside these 1-8 areas")},
       {"protect", area("Mask: leave these 1-8 areas alone, e.g. [{\"anchor\": \"cheek_l\", \"radius\": 0.03}] while shaping the jaw")},
       {"surfaces", surfaceIds}},
      {"tool", "radius"});
  stroke["description"] = "Center: exactly one of anchor, path, pick (x, y as 0..1 fractions of ONE panel of the picture, from its top left, on the current character) or position; offset is added. radius in metres (number or [x, y, z]); the effect fades to zero at its edge.";
  add("sculpt_character",
      "Freely reshape a generated character's mesh, face or body, beyond the sliders: brush strokes like a sculpting tool (stopped editor). Units are metres, feet at y 0, facing +Z, the character's left is +X; the head is about 0.25 m tall, so face strokes use radius 0.01-0.05, body strokes radius 0.05-0.25. Move as far as the difference is (faceShape change in mm), in one stroke with a large enough radius: many timid strokes cost more and end up lumpy. Strokes are stored in the recipe, run in order after the sliders and survive edit_character (except a preset change). Clothes, eyes, joints and the blink follow; hair and accessory only when listed in surfaces. Landmarks move with the surface; anchors use their current place. Returns pictures (reference if set | before | after | overlay with the outline of the reference in red), faceShape as in compare_character_reference with meanDifferenceBefore, warnings, the landmarks, landmarkShift (how far this call moved them) and the stroke list. Without strokes, remove or clear it changes nothing and just shows the views: do that first, using closeup to inspect any spot; the warnings then cover all existing strokes. Order of work: 1. with a 3D model as reference call matchReference 1 (with clear if there are old strokes): it fits outline, profile, eye openings and mouth of the face by itself, usually to below 1 mm, so do not sculpt those by hand; without one use sliders with edit_character (a stroke should never fight a slider), 2. move and scale for large forms that are still off, 3. crease, pinch and flatten with subdivide for sharp edges, last. smooth wipes out sharp edges: use it before them or keep it away with protect. If meanDifference did not go down, remove the strokes and try something else instead of adding more on top; when old strokes work against each other, clear and start over.",
      ObjectSchema({{"index", index},
                    {"matchReference", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"description", "Bend the head so the measured face outline, profile, eyes (place, opening, lids) and mouth line match the 3D or faceStyle reference; hair and accessories follow. 1 = fully, 0.5 = half way (keeps more of the own style), 0 = undo. Takes the current sliders and strokes into account; call it again after changing face sliders. Iris size (eye_iris), lips and brows are not measured: use sliders for those"}}},
                    {"strokes", {{"type", "array"}, {"items", stroke}, {"maxItems", 64}, {"description", "Appended to the existing strokes"}}},
                    {"remove", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}}, {"description", "Stroke numbers (as listed before this call) to delete"}}},
                    {"clear", {{"type", "boolean"}, {"description", "Delete all existing strokes first"}}},
                    {"overlay", {{"type", "boolean"}, {"description", "Add the outline of the reference over the result (default true; needs a 3D model as reference and a view straight from the front or side, also as closeup)"}}},
                    {"hideHair", {{"type", "boolean"}, {"description", "Draw the character without hair and accessory (default false)"}}},
                    {"views", {{"type", "array"}, {"items", {{"type", "string"}, {"enum", {"front", "side", "back", "face", "face_side", "face_quarter", "closeup"}}}}, {"maxItems", 4}, {"description", "Pictures to return (default face and face_side, or closeup if given)"}}},
                    {"closeup", ObjectSchema({{"anchor", {{"type", "string"}}}, {"position", xyz}, {"size", {{"type", "number"}, {"minimum", 0.02}, {"maximum", 3}, {"description", "Metres across the picture (default 0.3)"}}}, {"yaw", {{"type", "number"}, {"description", "0 = front, 90 = the character's left, 180 = back"}}}, {"pitch", {{"type", "number"}, {"minimum", -89}, {"maximum", 89}}}})}},
                   {"index"}));
  json paintStroke = ObjectSchema(
      {{"path", {{"type", "array"}, {"minItems", 1}, {"maxItems", 64}, {"items", {{"oneOf", json::array({json{{"type", "string"}}, xyz, json{{"type", "object"}}})}}}, {"description", "Points of the line, laid onto the surface: each a landmark name, [x, y, z] or {anchor | position | pick, offset}, e.g. {\"anchor\": \"cheek_l\", \"offset\": [0.01, 0.005, 0]} or {\"pick\": {\"view\": \"face\", \"x\": 0.7, \"y\": 0.6}}. One point makes a dot"}}},
       {"color", {{"type", "string"}, {"description", "#RRGGBB"}}},
       {"width", {{"type", "number"}, {"minimum", 0.0004}, {"maximum", 0.2}, {"description", "Line width in metres (default 0.002; the face is about 0.15 wide)"}}},
       {"opacity", unit},
       {"softness", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"description", "0 = crisp edge (default), 1 = airbrush"}}},
       {"closed", {{"type", "boolean"}, {"description", "Connect the end to the start"}}},
       {"fill", {{"type", "boolean"}, {"description", "Color the inside too"}}},
       {"curve", {{"type", "boolean"}, {"description", "Smooth curve through the points instead of straight segments"}}},
       {"mirror", {{"type", "boolean"}, {"description", "Also on the other side (default true)"}}},
       {"surface", {{"type", "string"}, {"enum", {"face", "skin", "top", "bottom", "shoes", "accessory"}}, {"description", "Default face. Left and right limbs share their texture, so paint on arms, legs and shoes shows on both sides"}}}},
      {"path", "color"});
  add("paint_character",
      "Draw on the surface of a generated character: tattoos, cyber lines, scars, face paint, moles, logos (stopped editor). Strokes are lines or filled shapes in real metres, laid onto the mesh, stored in the recipe and redrawn after every edit, later ones on top; for a glowing line draw a wide dark one, a colored one and a thin bright one along the same path. Points on the character's left have +X; _l landmarks are there. Returns pictures (reference if set | before | after), the stroke list with numbers and the landmarks. Without strokes, remove or clear it only shows the views; use closeup to work on details. Do it after the shape is right.",
      ObjectSchema({{"index", index},
                    {"strokes", {{"type", "array"}, {"items", paintStroke}, {"maxItems", 64}, {"description", "Appended to the existing strokes"}}},
                    {"remove", {{"type", "array"}, {"items", {{"type", "integer"}, {"minimum", 0}}}, {"description", "Stroke numbers (as listed before this call) to delete"}}},
                    {"clear", {{"type", "boolean"}, {"description", "Delete all existing strokes first"}}},
                    {"hideHair", {{"type", "boolean"}, {"description", "Draw the character without hair and accessory (default false)"}}},
                    {"overlay", {{"type", "boolean"}, {"description", "Add the outline of the reference (default false)"}}},
                    {"views", {{"type", "array"}, {"items", {{"type", "string"}, {"enum", {"front", "side", "back", "face", "face_side", "face_quarter", "closeup"}}}}, {"maxItems", 4}, {"description", "Pictures to return (default face and face_side, or closeup if given)"}}},
                    {"closeup", ObjectSchema({{"anchor", {{"type", "string"}}}, {"position", xyz}, {"size", {{"type", "number"}, {"minimum", 0.02}, {"maximum", 3}, {"description", "Metres across the picture (default 0.3)"}}}, {"yaw", {{"type", "number"}, {"description", "0 = front, 90 = the character's left, 180 = back"}}}, {"pitch", {{"type", "number"}, {"minimum", -89}, {"maximum", 89}}}})}},
                   {"index"}));

  // Procedural 3D Environment & Prop GameObject generator
  const json envOpening = ObjectSchema(
      {{"wall", {{"type", "string"}, {"enum", {"north", "south", "east", "west"}}}},
       {"type", {{"type", "string"}, {"enum", {"doorway", "window", "archway"}}}},
       {"offset", {{"type", "number"}, {"description", "Metres along wall from center"}}},
       {"width", {{"type", "number"}, {"minimum", 0.4}, {"maximum", 20}}},
       {"height", {{"type", "number"}, {"minimum", 0.4}, {"maximum", 12}}},
       {"sillHeight", {{"type", "number"}, {"minimum", 0}, {"maximum", 10}}}});
  const json envPropPlace = ObjectSchema(
      {{"type", {{"type", "string"}}},
       {"position", vec3},
       {"yaw", {{"type", "number"}}},
       {"scale", vec3},
       {"material", {{"type", "string"}}},
       {"seed", {{"type", "integer"}, {"minimum", 0}}},
       {"wear", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
       {"prop", {{"type", "object"}, {"description", "{params, parts, decals} as in generate_prop"}}}},
      {"type"});
  add("list_environment_catalog",
      "List what the procedural 3D environment & prop generator supports: built-in presets (horror_corridor, abandoned_room, school_hallway, warehouse, dark_forest, city_alley, courtyard), environment kinds (room, corridor, hall, stairwell, l_corridor, terrain, forest, alley, courtyard, prop), 13 procedural tileable material types, material slots, prop types and opening types. Call before generate_environment; for single props see list_prop_types.",
      ObjectSchema());
  add("generate_environment",
      "Generate a complete procedural 3D environment GameObject in the stopped editor: bakes a multi-material glTF with tileable procedural PNG textures and an editable .ilmeeeenv.json recipe into assets/environments/<name>/, spawns it at real 1:1 metre scale with an automatic Triangle Mesh Collider, optionally spawns child Lights & Particles at computed fixture anchors and optionally applies the preset's scene Atmosphere (sky, sun, fog, post-process). Records Undo. Returns root index, child light/particle indices, bounds and world-space anchors (player_spawn, doorways, lights) so you can place characters, triggers and dialogs accurately.",
      ObjectSchema(
          {{"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 63}}},
           {"preset", {{"type", "string"}, {"description", "Built-in preset id from list_environment_catalog (applied first; other fields override it)"}}},
           {"kind", {{"type", "string"}, {"enum", {"room", "corridor", "hall", "stairwell", "l_corridor", "terrain", "forest", "alley", "courtyard"}}}},
           {"seed", {{"type", "integer"}, {"minimum", 0}}},
           {"width", {{"type", "number"}, {"minimum", 2}, {"maximum", 160}}},
           {"length", {{"type", "number"}, {"minimum", 2}, {"maximum", 160}}},
           {"height", {{"type", "number"}, {"minimum", 2}, {"maximum", 24}}},
           {"wallThickness", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 1.5}}},
           {"hillHeight", {{"type", "number"}, {"minimum", 0}, {"maximum", 14}}},
           {"pathWidth", {{"type", "number"}, {"minimum", 0.8}, {"maximum", 24}}},
           {"terrainResolution", {{"type", "integer"}, {"minimum", 8}, {"maximum", 96}}},
           {"ceiling", {{"type", "boolean"}}},
           {"beams", {{"type", "boolean"}}},
           {"baseboards", {{"type", "boolean"}}},
           {"pillars", {{"type", "boolean"}}},
           {"lightCount", {{"type", "integer"}, {"minimum", 0}, {"maximum", 12}}},
           {"propDensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
           {"wear", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"description", "0..1 weathering, grime, cracks and rust"}}},
           {"materials", {{"type", "object"}, {"description", "Map of slot (floor, wall, ceiling, trim, ground, path, bark, foliage, rock, prop_wood, prop_metal, prop_stone) to material type string or {type, color, accentColor, tileScale, wear}"}}},
           {"openings", {{"type", "array"}, {"items", envOpening}, {"maxItems", 32}, {"description", "Explicit wall cutouts (doorway, window, archway); replaces default openings"}}},
           {"props", {{"type", "array"}, {"items", envPropPlace}, {"maxItems", 64}, {"description", "Extra baked-in props at local metre coordinates"}}},
           {"position", vec3},
           {"rotation", vec3},
           {"scale", vec3},
           {"parent", index},
           {"autoCollider", {{"type", "boolean"}, {"description", "Attach Triangle Mesh Collider automatically (default true)"}}},
           {"spawnLights", {{"type", "boolean"}, {"description", "Spawn child Point/Spot Light GameObjects at fixture anchors (default true)"}}},
           {"spawnParticles", {{"type", "boolean"}, {"description", "Spawn child dust/mist Particle GameObjects (default true)"}}},
           {"applyAtmosphere", {{"type", "boolean"}, {"description", "Apply preset sky, sun, fog and post-process settings to the scene (default false)"}}}}));
  add("edit_environment",
      "Edit an existing generated environment or prop GameObject in place (stopped editor): patches its .ilmeeeenv.json recipe (parameters of a single prop: set_prop_params), re-bakes its glTF & procedural textures and reloads every scene copy in place while keeping transform, parent, children and scripts. Records Undo.",
      ObjectSchema(
          {{"index", index},
           {"preset", {{"type", "string"}}},
           {"kind", {{"type", "string"}, {"enum", {"room", "corridor", "hall", "stairwell", "l_corridor", "terrain", "forest", "alley", "courtyard", "prop"}}}},
           {"propType", {{"type", "string"}}},
           {"seed", {{"type", "integer"}, {"minimum", 0}}},
           {"width", {{"type", "number"}, {"minimum", 1}, {"maximum", 160}}},
           {"length", {{"type", "number"}, {"minimum", 1}, {"maximum", 160}}},
           {"height", {{"type", "number"}, {"minimum", 1}, {"maximum", 24}}},
           {"wallThickness", {{"type", "number"}, {"minimum", 0.1}, {"maximum", 1.5}}},
           {"hillHeight", {{"type", "number"}, {"minimum", 0}, {"maximum", 14}}},
           {"pathWidth", {{"type", "number"}, {"minimum", 0.8}, {"maximum", 24}}},
           {"terrainResolution", {{"type", "integer"}, {"minimum", 8}, {"maximum", 96}}},
           {"ceiling", {{"type", "boolean"}}},
           {"beams", {{"type", "boolean"}}},
           {"baseboards", {{"type", "boolean"}}},
           {"pillars", {{"type", "boolean"}}},
           {"lightCount", {{"type", "integer"}, {"minimum", 0}, {"maximum", 12}}},
           {"propDensity", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
           {"wear", {{"type", "number"}, {"minimum", 0}, {"maximum", 1}}},
           {"materials", {{"type", "object"}}},
           {"openings", {{"type", "array"}, {"items", envOpening}, {"maxItems", 32}}},
           {"props", {{"type", "array"}, {"items", envPropPlace}, {"maxItems", 64}}},
           {"applyAtmosphere", {{"type", "boolean"}}},
           {"version", {{"type", "integer"}, {"enum", {1, 2}}, {"description", "2 upgrades an environment of the first generator to detailed props and surfaces; it then looks different"}}}},
          {"index"}));
  const json propType = {{"type", "string"}, {"enum", {"toilet", "sink", "bookshelf", "book", "book_stack", "wardrobe", "cabinet", "table", "chair", "school_desk", "bed", "vase", "cup", "trash_bin", "crate", "barrel", "shelf", "door", "bench", "lamp_post", "pillar", "stairs", "fence", "tombstone", "archway", "tree", "rock"}}};
  const json propParams = {{"type", "object"}, {"description", "Parameter name -> value, e.g. {\"width\": 1.2, \"fill\": 0.6, \"color\": \"#6E4A2E\"}. Names, ranges and options: list_prop_types with type. null = back to automatic"}};
  const json propLocks = {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "All parameters that keep their value when the prop is randomized"}};
  const json propParts = {{"type", "object"}, {"description", "Part name -> {hidden, mesh (.gltf/.glb in the project), fit, texture (PNG/JPG), textureTile (metres per repeat, 0 = once), material, color, offset, rotation, scale}; the rest of the prop stays. null = original part again"}};
  const json propDecals = {{"type", "array"}, {"maxItems", 64}, {"description", "All extra decals: {type (stain, drip, rust, crack, sticker, label, text, image), part, face (front, back, left, right, top, bottom), u, v (0..1 on the face), size (metres), rotation, opacity, color, text, image}"}};
  const json propSize = {{"type", "integer"}, {"enum", {0, 256, 512, 1024, 2048}}, {"description", "Pixels of the texture atlas, 0 = automatic"}};
  const json propWear = {{"type", "number"}, {"minimum", 0}, {"maximum", 1}, {"description", "0 = new, 1 = neglected: dirt gathers in corners, edges chip, metal rusts"}};
  const json propSeed = {{"type", "integer"}, {"minimum", 0}, {"description", "Same seed and parameters = same prop; another seed = another specimen"}};
  add("list_prop_types",
      "List the part-based prop types of the generator (toilet, bookshelf, book, wardrobe, table, ...) and prop presets, built in and saved in this project. With type: every parameter with range, options, default and whether the seed varies it, part names, and the presets of that type.",
      ObjectSchema({{"type", propType}}));
  add("generate_prop",
      "Generate a detailed 3D prop GameObject in the stopped editor from a prop type or a preset: real parts (a toilet has bowl, seat, lid, tank, button, pipe; a bookshelf individual books with titles), baked albedo, normal, roughness and occlusion textures and an editable .ilmeeeenv.json recipe in assets/props/<name>/, spawned in real metres with its origin on the floor and a collider. Vary seed for different specimens. Records Undo. Call list_prop_types first for parameters and presets.",
      ObjectSchema(
          {{"type", propType},
           {"preset", {{"type", "string"}, {"description", "Preset id from list_prop_types, e.g. toilet_sekolah_kotor; gives type, parameters, wear and seed, which other arguments override"}}},
           {"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 63}}},
           {"seed", propSeed},
           {"wear", propWear},
           {"params", propParams},
           {"locks", propLocks},
           {"parts", propParts},
           {"decals", propDecals},
           {"textureSize", propSize},
           {"material", {{"type", "string"}, {"description", "Short for params.material"}}},
           {"color", {{"type", "string"}, {"description", "Short for params.color, #RRGGBB"}}},
           {"position", vec3},
           {"rotation", vec3},
           {"scale", vec3},
           {"parent", index},
           {"autoCollider", {{"type", "boolean"}, {"description", "Attach collider automatically (default true)"}}}}));
  add("get_prop",
      "Read a generated prop in the scene: type, preset, seed, wear, all parameter values, which are set by hand or locked, part names, part overrides and decals.",
      ObjectSchema({{"index", index}}, {"index"}));
  add("set_prop_params",
      "Change parameters of a generated prop in place (stopped editor): params, wear, seed, locks, part overrides (own mesh, texture or colour for one part), decals. Only what is given changes; every copy of the asset in the scene follows and keeps its place. Records Undo.",
      ObjectSchema(
          {{"index", index},
           {"params", propParams},
           {"wear", propWear},
           {"seed", propSeed},
           {"locks", propLocks},
           {"parts", propParts},
           {"decals", propDecals},
           {"textureSize", propSize},
           {"upgrade", {{"type", "boolean"}, {"description", "Rebuild a prop of the first generator (plain boxes) from detailed parts; changes its look"}}}},
          {"index"}));
  add("randomize_prop",
      "Give a generated prop a new seed (stopped editor): every parameter that varies and is not locked is rolled again. Wear, type, style choices and locked parameters stay. Returns the new values. Records Undo.",
      ObjectSchema(
          {{"index", index},
           {"seed", propSeed},
           {"keep", {{"type", "array"}, {"items", {{"type", "string"}}}, {"description", "More parameters to keep, this time only"}}}},
          {"index"}));
  add("save_prop_preset",
      "Save the parameters, wear, seed, part overrides and decals of a generated prop as a reusable preset in assets/prop_presets/<id>.ilmeeeprop.json of the open project.",
      ObjectSchema(
          {{"index", index},
           {"name", {{"type", "string"}, {"minLength", 1}, {"maxLength", 80}}},
           {"description", {{"type", "string"}, {"maxLength", 400}}},
           {"overwrite", {{"type", "boolean"}, {"description", "Replace a preset with the same id (default false)"}}}},
          {"index", "name"}));
  add("apply_prop_preset",
      "Make a generated prop follow a preset, in place (stopped editor). Locked parameters, part overrides and decals stay if the type is the same. Records Undo.",
      ObjectSchema(
          {{"index", index},
           {"preset", {{"type", "string"}, {"description", "Preset id from list_prop_types"}}},
           {"seed", propSeed},
           {"wear", propWear}},
          {"index", "preset"}));
  return tools;
}

} // namespace

McpServer::McpServer(ToolHandler handler)
    : handler_([h = std::move(handler)](const std::string &name,
                                        const json &args,
                                        AsyncReply reply) {
        reply(h(name, args));
      }) {}

McpServer::McpServer(AsyncToolHandler handler)
    : handler_(std::move(handler)) {}

McpServer::~McpServer() { Stop(); }

void McpServer::SetResourceHandlers(ResourceListHandler listHandler,
                                    ResourceReadHandler readHandler) {
  std::lock_guard lock(mutex_);
  resourceListHandler_ = std::move(listHandler);
  resourceReadHandler_ = std::move(readHandler);
}

bool McpServer::Start(int port, std::string token, std::string &error,
                      std::string publicHost) {
  if (port < 1 || port > 65535 || token.empty()) {
    error = "invalid MCP port or empty token";
    return false;
  }
  token_ = std::move(token);
  publicHost_ = Lowercase(std::move(publicHost));
  stopping_ = false;
  ix::initNetSystem(); // WSAStartup on Windows; no-op elsewhere
  server_ = std::make_unique<ix::HttpServer>(
      port, "127.0.0.1", 16, 8, AF_INET, 10,
      ix::WebSocketServer::kDefaultHandShakeTimeoutSecs,
      static_cast<int>(kMaxRequestBytes), false);
  server_->setOnConnectionCallback([this, port](
                                       ix::HttpRequestPtr request,
                                       std::shared_ptr<ix::ConnectionState>) {
    if (!request)
      return Response(404);
    // "/" and "/mcp" authenticate with a Bearer header. "/mcp/<token>" carries
    // the token in the path for clients that cannot send custom headers
    // (e.g. claude.ai custom connectors through a tunnel).
    const std::string path = request->uri.substr(0, request->uri.find('?'));
    const bool pathToken = path.rfind("/mcp/", 0) == 0;
    if (path != "/" && path != "/mcp" && !pathToken)
      return Response(404);
    const std::string local = "127.0.0.1:" + std::to_string(port);
    const std::string localhost = "localhost:" + std::to_string(port);
    const std::string host = Lowercase(Header(*request, "Host"));
    const std::string origin = Lowercase(Header(*request, "Origin"));
    const bool publicRequest = !publicHost_.empty() &&
                               (host == publicHost_ ||
                                host == publicHost_ + ":443");
    if ((host != local && host != localhost && !publicRequest) ||
        (!origin.empty() && origin != "http://" + local &&
         origin != "http://" + localhost &&
         !(publicRequest && origin == "https://" + publicHost_)))
      return Response(403);
    if (request->method != "POST")
      return Response(405);
    const bool authorized =
        pathToken ? TokenMatches(path.substr(5), token_)
                  : TokenMatches(Header(*request, "Authorization"),
                                 "Bearer " + token_);
    if (!authorized)
      return Response(pathToken ? 404 : 401);
    if (request->body.size() > kMaxRequestBytes)
      return Response(413);
    if (Header(*request, "Content-Type").find("application/json") != 0)
      return Response(415);
    const std::string accept = Header(*request, "Accept");
    if (accept.find("application/json") == std::string::npos ||
        accept.find("text/event-stream") == std::string::npos)
      return Response(406);

    try {
      json rpc = json::parse(request->body, nullptr, false);
      if (!rpc.is_object() || rpc.value("jsonrpc", "") != "2.0" ||
          !rpc.contains("method") || !rpc["method"].is_string())
        return Response(
            400, RpcError(nullptr, -32600, "Invalid JSON-RPC request").dump());
      const json id = rpc.value("id", json(nullptr));
      const std::string method = rpc["method"].get<std::string>();
      const json params = rpc.value("params", json::object());
      if (!params.is_object())
        return Response(400, RpcError(id, -32602, "Invalid params").dump());
      const json meta = params.value("_meta", json::object());
      const bool modern = meta.is_object() && meta.contains(kVersionKey);
      const std::string headerVersion =
          Header(*request, "MCP-Protocol-Version");
      const std::string requestedVersion =
          modern && meta[kVersionKey].is_string()
              ? meta[kVersionKey].get<std::string>()
              : headerVersion;
      if (modern) {
        if (requestedVersion != kModern) {
          return Response(400,
                          RpcError(id, -32022, "Unsupported protocol version",
                                   {{"supported", {kModern, kLegacy}},
                                    {"requested", requestedVersion}})
                              .dump());
        }
        if (headerVersion != kModern ||
            Header(*request, "Mcp-Method") != method ||
            !meta.contains(kCapabilitiesKey) ||
            !meta[kCapabilitiesKey].is_object() ||
            (method == "tools/call" &&
             (!params.contains("name") || !params["name"].is_string() ||
              Header(*request, "Mcp-Name") !=
                  params["name"].get<std::string>())))
          return Response(
              400, RpcError(id, -32020, "Header or request metadata mismatch")
                       .dump());
      } else if (!headerVersion.empty() && !IsLegacyVersion(headerVersion)) {
        return Response(400,
                        RpcError(id, -32022, "Unsupported protocol version",
                                 {{"supported", {kModern, kLegacy}},
                                  {"requested", headerVersion}})
                            .dump());
      }

      if (method == "notifications/initialized" && id.is_null())
        return Response(202);
      if (id.is_null())
        return Response(400);

      const bool hasResources = [&]() {
        std::lock_guard lock(mutex_);
        return static_cast<bool>(resourceListHandler_ && resourceReadHandler_);
      }();
      auto makeCapabilities = [&]() {
        json caps = {{"tools", json::object()}};
        if (hasResources)
          caps["resources"] = json::object();
        return caps;
      };
      json result;
      if (method == "server/discover" && modern) {
        result = {{"supportedVersions", {kModern, kLegacy}},
                  {"capabilities", makeCapabilities()},
                  {"instructions", "Control the active Ilmeee Editor scene. "
                                   "Stop play mode before edits."},
                  {"ttlMs", 0},
                  {"cacheScope", "private"}};
      } else if (method == "initialize" && !modern) {
        const std::string wanted = params.value("protocolVersion", "");
        result = {
            {"protocolVersion", IsLegacyVersion(wanted) ? wanted : kLegacy},
            {"capabilities", makeCapabilities()},
            {"serverInfo", {{"name", "ilmeee-editor"}, {"version", "1.0.0"}}}};
        return Response(200, RpcResult(id, std::move(result), false).dump());
      } else if (method == "tools/list") {
        result = {{"tools", ToolList()}};
        if (modern) {
          result["ttlMs"] = 0;
          result["cacheScope"] = "private";
        }
      } else if (method == "resources/list") {
        if (!hasResources)
          return Response(404, RpcError(id, -32601, "Method not found").dump());
        auto pending = std::make_shared<Pending>();
        pending->kind = Pending::Kind::ResourceList;
        auto future = pending->reply.get_future();
        {
          std::lock_guard lock(mutex_);
          if (stopping_ || queue_.size() >= 64)
            return Response(503);
          queue_.push_back(pending);
        }
        if (future.wait_for(std::chrono::seconds(8)) !=
            std::future_status::ready) {
          pending->cancelled = true;
          return Response(
              503, RpcError(id, -32000, "Editor did not respond").dump());
        }
        json value = future.get();
        if (value.is_object() && value.contains("error"))
          return Response(
              200,
              RpcError(id, -32603, value["error"].get<std::string>()).dump());
        result = {{"resources", std::move(value)}};
        if (modern) {
          result["ttlMs"] = 0;
          result["cacheScope"] = "private";
        }
      } else if (method == "resources/read") {
        if (!hasResources)
          return Response(404, RpcError(id, -32601, "Method not found").dump());
        if (!params.contains("uri") || !params["uri"].is_string() ||
            params["uri"].get<std::string>().empty())
          return Response(
              200, RpcError(id, -32602, "Invalid resource URI").dump());
        const std::string uri = params["uri"].get<std::string>();
        auto pending = std::make_shared<Pending>();
        pending->kind = Pending::Kind::ResourceRead;
        pending->name = uri;
        auto future = pending->reply.get_future();
        {
          std::lock_guard lock(mutex_);
          if (stopping_ || queue_.size() >= 64)
            return Response(503);
          queue_.push_back(pending);
        }
        if (future.wait_for(std::chrono::seconds(8)) !=
            std::future_status::ready) {
          pending->cancelled = true;
          return Response(
              503, RpcError(id, -32000, "Editor did not respond").dump());
        }
        json value = future.get();
        if (value.is_object() && value.contains("error"))
          return Response(
              200, RpcError(id, -32002, value["error"].get<std::string>(),
                            {{"uri", uri}})
                       .dump());
        result = {{"contents", json::array({std::move(value)})}};
      } else if (method == "tools/call") {
        if (!params.contains("name") || !params["name"].is_string() ||
            !params.value("arguments", json::object()).is_object())
          return Response(
              200, RpcError(id, -32602, "Invalid tool arguments").dump());
        const std::string name = params["name"].get<std::string>();
        bool known = false;
        for (const auto &tool : ToolList())
          if (tool["name"] == name)
            known = true;
        if (!known)
          return Response(200, RpcError(id, -32602, "Unknown tool").dump());
        auto pending = std::make_shared<Pending>();
        pending->name = name;
        pending->arguments = params.value("arguments", json::object());
        auto future = pending->reply.get_future();
        {
          std::lock_guard lock(mutex_);
          if (stopping_)
            return Response(503);
          if (queue_.size() >= 64)
            return Response(503);
          queue_.push_back(pending);
        }
        // Script tools compile on the editor thread (clang, tens of seconds on
        // a cold cache): wait for the real result instead of a fake 503.
        const bool compiles = name == "create_script" ||
                              name == "edit_script" ||
                              name == "add_component" ||
                              name == "build_game";
        const int waitSec =
            compiles ? 240
            : (name == "download_asset") ? 120
            : (name == "spectate_world" || name == "preview_animation" ||
               name == "set_ui_element" || name == "create_ui_element" ||
               name == "create_object" || name == "set_surface_texture" ||
               name == "generate_character" || name == "edit_character" ||
               name == "generate_environment" || name == "edit_environment" ||
               name == "generate_prop" || name == "set_prop_params" ||
               name == "randomize_prop" || name == "apply_prop_preset" ||
               name == "set_character_reference" ||
               name == "compare_character_reference" ||
               name == "sculpt_character" || name == "paint_character" ||
               name == "get_face_guide")
                ? 60
                : 20;
        if (future.wait_for(std::chrono::seconds(waitSec)) !=
            std::future_status::ready) {
          // Do NOT cancel: the editor may already be running it. Answer with
          // a tool result (HTTP 200) so clients don't read it as a transport
          // failure and retry a call that will still succeed.
          const std::string msg =
              "'" + name + "' is still running in the editor after " +
              std::to_string(waitSec) +
              "s; it was not cancelled. " +
              (compiles ? "Poll get_compile_status (or list_scripts) for the "
                          "compile result."
                        : "Check the scene state before retrying.");
          json pendingResult = {
              {"content", json::array({{{"type", "text"}, {"text", msg}}})},
              {"isError", true}};
          return Response(200,
                          RpcResult(id, std::move(pendingResult), modern).dump());
        }
        json value = future.get();
        const bool failed = value.contains("error");
        json mcpImages = json::array();
        if (!failed && value.contains("_mcpImages") &&
            value["_mcpImages"].is_array()) {
          mcpImages = std::move(value["_mcpImages"]);
          value.erase("_mcpImages");
        }
        json content = json::array({{{"type", "text"}, {"text", value.dump()}}});
        for (const auto &img : mcpImages) {
          if (img.is_object() && img.contains("data") && img.contains("mimeType") &&
              img["data"].is_string() && img["mimeType"].is_string()) {
            content.push_back({{"type", "image"},
                               {"data", img["data"]},
                               {"mimeType", img["mimeType"]}});
          }
        }
        result = {{"content", std::move(content)}, {"isError", failed}};
        if (!failed)
          result["structuredContent"] = std::move(value);
      } else {
        return Response(404, RpcError(id, -32601, "Method not found").dump());
      }
      return Response(200, RpcResult(id, std::move(result), modern).dump());
    } catch (const json::exception &) {
      return Response(
          400, RpcError(nullptr, -32600, "Invalid JSON-RPC request").dump());
    } catch (const std::exception &) {
      return Response(500,
                      RpcError(nullptr, -32603, "Internal MCP error").dump());
    }
  });
  auto listening = server_->listen();
  if (!listening.first) {
    error = listening.second;
    server_.reset();
    stopping_ = true;
    return false;
  }
  port_ = port;
  server_->start();
  return true;
}

bool McpServer::StartEphemeral(std::string token, std::string &error) {
  ix::initNetSystem();
  for (int attempt = 0; attempt < 8; ++attempt) {
    const int port = ix::getFreePort();
    if (port <= 0) {
      error = "Could not find a free local TCP port";
      return false;
    }
    if (Start(port, token, error))
      return true;
  }
  return false;
}

void McpServer::Stop() {
  stopping_ = true;
  port_ = 0;
  std::deque<std::shared_ptr<Pending>> pending;
  std::deque<std::weak_ptr<Pending>> inflight;
  {
    std::lock_guard lock(mutex_);
    pending.swap(queue_);
    inflight.swap(inflight_);
  }
  for (auto &item : pending)
    item->Resolve({{"error", "Editor shutting down"}});
  for (auto &weak : inflight)
    if (auto item = weak.lock())
      item->Resolve({{"error", "Editor shutting down"}});
  if (server_) {
    server_->stop();
    server_.reset();
  }
}

void McpServer::Poll() {
  for (int i = 0; i < 16; ++i) {
    std::shared_ptr<Pending> item;
    {
      std::lock_guard lock(mutex_);
      while (!inflight_.empty() && inflight_.front().expired())
        inflight_.pop_front();
      if (queue_.empty())
        break;
      item = queue_.front();
      queue_.pop_front();
      inflight_.push_back(item);
    }
    if (item->cancelled) {
      item->Resolve({{"error", "Request timed out"}});
      continue;
    }
    try {
      if (item->kind == Pending::Kind::ResourceList) {
        ResourceListHandler listFn;
        {
          std::lock_guard lock(mutex_);
          listFn = resourceListHandler_;
        }
        item->Resolve(listFn ? listFn()
                             : json{{"error", "Resources not configured"}});
      } else if (item->kind == Pending::Kind::ResourceRead) {
        ResourceReadHandler readFn;
        {
          std::lock_guard lock(mutex_);
          readFn = resourceReadHandler_;
        }
        item->Resolve(readFn ? readFn(item->name)
                             : json{{"error", "Resources not configured"}});
      } else {
        handler_(item->name, item->arguments,
                 [item](json reply) { item->Resolve(std::move(reply)); });
      }
    } catch (const std::exception &e) {
      item->Resolve({{"error", e.what()}});
    } catch (...) {
      item->Resolve({{"error", "Unknown editor error"}});
    }
  }
}

} // namespace ilmeee::net
