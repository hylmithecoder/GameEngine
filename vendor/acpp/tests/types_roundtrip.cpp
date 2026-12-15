// toJson -> fromJson round trips for every v1 request/response, plus null-safety
// on hand-written wire samples. No framework: asserts only.
#include <acp/types.hpp>

#include <cassert>
#include <cstdio>

using namespace acp;

namespace {
    const json kMeta = {{"x", 1}};

    template <typename T> T rt(const T& value) {
        return T::fromJson(value.toJson());
    }

    void sharedTypes() {
        Implementation impl{"dearsql", "DearSQL", "1.2.3", kMeta};
        auto i2 = rt(impl);
        assert(i2.name == "dearsql" && i2.title == "DearSQL" && i2.version == "1.2.3");
        assert(i2.meta == kMeta);

        ClientCapabilities caps;
        caps.readTextFile = true;
        caps.terminal = true;
        caps.authTerminal = true;
        caps.elicitation = {{"form", json::object()}};
        auto c2 = rt(caps);
        assert(c2.readTextFile && !c2.writeTextFile && c2.terminal && c2.authTerminal);
        assert(c2.elicitation.contains("form"));

        AuthMethod term;
        term.id = "login";
        term.name = "Log in";
        term.type = "terminal";
        term.args = {"claude", "/login"};
        term.env = {{"FOO", "bar"}};
        auto t2 = rt(term);
        assert(t2.type == "terminal" && t2.args.size() == 2 && t2.env.front().second == "bar");
        AuthMethod agentAuth;
        agentAuth.id = "api";
        agentAuth.name = "API key";
        assert(!rt(agentAuth).toJson().contains("type"));

        AgentCapabilities ac;
        ac.loadSession = true;
        ac.promptImage = true;
        ac.mcpHttp = true;
        ac.sessionList = true;
        ac.sessionResume = true;
        ac.authLogout = true;
        auto a2 = rt(ac);
        assert(a2.loadSession && a2.promptImage && !a2.promptAudio && a2.mcpHttp && !a2.mcpSse);
        assert(a2.sessionList && a2.sessionResume && !a2.sessionDelete && a2.authLogout);

        McpServerHttp http{"db", "http://127.0.0.1:1/mcp", {{"Authorization", "Bearer t"}}};
        auto h2 = rt(http);
        assert(h2.type == "http" && h2.url == http.url && h2.headers.front().second == "Bearer t");
        McpServerStdio stdio{"fs", "npx", {"-y", "srv"}, {{"A", "1"}}};
        auto s2 = rt(stdio);
        assert(s2.command == "npx" && s2.args.size() == 2 && s2.env.front().first == "A");

        ToolCall tc;
        tc.id = "call_1";
        tc.title = "read file";
        tc.kind = "read";
        tc.status = "completed";
        tc.content = json::array({{{"type", "content"}, {"content", textBlock("hi")}}});
        tc.locations = json::array({ToolCallLocation{"/a.txt", 3}.toJson()});
        tc.rawInput = {{"path", "/a.txt"}};
        tc.meta = kMeta;
        auto tc2 = rt(tc);
        assert(tc2.id == "call_1" && tc2.kind == "read" && tc2.status == "completed");
        assert(tc2.contentText() == "hi\n");
        assert(tc2.locationList().size() == 1 && *tc2.locationList()[0].line == 3);
        assert(tc2.rawInput["path"] == "/a.txt" && tc2.rawOutput.is_null() && tc2.meta == kMeta);

        auto pe = rt(PlanEntry{"do it", "high", "pending"});
        assert(pe.content == "do it" && pe.priority == "high" && pe.status == "pending");
        auto po = rt(PermissionOption{"allow", "Allow", "allow_once"});
        assert(po.optionId == "allow" && po.kind == "allow_once");
        auto cmd = rt(AvailableCommand{"review", "Review code", "file"});
        assert(cmd.name == "review" && cmd.inputHint == "file");
        assert(!rt(AvailableCommand{"clear", "Clear"}).toJson().contains("input"));

        ConfigOption opt;
        opt.id = "model";
        opt.name = "Model";
        opt.category = "model";
        opt.type = "select";
        opt.currentValue = "sonnet";
        opt.options = {{"sonnet", "Sonnet"}, {"opus", "Opus"}};
        auto o2 = rt(opt);
        assert(o2.id == "model" && o2.type == "select" && o2.currentValue == "sonnet");
        assert(o2.options.size() == 2 && o2.options[1].name == "Opus");
        ConfigOption flag;
        flag.id = "fast";
        flag.name = "Fast";
        flag.type = "boolean";
        flag.currentValue = true;
        assert(rt(flag).currentValue == true && !rt(flag).toJson().contains("options"));

        SessionModeState modes{"ask", {{"ask", "Ask", "asks first"}, {"yolo", "Yolo"}}};
        auto m2 = rt(modes);
        assert(m2.currentModeId == "ask" && m2.availableModes.size() == 2);
        assert(m2.availableModes[0].description == "asks first");

        SessionInfo info{"s1", "/w", {"/x"}, "Title", "2026-01-01T00:00:00Z"};
        auto in2 = rt(info);
        assert(in2.sessionId == "s1" &&
               in2.additionalDirectories == std::vector<std::string>{"/x"});
        assert(in2.title == "Title" && in2.updatedAt == info.updatedAt);

        TerminalExitStatus es;
        es.exitCode = 0;
        es.signal = "";
        auto es2 = rt(es);
        assert(es2.exitCode && *es2.exitCode == 0 && es2.signal.empty());

        RpcError err{ErrorCode::AuthRequired, "auth", {{"why", "no key"}}};
        auto e2 = rt(err);
        assert(e2.code == -32000 && e2.message == "auth" && e2.data["why"] == "no key");
        assert(ErrorCode::MethodNotFound == -32601 && ErrorCode::ResourceNotFound == -32002);
    }

