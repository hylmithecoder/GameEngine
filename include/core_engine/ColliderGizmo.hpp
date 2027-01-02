#pragma once
#include <glm/glm.hpp>

namespace ilmeee {

// How the editor draws collider wireframes. Display only: physics never reads
// it, and it belongs to the user (editor-preferences.json), not to the scene.
struct ColliderGizmoSettings {
  bool show = false;
  bool selectedOnly = false;
  float opacity = 1.0f; // 0..1
  // Exact 8-bit colours, as they are stored: #59FF73 and #FFD940.
  glm::vec3 color = glm::vec3(89, 255, 115) / 255.0f;
  glm::vec3 triggerColor = glm::vec3(255, 217, 64) / 255.0f;

  bool operator==(const ColliderGizmoSettings &) const = default;
};

} // namespace ilmeee
