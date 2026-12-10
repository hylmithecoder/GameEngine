#pragma once
// Editor gizmos drawn with ImGui on top of the Scene viewport image:
//
//  - TransformGizmo: Move / Rotate / Scale handles on the selected object
//    (Move + Rotate work on world axes, Scale on the object's local axes).
//    Hold Ctrl while dragging to snap (0.25 units / 15 deg / 0.1). Escape
//    during a drag cancels it. The toolbar's Snap button turns Move snapping
//    on; Ctrl then turns it off.
//  - ObjectDrag: press on any object and drag it, without aiming for a handle.
//  - OrientationGizmo: the X/Y/Z axis widget in the top-right corner of the
//    viewport. Clicking an axis animates the editor camera to look at the
//    scene from that side, orbiting the selected object (or a point ahead).
//    In the 2D view it switches between the Front / Top / Side planes.
//
// Both are pure overlays (ImDrawList + mouse); nothing goes through Vulkan.

#include "../core_engine/SceneRenderer.hpp"
#include <glm/glm.hpp>
#include <imgui.h>

namespace ilmeee {

struct GizmoResult {
  // The cursor is on a handle or a drag is running: the viewport must not
  // treat this mouse input as a pick / free drag.
  bool usingMouse = false;
  // A gizmo action changed the scene/camera and just ended: record history.
  bool editFinished = false;
  // Move tool: the centre square was pressed. The caller starts an ObjectDrag
  // from the pivot, so it moves the same way as dragging the object itself.
  bool centerPressed = false;
};

struct TransformGizmoState {
  int active = -1; // handle being dragged, -1 = none
  int mesh = -1;   // mesh the drag started on
  glm::vec3 startPosition{0.0f};
  glm::vec3 startRotation{0.0f};
  glm::vec3 startScale{1.0f};
  glm::vec3 origin{0.0f};      // world pivot at drag start
  glm::vec3 axis{0.0f};        // world axis of an axis/ring drag
  glm::vec3 planeNormal{0.0f}; // plane the mouse ray is intersected with
  glm::vec3 startHit{0.0f};
  glm::vec3 prevDir{0.0f}; // rotate: last pivot→hit direction
  float startT = 0.0f;     // axis drag: hit parameter along `axis`
  float angle = 0.0f;      // rotate: accumulated radians
  ImVec2 startMouse{0.0f, 0.0f};
};

// `hovered`: the viewport image is under the cursor and free for gizmo
// input (no camera mouselook running).
GizmoResult TransformGizmo(SceneRenderer &renderer, size_t mesh,
                           SceneRenderer::EditMode mode, ImVec2 imgMin,
                           ImVec2 imgSize, bool hovered,
                           TransformGizmoState &state);

// Drag and drop of whole objects: the point grabbed stays under the cursor.
//  - 3D view: slides over the ground at the height it was grabbed (over the
//    XY plane in a 2D project); Shift moves it straight up / down. Looking
//    along the ground, where that is unusable, it moves in the screen plane.
//  - 2D view: moves in the plane of the view; Shift keeps one axis.
// Snapping and Escape work as in TransformGizmo.
struct ObjectDragState {
  int mesh = -1; // pressed object, -1 = none
  uint64_t objectId = 0;
  bool active = false;       // moved past the click threshold
  bool shift = false;
  bool lift = false;         // 3D + Shift: only up / down
  glm::vec3 startPosition{0.0f}; // local, for cancel and "did it change"
  glm::vec3 anchor{0.0f};    // world position the current plane started from
  glm::vec3 grab{0.0f};      // world point held by the cursor
  glm::vec3 planeNormal{0.0f};
  float maxDistance = 0.0f;  // ignore hits near the horizon
};

// `grabPoint`: where the press hit the object (PickMesh3DSurface).
void BeginObjectDrag(SceneRenderer &renderer, size_t mesh,
                     const glm::vec3 &grabPoint, ObjectDragState &state);
// Call every frame while state.mesh >= 0. `editFinished` when a drag that
// moved the object ended; state.mesh is -1 once the button is up.
GizmoResult UpdateObjectDrag(SceneRenderer &renderer, ImVec2 imgMin,
                             ImVec2 imgSize, ObjectDragState &state);

// Scene focus (captured mouse, no cursor): hold the left button on the object
// under the crosshair to pick it up. The grabbed point stays on the crosshair
// while the camera looks and flies; releasing drops the object there.
//  - 3D view of a 3D project: held at the distance it was grabbed; the wheel
//    pushes it away / pulls it closer.
//  - 2D view, or a 2D project: slides in the plane it was grabbed on (the
//    layer, Z, does not change); the wheel keeps zooming the view.
// Snap (toolbar / Ctrl) and Escape (cancel) work as in ObjectDrag.
struct ObjectCarryState {
  int mesh = -1; // carried object, -1 = none
  uint64_t objectId = 0;
  bool onPlane = false;          // see above; false = held at `distance`
  glm::vec3 startPosition{0.0f}; // local, for cancel and "did it change"
  glm::vec3 grab{0.0f};          // world point on the crosshair
  glm::vec3 grabToPivot{0.0f};   // world, pivot - grab point
  glm::vec3 planeNormal{0.0f};
  float distance = 0.0f;
  float maxDistance = 0.0f; // onPlane, perspective: ignore far hits
};

// `grabPoint`: where the crosshair ray hit the object (PickMesh3DSurface).
void BeginObjectCarry(SceneRenderer &renderer, size_t mesh,
                      const glm::vec3 &grabPoint, ObjectCarryState &state);
// Call every frame while state.mesh >= 0, after the camera moved and before
// the scene is rendered (so the object never trails the view by a frame).
// `held`: the left button is still down. `cancel`: Escape. `scroll`: wheel
// steps, used only when !state.onPlane. `editFinished` when a carry that
// moved the object ended.
GizmoResult UpdateObjectCarry(SceneRenderer &renderer, bool held, bool cancel,
                              float scroll, ObjectCarryState &state);
// Crosshair in the middle of the view; while carrying, the object's box and
// its position. `hoverName`: object under the crosshair ("" = none).
void DrawSceneCrosshair(const SceneRenderer &renderer, ImVec2 imgMin,
                        ImVec2 imgSize, const ObjectCarryState &state,
                        const char *hoverName);

// Box around an object as drawn, in its own orientation.
void DrawObjectBounds(const SceneRenderer &renderer, size_t mesh, ImVec2 imgMin,
                      ImVec2 imgSize, ImU32 color, float thickness = 1.5f);

struct OrientationGizmoState {
  bool animating = false;
  float t = 0.0f;
  float fromYaw = 0.0f, fromPitch = 0.0f;
  float toYaw = 0.0f, toPitch = 0.0f;
  glm::vec3 pivot{0.0f};
  float distance = 5.0f;
  // Start position minus the orbit position at t=0; faded out over the
  // animation so the camera starts exactly where it was.
  glm::vec3 startOffset{0.0f};
};

// `cameraInput`: the user is flying the camera this frame (RMB / WASD),
// which cancels a running snap animation.
GizmoResult OrientationGizmo(SceneRenderer &renderer, int selectedMesh,
                             ImVec2 imgMin, ImVec2 imgSize, bool hovered,
                             bool cameraInput, float deltaTime,
                             OrientationGizmoState &state);

} // namespace ilmeee