    void clientToAgent() {
        InitializeRequest ir;
        ir.clientCapabilities.readTextFile = true;
        ir.clientInfo = {"dearsql", "", "1.0"};
        ir.meta = kMeta;
        auto ir2 = rt(ir);
        assert(ir2.protocolVersion == 1 && ir2.clientCapabilities.readTextFile);
        assert(ir2.clientInfo.name == "dearsql" && ir2.meta == kMeta);

        InitializeResponse ires;
        ires.protocolVersion = 1;
        ires.agentCapabilities.loadSession = true;
        ires.authMethods = {AuthMethod{"api", "API key", "set the key"}};
        ires.agentInfo = {"claude", "Claude", "0.76"};
        auto ires2 = rt(ires);
        assert(ires2.agentCapabilities.loadSession && ires2.authMethods.size() == 1);
        assert(ires2.authMethods[0].description == "set the key" &&
               ires2.agentInfo.title == "Claude");
        InitializeResult alias = InitializeResult::fromJson(ires.toJson());
        assert(alias.raw.contains("agentInfo"));

        assert(rt(AuthenticateRequest{"api"}).methodId == "api");
        assert(rt(AuthenticateResponse{kMeta}).meta == kMeta);

        NewSessionRequest ns;
        ns.cwd = "/w";
        ns.additionalDirectories = {"/x"};
        ns.mcpServers = json::array({McpServerHttp{"db", "http://h", {}}.toJson()});
        auto ns2 = rt(ns);
        assert(ns2.cwd == "/w" && ns2.additionalDirectories.size() == 1 &&
               ns2.mcpServers.size() == 1);

        NewSessionResponse nr;
        nr.sessionId = "s1";
        nr.modes = {"ask", {{"ask", "Ask"}}};
        ConfigOption opt;
        opt.id = "model";
        opt.name = "Model";
        opt.type = "select";
        opt.currentValue = "a";
        opt.options = {{"a", "A"}};
        nr.configOptions = {opt};
        auto nr2 = rt(nr);
        assert(nr2.sessionId == "s1" && nr2.modes.currentModeId == "ask");
        assert(nr2.configOptions.size() == 1 && nr2.configOptions[0].options[0].name == "A");
        assert(!rt(NewSessionResponse{"s2"}).toJson().contains("modes"));

        LoadSessionRequest ls;
        ls.sessionId = "s1";
        ls.cwd = "/w";
        auto ls2 = rt(ls);
        assert(ls2.sessionId == "s1" && ls2.cwd == "/w" && ls2.mcpServers.is_array());
        LoadSessionResponse lr;
        lr.modes = nr.modes;
        lr.configOptions = nr.configOptions;
        assert(rt(lr).modes.availableModes.size() == 1 && rt(lr).configOptions.size() == 1);

        auto sm = rt(SetSessionModeRequest{"s1", "yolo"});
        assert(sm.sessionId == "s1" && sm.modeId == "yolo");
        assert(rt(SetSessionModeResponse{kMeta}).meta == kMeta);

        SetSessionConfigOptionRequest sc{"s1", "model", "opus"};
        auto sc2 = rt(sc);
        assert(sc2.configId == "model" && sc2.value == "opus" && !sc.toJson().contains("type"));
        SetSessionConfigOptionRequest sb{"s1", "fast", true};
        assert(sb.toJson()["type"] == "boolean" && rt(sb).value == true);
        SetSessionConfigOptionResponse scr{{opt}};
        assert(rt(scr).configOptions.size() == 1);

        PromptRequest pr{"s1", json::array({textBlock("hi"), resourceLinkBlock("file:///a", "a")})};
        auto pr2 = rt(pr);
        assert(pr2.sessionId == "s1" && pr2.prompt.size() == 2);
        assert(contentBlockText(pr2.prompt[0]) == "hi");
        PromptResponse pres{"end_turn", {{"inputTokens", 3}}};
        auto pres2 = rt(pres);
        assert(pres2.stopReason == "end_turn" && pres2.usage["inputTokens"] == 3);

        assert(rt(CancelNotification{"s1"}).sessionId == "s1");

        auto lsr = rt(ListSessionsRequest{"/w", "c1"});
        assert(lsr.cwd == "/w" && lsr.cursor == "c1");
        assert(rt(ListSessionsRequest{}).toJson() == json::object());
        ListSessionsResponse lsres{{SessionInfo{"s1", "/w"}}, "next"};
        auto lsres2 = rt(lsres);
        assert(lsres2.sessions.size() == 1 && lsres2.nextCursor == "next");

        assert(rt(DeleteSessionRequest{"s1"}).sessionId == "s1");
        assert(rt(DeleteSessionResponse{}).meta.is_null() ||
               rt(DeleteSessionResponse{}).meta.empty());

        ResumeSessionRequest rs;
        rs.sessionId = "s1";
        rs.cwd = "/w";
        auto rs2 = rt(rs);
        assert(rs2.sessionId == "s1" && !rs.toJson().contains("mcpServers"));
        ResumeSessionResponse rr;
        rr.modes = nr.modes;
        assert(rt(rr).modes.currentModeId == "ask");

        assert(rt(CloseSessionRequest{"s1"}).sessionId == "s1");
        assert(rt(CloseSessionResponse{kMeta}).meta == kMeta);
        assert(rt(LogoutRequest{kMeta}).meta == kMeta);
        assert(rt(LogoutResponse{}).toJson() == json::object());
    }

