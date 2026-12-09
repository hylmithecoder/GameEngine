#pragma once
// Dynamic (non-hardcoded) C++ Scripting API documentation extractor for MCP.
// Scans the engine's resolved script SDK include directory at runtime and
// parses C++ headers (Component.hpp, NativeScriptTypes.hpp, and everything
// under core_engine/script/) so new classes, methods, enums, aliases, macros,
// and headers appear automatically without maintaining hand-written docs.

#include "../../vendor/nlohmann/json.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace ilmeee {

// Discovers script SDK headers under `sdkInclude` in deterministic order:
// core_engine/core/Component.hpp, core_engine/NativeScriptTypes.hpp, and all
// .hpp/.h files recursively under core_engine/script/.
// Returns paths relative to `sdkInclude` (generic POSIX slash format).
std::vector<std::string>
DiscoverScriptSdkHeaders(const std::filesystem::path &sdkInclude);

// Handles the `get_scripting_api` MCP tool call.
// Supported optional arguments:
//   symbol        (string) - filter by class/struct/enum/macro/alias name
//   header        (string) - filter by SDK header path or filename
//   query         (string) - case-insensitive search across symbols/members/docs
//   summaryOnly   (bool)   - compact overview without full method/field lists
//   includeSource (bool)   - attach raw .hpp contents for matching headers
nlohmann::json
HandleScriptingApiTool(const nlohmann::json &args,
                       const std::filesystem::path &sdkInclude,
                       const std::vector<std::string> &movementScripts = {});

// Builds the MCP `resources/list` entries for the dynamic Scripting API docs:
//   ilmeee://scripting-api/overview
//   ilmeee://scripting-api/full
//   ilmeee://scripting-api/header/<relpath>  (one per discovered SDK header)
nlohmann::json
ListScriptingApiResources(const std::filesystem::path &sdkInclude);

// Reads a single MCP resource URI from the dynamic Scripting API docs.
// Returns either a resource content object {uri, mimeType, text} or
// {error: "..."} when the URI is unknown or unreadable.
nlohmann::json
ReadScriptingApiResource(const std::string &uri,
                         const std::filesystem::path &sdkInclude,
                         const std::vector<std::string> &movementScripts = {});

} // namespace ilmeee
