// Minimal ACP agent: echoes each prompt back word by word, honours cancel, and
// asks permission before "writing" anything. Speaks the protocol on stdio, so
// any ACP client can drive it:
//   acp-chat ./acp-echo-agent
#include <acp/agent.hpp>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <sstream>
#include <thread>

namespace {
    class EchoAgent : public acp::Agent {
    public:
        acp::AgentConnection* conn = nullptr;

        acp::InitializeResponse initialize(const acp::InitializeRequest& req) override {
            acp::InitializeResponse res;
            res.protocolVersion = req.protocolVersion;
            res.agentInfo.name = "acp-echo-agent";
            res.agentInfo.version = "0.1";
            if (std::getenv("ECHO_STEERING")) { // like claude-agent-acp: a follow-up can be injected into a running turn
                res.meta = {{"steering", {{"supported", true}}}};
            }
            return res;
        }

        acp::NewSessionResponse newSession(const acp::NewSessionRequest&) override {
            acp::NewSessionResponse res;
            res.sessionId = "echo-" + std::to_string(++sessions_);
            return res;
        }

        acp::PromptResponse prompt(const acp::PromptRequest& req) override {
            cancelled_ = false;
            std::string text;
            for (const auto& block : req.prompt) {
                text += acp::contentBlockText(block);
            }
            if (text.rfind("write ", 0) == 0) {
                acp::RequestPermissionRequest ask;
                ask.sessionId = req.sessionId;
                ask.toolCall.id = "write-1";
                ask.toolCall.title = "Write " + text.substr(6);
                ask.toolCall.kind = "edit";
                ask.options = {{"allow", "Allow", "allow_once"}, {"deny", "Deny", "reject_once"}};
                const auto answer = acp::RequestPermissionResponse::fromJson(
                    conn->requestPermission(ask).get().result);
                if (answer.outcome != "selected" || answer.optionId != "allow") {
                    text = "not allowed";
                }
            }
            if (text.rfind("md ", 0) == 0) { // the rest verbatim as one reply, \n written as two characters: markdown for the ui scenarios
                std::string body = text.substr(3);
                for (size_t at; (at = body.find("\\n")) != std::string::npos;) {
                    body.replace(at, 2, "\n");
                }
                conn->sessionUpdate(req.sessionId, acp::SessionUpdate::agentMessageChunk(body));
                acp::PromptResponse done;
                done.stopReason = "end_turn";
                return done;
            }
            running_ = true;
            std::istringstream words(text);
            std::string word;
            while (true) {
                {
                    std::lock_guard lock(steerMutex_);
                    if (!steered_.empty()) { // injected: what was streaming is dropped, this runs next
                        words = std::istringstream(std::exchange(steered_, {}));
                    }
                }
                if (!(words >> word)) {
                    break;
                }
                if (cancelled_) {
                    running_ = false;
                    acp::PromptResponse res;
                    res.stopReason = "cancelled";
                    return res;
                }
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(word + " "));
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            running_ = false;
            acp::PromptResponse res;
            res.stopReason = "end_turn";
            return res;
        }

        acp::json extRequest(const std::string& method, const acp::json& params) override {
            if (method != "_session/steering") {
                return acp::Agent::extRequest(method, params);
            }
            if (!running_) {
                return {{"outcome", "promptRequired"}, {"reason", "noRunningTurn"}};
            }
            std::string text;
            for (const auto& block : params.value("prompt", acp::json::array())) {
                text += acp::contentBlockText(block);
            }
            std::lock_guard lock(steerMutex_);
            steered_ = text;
            return {{"outcome", "injected"}};
        }

        void cancel(const acp::CancelNotification&) override {
            cancelled_ = true;
        }

    private:
        int sessions_ = 0;
        std::atomic<bool> cancelled_{false};
        std::atomic<bool> running_{false};
        std::mutex steerMutex_;
        std::string steered_;
    };
} // namespace

int main() {
    EchoAgent agent;
    acp::AgentConnection conn(agent, acp::stdioTransport());
    agent.conn = &conn;
    conn.run();
    return 0;
}
