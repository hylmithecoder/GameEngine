#pragma once

#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Agent Client Protocol v1 types (https://agentclientprotocol.com), one
// Request/Response pair per method in both directions, mirroring the official
// Rust crate's schema::v1. Enums are strings, content blocks are json, and every
// struct carries `meta` for the `_meta` passthrough. Parsing is null-safe:
// agents send explicit nulls for optional fields.
namespace acp {

    using json = nlohmann::json;

    inline std::string getString(const json& j, const char* key) {
        if (!j.is_object())
            return "";
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
    }
    inline int getInt(const json& j, const char* key, int fallback = 0) {
        if (!j.is_object())
            return fallback;
        const auto it = j.find(key);
        return it != j.end() && it->is_number_integer() ? it->get<int>() : fallback;
    }
    inline bool getBool(const json& j, const char* key, bool fallback = false) {
        if (!j.is_object())
            return fallback;
        const auto it = j.find(key);
        return it != j.end() && it->is_boolean() ? it->get<bool>() : fallback;
    }
    // object/array child, or an empty one of the given kind when missing/null
    inline json getObject(const json& j, const char* key) {
        if (!j.is_object())
            return json::object();
        const auto it = j.find(key);
        return it != j.end() && it->is_object() ? *it : json::object();
    }
    inline json getArray(const json& j, const char* key) {
        if (!j.is_object())
            return json::array();
        const auto it = j.find(key);
        return it != j.end() && it->is_array() ? *it : json::array();
    }
    inline std::vector<std::string> getStrings(const json& j, const char* key) {
        std::vector<std::string> out;
        for (const auto& s : getArray(j, key)) {
            if (s.is_string())
                out.push_back(s.get<std::string>());
        }
        return out;
    }
    // _meta passthrough
    inline json getMeta(const json& j) {
        return getObject(j, "_meta");
    }
    inline void putMeta(json& j, const json& meta) {
        if (meta.is_object() && !meta.empty())
            j["_meta"] = meta;
    }

    constexpr int kProtocolVersion = 1;

    // json-rpc error codes used by the schema
    namespace ErrorCode {
        constexpr int ParseError = -32700;
        constexpr int InvalidRequest = -32600;
        constexpr int MethodNotFound = -32601;
        constexpr int InvalidParams = -32602;
        constexpr int InternalError = -32603;
        constexpr int RequestCancelled = -32800;
        constexpr int AuthRequired = -32000;
        constexpr int ResourceNotFound = -32002;
    } // namespace ErrorCode

    struct RpcError {
        int code = 0;
        std::string message;
        json data;

        [[nodiscard]] std::string describe() const;
        [[nodiscard]] json toJson() const;
        static RpcError fromJson(const json& j);
    };

    // outcome of a request
    struct Response {
        json result;
        std::optional<RpcError> error;

        [[nodiscard]] bool ok() const {
            return !error.has_value();
        }
    };

    // ------------------------------------------------------------ shared

    struct Implementation {
        std::string name;
        std::string title;
        std::string version;
        json meta;

        [[nodiscard]] json toJson() const;
        static Implementation fromJson(const json& j);
    };

    struct EnvVariable {
        std::string name;
        std::string value;
        json meta;

        [[nodiscard]] json toJson() const;
        static EnvVariable fromJson(const json& j);
    };

    // what the client advertises in `initialize`
    struct ClientCapabilities {
        bool readTextFile = false;
        bool writeTextFile = false;
        bool terminal = false;
        bool authTerminal = false; // auth.terminal
        json session;              // ClientSessionCapabilities, as sent
        json elicitation;          // ElicitationCapabilities, as sent
        json meta;

        [[nodiscard]] json toJson() const;
        static ClientCapabilities fromJson(const json& j);
    };

    // terminal methods carry args/env; agent methods only id/name
    struct AuthMethod {
        std::string id;
        std::string name;
        std::string description;
        std::string type; // "terminal" or empty (agent)
        std::vector<std::string> args;
        std::vector<std::pair<std::string, std::string>> env;
        json meta;

