#include "../../include/core_engine/net/AcpClient.hpp"
#include <acp/agent.hpp>
#include <acp/transport.hpp>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <cstdlib>
#include <optional>
#include <string>
#include <thread>
#include <vector>
#ifndef _WIN32
#include <sys/stat.h>
#endif

using namespace ilmeee::net;
using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

template <typename Pred>
bool WaitUntil(Pred &&pred, std::chrono::milliseconds timeout = 5000ms) {
  const auto deadline = std::chrono::steady_clock::now() + timeout;
  while (std::chrono::steady_clock::now() < deadline) {
    if (pred())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return pred();
}

class MockEngineAgent : public acp::Agent {
public:
  acp::AgentConnection *conn = nullptr;
  bool rejectMcpServers = false;

  std::mutex mu;
  acp::InitializeRequest lastInit;
  acp::NewSessionRequest lastNewSession;
  acp::LoadSessionRequest lastLoadSession;
  std::vector<acp::SessionInfo> sessions;
  std::string lastPermissionOutcome;
  std::string lastPermissionOption;
  std::string readBackSlice;
  bool escapeWriteRejected = false;
  std::atomic<bool> cancelled{false};
  std::atomic<bool> inSlowCancel{false};
  std::atomic<int> sessionCounter{0};

  acp::InitializeResponse initialize(const acp::InitializeRequest &req) override {
    {
      std::lock_guard lock(mu);
      lastInit = req;
    }
    acp::InitializeResponse res;
    res.protocolVersion = req.protocolVersion;
    res.agentInfo.name = "mock-ilmeee-agent";
    res.agentInfo.version = "1.0.0";
    res.agentCapabilities.mcpHttp = !rejectMcpServers;
    res.agentCapabilities.sessionList = true;
    res.agentCapabilities.loadSession = true;
    res.agentCapabilities.sessionDelete = true;
    return res;
  }

  acp::NewSessionResponse newSession(const acp::NewSessionRequest &req) override {
    if (rejectMcpServers && req.mcpServers.is_array() && !req.mcpServers.empty()) {
      throw acp::RpcError{acp::ErrorCode::InvalidParams,
                          "HTTP MCP servers not supported", acp::json()};
    }
    acp::NewSessionResponse res;
    res.sessionId = "mock-" + std::to_string(++sessionCounter);
    {
      std::lock_guard lock(mu);
      lastNewSession = req;
      acp::SessionInfo info;
      info.sessionId = res.sessionId;
      info.cwd = req.cwd;
      info.title = "Session " + res.sessionId;
      info.updatedAt = "2026-12-15T18:00:00Z";
      sessions.push_back(std::move(info));
    }
    res.modes.currentModeId = "code";
    res.modes.availableModes = {
        {"code", "Code", "Default editing mode", {}},
        {"plan", "Plan", "Read-only planning mode", {}},
    };
    acp::ConfigOption modelOpt;
    modelOpt.id = "model";
    modelOpt.name = "Model";
    modelOpt.category = "model";
    modelOpt.type = "select";
    modelOpt.currentValue = "opus";
    modelOpt.options = {
        {"opus", "Claude Opus", "High capability", {}},
        {"sonnet", "Claude Sonnet", "Fast", {}},
    };
    res.configOptions = {modelOpt};
    return res;
  }

  acp::ListSessionsResponse
  listSessions(const acp::ListSessionsRequest &) override {
    acp::ListSessionsResponse res;
    std::lock_guard lock(mu);
    res.sessions = sessions;
    return res;
  }

  acp::LoadSessionResponse
  loadSession(const acp::LoadSessionRequest &req) override {
    if (rejectMcpServers && req.mcpServers.is_array() && !req.mcpServers.empty()) {
      throw acp::RpcError{acp::ErrorCode::InvalidParams,
                          "HTTP MCP servers not supported", acp::json()};
    }
    {
      std::lock_guard lock(mu);
      lastLoadSession = req;
    }
    conn->sessionUpdate(req.sessionId,
                        acp::SessionUpdate::userMessageChunk("replayed user"));
    conn->sessionUpdate(
        req.sessionId,
        acp::SessionUpdate::agentMessageChunk("replayed assistant"));
    acp::LoadSessionResponse res;
    res.modes.currentModeId = "code";
    res.modes.availableModes = {
        {"code", "Code", "Default editing mode", {}},
        {"plan", "Plan", "Read-only planning mode", {}},
    };
    return res;
  }

  acp::DeleteSessionResponse
  deleteSession(const acp::DeleteSessionRequest &req) override {
    std::lock_guard lock(mu);
    sessions.erase(std::remove_if(sessions.begin(), sessions.end(),
                                  [&](const acp::SessionInfo &s) {
                                    return s.sessionId == req.sessionId;
                                  }),
                   sessions.end());
    return {};
  }

  acp::SetSessionModeResponse
  setSessionMode(const acp::SetSessionModeRequest &req) override {
    conn->sessionUpdate(req.sessionId,
                        acp::SessionUpdate::currentMode(req.modeId));
    return {};
  }

  acp::SetSessionConfigOptionResponse
  setSessionConfigOption(const acp::SetSessionConfigOptionRequest &req) override {
    acp::ConfigOption modelOpt;
    modelOpt.id = req.configId;
    modelOpt.name = "Model";
    modelOpt.category = "model";
    modelOpt.type = "select";
    modelOpt.currentValue = req.value;
    modelOpt.options = {
        {"opus", "Claude Opus", "High capability", {}},
        {"sonnet", "Claude Sonnet", "Fast", {}},
    };
    acp::SetSessionConfigOptionResponse res;
    res.configOptions = {modelOpt};
    return res;
  }

  acp::PromptResponse prompt(const acp::PromptRequest &req) override {
    cancelled = false;
    std::string text;
    for (const auto &block : req.prompt)
      text += acp::contentBlockText(block);

    if (text.find("hello") != std::string::npos) {
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::agentThoughtChunk("thinking..."));
      conn->sessionUpdate(
          req.sessionId,
          acp::SessionUpdate::planUpdate(
              {acp::PlanEntry{"Inspect scene", "high", "completed", {}}}));

      acp::ToolCall tc;
      tc.id = "tc-1";
      tc.title = "get_scene";
      tc.kind = "read";
      tc.status = "in_progress";
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::toolCallStarted(tc));

      tc.status = "completed";
      tc.rawOutput = {{"meshCount", 3}};
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::toolCallUpdated(tc));

      conn->sessionUpdate(
          req.sessionId,
          acp::SessionUpdate::availableCommands(
              {{"review", "Review scene", "", {}}}));
      acp::SessionUpdate infoUpd;
      infoUpd.kind = acp::SessionUpdate::Kind::SessionInfoUpdate;
      infoUpd.title = "Scene Audit";
      infoUpd.updatedAt = "2026-12-15T18:05:00Z";
      conn->sessionUpdate(req.sessionId, infoUpd);
      acp::SessionUpdate usageUpd;
      usageUpd.kind = acp::SessionUpdate::Kind::UsageUpdate;
      usageUpd.used = 1200;
      usageUpd.size = 200000;
      conn->sessionUpdate(req.sessionId, usageUpd);
      conn->sessionUpdate(
          req.sessionId,
          acp::SessionUpdate::agentMessageChunk("Hello from mock agent!"));
    } else if (text.find("fs_roundtrip") != std::string::npos) {
      acp::WriteTextFileRequest w;
      w.sessionId = req.sessionId;
      w.path = "scripts/Player.cpp";
      w.content = "line1\nline2-target\nline3\n";
      auto wRes = conn->writeTextFile(w).get();
      assert(wRes.ok());

      acp::ReadTextFileRequest r;
      r.sessionId = req.sessionId;
      r.path = "scripts/Player.cpp";
      r.line = 2;
      r.limit = 1;
      auto rRes = conn->readTextFile(r).get();
      assert(rRes.ok());
      {
        std::lock_guard lock(mu);
        readBackSlice = acp::ReadTextFileResponse::fromJson(rRes.result).content;
      }

      acp::WriteTextFileRequest escapeReq;
      escapeReq.sessionId = req.sessionId;
      escapeReq.path = "../escape.txt";
      escapeReq.content = "nope";
      auto escRes = conn->writeTextFile(escapeReq).get();
      {
        std::lock_guard lock(mu);
        escapeWriteRejected = !escRes.ok();
      }
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::agentMessageChunk("fs done"));
    } else if (text.find("ask_perm") != std::string::npos) {
      acp::RequestPermissionRequest ask;
      ask.sessionId = req.sessionId;
      ask.toolCall.id = "edit-1";
      ask.toolCall.title = "Modify scene";
      ask.toolCall.kind = "edit";
      ask.options = {
          {"allow", "Allow", "allow_once", {}},
          {"deny", "Deny", "reject_once", {}},
      };
      auto resp = conn->requestPermission(ask).get();
      assert(resp.ok());
      const auto parsed = acp::RequestPermissionResponse::fromJson(resp.result);
      {
        std::lock_guard lock(mu);
        lastPermissionOutcome = parsed.outcome;
        lastPermissionOption = parsed.optionId;
      }
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::agentMessageChunk("perm:" + parsed.optionId));
    } else if (text.find("ask_mcp_read_perm") != std::string::npos) {
      acp::RequestPermissionRequest ask;
      ask.sessionId = req.sessionId;
      ask.toolCall.id = "mcp-read-1";
      ask.toolCall.title = "mcp__ilmeee-engine__get_compile_status";
      ask.toolCall.kind = "other";
      ask.options = {
          {"allow_mcp_read", "Allow MCP Read", "allow_once", {}},
          {"deny_mcp_read", "Deny", "reject_once", {}},
      };
      auto resp = conn->requestPermission(ask).get();
      assert(resp.ok());
      const auto parsed = acp::RequestPermissionResponse::fromJson(resp.result);
      {
        std::lock_guard lock(mu);
        lastPermissionOutcome = parsed.outcome;
        lastPermissionOption = parsed.optionId;
      }
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::agentMessageChunk("mcp:" + parsed.optionId));
    } else if (text.find("ask_read_perm") != std::string::npos) {
      acp::RequestPermissionRequest ask;
      ask.sessionId = req.sessionId;
      ask.toolCall.id = "read-1";
      ask.toolCall.title = "Inspect scene";
      ask.toolCall.kind = "read";
      ask.options = {
          {"allow_read", "Allow Read", "allow_once", {}},
          {"deny_read", "Deny", "reject_once", {}},
      };
      auto resp = conn->requestPermission(ask).get();
      assert(resp.ok());
      const auto parsed = acp::RequestPermissionResponse::fromJson(resp.result);
      {
        std::lock_guard lock(mu);
        lastPermissionOutcome = parsed.outcome;
        lastPermissionOption = parsed.optionId;
      }
      conn->sessionUpdate(req.sessionId,
                          acp::SessionUpdate::agentMessageChunk("auto:" + parsed.optionId));
    } else if (text.find("slow_cancel") != std::string::npos) {
      inSlowCancel = true;
      for (int i = 0; i < 400; ++i) {
        if (cancelled.load()) {
          acp::PromptResponse res;
          res.stopReason = "cancelled";
          return res;
        }
        std::this_thread::sleep_for(5ms);
      }
    }

    acp::PromptResponse done;
    done.stopReason = "end_turn";
    return done;
  }

  void cancel(const acp::CancelNotification &) override { cancelled = true; }
};

} // namespace

