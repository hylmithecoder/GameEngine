#pragma once
// The Scene view's camera: a perspective fly camera (3D view) that can switch
// to an orthographic one squared to a world plane (2D view).
//
// Header-only and free of Vulkan / ImGui so tests can use it directly.
//
// 2D view: `position` is the point at the centre of the view (not an eye far
// away), everything within kOrthoDepth in front of and behind it is drawn.
// Switching keeps what the user was looking at: the 3D view's focus point
// becomes the 2D centre at the same on-screen size, and back.

#include <algorithm>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace ilmeee {

// World plane a 2D view is squared to (and the Scene grid is drawn on).
enum class ViewPlane : int {
  Front = 0, // XY, seen from +Z: side-scrollers, sprites, visual novels
  Top = 1,   // XZ, seen from +Y: map / level layout of a 3D scene
  Side = 2,  // ZY, seen from +X
};

inline glm::vec3 ViewPlaneNormal(ViewPlane plane) {
  switch (plane) {
  case ViewPlane::Top:
    return {0.0f, 1.0f, 0.0f};
  case ViewPlane::Side:
    return {1.0f, 0.0f, 0.0f};
  default:
    return {0.0f, 0.0f, 1.0f};
  }
}

// Euler rotation that turns a flat object (quad / text facing +Z) towards the
// viewer of `plane`.
inline glm::vec3 ViewPlaneFacing(ViewPlane plane) {
  switch (plane) {
  case ViewPlane::Top:
    return {-90.0f, 0.0f, 0.0f};
  case ViewPlane::Side:
    return {0.0f, 90.0f, 0.0f};
  default:
    return glm::vec3(0.0f);
  }
}

struct EditorCamera {
  // Half the depth range of the 2D view.
  static constexpr float kOrthoDepth = 1000.0f;
  static constexpr float kMinOrthoSize = 0.05f;
  static constexpr float kMaxOrthoSize = 500.0f;

  glm::vec3 position = glm::vec3(0.0f, 1.6f, 3.0f);
  float yaw = -90.0f; // facing -Z
  float pitch = 0.0f;
  float fovDeg = 60.0f;
  float nearPlane = 0.01f;
  float farPlane = 500.0f;
  float moveSpeed = 2.5f;
  float mouseSensitivity = 0.12f;

  bool ortho = false;                // 2D view
  ViewPlane plane = ViewPlane::Top;  // plane the 2D view uses (kept in 3D)
  float orthoSize = 5.0f;            // half the visible height, world units
  float yaw3D = -90.0f;              // 3D angles to return to from 2D
  float pitch3D = 0.0f;

  // ---- basis ---------------------------------------------------------------
  // Built from yaw alone, so it also holds when looking straight down.
  // sin/cos noise is dropped: axis-aligned views must be exactly aligned.
  glm::vec3 Right() const {
    return {-Trig(std::sin(glm::radians(yaw))), 0.0f,
            Trig(std::cos(glm::radians(yaw)))};
  }
  glm::vec3 Forward() const {
    const float cp = Trig(std::cos(glm::radians(pitch)));
    return glm::normalize(glm::vec3(Trig(std::cos(glm::radians(yaw))) * cp,
                                    Trig(std::sin(glm::radians(pitch))),
                                    Trig(std::sin(glm::radians(yaw))) * cp));
  }
  glm::vec3 Up() const { return glm::cross(Right(), Forward()); }

  glm::mat4 View() const {
    return glm::lookAt(position, position + Forward(), Up());
  }
  glm::mat4 Proj(float aspect) const {
    if (ortho) // 0..1 depth: Vulkan clips the near half of a GL-style range
      return glm::orthoRH_ZO(-orthoSize * aspect, orthoSize * aspect,
                             -orthoSize, orthoSize, -kOrthoDepth, kOrthoDepth);
    return glm::perspective(glm::radians(fovDeg), aspect, nearPlane, farPlane);
  }