        [[nodiscard]] json toJson() const;
        static AuthMethod fromJson(const json& j);
    };

    struct AgentCapabilities {
        bool loadSession = false;
        bool promptImage = false;
        bool promptAudio = false;
        bool promptEmbeddedContext = false;
        bool mcpHttp = false;
        bool mcpSse = false;
        bool sessionList = false;
        bool sessionDelete = false;
        bool sessionResume = false;
        bool sessionClose = false;
        bool sessionAdditionalDirectories = false;
        bool authLogout = false;
        json raw; // full object as sent, for capabilities not lifted above
        json meta;

        [[nodiscard]] json toJson() const;
        static AgentCapabilities fromJson(const json& j);
    };

    // MCP servers handed to the agent in session/new, load and resume
    struct McpServerHttp {
        std::string name;
        std::string url;
        std::vector<std::pair<std::string, std::string>> headers;
        std::string type = "http"; // or "sse"
        json meta;

        [[nodiscard]] json toJson() const;
        static McpServerHttp fromJson(const json& j);
    };

    struct McpServerStdio {
        std::string name;
        std::string command;
        std::vector<std::string> args;
        std::vector<std::pair<std::string, std::string>> env;
        json meta;

        [[nodiscard]] json toJson() const;
        static McpServerStdio fromJson(const json& j);
    };

    struct ToolCallLocation {
        std::string path;
        std::optional<int> line;
        json meta;

        [[nodiscard]] json toJson() const;
        static ToolCallLocation fromJson(const json& j);
    };

    // ToolCall and ToolCallUpdate share this; an update leaves unset fields empty
    struct ToolCall {
        std::string id;
        std::string title;
        std::string kind;   // read/edit/execute/search/fetch/...
        std::string status; // pending/in_progress/completed/failed
        json content;       // ToolCallContent array as sent
        json locations;     // ToolCallLocation array as sent
        json rawInput;
        json rawOutput;
        json meta;

        // text from every content entry, best effort
        [[nodiscard]] std::string contentText() const;
        [[nodiscard]] std::vector<ToolCallLocation> locationList() const;
        [[nodiscard]] json toJson() const;
        static ToolCall fromJson(const json& j);
    };

    struct PlanEntry {
        std::string content;
        std::string priority; // high/medium/low
        std::string status;   // pending/in_progress/completed
        json meta;

        [[nodiscard]] json toJson() const;
        static PlanEntry fromJson(const json& j);
    };

    struct PermissionOption {
        std::string optionId;
        std::string name;
        std::string kind; // allow_once/allow_always/reject_once/reject_always
        json meta;

        [[nodiscard]] json toJson() const;
        static PermissionOption fromJson(const json& j);
    };

    struct AvailableCommand {
        std::string name;
        std::string description;
        std::string inputHint; // set when the command takes arguments
        json meta;

        [[nodiscard]] json toJson() const;
        static AvailableCommand fromJson(const json& j);
    };

    struct ConfigOptionValue {
        std::string value;
        std::string name;
        std::string description;
        json meta;

        [[nodiscard]] json toJson() const;
        static ConfigOptionValue fromJson(const json& j);
    };

    struct ConfigOption {
        std::string id;
        std::string name;
        std::string description;
        std::string category;                   // mode/model/model_config/thought_level/...
        std::string type;                       // select/boolean
        json currentValue;                      // value id string, or bool
        std::vector<ConfigOptionValue> options; // select: flattened, groups included
        json rawOptions;                        // select: as sent (may be grouped)
        json meta;

        [[nodiscard]] json toJson() const;
        static ConfigOption fromJson(const json& j);
    };

    // parses the configOptions field from a session result or session/update
    std::vector<ConfigOption> configOptionsFromJson(const json& j);
    json configOptionsToJson(const std::vector<ConfigOption>& options);

    struct SessionMode {
        std::string id;
        std::string name;
        std::string description;
        json meta;

        [[nodiscard]] json toJson() const;
        static SessionMode fromJson(const json& j);
    };

    struct SessionModeState {
        std::string currentModeId;
        std::vector<SessionMode> availableModes;
        json meta;

