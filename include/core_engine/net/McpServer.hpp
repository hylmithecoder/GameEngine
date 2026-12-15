#pragma once

#include "Message.hpp"
#include <atomic>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>

namespace ix {
class HttpServer;
}

namespace ilmeee::net {

// Local MCP endpoint. HTTP workers enqueue scene operations; Poll() runs them
// on the editor thread, where SceneRenderer and the undo history are owned.
class McpServer {
public:
  using ToolHandler = std::function<json(const std::string &, const json &)>;
  using AsyncReply = std::function<void(json)>;
  using AsyncToolHandler =
      std::function<void(const std::string &, const json &, AsyncReply)>;
  using ResourceListHandler = std::function<json()>;
  using ResourceReadHandler = std::function<json(const std::string &)>;
  explicit McpServer(ToolHandler handler);
  explicit McpServer(AsyncToolHandler handler);
  ~McpServer();
  McpServer(const McpServer &) = delete;
  McpServer &operator=(const McpServer &) = delete;

  // Optional MCP Resources capability (`resources/list` & `resources/read`),
  // invoked on the editor thread via Poll() just like tool handlers.
  void SetResourceHandlers(ResourceListHandler listHandler,
                           ResourceReadHandler readHandler);

  // publicHost (e.g. "mcp.example.com") is the hostname a reverse proxy or
  // tunnel forwards with; empty keeps the server reachable from loopback only.
  bool Start(int port, std::string token, std::string &error,
             std::string publicHost = {});
  // Pick a free local loopback port and start listening (used by the Editor's
  // ACP client when --mcp was not passed on the command line).
  bool StartEphemeral(std::string token, std::string &error);
  void Stop();
  void Poll();

  bool IsRunning() const { return !stopping_.load() && port_ > 0; }
  int Port() const { return port_; }
  const std::string &Token() const { return token_; }
  std::string Url() const {
    return port_ > 0 ? ("http://127.0.0.1:" + std::to_string(port_) + "/mcp")
                     : std::string{};
  }

private:
  struct Pending {
    enum class Kind { ToolCall, ResourceList, ResourceRead };
    Kind kind = Kind::ToolCall;
    std::string name; // tool name or resource URI
    json arguments;
    std::atomic<bool> cancelled{false};
    std::atomic<bool> replied{false};
    std::promise<json> reply;
    void Resolve(json value) {
      if (!replied.exchange(true))
        reply.set_value(std::move(value));
    }
  };
  AsyncToolHandler handler_;
  ResourceListHandler resourceListHandler_;
  ResourceReadHandler resourceReadHandler_;
  std::unique_ptr<ix::HttpServer> server_;
  int port_ = 0;
  std::string token_;
  std::string publicHost_;
  std::atomic<bool> stopping_{true};
  std::mutex mutex_;
  std::deque<std::shared_ptr<Pending>> queue_;
  std::deque<std::weak_ptr<Pending>> inflight_;
};

} // namespace ilmeee::net
