#pragma once
// Collision physics: Physics Body + Collider components and a small
// in-house solver (no external engine, so it builds unchanged for Android).
//
// Object roles, decided per fixed step from the components:
//   Collider, no Physics Body          -> Static (walls, floors, props)
//   Physics Body + Is Kinematic         -> Kinematic (moved by scripts,
//                                          pushes others, never pushed)
//   Movement Script + Collider          -> Character (the script moves it,
//                                          physics only stops it at solids
//                                          and reports ground under it)
//   Physics Body (not kinematic)        -> Dynamic (gravity, drag, bounce,
//                                          friction, pushed by everything)
// A trigger collider never blocks; it only reports overlaps.
//
// Bodies do not rotate from collisions (no angular dynamics yet); shapes
// follow the object's rotation and scale. Roadmap: Jolt replaces the
// solver behind PhysicsSystem without changing these components.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

class SceneRenderer;

namespace ilmeee {

class MovementSystem;

// Mesh = the object's own triangles (walls, buildings, terrain, props of
// any shape). Exact only for objects that never move by physics (Static /
// Kinematic); a Character or Dynamic body with a Mesh collider uses the
// box (center/size, fitted to the mesh bounds) instead.
enum class ColliderShape : uint32_t { Box = 0, Sphere = 1, Capsule = 2, Mesh = 3 };
inline constexpr const char *kColliderShapeNames = "Box\0Sphere\0Capsule\0Mesh\0";

// Saved form of the Physics Body fields that SceneRenderer::Mesh3D keeps
// loose (hasPhysics, useGravity, ...) — scene format v1.18.
struct RigidBodyComponent {
  bool enabled = false;
  bool useGravity = true;
  bool isKinematic = false;
  float mass = 1.0f;
  float drag = 0.0f;
  float gravityY = -9.81f;
};

// Collider in the object's own space: it follows position, rotation and
// scale (non-uniform scale stretches a box; spheres/capsules take the
// largest relevant axis so they stay round).
struct ColliderComponent {
  bool enabled = false;
  ColliderShape shape = ColliderShape::Box;
  glm::vec3 center{0.0f};
  glm::vec3 size{1.0f}; // Box: full extents
  float radius = 0.5f;  // Sphere, Capsule
  float height = 2.0f;  // Capsule: total height along local Y, caps included
  bool isTrigger = false;
  float friction = 0.5f;   // 0..1, combined as sqrt(a * b)
  float bounciness = 0.0f; // 0..1, the larger of the pair wins

  // Repairs non-finite / out-of-range values (loading, MCP, inspector).
  // Inline: IlmeeeScene.hpp is header-only and calls it from LoadScene.
  void Clamp() {
    const ColliderComponent fallback;
    const auto fix = [](float &v, float def, float lo, float hi) {
      v = std::isfinite(v) ? std::clamp(v, lo, hi) : def;
    };
    if (static_cast<uint32_t>(shape) > 3) shape = ColliderShape::Box;
    for (int k = 0; k < 3; ++k) {
      fix(center[k], fallback.center[k], -100000.0f, 100000.0f);
      size[k] = std::fabs(size[k]);
      fix(size[k], fallback.size[k], 0.0f, 10000.0f);
    }
    fix(radius, fallback.radius, 0.0f, 10000.0f);
    fix(height, fallback.height, 0.0f, 10000.0f);
    fix(friction, fallback.friction, 0.0f, 1.0f);
    fix(bounciness, fallback.bounciness, 0.0f, 1.0f);
  }
};

// Sizes `collider` (keeping its shape) to object-space mesh bounds. Flat
// meshes (planes) get a thin box that extends downward from the surface.
void FitColliderToBounds(ColliderComponent &collider, const glm::vec3 &min,
                         const glm::vec3 &max);

// Bounds of something that stands: taller than it is deep, and not much
// wider than tall (a T-pose is about as wide as it is tall).
bool LooksUpright(const glm::vec3 &min, const glm::vec3 &max);

// Capsule around a standing character's body. The arms of an A/T-pose make
// the bounding box several times wider than the body, so the radius comes
// from the typical (median) width of horizontal slices instead. `points` are
// object-space vertices; other shapes are left alone.
void FitCapsuleToCharacter(ColliderComponent &collider,
                           const std::vector<glm::vec3> &points);

// World-space triangles of a Mesh collider with a small AABB tree. Built
// once per transform (static walls are built once) and shared read-only.
class TriangleMeshCollider {
public:
  // `positions`/`indices` in object space, placed by `objectToWorld`.
  void Build(const std::vector<glm::vec3> &positions,
             const std::vector<uint32_t> &indices,
             const glm::mat4 &objectToWorld);
  bool Empty() const { return triangles_.empty(); }
  size_t TriangleCount() const { return triangles_.size() / 3; }
  const glm::vec3 &Min() const { return min_; }
  const glm::vec3 &Max() const { return max_; }
  // Calls fn(a, b, c) for every triangle whose bounds touch [lo, hi].
  void Query(const glm::vec3 &lo, const glm::vec3 &hi,
             const std::function<void(const glm::vec3 &, const glm::vec3 &,
                                      const glm::vec3 &)> &fn) const;

