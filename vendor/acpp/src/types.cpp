#include "acp/types.hpp"

namespace acp {

    namespace {
        // agents wrap upstream failures as data.error {message, status, code}; the message
        // is often itself a json blob with error.message inside (google apis)
        std::string nestedErrorText(const json& data) {
            if (!data.is_object()) {
                return "";
            }
            const json inner = data.contains("error") ? data["error"] : data;
            std::string msg = getString(inner, "message");
            if (msg.empty() && inner.is_string()) {
                msg = inner.get<std::string>();
            }
            if (!msg.empty() && msg.find('{') != std::string::npos) {
                const json parsed = json::parse(msg, nullptr, false);
                if (parsed.is_object()) {
                    const json e = parsed.contains("error") ? parsed["error"] : parsed;
                    const std::string deep = getString(e, "message");
                    if (!deep.empty()) {
                        msg = deep;
                        if (const std::string status = getString(e, "status"); !status.empty()) {
                            msg += " (" + status + ")";
                        }
                    }
                }
            }
            while (!msg.empty() && (msg.back() == '\n' || msg.back() == ' ')) {
                msg.pop_back();
            }
            return msg;
        }

        void putString(json& j, const char* key, const std::string& value) {
            if (!value.empty()) {
                j[key] = value;
            }
        }
        void putStrings(json& j, const char* key, const std::vector<std::string>& values) {
            if (!values.empty()) {
                j[key] = values;
            }
        }
        void putJson(json& j, const char* key, const json& value) {
            if (!value.is_null()) {
                j[key] = value;
            }
        }
        template <typename T> json toArray(const std::vector<T>& items) {
            json out = json::array();
            for (const auto& item : items) {
                out.push_back(item.toJson());
            }
            return out;
        }
        template <typename T> std::vector<T> fromArray(const json& j, const char* key) {
            std::vector<T> out;
            for (const auto& item : getArray(j, key)) {
                if (item.is_object()) {
                    out.push_back(T::fromJson(item));
                }
            }
            return out;
        }
        std::optional<int> getOptInt(const json& j, const char* key) {
            if (!j.is_object()) {
                return std::nullopt;
            }
            const auto it = j.find(key);
            if (it == j.end() || !it->is_number_integer()) {
                return std::nullopt;
            }
            return it->get<int>();
        }
        json pairsToArray(const std::vector<std::pair<std::string, std::string>>& pairs) {
            json out = json::array();
            for (const auto& [name, value] : pairs) {
                out.push_back({{"name", name}, {"value", value}});
            }
            return out;
        }
        std::vector<std::pair<std::string, std::string>> pairsFromArray(const json& j,
                                                                        const char* key) {
            std::vector<std::pair<std::string, std::string>> out;
            for (const auto& item : getArray(j, key)) {
                out.emplace_back(getString(item, "name"), getString(item, "value"));
            }
            return out;
        }
        // {sessionId, terminalId} pairs used by every terminal request
        json terminalRef(const std::string& sessionId, const std::string& terminalId,
                         const json& meta) {
            json j{{"sessionId", sessionId}, {"terminalId", terminalId}};
            putMeta(j, meta);
            return j;
        }
        json metaOnly(const json& meta) {
            json j = json::object();
            putMeta(j, meta);
            return j;
        }
    } // namespace

    // ------------------------------------------------------------ errors

    std::string RpcError::describe() const {
        std::string text = message.empty() ? "Agent error" : message;
        if (const std::string nested = nestedErrorText(data); !nested.empty()) {
            text += ": " + nested;
        } else if (data.is_object() && data.contains("details")) {
            text += ": " + data["details"].dump();
        }
        return text;
    }

    json RpcError::toJson() const {
        json j{{"code", code}, {"message", message}};
        putJson(j, "data", data);
        return j;
    }

    RpcError RpcError::fromJson(const json& j) {
        RpcError e;
        e.code = getInt(j, "code");
        e.message = getString(j, "message");
        e.data = j.is_object() ? j.value("data", json()) : json();
        return e;
    }

    // ------------------------------------------------------------ shared

    json Implementation::toJson() const {
        json j{{"name", name}, {"version", version}};
        putString(j, "title", title);
        putMeta(j, meta);
        return j;
    }

    Implementation Implementation::fromJson(const json& j) {
        Implementation out;
        out.name = getString(j, "name");
        out.title = getString(j, "title");
        out.version = getString(j, "version");
        out.meta = getMeta(j);
        return out;
    }

    json EnvVariable::toJson() const {
        json j{{"name", name}, {"value", value}};
        putMeta(j, meta);
        return j;
    }

    EnvVariable EnvVariable::fromJson(const json& j) {
        EnvVariable out;
        out.name = getString(j, "name");
        out.value = getString(j, "value");
        out.meta = getMeta(j);
        return out;
    }

    json ClientCapabilities::toJson() const {
        json j{{"fs", {{"readTextFile", readTextFile}, {"writeTextFile", writeTextFile}}},
               {"terminal", terminal}};
        if (authTerminal) {
            j["auth"] = {{"terminal", true}};
        }
        putJson(j, "session", session);
        putJson(j, "elicitation", elicitation);
        putMeta(j, meta);
        return j;
    }

