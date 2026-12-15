#pragma once

#include "acp/client.hpp"
#include "acp/jsonrpc.hpp"
#include "acp/transport.hpp"
#include "acp/types.hpp"
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace acp {

    // Client-side connection to one agent: what you call on the agent. Works
    // over any Transport; spawn() is the common case of a child process.
    // Requests return futures and can also take a callback, which runs on the
    // reader thread as soon as the response arrives.
    class ClientConnection : private Endpoint::Handler {
    public:
        ClientConnection(Client& client, std::unique_ptr<Transport> transport);
        ~ClientConnection() override;
        ClientConnection(const ClientConnection&) = delete;
        ClientConnection& operator=(const ClientConnection&) = delete;

        // spawn `argv` and start talking to it. nullptr + error when it cannot be launched
        static std::pair<std::unique_ptr<ClientConnection>, std::string>
        spawn(Client& client, const std::vector<std::string>& argv,
              const SpawnOptions& options = {});

        // terminate the agent (when spawned) and close; pending requests fail with an error
        void stop();
        [[nodiscard]] bool isRunning() const;

        // ---- agent methods (client → agent)
        std::future<Response> initialize(const ClientCapabilities& capabilities = {},
                                         int protocolVersion = kProtocolVersion,
                                         ResponseCallback callback = nullptr);
        std::future<Response> initialize(const InitializeRequest& request,
                                         ResponseCallback callback = nullptr);
        std::future<Response> authenticate(const std::string& methodId,
                                           ResponseCallback callback = nullptr);
        std::future<Response> newSession(const std::string& cwd,
                                         const json& mcpServers = json::array(),
                                         ResponseCallback callback = nullptr);
        std::future<Response> newSession(const NewSessionRequest& request,
                                         ResponseCallback callback = nullptr);
        std::future<Response> loadSession(const std::string& sessionId, const std::string& cwd,
                                          const json& mcpServers = json::array(),
                                          ResponseCallback callback = nullptr);
        std::future<Response> loadSession(const LoadSessionRequest& request,
                                          ResponseCallback callback = nullptr);
        std::future<Response> prompt(const std::string& sessionId, const json& contentBlocks,
                                     ResponseCallback callback = nullptr);
        std::future<Response> prompt(const PromptRequest& request,
                                     ResponseCallback callback = nullptr);
        std::future<Response> setSessionMode(const std::string& sessionId,
                                             const std::string& modeId,
                                             ResponseCallback callback = nullptr);
        std::future<Response> setSessionConfigOption(const std::string& sessionId,
                                                     const std::string& configId, json value,
                                                     ResponseCallback callback = nullptr);
        std::future<Response> listSessions(const ListSessionsRequest& request = {},
                                           ResponseCallback callback = nullptr);
        std::future<Response> deleteSession(const std::string& sessionId,
                                            ResponseCallback callback = nullptr);
        std::future<Response> resumeSession(const ResumeSessionRequest& request,
                                            ResponseCallback callback = nullptr);
        std::future<Response> closeSession(const std::string& sessionId,
                                           ResponseCallback callback = nullptr);
        std::future<Response> logout(ResponseCallback callback = nullptr);
        void cancel(const std::string& sessionId);

        // answer a PermissionRequest; empty optionId = cancelled
        void respondPermission(const json& rpcId, const std::string& optionId);

        // ---- raw JSON-RPC, for extension methods
        std::future<Response> request(const std::string& method, json params,
                                      ResponseCallback callback = nullptr);
        void notify(const std::string& method, json params);
        void respond(const json& id, json result);
        void respondError(const json& id, int code, const std::string& message);

        [[nodiscard]] Endpoint& endpoint() {
            return endpoint_;
        }

    private:
        void onRequest(const json& id, const std::string& method, const json& params) override;
        void onNotification(const std::string& method, const json& params) override;
        void onClosed() override;

        Client& client_;
        ProcessTransport* process_ = nullptr; // set when spawned; owned by endpoint_
        Endpoint endpoint_;
    };

    // the name DearSQL and the README grew up with
    using Connection = ClientConnection;

} // namespace acp
