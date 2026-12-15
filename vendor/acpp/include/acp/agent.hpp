#pragma once

#include "acp/jsonrpc.hpp"
#include "acp/transport.hpp"
#include "acp/types.hpp"
#include <future>
#include <memory>
#include <string>

namespace acp {

    // The agent side of the protocol: what the client calls on you. Implement
    // this and serve it with AgentConnection. Each request runs on its own
    // thread, so a long prompt() does not block the session/cancel notification
    // that interrupts it. Throw acp::RpcError to send a JSON-RPC error.
    //
    // Optional methods default to "method not supported"; advertise the ones
    // you implement in the capabilities you return from initialize().
    class Agent {
    public:
        virtual ~Agent() = default;

        virtual InitializeResponse initialize(const InitializeRequest& request) = 0;
        virtual AuthenticateResponse authenticate(const AuthenticateRequest&) {
            throw notSupported("authenticate");
        }
        virtual NewSessionResponse newSession(const NewSessionRequest& request) = 0;
        virtual LoadSessionResponse loadSession(const LoadSessionRequest&) {
            throw notSupported("session/load");
        }
        virtual SetSessionModeResponse setSessionMode(const SetSessionModeRequest&) {
            throw notSupported("session/set_mode");
        }
        virtual SetSessionConfigOptionResponse
        setSessionConfigOption(const SetSessionConfigOptionRequest&) {
            throw notSupported("session/set_config_option");
        }
        // stream output through AgentConnection::sessionUpdate while this runs
        virtual PromptResponse prompt(const PromptRequest& request) = 0;
        virtual void cancel(const CancelNotification&) {}
        virtual ListSessionsResponse listSessions(const ListSessionsRequest&) {
            throw notSupported("session/list");
        }
        virtual DeleteSessionResponse deleteSession(const DeleteSessionRequest&) {
            throw notSupported("session/delete");
        }
        virtual ResumeSessionResponse resumeSession(const ResumeSessionRequest&) {
            throw notSupported("session/resume");
        }
        virtual CloseSessionResponse closeSession(const CloseSessionRequest&) {
            throw notSupported("session/close");
        }
        virtual LogoutResponse logout(const LogoutRequest&) {
            throw notSupported("logout");
        }

        // extension methods (`_` prefixed by convention)
        virtual json extRequest(const std::string& method, const json& /*params*/) {
            throw notSupported(method);
        }
        virtual void extNotification(const std::string& /*method*/, const json& /*params*/) {}

        // the client went away
        virtual void clientDisconnected() {}

    protected:
        static RpcError notSupported(const std::string& method) {
            return RpcError{ErrorCode::MethodNotFound, "Method not supported: " + method, json()};
        }
    };

    // Serves an Agent over a transport and is what the agent uses to call back
    // into the client. An agent binary typically does
    //   acp::AgentConnection conn(agent, acp::stdioTransport());
    //   conn.run();
    class AgentConnection : private Endpoint::Handler {
    public:
        AgentConnection(Agent& agent, std::unique_ptr<Transport> transport);
        ~AgentConnection() override;
        AgentConnection(const AgentConnection&) = delete;
        AgentConnection& operator=(const AgentConnection&) = delete;

        // block until the client closes the connection or close() is called
        void run();
        void close();
        [[nodiscard]] bool isOpen() const;

        // ---- client methods (agent → client)
        void sessionUpdate(const std::string& sessionId, const SessionUpdate& update);
        void sessionUpdate(const SessionNotification& notification);
        std::future<Response> requestPermission(const RequestPermissionRequest& request,
                                                ResponseCallback callback = nullptr);
        std::future<Response> readTextFile(const ReadTextFileRequest& request,
                                           ResponseCallback callback = nullptr);
        std::future<Response> writeTextFile(const WriteTextFileRequest& request,
                                            ResponseCallback callback = nullptr);
        std::future<Response> createTerminal(const CreateTerminalRequest& request,
                                             ResponseCallback callback = nullptr);
        std::future<Response> terminalOutput(const TerminalOutputRequest& request,
                                             ResponseCallback callback = nullptr);
        std::future<Response> releaseTerminal(const ReleaseTerminalRequest& request,
                                              ResponseCallback callback = nullptr);
        std::future<Response> waitForTerminalExit(const WaitForTerminalExitRequest& request,
                                                  ResponseCallback callback = nullptr);
        std::future<Response> killTerminal(const KillTerminalRequest& request,
                                           ResponseCallback callback = nullptr);
        std::future<Response> createElicitation(const CreateElicitationRequest& request,
                                                ResponseCallback callback = nullptr);
        void completeElicitation(const CompleteElicitationNotification& notification);

        // ---- raw JSON-RPC, for extension methods
        std::future<Response> request(const std::string& method, json params,
                                      ResponseCallback callback = nullptr);
        void notify(const std::string& method, json params);

        [[nodiscard]] Endpoint& endpoint() {
            return endpoint_;
        }

    private:
        void onRequest(const json& id, const std::string& method, const json& params) override;
        void onNotification(const std::string& method, const json& params) override;
        void onClosed() override;

        Agent& agent_;
        Endpoint endpoint_;
        std::mutex doneMutex_;
        std::condition_variable doneCv_;
        bool done_ = false;
    };

} // namespace acp
