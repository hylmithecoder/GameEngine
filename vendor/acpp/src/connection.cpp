#include "acp/connection.hpp"
#include "acp/log.hpp"

namespace acp {

    ClientConnection::ClientConnection(Client& client, std::unique_ptr<Transport> transport)
        : client_(client), process_(dynamic_cast<ProcessTransport*>(transport.get())),
          endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    ClientConnection::~ClientConnection() {
        stop();
    }

    std::pair<std::unique_ptr<ClientConnection>, std::string>
    ClientConnection::spawn(Client& client, const std::vector<std::string>& argv,
                            const SpawnOptions& options) {
        SpawnOptions opts = options;
        if (!opts.onStderr) {
            opts.onStderr = [&client](const std::string& line) { client.agentStderr(line); };
        }
        auto [transport, err] = ProcessTransport::spawn(argv, opts);
        if (!transport) {
            return {nullptr, err};
        }
        return {std::make_unique<ClientConnection>(client, std::move(transport)), ""};
    }

    void ClientConnection::stop() {
        endpoint_.close(); // a ProcessTransport's close() terminates the agent
    }

    bool ClientConnection::isRunning() const {
        return endpoint_.isOpen() && (!process_ || !process_->processExited());
    }

    // ---------------------------------------------------------------- client → agent

    std::future<Response> ClientConnection::initialize(const ClientCapabilities& capabilities,
                                                       int protocolVersion,
                                                       ResponseCallback callback) {
        return request(
            "initialize",
            {{"protocolVersion", protocolVersion}, {"clientCapabilities", capabilities.toJson()}},
            std::move(callback));
    }

    std::future<Response> ClientConnection::initialize(const InitializeRequest& req,
                                                       ResponseCallback callback) {
        return request("initialize", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::authenticate(const std::string& methodId,
                                                         ResponseCallback callback) {
        return request("authenticate", {{"methodId", methodId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::newSession(const std::string& cwd,
                                                       const json& mcpServers,
                                                       ResponseCallback callback) {
        return request("session/new", {{"cwd", cwd}, {"mcpServers", mcpServers}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::newSession(const NewSessionRequest& req,
                                                       ResponseCallback callback) {
        return request("session/new", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::loadSession(const std::string& sessionId,
                                                        const std::string& cwd,
                                                        const json& mcpServers,
                                                        ResponseCallback callback) {
        return request("session/load",
                       {{"sessionId", sessionId}, {"cwd", cwd}, {"mcpServers", mcpServers}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::loadSession(const LoadSessionRequest& req,
                                                        ResponseCallback callback) {
        return request("session/load", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::prompt(const std::string& sessionId,
                                                   const json& contentBlocks,
                                                   ResponseCallback callback) {
        return request("session/prompt", {{"sessionId", sessionId}, {"prompt", contentBlocks}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::prompt(const PromptRequest& req,
                                                   ResponseCallback callback) {
        return request("session/prompt", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::setSessionMode(const std::string& sessionId,
                                                           const std::string& modeId,
                                                           ResponseCallback callback) {
        return request("session/set_mode", {{"sessionId", sessionId}, {"modeId", modeId}},
                       std::move(callback));
    }

    std::future<Response> ClientConnection::setSessionConfigOption(const std::string& sessionId,
                                                                   const std::string& configId,
                                                                   json value,
                                                                   ResponseCallback callback) {
        return request(
            "session/set_config_option",
            {{"sessionId", sessionId}, {"configId", configId}, {"value", std::move(value)}},
            std::move(callback));
    }

    std::future<Response> ClientConnection::listSessions(const ListSessionsRequest& req,
                                                         ResponseCallback callback) {
        return request("session/list", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::deleteSession(const std::string& sessionId,
                                                          ResponseCallback callback) {
        return request("session/delete", {{"sessionId", sessionId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::resumeSession(const ResumeSessionRequest& req,
                                                          ResponseCallback callback) {
        return request("session/resume", req.toJson(), std::move(callback));
    }

    std::future<Response> ClientConnection::closeSession(const std::string& sessionId,
                                                         ResponseCallback callback) {
        return request("session/close", {{"sessionId", sessionId}}, std::move(callback));
    }

    std::future<Response> ClientConnection::logout(ResponseCallback callback) {
        return request("logout", json::object(), std::move(callback));
    }

    void ClientConnection::cancel(const std::string& sessionId) {
        notify("session/cancel", {{"sessionId", sessionId}});
    }

    void ClientConnection::respondPermission(const json& rpcId, const std::string& optionId) {
        respond(rpcId, (optionId.empty() ? RequestPermissionResponse::cancelled()
                                         : RequestPermissionResponse::selected(optionId))
                           .toJson());
    }

    std::future<Response> ClientConnection::request(const std::string& method, json params,
                                                    ResponseCallback callback) {
        return endpoint_.request(method, std::move(params), std::move(callback));
    }
    void ClientConnection::notify(const std::string& method, json params) {
        endpoint_.notify(method, std::move(params));
    }
    void ClientConnection::respond(const json& id, json result) {
        endpoint_.respond(id, std::move(result));
    }
    void ClientConnection::respondError(const json& id, int code, const std::string& message) {
        endpoint_.respondError(id, code, message);
    }

    // ---------------------------------------------------------------- agent → client

    void ClientConnection::onRequest(const json& id, const std::string& method,
                                     const json& params) {
        if (method == "session/request_permission") {
            // answered by the host whenever the user decides; no response here
            PermissionRequest req;
            static_cast<RequestPermissionRequest&>(req) =
                RequestPermissionRequest::fromJson(params);
            req.rpcId = id;
            client_.requestPermission(req);
            return;
        }
        json result;
        if (method == "fs/read_text_file") {
            result = client_.readTextFile(ReadTextFileRequest::fromJson(params)).toJson();
        } else if (method == "fs/write_text_file") {
            result = client_.writeTextFile(WriteTextFileRequest::fromJson(params)).toJson();
        } else if (method == "terminal/create") {
            result = client_.createTerminal(CreateTerminalRequest::fromJson(params)).toJson();
        } else if (method == "terminal/output") {
            result = client_.terminalOutput(TerminalOutputRequest::fromJson(params)).toJson();
        } else if (method == "terminal/release") {
            result = client_.releaseTerminal(ReleaseTerminalRequest::fromJson(params)).toJson();
        } else if (method == "terminal/wait_for_exit") {
            result =
                client_.waitForTerminalExit(WaitForTerminalExitRequest::fromJson(params)).toJson();
        } else if (method == "terminal/kill") {
            result = client_.killTerminal(KillTerminalRequest::fromJson(params)).toJson();
        } else if (method == "elicitation/create") {
            result = client_.createElicitation(CreateElicitationRequest::fromJson(params)).toJson();
        } else {
            result = client_.extRequest(method, params);
        }
        respond(id, std::move(result));
    }

    void ClientConnection::onNotification(const std::string& method, const json& params) {
        if (method == "session/update") {
            client_.sessionUpdate(SessionNotification::fromJson(params));
        } else if (method == "elicitation/complete") {
            client_.completeElicitation(CompleteElicitationNotification::fromJson(params));
        } else {
            client_.extNotification(method, params);
        }
    }

    void ClientConnection::onClosed() {
        client_.agentExited();
    }

} // namespace acp