        [[nodiscard]] bool empty() const {
            return currentModeId.empty() && availableModes.empty();
        }
        [[nodiscard]] json toJson() const;
        static SessionModeState fromJson(const json& j);
    };

    struct SessionInfo {
        std::string sessionId;
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        std::string title;
        std::string updatedAt;
        json meta;

        [[nodiscard]] json toJson() const;
        static SessionInfo fromJson(const json& j);
    };

    struct TerminalExitStatus {
        std::optional<int> exitCode;
        std::string signal;
        json meta;

        [[nodiscard]] json toJson() const;
        static TerminalExitStatus fromJson(const json& j);
    };

    // ------------------------------------------------------ client → agent

    struct InitializeRequest {
        int protocolVersion = kProtocolVersion;
        ClientCapabilities clientCapabilities;
        Implementation clientInfo;
        json meta;

        [[nodiscard]] json toJson() const;
        static InitializeRequest fromJson(const json& j);
    };

    struct InitializeResponse {
        int protocolVersion = 0;
        AgentCapabilities agentCapabilities;
        std::vector<AuthMethod> authMethods;
        Implementation agentInfo;
        json raw;
        json meta;

        [[nodiscard]] json toJson() const;
        static InitializeResponse fromJson(const json& j);
    };
    using InitializeResult = InitializeResponse;

    struct AuthenticateRequest {
        std::string methodId;
        json meta;

        [[nodiscard]] json toJson() const;
        static AuthenticateRequest fromJson(const json& j);
    };

