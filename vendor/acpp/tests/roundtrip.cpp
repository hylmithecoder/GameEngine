// Client and agent in one process over pipePair(): the whole v1 handshake, a
// streamed prompt, cancel, a permission round trip, a client-side fs request
// and error propagation. Plus, when given a path, the same against a real
// child process (the echo agent example).
#include <acp/agent.hpp>
#include <acp/connection.hpp>

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {
    class TestAgent : public acp::Agent {
    public:
        acp::AgentConnection* conn = nullptr;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> disconnected{false};

        acp::InitializeResponse initialize(const acp::InitializeRequest& req) override {
            assert(req.protocolVersion == acp::kProtocolVersion);
            assert(req.clientCapabilities.readTextFile);
            acp::InitializeResponse res;
            res.protocolVersion = acp::kProtocolVersion;
            res.agentInfo.name = "test-agent";
            res.agentCapabilities.loadSession = true;
            return res;
        }
        acp::NewSessionResponse newSession(const acp::NewSessionRequest& req) override {
            assert(req.cwd == "/work");
            acp::NewSessionResponse res;
            res.sessionId = "s1";
            return res;
        }
        acp::PromptResponse prompt(const acp::PromptRequest& req) override {
            std::string text;
            for (const auto& b : req.prompt) {
                text += acp::contentBlockText(b);
            }
            acp::PromptResponse res;
            if (text == "slow") {
                for (int i = 0; i < 100 && !cancelled; ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                res.stopReason = cancelled ? "cancelled" : "end_turn";
                return res;
            }
            if (text == "read") {
                acp::ReadTextFileRequest r;
                r.sessionId = req.sessionId;
                r.path = "/etc/hosts";
                const auto reply = conn->readTextFile(r).get();
                assert(reply.ok());
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(
                                        acp::ReadTextFileResponse::fromJson(reply.result).content));
                res.stopReason = "end_turn";
                return res;
            }
            if (text == "ask") {
                acp::RequestPermissionRequest ask;
                ask.sessionId = req.sessionId;
                ask.toolCall.id = "t1";
                ask.toolCall.title = "do it";
                ask.options = {{"yes", "Yes", "allow_once"}, {"no", "No", "reject_once"}};
                const auto answer = acp::RequestPermissionResponse::fromJson(
                    conn->requestPermission(ask).get().result);
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(answer.optionId));
                res.stopReason = "end_turn";
                return res;
            }
            for (const char c : text) {
                conn->sessionUpdate(req.sessionId,
                                    acp::SessionUpdate::agentMessageChunk(std::string(1, c)));
            }
            res.stopReason = "end_turn";
            return res;
        }
        void cancel(const acp::CancelNotification& n) override {
            assert(n.sessionId == "s1");
            cancelled = true;
        }
        void clientDisconnected() override {
            disconnected = true;
        }
    };

    class TestClient : public acp::Client {
    public:
        acp::ClientConnection* conn = nullptr;
        std::mutex mutex;
        std::string received;
        std::atomic<int> permissionsAsked{0};
        std::atomic<bool> exited{false};

        void sessionUpdate(const acp::SessionNotification& n) override {
            std::lock_guard lock(mutex);
            if (n.update.kind == acp::SessionUpdate::Kind::AgentMessageChunk) {
                received += n.update.text;
            }
        }
        void requestPermission(const acp::PermissionRequest& req) override {
            ++permissionsAsked;
            assert(req.options.size() == 2);
            conn->respondPermission(req.rpcId, req.options.front().optionId);
        }
        acp::ReadTextFileResponse readTextFile(const acp::ReadTextFileRequest& req) override {
            assert(req.path == "/etc/hosts");
            acp::ReadTextFileResponse res;
            res.content = "hosts!";
            return res;
        }
        void agentExited() override {
            exited = true;
        }
        std::string take() {
            std::lock_guard lock(mutex);
            return std::exchange(received, "");
        }
    };

    void exercise(acp::ClientConnection& conn, TestClient& client) {
        acp::ClientCapabilities caps;
        caps.readTextFile = true;
        const auto init = conn.initialize(caps).get();
        assert(init.ok());
        const auto initRes = acp::InitializeResponse::fromJson(init.result);
        assert(initRes.protocolVersion == acp::kProtocolVersion);

        const auto session = conn.newSession("/work").get();
        assert(session.ok());
        const std::string sid = acp::NewSessionResponse::fromJson(session.result).sessionId;
        assert(sid == "s1" || sid.rfind("echo-", 0) == 0);

        // streamed reply arrives before the prompt response
        auto turn = conn.prompt(sid, acp::json::array({acp::textBlock("hello")})).get();
        assert(turn.ok());
        assert(acp::PromptResponse::fromJson(turn.result).stopReason == "end_turn");
        const std::string echoed = client.take();
        assert(echoed == "hello" || echoed == "hello ");

        // an unsupported optional method comes back as method-not-found
        const auto load = conn.loadSession(sid, "/work").get();
        assert(!load.ok() && load.error->code == acp::ErrorCode::MethodNotFound);
    }
} // namespace

int main(int argc, char** argv) {
    // ---- in-process
    {
        auto [agentSide, clientSide] = acp::pipePair();
        assert(agentSide && clientSide);
        TestAgent agent;
        TestClient client;
        acp::AgentConnection agentConn(agent, std::move(agentSide));
        agent.conn = &agentConn;
        acp::ClientConnection conn(client, std::move(clientSide));
        client.conn = &conn;

        exercise(conn, client);
        const std::string sid = "s1";

        // cancel interrupts a running prompt
        auto slow = conn.prompt(sid, acp::json::array({acp::textBlock("slow")}));
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        conn.cancel(sid);
        assert(acp::PromptResponse::fromJson(slow.get().result).stopReason == "cancelled");

        // agent → client request while a prompt is in flight
        auto read = conn.prompt(sid, acp::json::array({acp::textBlock("read")})).get();
        assert(read.ok());
        assert(client.take() == "hosts!");

        // permission round trip, answered from the client's own thread
        auto ask = conn.prompt(sid, acp::json::array({acp::textBlock("ask")})).get();
        assert(ask.ok());
        assert(client.permissionsAsked == 1);
        assert(client.take() == "yes");

        // ext method the agent does not implement
        const auto ext = conn.request("_acme/whatever", {{"x", 1}}).get();
        assert(!ext.ok() && ext.error->code == acp::ErrorCode::MethodNotFound);

        // closing the client side is seen by the agent
        conn.stop();
        for (int i = 0; i < 100 && !agent.disconnected; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(agent.disconnected);
        agentConn.close();
        std::puts("in-process: ok");
    }

    // ---- a real child process (the echo agent), when its path is given
    if (argc > 1) {
        TestClient client;
        std::vector<std::string> stderrLines;
        acp::SpawnOptions opts;
        auto [conn, err] = acp::ClientConnection::spawn(client, {argv[1]}, opts);
        assert(conn && err.empty());
        client.conn = conn.get();
        assert(conn->isRunning());
        exercise(*conn, client);
        // the echo agent asks permission for "write ..."
        auto turn = conn->prompt("echo-1", acp::json::array({acp::textBlock("write x")})).get();
        assert(turn.ok());
        assert(client.permissionsAsked == 1);
        conn->stop();
        assert(!conn->isRunning());
        std::puts("child process: ok");
    }
    std::puts("PASS");
    return 0;
}
