#pragma once
// View-frustum plane extraction and culling helpers (OBB + sphere).
// Header-only and free of Vulkan/ImGui so tests can exercise it directly.

#include <array>
#include <cmath>
#include <glm/glm.hpp>

namespace ilmeee {

struct Frustum {
  // Normalized planes: dot(p.xyz, x) + p.w >= 0 is inside.
  // Order: left, right, bottom, top, near, far.
  std::array<glm::vec4, 6> planes{};
  bool valid = false;

  // Extracts the 6 clip-volume planes from a Vulkan view-projection matrix
  // (-w <= x, y <= w, 0 <= z <= w). Works for both glm::orthoRH_ZO and
  // glm::perspective because Vulkan hardware always clips z_clip < 0.
  static Frustum FromViewProj(const glm::mat4 &vp) {
    Frustum f;
    const auto row = [&](int r) {
      return glm::vec4(vp[0][r], vp[1][r], vp[2][r], vp[3][r]);
    };
    const glm::vec4 r0 = row(0);
    const glm::vec4 r1 = row(1);
    const glm::vec4 r2 = row(2);
    const glm::vec4 r3 = row(3);

    const std::array<glm::vec4, 6> raw = {
        r3 + r0, // Left:   x + w >= 0
        r3 - r0, // Right:  w - x >= 0
        r3 + r1, // Bottom: y + w >= 0
        r3 - r1, // Top:    w - y >= 0
        r2,      // Near:   z >= 0 (Vulkan [0, w])
        r3 - r2, // Far:    w - z >= 0
    };
    for (size_t i = 0; i < 6; ++i) {
      const float len = glm::length(glm::vec3(raw[i]));
      if (!std::isfinite(len) || len <= 1e-8f) {
        f.valid = false;
        return f;
      }
      f.planes[i] = raw[i] / len;
    }
    f.valid = true;
    return f;
  }

  // Exact OBB-vs-frustum test for a local-space AABB [localMin, localMax]
  // transformed by `model`. Handles arbitrary rotation, non-uniform scale,
  // and flat quads/planes without inflating to a world-space AABB.
  bool IntersectsOBB(const glm::mat4 &model, const glm::vec3 &localMin,
                     const glm::vec3 &localMax) const {
    if (!valid)
      return true;
    const glm::vec3 localCenter = 0.5f * (localMin + localMax);
    const glm::vec3 halfExtents = 0.5f * (localMax - localMin);
    const glm::vec3 worldCenter = glm::vec3(model * glm::vec4(localCenter, 1.0f));
    const glm::vec3 axisX(model[0]);
    const glm::vec3 axisY(model[1]);
    const glm::vec3 axisZ(model[2]);

    for (const glm::vec4 &p : planes) {
      const glm::vec3 n(p);
      const float dist = glm::dot(n, worldCenter) + p.w;
      const float radius = std::fabs(glm::dot(n, axisX)) * halfExtents.x +
                           std::fabs(glm::dot(n, axisY)) * halfExtents.y +
                           std::fabs(glm::dot(n, axisZ)) * halfExtents.z;
      if (dist + radius < 0.0f)
        return false;
    }
    return true;
  }

  // Sphere-vs-frustum test (used for point/spot light culling).
  bool IntersectsSphere(const glm::vec3 &center, float radius) const {
    if (!valid)
      return true;
    for (const glm::vec4 &p : planes) {
      const float dist = glm::dot(glm::vec3(p), center) + p.w;
      if (dist < -radius)
        return false;
    }
    return true;
  }
};

} // namespace ilmeee