    void agentToClient() {
        RequestPermissionRequest rp;
        rp.sessionId = "s1";
        rp.toolCall.id = "c1";
        rp.toolCall.title = "rm -rf";
        rp.options = {{"allow", "Allow", "allow_once"}, {"reject", "Reject", "reject_once"}};
        auto rp2 = rt(rp);
        assert(rp2.sessionId == "s1" && rp2.toolCall.title == "rm -rf" && rp2.options.size() == 2);

        auto sel = rt(RequestPermissionResponse::selected("allow"));
        assert(sel.outcome == "selected" && sel.optionId == "allow");
        auto can = rt(RequestPermissionResponse::cancelled());
        assert(can.outcome == "cancelled" && can.optionId.empty());
        assert(!RequestPermissionResponse::cancelled().toJson()["outcome"].contains("optionId"));

        auto wf = rt(WriteTextFileRequest{"s1", "/a", "body"});
        assert(wf.path == "/a" && wf.content == "body");
        assert(rt(WriteTextFileResponse{}).toJson() == json::object());

        ReadTextFileRequest rf{"s1", "/a", 10, 5};
        auto rf2 = rt(rf);
        assert(rf2.path == "/a" && *rf2.line == 10 && *rf2.limit == 5);
        assert(!rt(ReadTextFileRequest{"s1", "/a"}).line);
        assert(rt(ReadTextFileResponse{"text"}).content == "text");

        CreateTerminalRequest ct;
        ct.sessionId = "s1";
        ct.command = "ls";
        ct.args = {"-l"};
        ct.env = {{"A", "1"}};
        ct.cwd = "/w";
        ct.outputByteLimit = 4096;
        auto ct2 = rt(ct);
        assert(ct2.command == "ls" && ct2.args.size() == 1 && ct2.env[0].value == "1");
        assert(ct2.cwd == "/w" && *ct2.outputByteLimit == 4096);
        assert(rt(CreateTerminalResponse{"t1"}).terminalId == "t1");

        auto to = rt(TerminalOutputRequest{"s1", "t1"});
        assert(to.sessionId == "s1" && to.terminalId == "t1");
        TerminalOutputResponse tor;
        tor.output = "out";
        tor.truncated = true;
        tor.exitStatus = TerminalExitStatus{};
        tor.exitStatus->signal = "SIGKILL";
        auto tor2 = rt(tor);
        assert(tor2.output == "out" && tor2.truncated && tor2.exitStatus->signal == "SIGKILL");
        assert(!tor2.exitStatus->exitCode);
        assert(!rt(TerminalOutputResponse{"o", false}).exitStatus);

        assert(rt(ReleaseTerminalRequest{"s1", "t1"}).terminalId == "t1");
        assert(rt(ReleaseTerminalResponse{}).toJson() == json::object());
        assert(rt(WaitForTerminalExitRequest{"s1", "t1"}).terminalId == "t1");
        WaitForTerminalExitResponse we;
        we.exitCode = 2;
        assert(*rt(we).exitCode == 2);
        assert(rt(KillTerminalRequest{"s1", "t1"}).sessionId == "s1");
        assert(rt(KillTerminalResponse{kMeta}).meta == kMeta);

        CreateElicitationRequest el;
        el.message = "pick one";
        el.mode = "form";
        el.sessionId = "s1";
        el.toolCallId = "c1";
        el.requestedSchema = {{"type", "object"}};
        auto el2 = rt(el);
        assert(el2.mode == "form" && el2.sessionId == "s1" && el2.toolCallId == "c1");
        assert(el2.requestedSchema["type"] == "object" && el2.requestId.is_null());
        CreateElicitationRequest url;
        url.message = "open";
        url.mode = "url";
        url.requestId = 7;
        url.elicitationId = "e1";
        url.url = "https://x";
        auto url2 = rt(url);
        assert(url2.requestId == 7 && url2.elicitationId == "e1" && url2.url == "https://x");
        assert(!url.toJson().contains("sessionId"));

        CreateElicitationResponse acc{"accept", {{"name", "v"}}};
        auto acc2 = rt(acc);
        assert(acc2.action == "accept" && acc2.content["name"] == "v");
        assert(!CreateElicitationResponse{"decline"}.toJson().contains("content"));
        assert(rt(CompleteElicitationNotification{"e1"}).elicitationId == "e1");
    }