  // Cache key: what the triangles were built from.
  glm::mat4 builtFor{0.0f};
  const void *source = nullptr;
  size_t sourceVertices = 0;
  size_t sourceIndices = 0;

private:
  struct Node {
    glm::vec3 lo, hi;
    uint32_t first = 0, count = 0; // leaf: triangle range in order_
    int32_t left = -1, right = -1;
  };
  int32_t BuildNode(uint32_t first, uint32_t count,
                    const std::vector<glm::vec3> &centroids);
  std::vector<glm::vec3> triangles_; // 3 per triangle, world space
  std::vector<uint32_t> order_;
  std::vector<Node> nodes_;
  glm::vec3 min_{0.0f}, max_{0.0f};
};

// A collider placed in the world. Spheres and capsules are a segment
// (center ± axes[1] * halfSegment) swept by `radius`.
struct PhysicsShape {
  ColliderShape shape = ColliderShape::Box;
  glm::vec3 center{0.0f};
  glm::mat3 axes{1.0f};          // orthonormal columns
  glm::vec3 halfExtents{0.5f};   // Box
  float radius = 0.5f;           // Sphere, Capsule
  float halfSegment = 0.0f;      // Capsule
  // Mesh: triangles (center/axes/halfExtents hold their world AABB). Null
  // for a Mesh shape without geometry, which then acts as that box.
  const TriangleMeshCollider *mesh = nullptr;
};

// World shape of a Mesh collider: its triangle AABB as a box + triangles.
PhysicsShape MakeMeshShape(const TriangleMeshCollider &mesh);

PhysicsShape MakeWorldShape(const ColliderComponent &collider,
                            const glm::mat4 &objectToWorld);
void ShapeBounds(const PhysicsShape &shape, glm::vec3 &min, glm::vec3 &max);

// Separating contact between two shapes. `normal` points from a to b;
// moving b by normal * depth separates them. depth may be slightly
// negative (down to -margin) for shapes that touch without overlapping.
struct Contact {
  glm::vec3 normal{0.0f, 1.0f, 0.0f};
  float depth = 0.0f;
};
bool Collide(const PhysicsShape &a, const PhysicsShape &b, Contact &out,
             float margin = 0.0f);

// Deepest contact between a Mesh shape and a box/sphere/capsule among the
// triangle contacts `accept` allows (all when empty). Normal mesh -> shape.
bool CollideMesh(const PhysicsShape &mesh, const PhysicsShape &shape,
                 Contact &out, float margin = 0.0f,
                 const std::function<bool(const Contact &)> &accept = {});

// Line-list wireframe of a shape (pairs of points), for the editor gizmo.
void AppendShapeWireframe(const PhysicsShape &shape,
                          std::vector<glm::vec3> &lines);

enum class BodyType { Static, Kinematic, Character, Dynamic };

struct PhysicsBody {
  size_t owner = 0; // caller's id (scene object index)
  BodyType type = BodyType::Static;
  bool hasCollider = true;
  bool trigger = false;
  PhysicsShape shape;
  float friction = 0.5f;
  float bounciness = 0.0f;
  // Dynamic only.
  float inverseMass = 1.0f;
  float drag = 0.0f;
  glm::vec3 gravity{0.0f};
  glm::vec3 velocity{0.0f};
  // Step results.
  glm::vec3 displacement{0.0f}; // total movement this step
  bool grounded = false;        // resting on something below it
};

class PhysicsWorld {
public:
  std::vector<PhysicsBody> bodies;
  // Pairs never tested (e.g. an object and its own children).
  std::function<bool(size_t ownerA, size_t ownerB)> ignorePair;

