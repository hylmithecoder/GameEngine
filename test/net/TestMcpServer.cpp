#include "../../include/core_engine/net/McpServer.hpp"
#include <atomic>
#include <cassert>
#include <chrono>
#include <iostream>
#include <ixwebsocket/IXGetFreePort.h>
#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXNetSystem.h>
#include <thread>

using namespace ilmeee::net;
using namespace std::chrono_literals;

static ix::HttpResponsePtr Post(int port, const json &body,
                                const std::string &token, bool modern,
                                const std::string &origin = {}) {
  ix::HttpClient client;
  auto args = client.createRequest();
  args->extraHeaders["Accept"] = "application/json, text/event-stream";
  args->extraHeaders["Content-Type"] = "application/json";
  args->extraHeaders["Authorization"] = "Bearer " + token;
  if (!origin.empty())
    args->extraHeaders["Origin"] = origin;
  if (modern) {
    args->extraHeaders["MCP-Protocol-Version"] = "2026-07-28";
    args->extraHeaders["Mcp-Method"] = body.at("method").get<std::string>();
    if (body.at("method") == "tools/call")
      args->extraHeaders["Mcp-Name"] =
          body.at("params").at("name").get<std::string>();
  }
  return client.post("http://127.0.0.1:" + std::to_string(port) + "/mcp",
                     body.dump(), args);
}

static json Modern(int id, const std::string &method,
                   json params = json::object()) {
  params["_meta"] = {
      {"io.modelcontextprotocol/protocolVersion", "2026-07-28"},
      {"io.modelcontextprotocol/clientCapabilities", json::object()}};
  return {{"jsonrpc", "2.0"},
          {"id", id},
          {"method", method},
          {"params", std::move(params)}};
}