    void sessionUpdates() {
        using K = SessionUpdate::Kind;
        auto msg = SessionUpdate::agentMessageChunk("hello");
        auto m2 = SessionUpdate::fromJson(msg.toJson());
        assert(m2.kind == K::AgentMessageChunk && m2.text == "hello");
        assert(SessionUpdate::fromJson(SessionUpdate::userMessageChunk("u").toJson()).kind ==
               K::UserMessageChunk);
        assert(SessionUpdate::fromJson(SessionUpdate::agentThoughtChunk("t").toJson()).text == "t");

        ToolCall tc;
        tc.id = "c1";
        tc.title = "grep";
        tc.status = "in_progress";
        auto t2 = SessionUpdate::fromJson(SessionUpdate::toolCallStarted(tc).toJson());
        assert(t2.kind == K::ToolCall && t2.toolCall.id == "c1" && t2.toolCall.title == "grep");
        tc.status = "completed";
        auto t3 = SessionUpdate::fromJson(SessionUpdate::toolCallUpdated(tc).toJson());
        assert(t3.kind == K::ToolCallUpdate && t3.toolCall.status == "completed");

        auto p = SessionUpdate::fromJson(
            SessionUpdate::planUpdate({{"a", "high", "pending"}, {"b", "low", "completed"}})
                .toJson());
        assert(p.kind == K::Plan && p.plan.size() == 2 && p.plan[1].status == "completed");

        auto c = SessionUpdate::fromJson(
            SessionUpdate::availableCommands({{"review", "Review", "file"}}).toJson());
        assert(c.kind == K::AvailableCommandsUpdate && c.commands[0].inputHint == "file");

        auto mode = SessionUpdate::fromJson(SessionUpdate::currentMode("yolo").toJson());
        assert(mode.kind == K::CurrentModeUpdate && mode.modeId == "yolo");

        ConfigOption opt;
        opt.id = "model";
        opt.name = "Model";
        opt.type = "select";
        opt.currentValue = "a";
        opt.options = {{"a", "A"}};
        auto co = SessionUpdate::fromJson(SessionUpdate::configOptionsUpdate({opt}).toJson());
        assert(co.kind == K::ConfigOptionsUpdate && co.configOptions[0].id == "model");

        SessionNotification n{"s1", SessionUpdate::agentMessageChunk("x"), kMeta};
        auto n2 = SessionNotification::fromJson(n.toJson());
        assert(n2.sessionId == "s1" && n2.update.text == "x" && n2.meta == kMeta);

        // update kinds without builders parse from the wire
        auto info = SessionUpdate::fromJson(
            {{"sessionUpdate", "session_info_update"}, {"title", "T"}, {"updatedAt", nullptr}});
        assert(info.kind == K::SessionInfoUpdate && info.title == "T" && info.updatedAt.empty());
        auto usage = SessionUpdate::fromJson({{"sessionUpdate", "usage_update"},
                                              {"used", 10},
                                              {"size", 200},
                                              {"cost", {{"amount", 0.5}, {"currency", "USD"}}}});
        assert(usage.kind == K::UsageUpdate && usage.used == 10 && usage.size == 200);
        assert(usage.cost["currency"] == "USD");
        assert(SessionUpdate::fromJson(usage.toJson()).size == 200);
        assert(SessionUpdate::fromJson({{"sessionUpdate", "something_new"}}).kind == K::Unknown);
    }

