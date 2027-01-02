#pragma once
#include "../../../include/core_engine/ColliderGizmo.hpp"
#include "../../../vendor/nlohmann/json.hpp"

#include <filesystem>
#include <string>

namespace ilmeee {

// {show, selectedOnly, opacity, color, triggerColor}; colours are "#RRGGBB".
nlohmann::json ColliderGizmoToJson(const ColliderGizmoSettings &settings);

// Changes only the keys `patch` has. All or nothing: on an unknown key or a bad
// value `settings` stays as it was and `error` says why.
bool PatchColliderGizmo(ColliderGizmoSettings &settings,
                        const nlohmann::json &patch, std::string &error);

// The "colliderGizmos" entry of the editor's preferences file. Loading gives
// the defaults when there is none; saving keeps every other preference.
ColliderGizmoSettings LoadColliderGizmo(const std::filesystem::path &file);
bool SaveColliderGizmo(const std::filesystem::path &file,
                       const ColliderGizmoSettings &settings,
                       std::string &error);

} // namespace ilmeee