    ClientCapabilities ClientCapabilities::fromJson(const json& j) {
        ClientCapabilities out;
        const json fs = getObject(j, "fs");
        out.readTextFile = getBool(fs, "readTextFile");
        out.writeTextFile = getBool(fs, "writeTextFile");
        out.terminal = getBool(j, "terminal");
        out.authTerminal = getBool(getObject(j, "auth"), "terminal");
        if (j.is_object() && j.contains("session") && j["session"].is_object()) {
            out.session = j["session"];
        }
        if (j.is_object() && j.contains("elicitation") && j["elicitation"].is_object()) {
            out.elicitation = j["elicitation"];
        }
        out.meta = getMeta(j);
        return out;
    }

    json AuthMethod::toJson() const {
        json j{{"id", id}, {"name", name}};
        putString(j, "description", description);
        if (type == "terminal") {
            j["type"] = "terminal";
            putStrings(j, "args", args);
            if (!env.empty()) {
                json e = json::object();
                for (const auto& [k, v] : env) {
                    e[k] = v;
                }
                j["env"] = e;
            }
        }
        putMeta(j, meta);
        return j;
    }

    AuthMethod AuthMethod::fromJson(const json& j) {
        AuthMethod out;
        out.id = getString(j, "id");
        out.name = getString(j, "name");
        out.description = getString(j, "description");
        out.type = getString(j, "type");
        out.args = getStrings(j, "args");
        const json env = getObject(j, "env"); // items() on a temporary dangles
        for (const auto& [k, v] : env.items()) {
            if (v.is_string()) {
                out.env.emplace_back(k, v.get<std::string>());
            }
        }
        out.meta = getMeta(j);
        return out;
    }

    json AgentCapabilities::toJson() const {
        json j = raw.is_object() ? raw : json::object();
        j["loadSession"] = loadSession;
        j["promptCapabilities"] = {{"image", promptImage},
                                   {"audio", promptAudio},
                                   {"embeddedContext", promptEmbeddedContext}};
        j["mcpCapabilities"] = {{"http", mcpHttp}, {"sse", mcpSse}};
        json session = j.contains("sessionCapabilities") && j["sessionCapabilities"].is_object()
                           ? j["sessionCapabilities"]
                           : json::object();
        if (sessionList)
            session["list"] = json::object();
        if (sessionDelete)
            session["delete"] = json::object();
        if (sessionResume)
            session["resume"] = json::object();
        if (sessionClose)
            session["close"] = json::object();
        if (sessionAdditionalDirectories)
            session["additionalDirectories"] = json::object();
        j["sessionCapabilities"] = session;
        json auth = j.contains("auth") && j["auth"].is_object() ? j["auth"] : json::object();
        if (authLogout)
            auth["logout"] = json::object();
        j["auth"] = auth;
        putMeta(j, meta);
        return j;
    }

    AgentCapabilities AgentCapabilities::fromJson(const json& j) {
        AgentCapabilities out;
        out.raw = j.is_object() ? j : json::object();
        out.loadSession = getBool(j, "loadSession");
        const json prompt = getObject(j, "promptCapabilities");
        out.promptImage = getBool(prompt, "image");
        out.promptAudio = getBool(prompt, "audio");
        out.promptEmbeddedContext = getBool(prompt, "embeddedContext");
        const json mcp = getObject(j, "mcpCapabilities");
        out.mcpHttp = getBool(mcp, "http");
        out.mcpSse = getBool(mcp, "sse");
        const json session = getObject(j, "sessionCapabilities");
        const auto has = [](const json& o, const char* k) {
            return o.contains(k) && o[k].is_object();
        };
        out.sessionList = has(session, "list");
        out.sessionDelete = has(session, "delete");
        out.sessionResume = has(session, "resume");
        out.sessionClose = has(session, "close");
        out.sessionAdditionalDirectories = has(session, "additionalDirectories");
        out.authLogout = has(getObject(j, "auth"), "logout");
        out.meta = getMeta(j);
        return out;
    }

    json McpServerHttp::toJson() const {
        json j{{"type", type.empty() ? "http" : type},
               {"name", name},
               {"url", url},
               {"headers", pairsToArray(headers)}};
        putMeta(j, meta);
        return j;
    }

    McpServerHttp McpServerHttp::fromJson(const json& j) {
        McpServerHttp out;
        out.type = getString(j, "type");
        out.name = getString(j, "name");
        out.url = getString(j, "url");
        out.headers = pairsFromArray(j, "headers");
        out.meta = getMeta(j);
        return out;
    }

    json McpServerStdio::toJson() const {
        json j{{"name", name}, {"command", command}, {"args", args}, {"env", pairsToArray(env)}};
        putMeta(j, meta);
        return j;
    }

    McpServerStdio McpServerStdio::fromJson(const json& j) {
        McpServerStdio out;
        out.name = getString(j, "name");
        out.command = getString(j, "command");
        out.args = getStrings(j, "args");
        out.env = pairsFromArray(j, "env");
        out.meta = getMeta(j);
        return out;
    }

    json ToolCallLocation::toJson() const {
        json j{{"path", path}};
        if (line) {
            j["line"] = *line;
        }
        putMeta(j, meta);
        return j;
    }

    ToolCallLocation ToolCallLocation::fromJson(const json& j) {
        ToolCallLocation out;
        out.path = getString(j, "path");
        out.line = getOptInt(j, "line");
        out.meta = getMeta(j);
        return out;
    }

    std::string contentBlockText(const json& block) {
        if (!block.is_object()) {
            return "";
        }
        const std::string type = getString(block, "type");
        if (type == "text") {
            return getString(block, "text");
        }
        if (type == "resource") {
            return getString(getObject(block, "resource"), "text");
        }
        if (type == "resource_link") {
            return getString(block, "uri");
        }
        return "";
    }

