#pragma once
// Camera maths for VR. No OpenXR here, so it can be tested without a runtime.

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace ilmeee::XR {

// The game camera as the origin of the player's tracking space: same position
// and heading, but upright. The headset already pitches and rolls the view; a
// tilted origin would tilt the horizon. `keepTilt` is for top-down cameras,
// which would otherwise show the horizon instead of the level below.
inline glm::mat4 TrackingOriginView(const glm::mat4 &cameraView, bool keepTilt) {
  if (keepTilt)
    return cameraView;
  const glm::mat4 world = glm::inverse(cameraView);
  const glm::vec3 position(world[3]);
  glm::vec3 forward = -glm::vec3(world[2]);
  forward.y = 0.0f;
  if (glm::dot(forward, forward) < 1e-6f) {
    // Looking straight up or down: the top of the picture is the heading.
    forward = glm::vec3(world[1]) * (world[2].y > 0.0f ? 1.0f : -1.0f);
    forward.y = 0.0f;
  }
  if (glm::dot(forward, forward) < 1e-6f)
    forward = glm::vec3(0.0f, 0.0f, -1.0f);
  return glm::lookAt(position, position + glm::normalize(forward),
                     glm::vec3(0.0f, 1.0f, 0.0f));
}

// Turns a stick (x = right, y = forward) from "where the head looks" into the
// camera's own axes, which is what the movement system expects.
inline glm::vec2 HeadRelativeStick(glm::vec2 stick, const glm::mat4 &headPose) {
  glm::vec2 forward(-headPose[2].x, -headPose[2].z); // x, z of the look vector
  const float length = glm::length(forward);
  if (length < 1e-3f)
    return stick; // looking straight up or down
  forward /= length;
  return {stick.y * forward.x - stick.x * forward.y,
          -stick.y * forward.y - stick.x * forward.x};
}

// Near and far plane of a right-handed 0..1 depth perspective matrix. An
// orthographic camera has no use in VR and keeps the defaults given.
inline void ClipPlanes(const glm::mat4 &proj, float &nearP, float &farP) {
  if (proj[2][3] > -0.5f)
    return;
  const float n = proj[3][2] / proj[2][2];
  const float f = proj[3][2] / (proj[2][2] + 1.0f);
  if (std::isfinite(n) && std::isfinite(f) && n > 0.0f && f > n) {
    nearP = std::max(n, 0.01f);
    farP = f;
  }
}

} // namespace ilmeee::XR