int main() {
  ix::initNetSystem(); // getFreePort() opens a socket before the server does
  const int port = ix::getFreePort();
  assert(port > 0);
  std::atomic<int> calls{0};
  McpServer server([&](const std::string &name, const json &args) {
    ++calls;
    if (name == "spectate_world")
      return json{{"ok", true},
                  {"_mcpImages",
                   json::array({{{"mimeType", "image/png"}, {"data", "QUJD"}}})}};
    return json{{"name", name}, {"arguments", args}};
  });
  server.SetResourceHandlers(
      []() {
        return json::array(
            {{{"uri", "ilmeee://scripting-api/overview"},
              {"name", "Overview"},
              {"mimeType", "application/json"}}});
      },
      [](const std::string &uri) {
        if (uri == "ilmeee://scripting-api/overview")
          return json{{"uri", uri},
                      {"mimeType", "application/json"},
                      {"text", "{\"apiVersion\":8}"}};
        return json{{"error", "Resource not found"}};
      });
  std::string error;
  if (!server.Start(port, "test-secret", error)) {
    std::cerr << "McpServer::Start failed on port " << port << ": " << error << "\n";
    return 1;
  }
  McpServer collision(
      [](const std::string &, const json &) { return json::object(); });
  std::string collisionError;
  // A second server on a busy port must fail (on Windows this needs
  // SO_EXCLUSIVEADDRUSE, see the patch in vendor IXSocketServer.cpp).
  assert(!collision.Start(port, "other-secret", collisionError));
  assert(!collisionError.empty());
  std::atomic<bool> running{true};
  std::thread editor([&] {
    while (running) {
      server.Poll();
      std::this_thread::sleep_for(1ms);
    }
  });

  auto unauthorized = Post(port, Modern(1, "server/discover"), "wrong", true);
  assert(unauthorized->statusCode == 401);
  auto origin = Post(port, Modern(2, "server/discover"), "test-secret", true,
                     "https://untrusted.example");
  assert(origin->statusCode == 403);
  auto discover = Post(port, Modern(3, "server/discover"), "test-secret", true);
  assert(discover->statusCode == 200);
  auto discovery = json::parse(discover->body);
  assert(discovery["result"]["supportedVersions"].size() == 2);
  auto list = Post(port, Modern(4, "tools/list"), "test-secret", true);
  assert(list->statusCode == 200);
  const auto tools = json::parse(list->body)["result"]["tools"];
  assert(discovery["result"]["capabilities"].contains("resources"));
  assert(tools.size() == 94);
  for (const char *name : {"get_compile_status", "get_editor_log",
                           "get_audio_mixer", "set_audio_mixer",
                           "get_post_process", "set_post_process",
                           "list_settings", "fade_setting",
                           "list_assets", "set_surface_texture",
                           "download_asset", "delete_object", "set_object_properties",
                           "list_prefabs", "create_prefab", "instantiate_prefab",
                           "get_scene_environment", "set_scene_environment",
                           "get_scene_fog", "set_scene_fog",
                           "get_character_state", "set_blend_shapes", "set_expression",
                           "edit_expression_presets", "play_character_animation",
                           "create_ui_element", "delete_ui_element",
                           "create_animation_controller", "set_play_mode", "build_game",
                           "list_components", "add_component", "remove_component",
                           "get_scripting_api", "list_scripts", "get_script",
                           "create_script", "edit_script",
                           "get_skeleton", "get_animation", "create_animation",
                           "edit_animation", "generate_animation", "sample_animation",
                           "spectate_world", "preview_animation",
                           "get_selection", "select_object",
                           "duplicate_object", "undo", "redo",
                           "list_scenes", "load_scene", "create_scene",
                           "list_cinematics", "get_cinematic", "save_cinematic",
                           "list_character_catalog", "generate_character",
                           "get_character_recipe", "edit_character",
                           "set_character_reference",
                           "compare_character_reference", "sculpt_character", "paint_character", "get_face_guide",
                           "list_environment_catalog", "generate_environment",
                           "edit_environment", "generate_prop",
                           "get_collider_display", "set_collider_display",
                           "list_prop_types", "get_prop",
                           "set_prop_params", "randomize_prop",
                           "save_prop_preset", "apply_prop_preset"}) {
    bool found = false;
    for (const auto &tool : tools) if (tool["name"] == name) {
      found = true;
      assert(tool["inputSchema"]["additionalProperties"] == false);
      assert(tool["inputSchema"]["properties"].is_object());
    }
    assert(found);
  }
  auto call =
      Post(port,
           Modern(5, "tools/call",
                  {{"name", "get_object"}, {"arguments", {{"index", 2}}}}),
           "test-secret", true);
  assert(call->statusCode == 200);
  assert(json::parse(
             call->body)["result"]["structuredContent"]["arguments"]["index"] ==
         2);
  assert(calls == 1);
  auto imgCall =
      Post(port,
           Modern(8, "tools/call",
                  {{"name", "spectate_world"}, {"arguments", json::object()}}),
           "test-secret", true);
  assert(imgCall->statusCode == 200);
  {
    const auto res = json::parse(imgCall->body)["result"];
    assert(res["isError"] == false);
    assert(res["structuredContent"]["ok"] == true);
    assert(!res["structuredContent"].contains("_mcpImages"));
    assert(res["content"].size() == 2);
    assert(res["content"][0]["type"] == "text");
    assert(!json::parse(res["content"][0]["text"].get<std::string>())
                .contains("_mcpImages"));
    assert(res["content"][1]["type"] == "image");
    assert(res["content"][1]["mimeType"] == "image/png");
    assert(res["content"][1]["data"] == "QUJD");
  }
  auto resList = Post(port, Modern(10, "resources/list"), "test-secret", true);
  assert(resList->statusCode == 200);
  {
    const auto resources = json::parse(resList->body)["result"]["resources"];
    assert(resources.size() == 1);
    assert(resources[0]["uri"] == "ilmeee://scripting-api/overview");
  }
  auto resRead = Post(
      port,
      Modern(11, "resources/read", {{"uri", "ilmeee://scripting-api/overview"}}),
      "test-secret", true);
  assert(resRead->statusCode == 200);
  {
    const auto contents = json::parse(resRead->body)["result"]["contents"];
    assert(contents.size() == 1);
    assert(contents[0]["mimeType"] == "application/json");
    assert(json::parse(contents[0]["text"].get<std::string>())["apiVersion"] == 8);
  }
  auto resMissing = Post(
      port,
      Modern(12, "resources/read", {{"uri", "ilmeee://scripting-api/missing"}}),
      "test-secret", true);
  assert(resMissing->statusCode == 200);
  assert(json::parse(resMissing->body)["error"]["code"] == -32002);
  auto init = Post(port,
                   {{"jsonrpc", "2.0"},
                    {"id", 6},
                    {"method", "initialize"},
                    {"params",
                     {{"protocolVersion", "2025-11-25"},
                      {"capabilities", json::object()},
                      {"clientInfo", {{"name", "test"}, {"version", "1"}}}}}},
                   "test-secret", false);
  assert(init->statusCode == 200);
  assert(json::parse(init->body)["result"]["protocolVersion"] == "2025-11-25");
  running = false;
  editor.join();
  server.Stop();

  // Tunnel mode: forwarded Host header, token in the URL path, no Bearer.
  McpServer tunneled([](const std::string &, const json &) {
    return json{{"ok", true}};
  });
  // Fresh port: Windows (SO_EXCLUSIVEADDRUSE) may refuse to rebind the old
  // one while its closed connections sit in TIME_WAIT.
  const int tport = ix::getFreePort();
  if (!tunneled.Start(tport, "path-secret", error, "MCP.Example.com")) {
    std::cerr << "tunnel McpServer::Start failed on port " << tport << ": " << error << "\n";
    return 1;
  }
  running = true;
  std::thread tunnelEditor([&] {
    while (running) {
      tunneled.Poll();
      std::this_thread::sleep_for(1ms);
    }
  });
  auto viaTunnel = [&](const std::string &path, const std::string &host,
                       const json &body) {
    ix::HttpClient client;
    auto args = client.createRequest();
    args->extraHeaders["Accept"] = "application/json, text/event-stream";
    args->extraHeaders["Content-Type"] = "application/json";
    args->extraHeaders["Host"] = host;
    return client.post("http://127.0.0.1:" + std::to_string(tport) + path,
                       body.dump(), args);
  };
  const json legacyInit = {{"jsonrpc", "2.0"},
                           {"id", 7},
                           {"method", "initialize"},
                           {"params", {{"protocolVersion", "2025-06-18"}}}};
  auto tunnelInit = viaTunnel("/mcp/path-secret", "mcp.example.com", legacyInit);
  assert(tunnelInit->statusCode == 200);
  assert(json::parse(tunnelInit->body)["result"]["protocolVersion"] ==
         "2025-06-18");
  assert(viaTunnel("/mcp/wrong", "mcp.example.com", legacyInit)->statusCode ==
         404);
  assert(viaTunnel("/", "mcp.example.com", legacyInit)->statusCode == 401);
  assert(viaTunnel("/mcp/path-secret", "evil.example.com", legacyInit)
             ->statusCode == 403);
  assert(viaTunnel("/other", "mcp.example.com", legacyInit)->statusCode == 404);
  running = false;
  tunnelEditor.join();
  tunneled.Stop();

  // Async handler overload: deferred completion on a background thread plus
  // multi-image MCP content extraction.
  std::thread worker;
  McpServer asyncServer([&](const std::string &name, const json &args,
                            McpServer::AsyncReply reply) {
    if (worker.joinable()) worker.join();
    worker = std::thread([name, args, reply = std::move(reply)]() mutable {
      std::this_thread::sleep_for(15ms);
      reply(json{{"asyncOk", true},
                 {"tool", name},
                 {"args", args},
                 {"_mcpImages",
                  json::array({{{"mimeType", "image/gif"}, {"data", "R0lG"}}})}});
    });
  });
  const int aport = ix::getFreePort();
  assert(aport > 0);
  if (!asyncServer.Start(aport, "async-secret", error)) {
    std::cerr << "async McpServer::Start failed on port " << aport << ": " << error << "\n";
    return 1;
  }
  running = true;
  std::thread asyncEditor([&] {
    while (running) {
      asyncServer.Poll();
      std::this_thread::sleep_for(1ms);
    }
  });
  auto asyncRes =
      Post(aport,
           Modern(9, "tools/call",
                  {{"name", "preview_animation"},
                   {"arguments", {{"path", "a.ilmeeeanim"}}}}),
           "async-secret", true);
  assert(asyncRes->statusCode == 200);
  {
    const auto res = json::parse(asyncRes->body)["result"];
    assert(res["isError"] == false);
    assert(res["structuredContent"]["asyncOk"] == true);
    assert(res["structuredContent"]["tool"] == "preview_animation");
    assert(!res["structuredContent"].contains("_mcpImages"));
    assert(res["content"].size() == 2);
    assert(res["content"][1]["type"] == "image");
    assert(res["content"][1]["mimeType"] == "image/gif");
    assert(res["content"][1]["data"] == "R0lG");
  }
  running = false;
  asyncEditor.join();
  asyncServer.Stop();
  if (worker.joinable()) worker.join();

  // Ephemeral port startup & getters (used by ACP auto-attached MCP server).
  {
    McpServer eph([](const std::string &, const json &) {
      return json{{"ok", true}};
    });
    assert(!eph.IsRunning());
    assert(eph.StartEphemeral("ephemeral-secret", error));
    assert(eph.IsRunning());
    assert(eph.Port() > 0);
    assert(eph.Token() == "ephemeral-secret");
    assert(eph.Url() ==
           "http://127.0.0.1:" + std::to_string(eph.Port()) + "/mcp");
    auto ephDiscover =
        Post(eph.Port(), Modern(13, "server/discover"), "ephemeral-secret", true);
    assert(ephDiscover->statusCode == 200);
    eph.Stop();
    assert(!eph.IsRunning());
  }

  std::cout << "MCP HTTP protocol checks passed\n";
}
