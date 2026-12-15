#pragma once

#include "acp/types.hpp"
#include <string>

namespace acp {

    // The client side of the protocol: what the agent calls on you. Implement
    // this and hand it to ClientConnection. Notifications arrive on the reader
    // thread in order; each request runs on its own thread. Hop to your UI
    // thread yourself if you need to.
    //
    // Optional methods default to "method not supported", which is what an
    // agent gets when you did not advertise the capability in `initialize`.
    // Throw acp::RpcError from any of them to send a JSON-RPC error.
    class Client {
    public:
        virtual ~Client() = default;

        virtual void sessionUpdate(const SessionNotification& notification) = 0;

        // answer later through ClientConnection::respondPermission(request.rpcId, ...):
        // permission prompts are UI, and the agent waits as long as it takes
        virtual void requestPermission(const PermissionRequest& request) = 0;

        // fs/*
        virtual ReadTextFileResponse readTextFile(const ReadTextFileRequest&) {
            throw notSupported("fs/read_text_file");
        }
        virtual WriteTextFileResponse writeTextFile(const WriteTextFileRequest&) {
            throw notSupported("fs/write_text_file");
        }

        // terminal/*
        virtual CreateTerminalResponse createTerminal(const CreateTerminalRequest&) {
            throw notSupported("terminal/create");
        }
        virtual TerminalOutputResponse terminalOutput(const TerminalOutputRequest&) {
            throw notSupported("terminal/output");
        }
        virtual ReleaseTerminalResponse releaseTerminal(const ReleaseTerminalRequest&) {
            throw notSupported("terminal/release");
        }
        virtual WaitForTerminalExitResponse waitForTerminalExit(const WaitForTerminalExitRequest&) {
            throw notSupported("terminal/wait_for_exit");
        }
        virtual KillTerminalResponse killTerminal(const KillTerminalRequest&) {
            throw notSupported("terminal/kill");
        }

        // elicitation/*
        virtual CreateElicitationResponse createElicitation(const CreateElicitationRequest&) {
            throw notSupported("elicitation/create");
        }
        virtual void completeElicitation(const CompleteElicitationNotification&) {}

        // extension methods (`_` prefixed by convention)
        virtual json extRequest(const std::string& method, const json& /*params*/) {
            throw notSupported(method);
        }
        virtual void extNotification(const std::string& /*method*/, const json& /*params*/) {}

        // process lifecycle
        virtual void agentStderr(const std::string& /*line*/) {}
        virtual void agentExited() {}

    protected:
        static RpcError notSupported(const std::string& method) {
            return RpcError{ErrorCode::MethodNotFound, "Method not supported: " + method, json()};
        }
    };

} // namespace acp