    void nullSafety() {
        // an agent's initialize reply with explicit nulls and missing sections
        const json init = json::parse(R"({
            "protocolVersion": 1,
            "agentCapabilities": {"loadSession": null, "promptCapabilities": null,
                                  "sessionCapabilities": {"list": null, "resume": {}}},
            "authMethods": [{"id": "api", "name": null, "description": null}, null],
            "agentInfo": null, "_meta": null
        })");
        auto r = InitializeResponse::fromJson(init);
        assert(r.protocolVersion == 1 && !r.agentCapabilities.loadSession);
        assert(!r.agentCapabilities.sessionList && r.agentCapabilities.sessionResume);
        assert(r.authMethods.size() == 1 && r.authMethods[0].id == "api" &&
               r.authMethods[0].name.empty());
        assert(r.agentInfo.name.empty() && r.meta.is_object() && r.meta.empty());

        const json update = json::parse(R"({
            "sessionUpdate": "tool_call_update", "toolCallId": "c1", "title": null,
            "kind": null, "status": "failed", "content": null, "locations": null,
            "rawInput": null, "rawOutput": {"error": "boom"}
        })");
        auto u = SessionUpdate::fromJson(update);
        assert(u.kind == SessionUpdate::Kind::ToolCallUpdate && u.toolCall.id == "c1");
        assert(u.toolCall.title.empty() && u.toolCall.status == "failed");
        assert(u.toolCall.content.is_array() && u.toolCall.content.empty());
        assert(u.toolCall.contentText().empty() && u.toolCall.rawOutput["error"] == "boom");

        const json chunk = json::parse(R"({"sessionUpdate": "agent_message_chunk",
                                           "content": {"type": "text", "text": null}})");
        assert(SessionUpdate::fromJson(chunk).text.empty());

        const json session = json::parse(R"({"sessionId": "s1", "modes": null,
            "configOptions": [{"id": "model", "name": "Model", "type": "select",
                               "category": null, "currentValue": "a",
                               "options": [{"group": "g", "name": "G",
                                            "options": [{"value": "a", "name": "A"}]}]},
                              {"id": null}]})");
        auto ns = NewSessionResponse::fromJson(session);
        assert(ns.sessionId == "s1" && ns.modes.empty());
        assert(ns.configOptions.size() == 1 && ns.configOptions[0].options.size() == 1);
        assert(ns.configOptions[0].options[0].name == "A");
        assert(ns.configOptions[0].toJson()["options"][0]["group"] == "g"); // grouped shape kept

        const json perm = json::parse(R"({"sessionId": "s1", "toolCall": null, "options": null})");
        auto p = RequestPermissionRequest::fromJson(perm);
        assert(p.toolCall.id.empty() && p.options.empty());
        assert(RequestPermissionResponse::fromJson({{"outcome", nullptr}}).outcome.empty());

        const json term = json::parse(R"({"sessionId": "s1", "command": "ls", "args": null,
                                          "env": [null, {"name": "A", "value": "1"}],
                                          "cwd": null, "outputByteLimit": null})");
        auto t = CreateTerminalRequest::fromJson(term);
        assert(t.args.empty() && t.env.size() == 1 && t.cwd.empty() && !t.outputByteLimit);
        assert(ReadTextFileRequest::fromJson({{"path", "/a"}, {"line", nullptr}}).line ==
               std::nullopt);
        assert(TerminalOutputResponse::fromJson({{"output", "o"}, {"exitStatus", nullptr}})
                   .exitStatus == std::nullopt);

        // scalars and non-objects never throw
        assert(InitializeRequest::fromJson(nullptr).protocolVersion == kProtocolVersion);
        assert(PromptRequest::fromJson("nope").prompt.is_array());
        assert(SessionNotification::fromJson(json::array()).update.kind ==
               SessionUpdate::Kind::Unknown);
        assert(RpcError::fromJson(nullptr).code == 0);
    }
} // namespace

int main() {
    sharedTypes();
    clientToAgent();
    agentToClient();
    sessionUpdates();
    nullSafety();
    std::puts("types_roundtrip: ok");
    return 0;
}