    struct AuthenticateResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static AuthenticateResponse fromJson(const json& j);
    };

    struct NewSessionRequest {
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        json mcpServers = json::array(); // McpServer*::toJson() entries
        json meta;

        [[nodiscard]] json toJson() const;
        static NewSessionRequest fromJson(const json& j);
    };

    struct NewSessionResponse {
        std::string sessionId;
        SessionModeState modes;
        std::vector<ConfigOption> configOptions;
        json meta;

        [[nodiscard]] json toJson() const;
        static NewSessionResponse fromJson(const json& j);
    };

    struct LoadSessionRequest {
        std::string sessionId;
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        json mcpServers = json::array();
        json meta;

        [[nodiscard]] json toJson() const;
        static LoadSessionRequest fromJson(const json& j);
    };

    struct LoadSessionResponse {
        SessionModeState modes;
        std::vector<ConfigOption> configOptions;
        json meta;

        [[nodiscard]] json toJson() const;
        static LoadSessionResponse fromJson(const json& j);
    };

    struct SetSessionModeRequest {
        std::string sessionId;
        std::string modeId;
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionModeRequest fromJson(const json& j);
    };

    struct SetSessionModeResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionModeResponse fromJson(const json& j);
    };

    struct SetSessionConfigOptionRequest {
        std::string sessionId;
        std::string configId;
        json value; // value id string, or bool (then type "boolean" goes on the wire)
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionConfigOptionRequest fromJson(const json& j);
    };

    struct SetSessionConfigOptionResponse {
        std::vector<ConfigOption> configOptions;
        json meta;

        [[nodiscard]] json toJson() const;
        static SetSessionConfigOptionResponse fromJson(const json& j);
    };

    struct PromptRequest {
        std::string sessionId;
        json prompt = json::array(); // content blocks
        json meta;

        [[nodiscard]] json toJson() const;
        static PromptRequest fromJson(const json& j);
    };

    struct PromptResponse {
        std::string stopReason; // end_turn/max_tokens/max_turn_requests/refusal/cancelled
        json usage;
        json meta;

        [[nodiscard]] json toJson() const;
        static PromptResponse fromJson(const json& j);
    };

    struct CancelNotification {
        std::string sessionId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CancelNotification fromJson(const json& j);
    };

    struct ListSessionsRequest {
        std::string cwd;
        std::string cursor;
        json meta;

        [[nodiscard]] json toJson() const;
        static ListSessionsRequest fromJson(const json& j);
    };

    struct ListSessionsResponse {
        std::vector<SessionInfo> sessions;
        std::string nextCursor;
        json meta;

        [[nodiscard]] json toJson() const;
        static ListSessionsResponse fromJson(const json& j);
    };

    struct DeleteSessionRequest {
        std::string sessionId;
        json meta;

        [[nodiscard]] json toJson() const;
        static DeleteSessionRequest fromJson(const json& j);
    };

    struct DeleteSessionResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static DeleteSessionResponse fromJson(const json& j);
    };

    struct ResumeSessionRequest {
        std::string sessionId;
        std::string cwd;
        std::vector<std::string> additionalDirectories;
        json mcpServers = json::array();
        json meta;

        [[nodiscard]] json toJson() const;
        static ResumeSessionRequest fromJson(const json& j);
    };

    struct ResumeSessionResponse {
        SessionModeState modes;
        std::vector<ConfigOption> configOptions;
        json meta;

        [[nodiscard]] json toJson() const;
        static ResumeSessionResponse fromJson(const json& j);
    };

    struct CloseSessionRequest {
        std::string sessionId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CloseSessionRequest fromJson(const json& j);
    };

    struct CloseSessionResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static CloseSessionResponse fromJson(const json& j);
    };

    struct LogoutRequest {
        json meta;

        [[nodiscard]] json toJson() const;
        static LogoutRequest fromJson(const json& j);
    };

    struct LogoutResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static LogoutResponse fromJson(const json& j);
    };

    // ------------------------------------------------------ agent → client

    struct RequestPermissionRequest {
        std::string sessionId;
        ToolCall toolCall;
        std::vector<PermissionOption> options;
        json meta;

        [[nodiscard]] json toJson() const;
        static RequestPermissionRequest fromJson(const json& j);
    };

    struct RequestPermissionResponse {
        std::string outcome; // selected/cancelled
        std::string optionId;
        json meta;

        static RequestPermissionResponse selected(const std::string& optionId);
        static RequestPermissionResponse cancelled();
        [[nodiscard]] json toJson() const;
        static RequestPermissionResponse fromJson(const json& j);
    };

    // session/request_permission as delivered to a Client; answer through
    // Connection::respondPermission(rpcId, optionId)
    struct PermissionRequest : RequestPermissionRequest {
        json rpcId;
    };

    struct WriteTextFileRequest {
        std::string sessionId;
        std::string path;
        std::string content;
        json meta;

        [[nodiscard]] json toJson() const;
        static WriteTextFileRequest fromJson(const json& j);
    };

    struct WriteTextFileResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static WriteTextFileResponse fromJson(const json& j);
    };

    struct ReadTextFileRequest {
        std::string sessionId;
        std::string path;
        std::optional<int> line;
        std::optional<int> limit;
        json meta;

        [[nodiscard]] json toJson() const;
        static ReadTextFileRequest fromJson(const json& j);
    };

    struct ReadTextFileResponse {
        std::string content;
        json meta;

        [[nodiscard]] json toJson() const;
        static ReadTextFileResponse fromJson(const json& j);
    };

    struct CreateTerminalRequest {
        std::string sessionId;
        std::string command;
        std::vector<std::string> args;
        std::vector<EnvVariable> env;
        std::string cwd;
        std::optional<long long> outputByteLimit;
        json meta;

        [[nodiscard]] json toJson() const;
        static CreateTerminalRequest fromJson(const json& j);
    };

    struct CreateTerminalResponse {
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CreateTerminalResponse fromJson(const json& j);
    };

    struct TerminalOutputRequest {
        std::string sessionId;
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static TerminalOutputRequest fromJson(const json& j);
    };

    struct TerminalOutputResponse {
        std::string output;
        bool truncated = false;
        std::optional<TerminalExitStatus> exitStatus;
        json meta;

        [[nodiscard]] json toJson() const;
        static TerminalOutputResponse fromJson(const json& j);
    };

    struct ReleaseTerminalRequest {
        std::string sessionId;
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static ReleaseTerminalRequest fromJson(const json& j);
    };

    struct ReleaseTerminalResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static ReleaseTerminalResponse fromJson(const json& j);
    };

    struct WaitForTerminalExitRequest {
        std::string sessionId;
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static WaitForTerminalExitRequest fromJson(const json& j);
    };

    struct WaitForTerminalExitResponse : TerminalExitStatus {
        [[nodiscard]] json toJson() const;
        static WaitForTerminalExitResponse fromJson(const json& j);
    };

    struct KillTerminalRequest {
        std::string sessionId;
        std::string terminalId;
        json meta;

        [[nodiscard]] json toJson() const;
        static KillTerminalRequest fromJson(const json& j);
    };

    struct KillTerminalResponse {
        json meta;

        [[nodiscard]] json toJson() const;
        static KillTerminalResponse fromJson(const json& j);
    };

    // ponytail: elicitation schemas stay raw json; form/url modes differ only in
    // which of requestedSchema / elicitationId+url are set
    struct CreateElicitationRequest {
        std::string message;
        std::string mode; // form/url/other
        std::string sessionId;
        std::string toolCallId;
        json requestId;            // request scope instead of session scope
        json requestedSchema;      // form
        std::string elicitationId; // url
        std::string url;           // url
        json meta;

        [[nodiscard]] json toJson() const;
        static CreateElicitationRequest fromJson(const json& j);
    };

    struct CreateElicitationResponse {
        std::string action; // accept/decline/cancel/other
        json content;       // accept: field values
        json meta;

        [[nodiscard]] json toJson() const;
        static CreateElicitationResponse fromJson(const json& j);
    };

    struct CompleteElicitationNotification {
        std::string elicitationId;
        json meta;

        [[nodiscard]] json toJson() const;
        static CompleteElicitationNotification fromJson(const json& j);
    };

    // one session/update notification
    struct SessionUpdate {
        enum class Kind {
            UserMessageChunk,
            AgentMessageChunk,
            AgentThoughtChunk,
            ToolCall,
            ToolCallUpdate,
            Plan,
            AvailableCommandsUpdate,
            CurrentModeUpdate,
            ConfigOptionsUpdate,
            SessionInfoUpdate,
            UsageUpdate,
            Unknown,
        };
        Kind kind = Kind::Unknown;
        std::string text; // chunk text, best effort
        json content;     // the chunk's content block
        std::string messageId;
        ToolCall toolCall;
        std::vector<PlanEntry> plan;
        std::vector<AvailableCommand> commands;
        std::string modeId;
        std::vector<ConfigOption> configOptions;
        std::string title;     // session_info_update
        std::string updatedAt; // session_info_update
        long long used = 0;    // usage_update
        long long size = 0;
        json cost;
        json meta;
        json raw;

        static SessionUpdate fromJson(const json& j);
        [[nodiscard]] json toJson() const;

        // builders for agents (names avoid clashing with the members above)
        static SessionUpdate userMessageChunk(const std::string& text);
        static SessionUpdate agentMessageChunk(const std::string& text);
        static SessionUpdate agentThoughtChunk(const std::string& text);
        static SessionUpdate toolCallStarted(ToolCall call);
        static SessionUpdate toolCallUpdated(ToolCall call);
        static SessionUpdate planUpdate(std::vector<PlanEntry> entries);
        static SessionUpdate availableCommands(std::vector<AvailableCommand> commands);
        static SessionUpdate currentMode(const std::string& modeId);
        static SessionUpdate configOptionsUpdate(std::vector<ConfigOption> options);
    };

    struct SessionNotification {
        std::string sessionId;
        SessionUpdate update;
        json meta;

        [[nodiscard]] json toJson() const;
        static SessionNotification fromJson(const json& j);
    };

    // content blocks for prompts
    json textBlock(const std::string& text);
    json resourceBlock(const std::string& uri, const std::string& mimeType,
                       const std::string& text);
    json resourceLinkBlock(const std::string& uri, const std::string& name);

    // text carried by a content block, best effort
    std::string contentBlockText(const json& block);

} // namespace acp