  // ---- measuring -----------------------------------------------------------
  float TanHalfFov() const {
    return std::tan(glm::radians(fovDeg) * 0.5f);
  }
  // Where a perspective camera would stand to see the same thing. In 3D this
  // is just the position.
  glm::vec3 Eye() const {
    return ortho ? position - Forward() * (orthoSize / TanHalfFov()) : position;
  }
  // Point to measure view directions to `p` from.
  glm::vec3 ViewOrigin(const glm::vec3 &p) const {
    return ortho ? p - Forward() * kOrthoDepth : position;
  }
  // World units one pixel covers at `p`.
  float UnitsPerPixel(const glm::vec3 &p, float viewHeight) const {
    if (viewHeight <= 0.0f)
      return 0.0f;
    const float half =
        ortho ? orthoSize
              : std::max(0.1f, glm::dot(p - position, Forward())) * TanHalfFov();
    return 2.0f * half / viewHeight;
  }
  // Ray through a panel pixel (top-left origin, y down).
  void Ray(float px, float py, float width, float height, glm::vec3 &origin,
           glm::vec3 &dir) const {
    const float nx = 2.0f * px / width - 1.0f;
    const float ny = 1.0f - 2.0f * py / height;
    const float aspect = width / height;
    if (ortho) {
      dir = Forward();
      origin = position + Right() * (nx * orthoSize * aspect) +
               Up() * (ny * orthoSize) - dir * kOrthoDepth;
    } else {
      const float t = TanHalfFov();
      origin = position;
      dir = glm::normalize(Forward() + Right() * (nx * t * aspect) +
                           Up() * (ny * t));
    }
  }

  // ---- 2D <-> 3D -----------------------------------------------------------
  // `workNormal`: normal of the plane through the origin the scene is built
  // on (ground of a 3D scene, XY of a 2D one); the centre of the 3D view is
  // looked up on it.
  void Enter2D(ViewPlane newPlane, const glm::vec3 &workNormal) {
    if (!ortho) {
      const glm::vec3 f = Forward();
      const float denom = glm::dot(f, workNormal);
      float dist = std::fabs(denom) > 1e-4f
                       ? -glm::dot(position, workNormal) / denom
                       : -1.0f;
      if (dist < 0.1f || dist > 300.0f)
        dist = 10.0f; // looking at the sky / along the ground
      yaw3D = yaw;
      pitch3D = pitch;
      position += f * dist;
      orthoSize = std::clamp(dist * TanHalfFov(), kMinOrthoSize, kMaxOrthoSize);
      ortho = true;
    }
    plane = newPlane;
    yaw = plane == ViewPlane::Side ? 180.0f : -90.0f;
    pitch = plane == ViewPlane::Top ? -90.0f : 0.0f;
  }
  void Enter3D() {
    if (!ortho)
      return;
    ortho = false;
    yaw = yaw3D;
    pitch = pitch3D;
    position -= Forward() * (orthoSize / TanHalfFov());
  }
  // Take over a 3D pose (another user's camera, a tool's result).
  void Set3DPose(const glm::vec3 &pos, float yawDeg, float pitchDeg) {
    ortho = false;
    position = pos;
    yaw = yawDeg;
    pitch = std::clamp(pitchDeg, -89.0f, 89.0f);
  }

  // ---- 2D navigation -------------------------------------------------------
  void Pan(float dxPx, float dyPx, float viewHeight) {
    const float u = UnitsPerPixel(position, viewHeight);
    position += Up() * (dyPx * u) - Right() * (dxPx * u);
  }
  // Zoom by wheel steps, keeping the point under the cursor where it is.
  void ZoomAt(float steps, float px, float py, float width, float height) {
    if (width <= 0.0f || height <= 0.0f)
      return;
    const float before = orthoSize;
    orthoSize = std::clamp(orthoSize * std::pow(0.88f, steps), kMinOrthoSize,
                           kMaxOrthoSize);
    const float nx = 2.0f * px / width - 1.0f;
    const float ny = 1.0f - 2.0f * py / height;
    const float d = before - orthoSize;
    position += Right() * (nx * d * width / height) + Up() * (ny * d);
  }

  // Fit a world box in the view without turning the camera.
  void Frame(const glm::vec3 &min, const glm::vec3 &max, float aspect) {
    aspect = std::max(aspect, 0.01f);
    const glm::vec3 center = (min + max) * 0.5f, half = (max - min) * 0.5f;
    if (ortho) {
      const float h = glm::dot(glm::abs(Up()), half);
      const float w = glm::dot(glm::abs(Right()), half);
      orthoSize = std::clamp(std::max({h, w / aspect, 0.4f}) * 1.15f,
                             kMinOrthoSize, kMaxOrthoSize);
      position = center;
      return;
    }
    const float radius = std::max(glm::length(half), 0.3f);
    const float t = TanHalfFov() * std::min(aspect, 1.0f);
    position = center - Forward() * (radius / std::sin(std::atan(t)) * 1.05f);
  }

private:
  static float Trig(float v) { return std::fabs(v) < 1e-6f ? 0.0f : v; }
};

} // namespace ilmeee
