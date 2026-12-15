#include "acp/agent.hpp"

namespace acp {

    AgentConnection::AgentConnection(Agent& agent, std::unique_ptr<Transport> transport)
        : agent_(agent), endpoint_(std::move(transport), *this) {
        endpoint_.start();
    }

    AgentConnection::~AgentConnection() {
        close();
    }

    void AgentConnection::run() {
        std::unique_lock lock(doneMutex_);
        doneCv_.wait(lock, [this] { return done_; });
    }

    void AgentConnection::close() {
        endpoint_.close();
        std::lock_guard lock(doneMutex_);
        done_ = true;
        doneCv_.notify_all();
    }

    bool AgentConnection::isOpen() const {
        return endpoint_.isOpen();
    }

    // ---------------------------------------------------------------- agent → client

    void AgentConnection::sessionUpdate(const std::string& sessionId, const SessionUpdate& update) {
        SessionNotification n;
        n.sessionId = sessionId;
        n.update = update;
        sessionUpdate(n);
    }

    void AgentConnection::sessionUpdate(const SessionNotification& notification) {
        notify("session/update", notification.toJson());
    }

    std::future<Response> AgentConnection::requestPermission(const RequestPermissionRequest& req,
                                                             ResponseCallback callback) {
        return request("session/request_permission", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::readTextFile(const ReadTextFileRequest& req,
                                                        ResponseCallback callback) {
        return request("fs/read_text_file", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::writeTextFile(const WriteTextFileRequest& req,
                                                         ResponseCallback callback) {
        return request("fs/write_text_file", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::createTerminal(const CreateTerminalRequest& req,
                                                          ResponseCallback callback) {
        return request("terminal/create", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::terminalOutput(const TerminalOutputRequest& req,
                                                          ResponseCallback callback) {
        return request("terminal/output", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::releaseTerminal(const ReleaseTerminalRequest& req,
                                                           ResponseCallback callback) {
        return request("terminal/release", req.toJson(), std::move(callback));
    }
    std::future<Response>
    AgentConnection::waitForTerminalExit(const WaitForTerminalExitRequest& req,
                                         ResponseCallback callback) {
        return request("terminal/wait_for_exit", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::killTerminal(const KillTerminalRequest& req,
                                                        ResponseCallback callback) {
        return request("terminal/kill", req.toJson(), std::move(callback));
    }
    std::future<Response> AgentConnection::createElicitation(const CreateElicitationRequest& req,
                                                             ResponseCallback callback) {
        return request("elicitation/create", req.toJson(), std::move(callback));
    }
    void AgentConnection::completeElicitation(const CompleteElicitationNotification& n) {
        notify("elicitation/complete", n.toJson());
    }

    std::future<Response> AgentConnection::request(const std::string& method, json params,
                                                   ResponseCallback callback) {
        return endpoint_.request(method, std::move(params), std::move(callback));
    }
    void AgentConnection::notify(const std::string& method, json params) {
        endpoint_.notify(method, std::move(params));
    }

    // ---------------------------------------------------------------- client → agent

    void AgentConnection::onRequest(const json& id, const std::string& method, const json& params) {
        json result;
        if (method == "initialize") {
            result = agent_.initialize(InitializeRequest::fromJson(params)).toJson();
        } else if (method == "authenticate") {
            result = agent_.authenticate(AuthenticateRequest::fromJson(params)).toJson();
        } else if (method == "session/new") {
            result = agent_.newSession(NewSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/load") {
            result = agent_.loadSession(LoadSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/set_mode") {
            result = agent_.setSessionMode(SetSessionModeRequest::fromJson(params)).toJson();
        } else if (method == "session/set_config_option") {
            result = agent_.setSessionConfigOption(SetSessionConfigOptionRequest::fromJson(params))
                         .toJson();
        } else if (method == "session/prompt") {
            result = agent_.prompt(PromptRequest::fromJson(params)).toJson();
        } else if (method == "session/list") {
            result = agent_.listSessions(ListSessionsRequest::fromJson(params)).toJson();
        } else if (method == "session/delete") {
            result = agent_.deleteSession(DeleteSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/resume") {
            result = agent_.resumeSession(ResumeSessionRequest::fromJson(params)).toJson();
        } else if (method == "session/close") {
            result = agent_.closeSession(CloseSessionRequest::fromJson(params)).toJson();
        } else if (method == "logout") {
            result = agent_.logout(LogoutRequest::fromJson(params)).toJson();
        } else {
            result = agent_.extRequest(method, params);
        }
        endpoint_.respond(id, std::move(result));
    }

    void AgentConnection::onNotification(const std::string& method, const json& params) {
        if (method == "session/cancel") {
            agent_.cancel(CancelNotification::fromJson(params));
        } else {
            agent_.extNotification(method, params);
        }
    }

    void AgentConnection::onClosed() {
        agent_.clientDisconnected();
        std::lock_guard lock(doneMutex_);
        done_ = true;
        doneCv_.notify_all();
    }

} // namespace acp