    std::string ToolCall::contentText() const {
        std::string out;
        if (!content.is_array()) {
            return out;
        }
        for (const auto& item : content) {
            const std::string type = getString(item, "type");
            if (type == "content") {
                out += contentBlockText(getObject(item, "content"));
            } else if (type == "diff") {
                out += "diff: " + getString(item, "path");
            } else if (type == "terminal") {
                out += "[terminal output]";
            }
            if (!out.empty() && out.back() != '\n') {
                out += "\n";
            }
        }
        return out;
    }

    std::vector<ToolCallLocation> ToolCall::locationList() const {
        std::vector<ToolCallLocation> out;
        if (locations.is_array()) {
            for (const auto& l : locations) {
                if (l.is_object()) {
                    out.push_back(ToolCallLocation::fromJson(l));
                }
            }
        }
        return out;
    }

    json ToolCall::toJson() const {
        json j{{"toolCallId", id}};
        putString(j, "title", title);
        putString(j, "kind", kind);
        putString(j, "status", status);
        if (content.is_array()) {
            j["content"] = content;
        }
        if (locations.is_array()) {
            j["locations"] = locations;
        }
        putJson(j, "rawInput", rawInput);
        putJson(j, "rawOutput", rawOutput);
        putMeta(j, meta);
        return j;
    }

    ToolCall ToolCall::fromJson(const json& j) {
        ToolCall tc;
        tc.id = getString(j, "toolCallId");
        tc.title = getString(j, "title");
        tc.kind = getString(j, "kind");
        tc.status = getString(j, "status");
        tc.content = getArray(j, "content");
        tc.locations = getArray(j, "locations");
        tc.rawInput = j.is_object() ? j.value("rawInput", json()) : json();
        tc.rawOutput = j.is_object() ? j.value("rawOutput", json()) : json();
        tc.meta = getMeta(j);
        return tc;
    }

    json PlanEntry::toJson() const {
        json j{{"content", content}, {"priority", priority}, {"status", status}};
        putMeta(j, meta);
        return j;
    }

    PlanEntry PlanEntry::fromJson(const json& j) {
        PlanEntry out;
        out.content = getString(j, "content");
        out.priority = getString(j, "priority");
        out.status = getString(j, "status");
        out.meta = getMeta(j);
        return out;
    }

    json PermissionOption::toJson() const {
        json j{{"optionId", optionId}, {"name", name}, {"kind", kind}};
        putMeta(j, meta);
        return j;
    }

    PermissionOption PermissionOption::fromJson(const json& j) {
        PermissionOption out;
        out.optionId = getString(j, "optionId");
        out.name = getString(j, "name");
        out.kind = getString(j, "kind");
        out.meta = getMeta(j);
        return out;
    }

    json AvailableCommand::toJson() const {
        json j{{"name", name}, {"description", description}};
        if (!inputHint.empty()) {
            j["input"] = {{"hint", inputHint}};
        }
        putMeta(j, meta);
        return j;
    }

    AvailableCommand AvailableCommand::fromJson(const json& j) {
        AvailableCommand out;
        out.name = getString(j, "name");
        out.description = getString(j, "description");
        out.inputHint = getString(getObject(j, "input"), "hint");
        out.meta = getMeta(j);
        return out;
    }

    json ConfigOptionValue::toJson() const {
        json j{{"value", value}, {"name", name}};
        putString(j, "description", description);
        putMeta(j, meta);
        return j;
    }

    ConfigOptionValue ConfigOptionValue::fromJson(const json& j) {
        ConfigOptionValue out;
        out.value = getString(j, "value");
        out.name = getString(j, "name");
        out.description = getString(j, "description");
        out.meta = getMeta(j);
        return out;
    }

    json ConfigOption::toJson() const {
        json j{{"id", id}, {"name", name}, {"type", type}};
        putString(j, "description", description);
        putString(j, "category", category);
        putJson(j, "currentValue", currentValue);
        if (type == "select") {
            j["options"] = rawOptions.is_array() ? rawOptions : toArray(options);
        }
        putMeta(j, meta);
        return j;
    }

    ConfigOption ConfigOption::fromJson(const json& raw) {
        ConfigOption option;
        option.id = getString(raw, "id");
        option.name = getString(raw, "name");
        option.description = getString(raw, "description");
        option.category = getString(raw, "category");
        option.type = getString(raw, "type");
        option.currentValue = raw.is_object() ? raw.value("currentValue", json()) : json();
        option.rawOptions = getArray(raw, "options");
        option.meta = getMeta(raw);
        // ungrouped entries have a value; grouped ones nest their options
        for (const auto& entry : option.rawOptions) {
            if (entry.contains("options") && entry["options"].is_array()) {
                for (const auto& rawValue : entry["options"]) {
                    ConfigOptionValue value = ConfigOptionValue::fromJson(rawValue);
                    if (!value.value.empty()) {
                        option.options.push_back(std::move(value));
                    }
                }
                continue;
            }
            ConfigOptionValue value = ConfigOptionValue::fromJson(entry);
            if (!value.value.empty()) {
                option.options.push_back(std::move(value));
            }
        }
        return option;
    }

    std::vector<ConfigOption> configOptionsFromJson(const json& j) {
        const json rawOptions = j.is_array() ? j : getArray(j, "configOptions");
        std::vector<ConfigOption> out;
        for (const auto& raw : rawOptions) {
            ConfigOption option = ConfigOption::fromJson(raw);
            if (!option.id.empty()) {
                out.push_back(std::move(option));
            }
        }
        return out;
    }

    json configOptionsToJson(const std::vector<ConfigOption>& options) {
        return toArray(options);
    }