int main() {
  // 1. Command-line splitting & provider launch resolution
  {
    const auto parts =
        SplitCommandLine("npx -y \"@scope/pkg name\" '--flag=a b' plain");
    assert(parts.size() == 5);
    assert(parts[0] == "npx");
    assert(parts[1] == "-y");
    assert(parts[2] == "@scope/pkg name");
    assert(parts[3] == "--flag=a b");
    assert(parts[4] == "plain");

    const auto claude = ResolveAcpProviderLaunch(AcpProvider::ClaudeCode);
    assert(!claude.argv.empty());
    assert(std::find(claude.dropEnv.begin(), claude.dropEnv.end(),
                     "CLAUDECODE") != claude.dropEnv.end());

    const auto agy = ResolveAcpProviderLaunch(AcpProvider::Antigravity);
    assert(agy.argv.size() == 2);
    assert(fs::path(agy.argv[0]).filename() == "agy" ||
           fs::path(agy.argv[0]).stem() == "agy");
    assert(agy.argv[1] == "acp");

    AcpProviderConfig agyYoloCfg;
    agyYoloCfg.yoloMode = true;
    const auto agyYolo =
        ResolveAcpProviderLaunch(AcpProvider::Antigravity, agyYoloCfg);
    assert(agyYolo.argv.size() == 3);
    assert(fs::path(agyYolo.argv[0]).filename() == "agy" ||
           fs::path(agyYolo.argv[0]).stem() == "agy");
    assert(agyYolo.argv[1] == "acp");
    assert(agyYolo.argv[2] == "--dangerously-skip-permissions");

    const auto codex = ResolveAcpProviderLaunch(AcpProvider::Codex);
    assert(!codex.argv.empty());

    const auto opencode = ResolveAcpProviderLaunch(AcpProvider::OpenCode);
    assert(opencode.argv.size() >= 2);
    assert(opencode.argv.back() == "acp");
    assert(std::string(AcpProviderId(AcpProvider::OpenCode)) == "opencode");
    assert(std::string(AcpProviderDisplayName(AcpProvider::OpenCode)) == "OpenCode");
    assert(AcpProviderFromId("opencode") == AcpProvider::OpenCode);

    auto findEnv = [](const AcpLaunchSpec &s,
                      const std::string &key) -> std::optional<std::string> {
      for (const auto &[k, v] : s.env) {
        if (k == key)
          return v;
      }
      return std::nullopt;
    };

    AcpProviderConfig custom;
    custom.customCommand = "/opt/custom-agent --acp \"with space\"";
    custom.extraEnv = {{"MY_KEY", "123"}};
    const auto resolved =
        ResolveAcpProviderLaunch(AcpProvider::Codex, custom);
    assert(resolved.argv.size() == 3);
    assert(resolved.argv[0] == "/opt/custom-agent");
    assert(resolved.argv[2] == "with space");
    assert(findEnv(resolved, "MY_KEY") == std::optional<std::string>("123"));

    // 1b. Deterministic runner fallback & PATH augmentation checks
    auto makeFakeExec = [](const fs::path &p) {
      fs::create_directories(p.parent_path());
      std::ofstream out(p, std::ios::binary | std::ios::trunc);
      out << "#!/bin/sh\nexit 0\n";
      out.close();
#ifndef _WIN32
      ::chmod(p.c_str(), 0755);
#endif
    };
#ifdef _WIN32
    const std::string kExe = ".cmd";
#else
    const std::string kExe = "";
#endif

    const fs::path binRoot =
        fs::temp_directory_path() /
        ("ilmeee_acp_bins_" +
         std::to_string(
             std::chrono::steady_clock::now().time_since_epoch().count()));

    // (a) Native binary wins over npx/bunx
    {
      const fs::path dir = binRoot / "native";
      makeFakeExec(dir / ("claude-agent-acp" + kExe));
      makeFakeExec(dir / ("npx" + kExe));
      makeFakeExec(dir / ("node" + kExe));
      makeFakeExec(dir / ("bunx" + kExe));
      const auto spec = ResolveAcpProviderLaunchInDirs(AcpProvider::ClaudeCode,
                                                       {}, {dir.string()});
      assert(spec.argv.size() == 1);
      assert(spec.argv[0] == (dir / ("claude-agent-acp" + kExe)).string());
      const auto childPath = findEnv(spec, "PATH");
      assert(childPath.has_value() &&
             childPath->find(dir.string()) != std::string::npos);
    }

    // (b) Node.js (npx + node) preferred over Bun when both exist
    {
      const fs::path dir = binRoot / "node_and_bun";
      makeFakeExec(dir / ("npx" + kExe));
      makeFakeExec(dir / ("node" + kExe));
      makeFakeExec(dir / ("bunx" + kExe));
      makeFakeExec(dir / ("bun" + kExe));
      const auto spec = ResolveAcpProviderLaunchInDirs(AcpProvider::ClaudeCode,
                                                       {}, {dir.string()});
      assert(spec.argv.size() == 3);
      assert(spec.argv[0] == (dir / ("npx" + kExe)).string());
      assert(spec.argv[1] == "-y");
      assert(spec.argv[2] == "@agentclientprotocol/claude-agent-acp");
      const auto childPath = findEnv(spec, "PATH");
      assert(childPath.has_value() &&
             childPath->find(dir.string()) != std::string::npos);
    }

    // (c) Fallback to `bunx --bun` when Node.js is absent (or npx has no node)
    {
      const fs::path dir = binRoot / "orphan_npx_with_bunx";
      makeFakeExec(dir / ("npx" + kExe)); // intentionally no `node`
      makeFakeExec(dir / ("bunx" + kExe));
      const auto spec = ResolveAcpProviderLaunchInDirs(AcpProvider::OpenCode,
                                                       {}, {dir.string()});
      assert(spec.argv.size() == 4);
      assert(spec.argv[0] == (dir / ("bunx" + kExe)).string());
      assert(spec.argv[1] == "--bun");
      assert(spec.argv[2] == "opencode-ai");
      assert(spec.argv[3] == "acp");
    }

    // (d) Fallback to `bun x --bun` when only `bun` binary exists
    {
      const fs::path dir = binRoot / "bun_only";
      makeFakeExec(dir / ("bun" + kExe));
      const auto spec =
          ResolveAcpProviderLaunchInDirs(AcpProvider::Codex, {}, {dir.string()});
      assert(spec.argv.size() == 4);
      assert(spec.argv[0] == (dir / ("bun" + kExe)).string());
      assert(spec.argv[1] == "x");
      assert(spec.argv[2] == "--bun");
      assert(spec.argv[3] == "@agentclientprotocol/codex-acp");
    }

    // (e) Unresolved fallback when no runtime exists
    {
      const fs::path dir = binRoot / "empty";
      fs::create_directories(dir);
      const auto spec = ResolveAcpProviderLaunchInDirs(AcpProvider::ClaudeCode,
                                                       {}, {dir.string()});
      assert(spec.argv.size() == 3);
      assert(spec.argv[0] == "npx");
      assert(spec.argv[1] == "-y");
      assert(spec.argv[2] == "@agentclientprotocol/claude-agent-acp");
      assert(spec.description.find("neither npx/node nor bunx/bun found") !=
             std::string::npos);
    }

    // (f) Custom bare command resolves against searchDirs & respects explicit PATH
    {
      const fs::path dir = binRoot / "custom_bare";
      makeFakeExec(dir / ("my-agent" + kExe));
      AcpProviderConfig cfg;
      cfg.customCommand = "my-agent --stdio";
      cfg.extraEnv = {{"PATH", "/explicit/path"}};
      const auto spec = ResolveAcpProviderLaunchInDirs(AcpProvider::ClaudeCode,
                                                       cfg, {dir.string()});
      assert(spec.argv.size() == 2);
      assert(spec.argv[0] == (dir / ("my-agent" + kExe)).string());
      assert(spec.argv[1] == "--stdio");
      assert(findEnv(spec, "PATH") == std::optional<std::string>("/explicit/path"));
    }

#ifndef _WIN32
    // (g) Host fallback discovery (NVM semver + alias/default & BUN_INSTALL)
    // when inherited PATH is minimal (simulating macOS .app launchd PATH).
    {
      struct ScopedEnv {
        std::string key;
        std::optional<std::string> prev;
        ScopedEnv(std::string k, const std::string &val) : key(std::move(k)) {
          if (const char *old = std::getenv(key.c_str()))
            prev = std::string(old);
          ::setenv(key.c_str(), val.c_str(), 1);
        }
        ~ScopedEnv() {
          if (prev)
            ::setenv(key.c_str(), prev->c_str(), 1);
          else
            ::unsetenv(key.c_str());
        }
      };

      const fs::path fakeHome = binRoot / "fake_home";
      const fs::path nvmRoot = fakeHome / ".nvm";
      const fs::path v18Bin = nvmRoot / "versions" / "node" / "v18.20.0" / "bin";
      const fs::path v22Bin = nvmRoot / "versions" / "node" / "v22.14.0" / "bin";
      const fs::path bunRoot = fakeHome / ".bun";
      makeFakeExec(v18Bin / "npx");
      makeFakeExec(v18Bin / "node");
      makeFakeExec(v22Bin / "npx");
      makeFakeExec(v22Bin / "node");
      makeFakeExec(bunRoot / "bin" / "bunx");

      ScopedEnv envPath("PATH", "/nonexistent_minimal_bin");
      ScopedEnv envHome("HOME", fakeHome.string());
      ScopedEnv envNvm("NVM_DIR", nvmRoot.string());
      ScopedEnv envBun("BUN_INSTALL", bunRoot.string());

      // Without alias/default, highest semver (v22.14.0) wins over v18.20.0.
      const auto specLatest = ResolveAcpProviderLaunch(AcpProvider::ClaudeCode);
      assert(specLatest.argv.size() == 3);
      assert(specLatest.argv[0] == (v22Bin / "npx").string());
      const auto latestPath = findEnv(specLatest, "PATH");
      assert(latestPath.has_value() &&
             latestPath->find(v22Bin.string()) != std::string::npos);

      // With alias/default = "18", nvm default alias (v18.20.0) wins.
      fs::create_directories(nvmRoot / "alias");
      {
        std::ofstream aliasOut(nvmRoot / "alias" / "default");
        aliasOut << "18\n";
      }
      const auto specAlias = ResolveAcpProviderLaunch(AcpProvider::ClaudeCode);
      assert(specAlias.argv.size() == 3);
      assert(specAlias.argv[0] == (v18Bin / "npx").string());
    }
#endif

    std::error_code cleanupEc;
    fs::remove_all(binRoot, cleanupEc);
  }

  // Create isolated temp project directory
  const fs::path tempRoot =
      fs::temp_directory_path() /
      ("ilmeee_acp_test_" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(tempRoot / "scripts");

  // 2. Sandbox path resolution
  {
    std::string absPath, relPath, err;
    assert(AcpClient::ResolveSandboxedPath(tempRoot.string(),
                                           "scripts/Hero.cpp", absPath, relPath,
                                           err));
    assert(relPath == "scripts/Hero.cpp");

    assert(AcpClient::ResolveSandboxedPath(
        tempRoot.string(), (tempRoot / "scenes" / "Level1.ilmeeescene").string(),
        absPath, relPath, err));
    assert(relPath == "scenes/Level1.ilmeeescene");

    assert(!AcpClient::ResolveSandboxedPath(tempRoot.string(), "../outside.txt",
                                            absPath, relPath, err));
    assert(!AcpClient::ResolveSandboxedPath(tempRoot.string(),
                                            "scripts/../../outside.txt",
                                            absPath, relPath, err));
#ifndef _WIN32
    assert(!AcpClient::ResolveSandboxedPath(tempRoot.string(), "/etc/passwd",
                                            absPath, relPath, err));
#endif
  }

  // 3. Full in-process ACP roundtrip over acp::pipePair()
  {
    auto [clientTransport, agentTransport] = acp::pipePair();
    MockEngineAgent agent;
    acp::AgentConnection agentConn(agent, std::move(agentTransport));
    agent.conn = &agentConn;
    std::thread agentThread([&] { agentConn.run(); });

    std::vector<std::string> writtenFiles;
    AcpConnectOptions opts;
    opts.provider = AcpProvider::Antigravity;
    opts.projectRoot = tempRoot.string();
    opts.mcpEndpoint.name = "ilmeee-engine";
    opts.mcpEndpoint.url = "http://127.0.0.1:43210/mcp";
    opts.mcpEndpoint.token = "secret-tok";
    opts.attachMcp = true;
    opts.enableFsTools = true;
    opts.onProjectFileWritten = [&](const std::string &rel) {
      writtenFiles.push_back(rel);
    };

    AcpClient client;
    std::string err;
    assert(client.ConnectTransport(std::move(clientTransport), opts, err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));

    auto snap = client.Snapshot();
    assert(snap.agentName == "mock-ilmeee-agent");
    assert(snap.sessionId == "mock-1");
    assert(snap.mcpAttached);
    assert(snap.agentAdvertisedMcpHttp);
    assert(snap.canListSessions);
    assert(snap.canLoadSession);
    assert(snap.canDeleteSession);

    // Check initialize capabilities & MCP server attachment received by agent
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastInit.clientInfo.name == "ilmeee-editor");
      assert(agent.lastInit.clientCapabilities.readTextFile);
      assert(agent.lastInit.clientCapabilities.writeTextFile);
      assert(agent.lastNewSession.mcpServers.is_array());
      assert(agent.lastNewSession.mcpServers.size() == 1);
      const auto &srv = agent.lastNewSession.mcpServers[0];
      assert(srv["type"] == "http");
      assert(srv["name"] == "ilmeee-engine");
      assert(srv["url"] == "http://127.0.0.1:43210/mcp");
      bool hasAuth = false;
      for (const auto &h : srv["headers"]) {
        if (h["name"] == "Authorization" &&
            h["value"] == "Bearer secret-tok") {
          hasAuth = true;
        }
      }
      assert(hasAuth);
    }

    // Streaming message, thought, tool call, plan, session info update
    assert(client.SendPrompt("hello", "[Scene Context] meshCount=3", err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    snap = client.Snapshot();
    assert(snap.sessionTitle == "Scene Audit");
    assert(snap.plan.size() == 1 && snap.plan[0].content == "Inspect scene");
    bool sawAssistant = false;
    for (const auto &m : snap.messages) {
      if (m.role == AcpMessageEntry::Role::Assistant &&
          m.text == "Hello from mock agent!") {
        sawAssistant = true;
        assert(m.thought == "thinking...");
        assert(m.toolCalls.size() == 1);
        assert(m.toolCalls[0].id == "tc-1");
        assert(m.toolCalls[0].status == "completed");
      }
    }
    assert(sawAssistant);

    // Sandboxed FS write + read slice + escape rejection
    assert(client.SendPrompt("fs_roundtrip", "", err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    client.Poll();
    assert(writtenFiles.size() == 1 && writtenFiles[0] == "scripts/Player.cpp");
    assert(fs::exists(tempRoot / "scripts" / "Player.cpp"));
    {
      std::lock_guard lock(agent.mu);
      assert(agent.readBackSlice == "line2-target");
      assert(agent.escapeWriteRejected);
    }

    // Manual permission approval
    assert(client.SendPrompt("ask_perm", "", err));
    assert(WaitUntil([&] {
      return !client.Snapshot().pendingPermissions.empty();
    }));
    auto permSnap = client.Snapshot();
    assert(permSnap.pendingPermissions.size() == 1);
    assert(permSnap.pendingPermissions[0].toolCall.title == "Modify scene");
    client.RespondPermission(permSnap.pendingPermissions[0].rpcId, "allow");
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastPermissionOutcome == "selected");
      assert(agent.lastPermissionOption == "allow");
    }

    // Check session modes, config options, slash commands, and usage updates
    assert(snap.currentModeId == "code");
    assert(snap.availableModes.size() == 2);
    assert(snap.configOptions.size() == 1);
    assert(snap.configOptions[0].currentValue == "opus");
    assert(snap.availableCommands.size() == 1 &&
           snap.availableCommands[0].name == "review");
    assert(snap.contextUsed == 1200 && snap.contextSize == 200000);

    assert(client.SetSessionMode("plan", err));
    assert(WaitUntil([&] { return client.Snapshot().currentModeId == "plan"; }));

    assert(client.SetConfigOption("model", "sonnet", err));
    assert(WaitUntil([&] {
      const auto s = client.Snapshot();
      return !s.configOptions.empty() &&
             s.configOptions[0].currentValue == "sonnet";
    }));

    // Auto-approve safe read tool
    client.SetAutoApproveSafeTools(true);
    assert(client.SendPrompt("ask_read_perm", "", err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastPermissionOutcome == "selected");
      assert(agent.lastPermissionOption == "allow_read");
    }

    // Auto-approve Ilmeee Engine read-only MCP tool even when kind="other"
    assert(client.SendPrompt("ask_mcp_read_perm", "", err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastPermissionOutcome == "selected");
      assert(agent.lastPermissionOption == "allow_mcp_read");
    }

    // Enabling YOLO (autoApproveAllTools) mid-turn approves queued edit
    // permissions immediately and auto-approves subsequent non-read tools.
    assert(client.SendPrompt("ask_perm", "", err));
    assert(WaitUntil([&] {
      return !client.Snapshot().pendingPermissions.empty();
    }));
    client.SetAutoApproveAllTools(true);
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    assert(client.Snapshot().pendingPermissions.empty());
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastPermissionOutcome == "selected");
      assert(agent.lastPermissionOption == "allow");
      agent.lastPermissionOutcome.clear();
      agent.lastPermissionOption.clear();
    }
    assert(client.SendPrompt("ask_perm", "", err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastPermissionOutcome == "selected");
      assert(agent.lastPermissionOption == "allow");
    }
    client.SetAutoApproveAllTools(false);

    // Cancel running turn
    assert(client.SendPrompt("slow_cancel", "", err));
    assert(WaitUntil([&] { return agent.inSlowCancel.load(); }));
    client.CancelTurn();
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    assert(agent.cancelled.load());

    // New session on existing connection
    assert(client.NewSession(err));
    assert(WaitUntil([&] { return client.Snapshot().sessionId == "mock-2"; }));

    // List remote sessions (should contain mock-1 and mock-2)
    assert(client.ListSessions(err));
    assert(WaitUntil([&] {
      const auto s = client.Snapshot();
      bool has1 = false, has2 = false;
      for (const auto &rs : s.remoteSessions) {
        if (rs.sessionId == "mock-1")
          has1 = true;
        if (rs.sessionId == "mock-2")
          has2 = true;
      }
      return has1 && has2;
    }));

    // Load previous session (mock-1) and verify history replay + MCP attachment
    assert(client.LoadOrResumeSession("mock-1", {}, err));
    assert(WaitUntil([&] {
      const auto s = client.Snapshot();
      return s.state == AcpState::Ready && s.sessionId == "mock-1";
    }));
    {
      const auto loaded = client.Snapshot();
      assert(loaded.mcpAttached);
      bool sawReplayedUser = false;
      bool sawReplayedAssistant = false;
      for (const auto &m : loaded.messages) {
        if (m.role == AcpMessageEntry::Role::User && m.text == "replayed user")
          sawReplayedUser = true;
        if (m.role == AcpMessageEntry::Role::Assistant &&
            m.text == "replayed assistant")
          sawReplayedAssistant = true;
      }
      assert(sawReplayedUser);
      assert(sawReplayedAssistant);
    }
    {
      std::lock_guard lock(agent.mu);
      assert(agent.lastLoadSession.sessionId == "mock-1");
      assert(agent.lastLoadSession.mcpServers.is_array() &&
             agent.lastLoadSession.mcpServers.size() == 1);
    }

    // Delete inactive remote session (mock-2)
    assert(client.DeleteRemoteSession("mock-2", err));
    assert(WaitUntil([&] {
      const auto s = client.Snapshot();
      for (const auto &rs : s.remoteSessions) {
        if (rs.sessionId == "mock-2")
          return false;
      }
      return !s.remoteSessions.empty();
    }));

    client.Disconnect();
    agentConn.close();
    agentThread.join();
  }

  // 4. Fallback when agent rejects HTTP MCP servers in session/new
  {
    auto [clientTransport, agentTransport] = acp::pipePair();
    MockEngineAgent agent;
    agent.rejectMcpServers = true;
    acp::AgentConnection agentConn(agent, std::move(agentTransport));
    agent.conn = &agentConn;
    std::thread agentThread([&] { agentConn.run(); });

    AcpConnectOptions opts;
    opts.provider = AcpProvider::Codex;
    opts.projectRoot = tempRoot.string();
    opts.mcpEndpoint.url = "http://127.0.0.1:43211/mcp";
    opts.mcpEndpoint.token = "tok";
    opts.attachMcp = true;

    AcpClient client;
    std::string err;
    assert(client.ConnectTransport(std::move(clientTransport), opts, err));
    assert(WaitUntil([&] { return client.State() == AcpState::Ready; }));
    const auto snap = client.Snapshot();
    assert(!snap.mcpAttached);
    assert(snap.sessionId == "mock-1");

    client.Disconnect();
    agentConn.close();
    agentThread.join();
  }

  std::error_code ec;
  fs::remove_all(tempRoot, ec);
  std::cout << "ACP client protocol & sandbox checks passed\n";
  return 0;
}
