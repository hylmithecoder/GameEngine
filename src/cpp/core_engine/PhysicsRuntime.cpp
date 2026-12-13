// Feeds scene objects into PhysicsWorld each fixed step and writes the
// result back (positions, character ground). See Physics.hpp for roles.
#include "../../../include/core_engine/MovementScript.hpp"
#include "../../../include/core_engine/Physics.hpp"
#include "../../../include/core_engine/MeshRemap.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"
#include <algorithm>
#include <cmath>

namespace ilmeee {
namespace {
constexpr float kStep = 1.0f / 60.0f;

bool Finite(const glm::vec3 &v) {
  return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

bool IsAncestor(const SceneRenderer &renderer, size_t ancestor, size_t i) {
  const size_t count = renderer.GetMesh3DCount();
  int p = renderer.GetMesh3DParent(i);
  for (size_t steps = 0; p >= 0 && steps < count; ++steps) {
    if ((size_t)p == ancestor) return true;
    p = renderer.GetMesh3DParent((size_t)p);
  }
  return false;
}

bool DrivenByMovementScript(const SceneRenderer::Mesh3D &mesh) {
  return mesh.movable && !mesh.movementScript.empty();
}
} // namespace

void PhysicsSystem::RemapMeshes(const std::vector<int> &remap) {
  RemapMeshKeys(velocities_, remap);
  RemapMeshKeys(pendingForces_, remap);
  RemapMeshKeys(grounded_, remap);
  world_.RemapOwners(remap);
}

void PhysicsSystem::Reset() {
  world_.bodies.clear();
  velocities_.clear();
  pendingForces_.clear();
  grounded_.clear();
  accumulator_ = 0.0f;
}

glm::vec3 PhysicsSystem::GetVelocity(size_t index) const {
  const auto it = velocities_.find(index);
  return it != velocities_.end() ? it->second : glm::vec3(0.0f);
}

bool PhysicsSystem::SetVelocity(SceneRenderer &renderer, size_t index,
                                const glm::vec3 &velocity) {
  if (index >= renderer.GetMesh3DCount() || !Finite(velocity))
    return false;
  auto &mesh = renderer.meshes3d[index];
  if (mesh.isLight || mesh.isCamera || !mesh.hasPhysics)
    return false;
  velocities_[index] = velocity;
  mesh.velocity = velocity;
  return true;
}

bool PhysicsSystem::AddImpulse(SceneRenderer &renderer, size_t index,
                               const glm::vec3 &impulse) {
  if (index >= renderer.GetMesh3DCount() || !Finite(impulse))
    return false;
  auto &mesh = renderer.meshes3d[index];
  if (mesh.isLight || mesh.isCamera || !mesh.hasPhysics || mesh.isKinematic ||
      DrivenByMovementScript(mesh))
    return false;
  const float invMass = 1.0f / std::max(mesh.mass, 1e-4f);
  velocities_[index] += impulse * invMass;
  mesh.velocity = velocities_[index];
  return true;
}

bool PhysicsSystem::AddForce(SceneRenderer &renderer, size_t index,
                             const glm::vec3 &force) {
  if (index >= renderer.GetMesh3DCount() || !Finite(force))
    return false;
  const auto &mesh = renderer.meshes3d[index];
  if (mesh.isLight || mesh.isCamera || !mesh.hasPhysics || mesh.isKinematic ||
      DrivenByMovementScript(mesh))
    return false;
  pendingForces_[index] += force;
  return true;
}

bool PhysicsSystem::IsGrounded(size_t index) const {
  const auto it = grounded_.find(index);
  return it != grounded_.end() && it->second;
}

bool PhysicsSystem::MoveAndSlide(SceneRenderer &renderer, size_t index,
                                 const glm::vec3 &worldDelta) {
  if (index >= renderer.GetMesh3DCount() || !Finite(worldDelta)) return false;
  const auto &self = renderer.meshes3d[index];
  if (self.isLight || self.isCamera) {
    // Nothing to collide with: plain move.
    const glm::vec3 p = renderer.GetMesh3DPosition(index);
    renderer.SetMesh3DTransform(index, p + worldDelta,
                                renderer.GetMesh3DRotation(index),
                                renderer.GetMesh3DScale(index));
    return false;
  }
  const glm::mat4 world = renderer.GetMesh3DWorldTRS(index);
  PhysicsShape shape;
  if (self.collider.enabled && !self.collider.isTrigger) {
    shape = MakeWorldShape(self.collider, world); // Mesh -> its box
  } else {
    ColliderComponent capsule;
    capsule.shape = ColliderShape::Capsule;
    glm::vec3 lo(-0.5f), hi(0.5f);
    renderer.GetMesh3DColliderBounds(index, lo, hi);
    FitColliderToBounds(capsule, lo, hi);
    shape = MakeWorldShape(capsule, world);
  }
  glm::vec3 lo, hi;
  ShapeBounds(shape, lo, hi);
  const glm::vec3 extent = hi - lo;
  const float thinnest = std::max(0.02f, std::min({extent.x, extent.y, extent.z}));
  const glm::vec3 start = shape.center;

  // Solid colliders near the swept path.
  const glm::vec3 pad(0.1f);
  const glm::vec3 sweepLo = glm::min(lo, lo + worldDelta) - pad;
  const glm::vec3 sweepHi = glm::max(hi, hi + worldDelta) + pad;
  std::vector<PhysicsShape> obstacles;
  for (size_t i = 0; i < renderer.GetMesh3DCount(); ++i) {
    if (i == index) continue;
    const auto &mesh = renderer.meshes3d[i];
    if (mesh.isLight || mesh.isCamera || !mesh.collider.enabled ||
        mesh.collider.isTrigger)
      continue;
    if (IsAncestor(renderer, index, i) || IsAncestor(renderer, i, index))
      continue;
    PhysicsShape other = MakeWorldShape(mesh.collider, renderer.GetMesh3DWorldTRS(i));
    if (mesh.collider.shape == ColliderShape::Mesh)
      if (const TriangleMeshCollider *tris = renderer.GetMeshCollider(i))
        other = MakeMeshShape(*tris);
    glm::vec3 olo, ohi;
    ShapeBounds(other, olo, ohi);
    if (glm::any(glm::lessThan(ohi, sweepLo)) || glm::any(glm::lessThan(sweepHi, olo)))
      continue;
    obstacles.push_back(other);
  }

  // Sub-steps no longer than ~40% of the shape, so it cannot skip a wall.
  const float distance = glm::length(worldDelta);
  const int steps = std::clamp((int)std::ceil(distance / (0.4f * thinnest)), 1, 64);
  const glm::vec3 stepDelta = worldDelta / (float)steps;
  // A level move (no Y) keeps the object's height: floors and ceilings
  // don't push it, walls push it sideways only. Moves with Y use full
  // contact normals (land on / bump into things).
  const bool level = worldDelta.y == 0.0f;
  bool blocked = false;
  for (int s = 0; s < steps; ++s) {
    shape.center += stepDelta;
    for (int iteration = 0; iteration < 4; ++iteration) {
      bool pushed = false;
      // Level moves ignore floor/ceiling contacts, also inside one mesh
      // that holds both the floor and the walls.
      const auto sideways = [](const Contact &c) {
        return glm::length(glm::vec2(c.normal.x, c.normal.z)) >= 0.3f;
      };
      for (const PhysicsShape &other : obstacles) {
        Contact c;
        const bool hit =
            other.shape == ColliderShape::Mesh && other.mesh
                ? CollideMesh(other, shape, c, 0.0f,
                              level ? std::function<bool(const Contact &)>(sideways)
                                    : std::function<bool(const Contact &)>())
                : Collide(other, shape, c, 0.0f);
        if (!hit || c.depth <= 1e-4f) continue;
        glm::vec3 push = c.normal * c.depth;
        if (level) {
          const glm::vec3 flat(c.normal.x, 0.0f, c.normal.z);
          const float side = glm::length(flat);
          if (side < 0.3f) continue; // ground / ceiling
          push = flat / side * std::min(c.depth / side, c.depth * 4.0f);
        }
        shape.center += push;
        pushed = blocked = true;
      }
      if (!pushed) break;
    }
  }
  const glm::vec3 moved = shape.center - start;
  if (!Finite(moved)) return false;
  const glm::vec3 worldPos = renderer.GetMesh3DWorldPosition(index) + moved;
  glm::vec3 local = worldPos;
  const int parent = renderer.GetMesh3DParent(index);
  if (parent >= 0)
    local = glm::vec3(glm::inverse(renderer.GetMesh3DWorldTRS((size_t)parent)) *
                      glm::vec4(worldPos, 1.0f));
  if (Finite(local))
    renderer.SetMesh3DTransform(index, local, renderer.GetMesh3DRotation(index),
                                renderer.GetMesh3DScale(index));
  return blocked;
}

void PhysicsSystem::Update(SceneRenderer &renderer, float deltaSeconds,
                           MovementSystem *movement) {
  if (!std::isfinite(deltaSeconds) || deltaSeconds <= 0.0f) return;
  accumulator_ = std::min(accumulator_ + deltaSeconds, 0.25f);
  for (int steps = 0; accumulator_ >= kStep && steps < 5; ++steps) {
    Step(renderer, kStep, movement);
    accumulator_ -= kStep;
  }
}

void PhysicsSystem::Step(SceneRenderer &renderer, float deltaSeconds,
                         MovementSystem *movement) {
  world_.bodies.clear();
  for (size_t i = 0; i < renderer.GetMesh3DCount(); ++i) {
    const auto &mesh = renderer.meshes3d[i];
    if (mesh.isLight || mesh.isCamera) continue;
    const bool collider = mesh.collider.enabled;
    if (!collider && !mesh.hasPhysics) continue;

    PhysicsBody body;
    body.owner = i;
    body.hasCollider = collider;
    body.trigger = collider && mesh.collider.isTrigger;
    body.friction = mesh.collider.friction;
    body.bounciness = mesh.collider.bounciness;
    if (DrivenByMovementScript(mesh))
      body.type = BodyType::Character;
    else if (mesh.hasPhysics)
      body.type = mesh.isKinematic ? BodyType::Kinematic : BodyType::Dynamic;
    else
      body.type = BodyType::Static;

    const glm::mat4 world = renderer.GetMesh3DWorldTRS(i);
    if (collider) {
      body.shape = MakeWorldShape(mesh.collider, world);
      // Exact triangles for things physics never moves; movers keep the box.
      if (mesh.collider.shape == ColliderShape::Mesh &&
          (body.type == BodyType::Static || body.type == BodyType::Kinematic))
        if (const TriangleMeshCollider *tris = renderer.GetMeshCollider(i))
          body.shape = MakeMeshShape(*tris);
    } else {
      body.shape.center = glm::vec3(world[3]);
    }
    if (body.type == BodyType::Dynamic) {
      body.inverseMass = 1.0f / std::max(mesh.mass, 1e-4f);
      body.drag = mesh.drag;
      body.gravity = mesh.useGravity ? glm::vec3(0.0f, mesh.gravityY, 0.0f)
                                     : glm::vec3(0.0f);
      if (auto fit = pendingForces_.find(i); fit != pendingForces_.end())
        body.gravity += fit->second * body.inverseMass;
      if (auto it = velocities_.find(i); it != velocities_.end())
        body.velocity = it->second;
    }
    world_.bodies.push_back(body);
  }
  pendingForces_.clear();
  // A child collider rides on its parent; they must not push each other.
  world_.ignorePair = [&renderer](size_t a, size_t b) {
    return IsAncestor(renderer, a, b) || IsAncestor(renderer, b, a);
  };
  world_.Step(deltaSeconds);
  world_.ignorePair = nullptr;

  grounded_.clear();
  for (const PhysicsBody &body : world_.bodies) {
    const size_t i = body.owner;
    grounded_[i] = body.grounded;
    if (body.type == BodyType::Dynamic) {
      velocities_[i] = Finite(body.velocity) ? body.velocity : glm::vec3(0.0f);
      renderer.meshes3d[i].velocity = velocities_[i];
    }
    if (body.type != BodyType::Dynamic && body.type != BodyType::Character)
      continue;
    glm::vec3 local = renderer.GetMesh3DPosition(i);
    if (Finite(body.displacement) && glm::dot(body.displacement, body.displacement) > 0.0f) {
      const glm::vec3 worldPos = renderer.GetMesh3DWorldPosition(i) + body.displacement;
      local = worldPos;
      const int parent = renderer.GetMesh3DParent(i);
      if (parent >= 0)
        local = glm::vec3(glm::inverse(renderer.GetMesh3DWorldTRS((size_t)parent)) *
                          glm::vec4(worldPos, 1.0f));
      if (Finite(local))
        renderer.SetMesh3DTransform(i, local, renderer.GetMesh3DRotation(i),
                                    renderer.GetMesh3DScale(i));
    }
    if (body.type == BodyType::Character && movement)
      movement->SetGroundSupport(i, body.grounded, local.y);
  }
}

} // namespace ilmeee