    json SessionMode::toJson() const {
        json j{{"id", id}, {"name", name}};
        putString(j, "description", description);
        putMeta(j, meta);
        return j;
    }

    SessionMode SessionMode::fromJson(const json& j) {
        SessionMode out;
        out.id = getString(j, "id");
        out.name = getString(j, "name");
        out.description = getString(j, "description");
        out.meta = getMeta(j);
        return out;
    }

    json SessionModeState::toJson() const {
        json j{{"currentModeId", currentModeId}, {"availableModes", toArray(availableModes)}};
        putMeta(j, meta);
        return j;
    }

    SessionModeState SessionModeState::fromJson(const json& j) {
        SessionModeState out;
        out.currentModeId = getString(j, "currentModeId");
        out.availableModes = fromArray<SessionMode>(j, "availableModes");
        out.meta = getMeta(j);
        return out;
    }

    json SessionInfo::toJson() const {
        json j{{"sessionId", sessionId}, {"cwd", cwd}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        putString(j, "title", title);
        putString(j, "updatedAt", updatedAt);
        putMeta(j, meta);
        return j;
    }

    SessionInfo SessionInfo::fromJson(const json& j) {
        SessionInfo out;
        out.sessionId = getString(j, "sessionId");
        out.cwd = getString(j, "cwd");
        out.additionalDirectories = getStrings(j, "additionalDirectories");
        out.title = getString(j, "title");
        out.updatedAt = getString(j, "updatedAt");
        out.meta = getMeta(j);
        return out;
    }

    json TerminalExitStatus::toJson() const {
        json j = json::object();
        if (exitCode) {
            j["exitCode"] = *exitCode;
        }
        putString(j, "signal", signal);
        putMeta(j, meta);
        return j;
    }

    TerminalExitStatus TerminalExitStatus::fromJson(const json& j) {
        TerminalExitStatus out;
        out.exitCode = getOptInt(j, "exitCode");
        out.signal = getString(j, "signal");
        out.meta = getMeta(j);
        return out;
    }

    // ------------------------------------------------------ client → agent

    json InitializeRequest::toJson() const {
        json j{{"protocolVersion", protocolVersion},
               {"clientCapabilities", clientCapabilities.toJson()}};
        if (!clientInfo.name.empty()) {
            j["clientInfo"] = clientInfo.toJson();
        }
        putMeta(j, meta);
        return j;
    }

    InitializeRequest InitializeRequest::fromJson(const json& j) {
        InitializeRequest out;
        out.protocolVersion = getInt(j, "protocolVersion", kProtocolVersion);
        out.clientCapabilities = ClientCapabilities::fromJson(getObject(j, "clientCapabilities"));
        out.clientInfo = Implementation::fromJson(getObject(j, "clientInfo"));
        out.meta = getMeta(j);
        return out;
    }

    json InitializeResponse::toJson() const {
        json j{{"protocolVersion", protocolVersion},
               {"agentCapabilities", agentCapabilities.toJson()},
               {"authMethods", toArray(authMethods)}};
        if (!agentInfo.name.empty()) {
            j["agentInfo"] = agentInfo.toJson();
        }
        putMeta(j, meta);
        return j;
    }

    InitializeResponse InitializeResponse::fromJson(const json& j) {
        InitializeResponse out;
        out.raw = j;
        out.protocolVersion = getInt(j, "protocolVersion");
        out.agentCapabilities = AgentCapabilities::fromJson(getObject(j, "agentCapabilities"));
        out.authMethods = fromArray<AuthMethod>(j, "authMethods");
        out.agentInfo = Implementation::fromJson(getObject(j, "agentInfo"));
        out.meta = getMeta(j);
        return out;
    }

    json AuthenticateRequest::toJson() const {
        json j{{"methodId", methodId}};
        putMeta(j, meta);
        return j;
    }

    AuthenticateRequest AuthenticateRequest::fromJson(const json& j) {
        return {getString(j, "methodId"), getMeta(j)};
    }

    json AuthenticateResponse::toJson() const {
        return metaOnly(meta);
    }

    AuthenticateResponse AuthenticateResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json NewSessionRequest::toJson() const {
        json j{{"cwd", cwd}, {"mcpServers", mcpServers.is_array() ? mcpServers : json::array()}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        putMeta(j, meta);
        return j;
    }

    NewSessionRequest NewSessionRequest::fromJson(const json& j) {
        NewSessionRequest out;
        out.cwd = getString(j, "cwd");
        out.additionalDirectories = getStrings(j, "additionalDirectories");
        out.mcpServers = getArray(j, "mcpServers");
        out.meta = getMeta(j);
        return out;
    }

    json NewSessionResponse::toJson() const {
        json j{{"sessionId", sessionId}};
        if (!modes.empty()) {
            j["modes"] = modes.toJson();
        }
        if (!configOptions.empty()) {
            j["configOptions"] = toArray(configOptions);
        }
        putMeta(j, meta);
        return j;
    }

    NewSessionResponse NewSessionResponse::fromJson(const json& j) {
        NewSessionResponse out;
        out.sessionId = getString(j, "sessionId");
        out.modes = SessionModeState::fromJson(getObject(j, "modes"));
        out.configOptions = configOptionsFromJson(j);
        out.meta = getMeta(j);
        return out;
    }

    json LoadSessionRequest::toJson() const {
        json j{{"sessionId", sessionId},
               {"cwd", cwd},
               {"mcpServers", mcpServers.is_array() ? mcpServers : json::array()}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        putMeta(j, meta);
        return j;
    }

    LoadSessionRequest LoadSessionRequest::fromJson(const json& j) {
        LoadSessionRequest out;
        out.sessionId = getString(j, "sessionId");
        out.cwd = getString(j, "cwd");
        out.additionalDirectories = getStrings(j, "additionalDirectories");
        out.mcpServers = getArray(j, "mcpServers");
        out.meta = getMeta(j);
        return out;
    }

    json LoadSessionResponse::toJson() const {
        json j = json::object();
        if (!modes.empty()) {
            j["modes"] = modes.toJson();
        }
        if (!configOptions.empty()) {
            j["configOptions"] = toArray(configOptions);
        }
        putMeta(j, meta);
        return j;
    }

    LoadSessionResponse LoadSessionResponse::fromJson(const json& j) {
        LoadSessionResponse out;
        out.modes = SessionModeState::fromJson(getObject(j, "modes"));
        out.configOptions = configOptionsFromJson(j);
        out.meta = getMeta(j);
        return out;
    }

    json SetSessionModeRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"modeId", modeId}};
        putMeta(j, meta);
        return j;
    }