  // Integrates Dynamic bodies, then pushes overlapping bodies apart and
  // applies bounce/friction. Fills displacement/grounded and triggers().
  void Step(float deltaSeconds);

  // (trigger owner, other owner) overlapping after the last Step.
  const std::vector<std::pair<size_t, size_t>> &Triggers() const {
    return triggers_;
  }

  // (ownerA, ownerB) solid pairs in contact during the last Step.
  const std::vector<std::pair<size_t, size_t>> &Collisions() const {
    return collisions_;
  }

  // Meshes were removed/renumbered (see MeshRemap.hpp).
  void RemapOwners(const std::vector<int> &remap);

private:
  std::vector<std::pair<size_t, size_t>> triggers_;
  std::vector<std::pair<size_t, size_t>> collisions_;
};

// Runs scene-object physics at a fixed 60 Hz during Play. Shared by the
// editor's Game tab and IlmeeePlayer. Call after MovementSystem::Update.
class PhysicsSystem {
public:
  void Reset();
  void Update(SceneRenderer &renderer, float deltaSeconds,
              MovementSystem *movement = nullptr);
  void Step(SceneRenderer &renderer, float deltaSeconds,
            MovementSystem *movement = nullptr);

  // Scene objects inside trigger colliders after the last step.
  const std::vector<std::pair<size_t, size_t>> &Triggers() const {
    return world_.Triggers();
  }
  // Solid scene objects in contact during the last step.
  const std::vector<std::pair<size_t, size_t>> &Collisions() const {
    return world_.Collisions();
  }

  glm::vec3 GetVelocity(size_t index) const;
  bool SetVelocity(SceneRenderer &renderer, size_t index,
                   const glm::vec3 &velocity);
  bool AddImpulse(SceneRenderer &renderer, size_t index,
                  const glm::vec3 &impulse);
  bool AddForce(SceneRenderer &renderer, size_t index, const glm::vec3 &force);
  bool IsGrounded(size_t index) const;
  // Moves object `index` by `worldDelta` like a character controller: it
  // is stopped by (and slides along) every solid collider, in small steps
  // so fast movers cannot tunnel through thin walls. Uses the object's own
  // collider, or a capsule fitted to its mesh when it has none. Works for
  // any object (scripted NPCs too), in or out of a physics step. Returns
  // true when something blocked part of the move.
  bool MoveAndSlide(SceneRenderer &renderer, size_t index,
                    const glm::vec3 &worldDelta);
  // Objects were destroyed during Play: follow the renumbered mesh indices.
  void RemapMeshes(const std::vector<int> &remap);

private:
  PhysicsWorld world_;
  std::unordered_map<size_t, glm::vec3> velocities_;
  std::unordered_map<size_t, glm::vec3> pendingForces_;
  std::unordered_map<size_t, bool> grounded_;
  float accumulator_ = 0.0f;
};

} // namespace ilmeee
