# acpp

A C++20 SDK for the [Agent Client Protocol](https://agentclientprotocol.com), the
JSON-RPC protocol editors like Zed use to talk to coding agents (Claude Code,
Gemini CLI, Codex, …). It follows the shape of the official
[Rust SDK](https://github.com/agentclientprotocol/rust-sdk): typed v1 schema,
a `Client` role and an `Agent` role, transports underneath.

Extracted from [DearSQL](http://github.com/dunkbing/dearsql).

## Client: talk to an agent

Implement `acp::Client` (what the agent calls on you) and drive an
`acp::ClientConnection` (what you call on the agent).

```cpp
#include <acp/connection.hpp>

struct MyClient : acp::Client {
    acp::ClientConnection* conn = nullptr;

    void sessionUpdate(const acp::SessionNotification& n) override {
        if (n.update.kind == acp::SessionUpdate::Kind::AgentMessageChunk)
            std::cout << n.update.text;
    }
    void requestPermission(const acp::PermissionRequest& req) override {
        conn->respondPermission(req.rpcId, req.options.front().optionId);
    }
};

MyClient client;
auto [conn, err] = acp::ClientConnection::spawn(client, {"claude-agent-acp"}, {.cwd = "/work"});
client.conn = conn.get();

conn->initialize().get();
auto session = acp::NewSessionResponse::fromJson(conn->newSession("/work").get().result);
conn->prompt(session.sessionId, acp::json::array({acp::textBlock("list the tables")})).get();
```

Every request returns a `std::future<acp::Response>` and optionally takes a
callback that fires on the reader thread when the reply lands. Typed results
are one `fromJson` away (`acp::PromptResponse::fromJson(r.result)`).

## Agent: be one

Implement `acp::Agent` (what the client calls on you) and serve it with an
`acp::AgentConnection`, which is also how you call back into the client.

```cpp
#include <acp/agent.hpp>

struct Echo : acp::Agent {
    acp::AgentConnection* conn = nullptr;

    acp::InitializeResponse initialize(const acp::InitializeRequest& req) override {
        acp::InitializeResponse res;
        res.protocolVersion = req.protocolVersion;
        return res;
    }
    acp::NewSessionResponse newSession(const acp::NewSessionRequest&) override {
        return {.sessionId = "s1"};
    }
    acp::PromptResponse prompt(const acp::PromptRequest& req) override {
        for (const auto& block : req.prompt)
            conn->sessionUpdate(req.sessionId,
                                acp::SessionUpdate::agentMessageChunk(acp::contentBlockText(block)));
        return {.stopReason = "end_turn"};
    }
};

int main() {
    Echo agent;
    acp::AgentConnection conn(agent, acp::stdioTransport());
    agent.conn = &conn;
    conn.run(); // until the client hangs up
}
```

Each incoming request runs on its own thread, so a long `prompt()` never
blocks the `session/cancel` notification meant to interrupt it. Throw
`acp::RpcError` from a handler to answer with a JSON-RPC error; optional
methods you do not override answer "method not supported".

## What is in the box

| Header | Contents |
|--------|----------|
| `acp/types.hpp` | the v1 schema: a `Request`/`Response` struct per method in both directions, `SessionUpdate` (with builders), `ToolCall`, `PlanEntry`, `ConfigOption`, capabilities, MCP server descriptors, content-block helpers, `ErrorCode`. All `toJson()`/`fromJson()`, null-safe, `_meta` passthrough |
| `acp/client.hpp` | `Client`: `sessionUpdate`, `requestPermission`, optional `fs/*`, `terminal/*`, `elicitation/*`, ext methods, process lifecycle hooks |
| `acp/connection.hpp` | `ClientConnection` (alias `Connection`): `spawn`, `initialize`, `authenticate`, `newSession`, `loadSession`, `prompt`, `cancel`, `setSessionMode`, `setSessionConfigOption`, `listSessions`, `deleteSession`, `resumeSession`, `closeSession`, `logout`, raw `request`/`notify` |
| `acp/agent.hpp` | `Agent`: one virtual per agent method; `AgentConnection`: `run`, `sessionUpdate`, `requestPermission`, `fs/*`, `terminal/*`, `elicitation/*`, raw `request`/`notify` |
| `acp/jsonrpc.hpp` | `Endpoint`: JSON-RPC 2.0 over a `Transport`, shared by both roles. Notifications inline and in order, requests on their own threads |
| `acp/transport.hpp` | `Transport` interface; `ProcessTransport::spawn` (child process: env, cwd, process group / Job Object, stderr), `stdioTransport()` (this process), `pipePair()` (in-process) |
| `acp/log.hpp` | `setLogger` — silent by default |

## Building

```cmake
add_subdirectory(external/acpp)
target_link_libraries(myapp PRIVATE acp::acp)
```

Dependencies: [nlohmann_json](https://github.com/nlohmann/json) and threads. Nothing else.

- `-DACP_BUILD_EXAMPLES=ON` builds `acp-chat` (a terminal client) and `acp-echo-agent`:

  ```
  acp-chat npx --yes @agentclientprotocol/claude-agent-acp
  acp-chat ./acp-echo-agent
  ```

- `-DACP_BUILD_TESTS=ON` builds the tests for `ctest`: schema round trips, and a
  client and agent talking in one process over `pipePair()` and across a real
  child process.

## What the host supplies

Like the Rust crate, this library stops at the protocol and the agent process. It has no opinion on which agents exist or how they get onto the machine, so a host brings its own:

- **Agent catalog** — names, packages, install commands, auth hints.
- **Launch resolution** — finding a binary on PATH, package runners (`npx`, `bunx`, `uvx`, …), and the argv to hand to `ClientConnection::spawn`.
- **Distribution** — the [ACP agent registry](https://cdn.agentclientprotocol.com/registry/v1/latest/registry.json), binary downloads and checksums, managed runtimes such as a bundled Node or Bun.
- **Environment** — the login shell PATH, proxy variables, API keys.

DearSQL keeps all of that in its own `src/ai/acp_agents.cpp` and `src/ai/acp_registry.cpp`.

## Compared with the Rust SDK

Same boundary, same roles, same schema. Not here: the draft protocol v2, the
HTTP/WebSocket transport crate, the MCP server module, the conductor and proxy
chains, derive macros, WebAssembly. A proxy in C++ is an `Agent` that owns a
`ClientConnection`.

## Notes

- macOS, Linux and Windows. On Windows, `ProcessTransport` uses `CreateProcessW` with UTF-8 argv/environment conversion and a Job Object, so `stop()` also reaches wrapper and child processes such as `npx` → `node`.
- `SpawnOptions::env` / `dropEnv` let you fix up the environment — GUI apps
  typically pass the login shell's `PATH` (a GUI app inherits a minimal one) and
  drop `CLAUDECODE`, which makes Claude Code refuse to start when it believes it
  is nested.
- No fs or terminal support is advertised unless you override those `Client`
  methods and set the matching `ClientCapabilities` in `initialize`.
- Enums travel as `std::string` (`kind`, `status`, `stopReason`) — the wire
  values, unchanged. Content blocks are `json`; `textBlock()` and friends build
  them, `contentBlockText()` reads them.

## License

MIT