    SetSessionModeRequest SetSessionModeRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "modeId"), getMeta(j)};
    }

    json SetSessionModeResponse::toJson() const {
        return metaOnly(meta);
    }

    SetSessionModeResponse SetSessionModeResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json SetSessionConfigOptionRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"configId", configId}, {"value", value}};
        if (value.is_boolean()) {
            j["type"] = "boolean";
        }
        putMeta(j, meta);
        return j;
    }

    SetSessionConfigOptionRequest SetSessionConfigOptionRequest::fromJson(const json& j) {
        SetSessionConfigOptionRequest out;
        out.sessionId = getString(j, "sessionId");
        out.configId = getString(j, "configId");
        out.value = j.is_object() ? j.value("value", json()) : json();
        out.meta = getMeta(j);
        return out;
    }

    json SetSessionConfigOptionResponse::toJson() const {
        json j{{"configOptions", toArray(configOptions)}};
        putMeta(j, meta);
        return j;
    }

    SetSessionConfigOptionResponse SetSessionConfigOptionResponse::fromJson(const json& j) {
        return {configOptionsFromJson(j), getMeta(j)};
    }

    json PromptRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"prompt", prompt.is_array() ? prompt : json::array()}};
        putMeta(j, meta);
        return j;
    }

    PromptRequest PromptRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getArray(j, "prompt"), getMeta(j)};
    }

    json PromptResponse::toJson() const {
        json j{{"stopReason", stopReason}};
        putJson(j, "usage", usage);
        putMeta(j, meta);
        return j;
    }

    PromptResponse PromptResponse::fromJson(const json& j) {
        PromptResponse out;
        out.stopReason = getString(j, "stopReason");
        out.usage = j.is_object() ? j.value("usage", json()) : json();
        out.meta = getMeta(j);
        return out;
    }

    json CancelNotification::toJson() const {
        json j{{"sessionId", sessionId}};
        putMeta(j, meta);
        return j;
    }

    CancelNotification CancelNotification::fromJson(const json& j) {
        return {getString(j, "sessionId"), getMeta(j)};
    }

    json ListSessionsRequest::toJson() const {
        json j = json::object();
        putString(j, "cwd", cwd);
        putString(j, "cursor", cursor);
        putMeta(j, meta);
        return j;
    }

    ListSessionsRequest ListSessionsRequest::fromJson(const json& j) {
        return {getString(j, "cwd"), getString(j, "cursor"), getMeta(j)};
    }

    json ListSessionsResponse::toJson() const {
        json j{{"sessions", toArray(sessions)}};
        putString(j, "nextCursor", nextCursor);
        putMeta(j, meta);
        return j;
    }

    ListSessionsResponse ListSessionsResponse::fromJson(const json& j) {
        return {fromArray<SessionInfo>(j, "sessions"), getString(j, "nextCursor"), getMeta(j)};
    }

    json DeleteSessionRequest::toJson() const {
        json j{{"sessionId", sessionId}};
        putMeta(j, meta);
        return j;
    }

    DeleteSessionRequest DeleteSessionRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getMeta(j)};
    }

    json DeleteSessionResponse::toJson() const {
        return metaOnly(meta);
    }

    DeleteSessionResponse DeleteSessionResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json ResumeSessionRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"cwd", cwd}};
        putStrings(j, "additionalDirectories", additionalDirectories);
        if (mcpServers.is_array() && !mcpServers.empty()) {
            j["mcpServers"] = mcpServers;
        }
        putMeta(j, meta);
        return j;
    }

    ResumeSessionRequest ResumeSessionRequest::fromJson(const json& j) {
        ResumeSessionRequest out;
        out.sessionId = getString(j, "sessionId");
        out.cwd = getString(j, "cwd");
        out.additionalDirectories = getStrings(j, "additionalDirectories");
        out.mcpServers = getArray(j, "mcpServers");
        out.meta = getMeta(j);
        return out;
    }

    json ResumeSessionResponse::toJson() const {
        json j = json::object();
        if (!modes.empty()) {
            j["modes"] = modes.toJson();
        }
        if (!configOptions.empty()) {
            j["configOptions"] = toArray(configOptions);
        }
        putMeta(j, meta);
        return j;
    }

    ResumeSessionResponse ResumeSessionResponse::fromJson(const json& j) {
        ResumeSessionResponse out;
        out.modes = SessionModeState::fromJson(getObject(j, "modes"));
        out.configOptions = configOptionsFromJson(j);
        out.meta = getMeta(j);
        return out;
    }

    json CloseSessionRequest::toJson() const {
        json j{{"sessionId", sessionId}};
        putMeta(j, meta);
        return j;
    }

    CloseSessionRequest CloseSessionRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getMeta(j)};
    }

    json CloseSessionResponse::toJson() const {
        return metaOnly(meta);
    }

    CloseSessionResponse CloseSessionResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json LogoutRequest::toJson() const {
        return metaOnly(meta);
    }

    LogoutRequest LogoutRequest::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json LogoutResponse::toJson() const {
        return metaOnly(meta);
    }

    LogoutResponse LogoutResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    // ------------------------------------------------------ agent → client

    json RequestPermissionRequest::toJson() const {
        json j{{"sessionId", sessionId},
               {"toolCall", toolCall.toJson()},
               {"options", toArray(options)}};
        putMeta(j, meta);
        return j;
    }

    RequestPermissionRequest RequestPermissionRequest::fromJson(const json& j) {
        RequestPermissionRequest out;
        out.sessionId = getString(j, "sessionId");
        out.toolCall = ToolCall::fromJson(getObject(j, "toolCall"));
        out.options = fromArray<PermissionOption>(j, "options");
        out.meta = getMeta(j);
        return out;
    }

    RequestPermissionResponse RequestPermissionResponse::selected(const std::string& optionId) {
        RequestPermissionResponse r;
        r.outcome = "selected";
        r.optionId = optionId;
        return r;
    }

    RequestPermissionResponse RequestPermissionResponse::cancelled() {
        RequestPermissionResponse r;
        r.outcome = "cancelled";
        return r;
    }

    json RequestPermissionResponse::toJson() const {
        json outcomeJson{{"outcome", outcome}};
        if (outcome == "selected") {
            outcomeJson["optionId"] = optionId;
        }
        json j{{"outcome", outcomeJson}};
        putMeta(j, meta);
        return j;
    }

    RequestPermissionResponse RequestPermissionResponse::fromJson(const json& j) {
        RequestPermissionResponse out;
        const json o = getObject(j, "outcome");
        out.outcome = getString(o, "outcome");
        out.optionId = getString(o, "optionId");
        out.meta = getMeta(j);
        return out;
    }

    json WriteTextFileRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"path", path}, {"content", content}};
        putMeta(j, meta);
        return j;
    }

    WriteTextFileRequest WriteTextFileRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "path"), getString(j, "content"),
                getMeta(j)};
    }

    json WriteTextFileResponse::toJson() const {
        return metaOnly(meta);
    }

    WriteTextFileResponse WriteTextFileResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json ReadTextFileRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"path", path}};
        if (line) {
            j["line"] = *line;
        }
        if (limit) {
            j["limit"] = *limit;
        }
        putMeta(j, meta);
        return j;
    }

    ReadTextFileRequest ReadTextFileRequest::fromJson(const json& j) {
        ReadTextFileRequest out;
        out.sessionId = getString(j, "sessionId");
        out.path = getString(j, "path");
        out.line = getOptInt(j, "line");
        out.limit = getOptInt(j, "limit");
        out.meta = getMeta(j);
        return out;
    }

    json ReadTextFileResponse::toJson() const {
        json j{{"content", content}};
        putMeta(j, meta);
        return j;
    }

    ReadTextFileResponse ReadTextFileResponse::fromJson(const json& j) {
        return {getString(j, "content"), getMeta(j)};
    }

    json CreateTerminalRequest::toJson() const {
        json j{{"sessionId", sessionId}, {"command", command}};
        putStrings(j, "args", args);
        if (!env.empty()) {
            j["env"] = toArray(env);
        }
        putString(j, "cwd", cwd);
        if (outputByteLimit) {
            j["outputByteLimit"] = *outputByteLimit;
        }
        putMeta(j, meta);
        return j;
    }

    CreateTerminalRequest CreateTerminalRequest::fromJson(const json& j) {
        CreateTerminalRequest out;
        out.sessionId = getString(j, "sessionId");
        out.command = getString(j, "command");
        out.args = getStrings(j, "args");
        out.env = fromArray<EnvVariable>(j, "env");
        out.cwd = getString(j, "cwd");
        if (j.is_object() && j.contains("outputByteLimit") &&
            j["outputByteLimit"].is_number_integer()) {
            out.outputByteLimit = j["outputByteLimit"].get<long long>();
        }
        out.meta = getMeta(j);
        return out;
    }

    json CreateTerminalResponse::toJson() const {
        json j{{"terminalId", terminalId}};
        putMeta(j, meta);
        return j;
    }

    CreateTerminalResponse CreateTerminalResponse::fromJson(const json& j) {
        return {getString(j, "terminalId"), getMeta(j)};
    }

    json TerminalOutputRequest::toJson() const {
        return terminalRef(sessionId, terminalId, meta);
    }

    TerminalOutputRequest TerminalOutputRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "terminalId"), getMeta(j)};
    }

    json TerminalOutputResponse::toJson() const {
        json j{{"output", output}, {"truncated", truncated}};
        if (exitStatus) {
            j["exitStatus"] = exitStatus->toJson();
        }
        putMeta(j, meta);
        return j;
    }

    TerminalOutputResponse TerminalOutputResponse::fromJson(const json& j) {
        TerminalOutputResponse out;
        out.output = getString(j, "output");
        out.truncated = getBool(j, "truncated");
        if (j.is_object() && j.contains("exitStatus") && j["exitStatus"].is_object()) {
            out.exitStatus = TerminalExitStatus::fromJson(j["exitStatus"]);
        }
        out.meta = getMeta(j);
        return out;
    }

    json ReleaseTerminalRequest::toJson() const {
        return terminalRef(sessionId, terminalId, meta);
    }

    ReleaseTerminalRequest ReleaseTerminalRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "terminalId"), getMeta(j)};
    }

    json ReleaseTerminalResponse::toJson() const {
        return metaOnly(meta);
    }

    ReleaseTerminalResponse ReleaseTerminalResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json WaitForTerminalExitRequest::toJson() const {
        return terminalRef(sessionId, terminalId, meta);
    }

    WaitForTerminalExitRequest WaitForTerminalExitRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "terminalId"), getMeta(j)};
    }

    json WaitForTerminalExitResponse::toJson() const {
        return TerminalExitStatus::toJson();
    }

    WaitForTerminalExitResponse WaitForTerminalExitResponse::fromJson(const json& j) {
        WaitForTerminalExitResponse out;
        static_cast<TerminalExitStatus&>(out) = TerminalExitStatus::fromJson(j);
        return out;
    }

    json KillTerminalRequest::toJson() const {
        return terminalRef(sessionId, terminalId, meta);
    }

    KillTerminalRequest KillTerminalRequest::fromJson(const json& j) {
        return {getString(j, "sessionId"), getString(j, "terminalId"), getMeta(j)};
    }

    json KillTerminalResponse::toJson() const {
        return metaOnly(meta);
    }

    KillTerminalResponse KillTerminalResponse::fromJson(const json& j) {
        return {getMeta(j)};
    }

    json CreateElicitationRequest::toJson() const {
        json j{{"message", message}, {"mode", mode}};
        if (!requestId.is_null()) {
            j["requestId"] = requestId;
        } else {
            j["sessionId"] = sessionId;
            putString(j, "toolCallId", toolCallId);
        }
        putJson(j, "requestedSchema", requestedSchema);
        putString(j, "elicitationId", elicitationId);
        putString(j, "url", url);
        putMeta(j, meta);
        return j;
    }

    CreateElicitationRequest CreateElicitationRequest::fromJson(const json& j) {
        CreateElicitationRequest out;
        out.message = getString(j, "message");
        out.mode = getString(j, "mode");
        out.sessionId = getString(j, "sessionId");
        out.toolCallId = getString(j, "toolCallId");
        out.requestId = j.is_object() ? j.value("requestId", json()) : json();
        out.requestedSchema = j.is_object() ? j.value("requestedSchema", json()) : json();
        out.elicitationId = getString(j, "elicitationId");
        out.url = getString(j, "url");
        out.meta = getMeta(j);
        return out;
    }

    json CreateElicitationResponse::toJson() const {
        json j{{"action", action}};
        if (action == "accept") {
            j["content"] = content.is_object() ? content : json::object();
        }
        putMeta(j, meta);
        return j;
    }

    CreateElicitationResponse CreateElicitationResponse::fromJson(const json& j) {
        CreateElicitationResponse out;
        out.action = getString(j, "action");
        out.content = getObject(j, "content");
        out.meta = getMeta(j);
        return out;
    }

    json CompleteElicitationNotification::toJson() const {
        json j{{"elicitationId", elicitationId}};
        putMeta(j, meta);
        return j;
    }

    CompleteElicitationNotification CompleteElicitationNotification::fromJson(const json& j) {
        return {getString(j, "elicitationId"), getMeta(j)};
    }

    // ------------------------------------------------------ session/update

    namespace {
        const char* kindName(SessionUpdate::Kind kind) {
            using K = SessionUpdate::Kind;
            switch (kind) {
            case K::UserMessageChunk:
                return "user_message_chunk";
            case K::AgentMessageChunk:
                return "agent_message_chunk";
            case K::AgentThoughtChunk:
                return "agent_thought_chunk";
            case K::ToolCall:
                return "tool_call";
            case K::ToolCallUpdate:
                return "tool_call_update";
            case K::Plan:
                return "plan";
            case K::AvailableCommandsUpdate:
                return "available_commands_update";
            case K::CurrentModeUpdate:
                return "current_mode_update";
            case K::ConfigOptionsUpdate:
                return "config_option_update";
            case K::SessionInfoUpdate:
                return "session_info_update";
            case K::UsageUpdate:
                return "usage_update";
            case K::Unknown:
                break;
            }
            return "";
        }

        SessionUpdate chunk(SessionUpdate::Kind kind, const std::string& text) {
            SessionUpdate u;
            u.kind = kind;
            u.text = text;
            u.content = textBlock(text);
            return u;
        }
    } // namespace

    SessionUpdate SessionUpdate::fromJson(const json& j) {
        SessionUpdate u;
        u.raw = j;
        u.meta = getMeta(j);
        const std::string kind = getString(j, "sessionUpdate");
        if (kind == "user_message_chunk" || kind == "agent_message_chunk" ||
            kind == "agent_thought_chunk") {
            u.kind = kind == "user_message_chunk"    ? Kind::UserMessageChunk
                     : kind == "agent_message_chunk" ? Kind::AgentMessageChunk
                                                     : Kind::AgentThoughtChunk;
            u.content = getObject(j, "content");
            u.text = contentBlockText(u.content);
            u.messageId = getString(j, "messageId");
        } else if (kind == "tool_call" || kind == "tool_call_update") {
            u.kind = kind == "tool_call" ? Kind::ToolCall : Kind::ToolCallUpdate;
            u.toolCall = ToolCall::fromJson(j);
        } else if (kind == "plan") {
            u.kind = Kind::Plan;
            u.plan = fromArray<PlanEntry>(j, "entries");
        } else if (kind == "available_commands_update") {
            u.kind = Kind::AvailableCommandsUpdate;
            for (const auto& cmd : getArray(j, "availableCommands")) {
                AvailableCommand out = AvailableCommand::fromJson(cmd);
                if (!out.name.empty()) {
                    u.commands.push_back(std::move(out));
                }
            }
        } else if (kind == "current_mode_update") {
            u.kind = Kind::CurrentModeUpdate;
            u.modeId = getString(j, "currentModeId");
        } else if (kind == "config_option_update") {
            u.kind = Kind::ConfigOptionsUpdate;
            u.configOptions = configOptionsFromJson(j);
        } else if (kind == "session_info_update") {
            u.kind = Kind::SessionInfoUpdate;
            u.title = getString(j, "title");
            u.updatedAt = getString(j, "updatedAt");
        } else if (kind == "usage_update") {
            u.kind = Kind::UsageUpdate;
            if (j.contains("used") && j["used"].is_number_integer()) {
                u.used = j["used"].get<long long>();
            }
            if (j.contains("size") && j["size"].is_number_integer()) {
                u.size = j["size"].get<long long>();
            }
            u.cost = j.value("cost", json());
        }
        return u;
    }

    json SessionUpdate::toJson() const {
        json j;
        switch (kind) {
        case Kind::UserMessageChunk:
        case Kind::AgentMessageChunk:
        case Kind::AgentThoughtChunk:
            j["content"] = content.is_object() ? content : textBlock(text);
            putString(j, "messageId", messageId);
            break;
        case Kind::ToolCall:
        case Kind::ToolCallUpdate:
            j = toolCall.toJson();
            break;
        case Kind::Plan:
            j["entries"] = toArray(plan);
            break;
        case Kind::AvailableCommandsUpdate:
            j["availableCommands"] = toArray(commands);
            break;
        case Kind::CurrentModeUpdate:
            j["currentModeId"] = modeId;
            break;
        case Kind::ConfigOptionsUpdate:
            j["configOptions"] = toArray(configOptions);
            break;
        case Kind::SessionInfoUpdate:
            putString(j, "title", title);
            putString(j, "updatedAt", updatedAt);
            break;
        case Kind::UsageUpdate:
            j["used"] = used;
            j["size"] = size;
            putJson(j, "cost", cost);
            break;
        case Kind::Unknown:
            j = raw.is_object() ? raw : json::object();
            break;
        }
        if (kind != Kind::Unknown) {
            j["sessionUpdate"] = kindName(kind);
        }
        putMeta(j, meta);
        return j;
    }

    SessionUpdate SessionUpdate::userMessageChunk(const std::string& text) {
        return chunk(Kind::UserMessageChunk, text);
    }
    SessionUpdate SessionUpdate::agentMessageChunk(const std::string& text) {
        return chunk(Kind::AgentMessageChunk, text);
    }
    SessionUpdate SessionUpdate::agentThoughtChunk(const std::string& text) {
        return chunk(Kind::AgentThoughtChunk, text);
    }
    SessionUpdate SessionUpdate::toolCallStarted(ToolCall call) {
        SessionUpdate u;
        u.kind = Kind::ToolCall;
        u.toolCall = std::move(call);
        return u;
    }
    SessionUpdate SessionUpdate::toolCallUpdated(ToolCall call) {
        SessionUpdate u;
        u.kind = Kind::ToolCallUpdate;
        u.toolCall = std::move(call);
        return u;
    }
    SessionUpdate SessionUpdate::planUpdate(std::vector<PlanEntry> entries) {
        SessionUpdate u;
        u.kind = Kind::Plan;
        u.plan = std::move(entries);
        return u;
    }
    SessionUpdate SessionUpdate::availableCommands(std::vector<AvailableCommand> commands) {
        SessionUpdate u;
        u.kind = Kind::AvailableCommandsUpdate;
        u.commands = std::move(commands);
        return u;
    }
    SessionUpdate SessionUpdate::currentMode(const std::string& modeId) {
        SessionUpdate u;
        u.kind = Kind::CurrentModeUpdate;
        u.modeId = modeId;
        return u;
    }
    SessionUpdate SessionUpdate::configOptionsUpdate(std::vector<ConfigOption> options) {
        SessionUpdate u;
        u.kind = Kind::ConfigOptionsUpdate;
        u.configOptions = std::move(options);
        return u;
    }

    json SessionNotification::toJson() const {
        json j{{"sessionId", sessionId}, {"update", update.toJson()}};
        putMeta(j, meta);
        return j;
    }

    SessionNotification SessionNotification::fromJson(const json& j) {
        SessionNotification n;
        n.sessionId = getString(j, "sessionId");
        n.update = SessionUpdate::fromJson(getObject(j, "update"));
        n.meta = getMeta(j);
        return n;
    }

    // ------------------------------------------------------ content blocks

    json textBlock(const std::string& text) {
        return {{"type", "text"}, {"text", text}};
    }

    json resourceBlock(const std::string& uri, const std::string& mimeType,
                       const std::string& text) {
        return {{"type", "resource"},
                {"resource", {{"uri", uri}, {"mimeType", mimeType}, {"text", text}}}};
    }

    json resourceLinkBlock(const std::string& uri, const std::string& name) {
        return {{"type", "resource_link"}, {"uri", uri}, {"name", name}};
    }

} // namespace acp
