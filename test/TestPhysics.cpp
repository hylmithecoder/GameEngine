// Collision physics solver (PhysicsWorld.cpp): shapes, contacts, resting,
// bouncing, friction, characters, kinematic pushers and triggers.
//
//   cmake --build build --target TestPhysics && ./build/bin/TestPhysics

#include "../include/core_engine/Physics.hpp"
#include <cmath>
#include <cstdio>
#include <glm/gtc/matrix_transform.hpp>

using namespace ilmeee;

static int g_failures = 0;
static int g_checks = 0;

#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failures;                                                            \
      std::fprintf(stderr, "  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                          \
  } while (0)

static bool Near(float a, float b, float eps = 0.02f) {
  return std::fabs(a - b) <= eps;
}

static PhysicsShape Box(glm::vec3 center, glm::vec3 half) {
  PhysicsShape s;
  s.shape = ColliderShape::Box;
  s.center = center;
  s.halfExtents = half;
  return s;
}

static PhysicsShape Sphere(glm::vec3 center, float radius) {
  PhysicsShape s;
  s.shape = ColliderShape::Sphere;
  s.center = center;
  s.radius = radius;
  return s;
}

static PhysicsShape Capsule(glm::vec3 center, float radius, float halfSegment) {
  PhysicsShape s;
  s.shape = ColliderShape::Capsule;
  s.center = center;
  s.radius = radius;
  s.halfSegment = halfSegment;
  return s;
}

static PhysicsBody Body(size_t owner, BodyType type, PhysicsShape shape) {
  PhysicsBody b;
  b.owner = owner;
  b.type = type;
  b.shape = shape;
  if (type == BodyType::Dynamic) b.gravity = {0.0f, -9.81f, 0.0f};
  return b;
}

// Floor: 20 x 1 x 20 box whose top face is y = 0.
static PhysicsBody Floor(size_t owner = 0) {
  return Body(owner, BodyType::Static, Box({0, -0.5f, 0}, {10, 0.5f, 10}));
}

static void Run(PhysicsWorld &world, float seconds) {
  for (int i = 0; i < (int)(seconds * 60.0f); ++i) world.Step(1.0f / 60.0f);
}

int main() {
  // 1. Contacts per shape pair, normal from a to b.
  {
    Contact c;
    CHECK(Collide(Sphere({0, 0, 0}, 1), Sphere({1.5f, 0, 0}, 1), c));
    CHECK(Near(c.depth, 0.5f, 1e-4f) && Near(c.normal.x, 1, 1e-4f));
    CHECK(!Collide(Sphere({0, 0, 0}, 1), Sphere({3, 0, 0}, 1), c));
    // Within the margin: touching, negative depth.
    CHECK(Collide(Sphere({0, 0, 0}, 1), Sphere({2.01f, 0, 0}, 1), c, 0.02f));
    CHECK(c.depth < 0.0f);

    CHECK(Collide(Box({0, 0, 0}, {1, 1, 1}), Sphere({0, 1.5f, 0}, 1), c));
    CHECK(Near(c.depth, 0.5f, 1e-4f) && Near(c.normal.y, 1, 1e-4f));
    CHECK(Collide(Sphere({0, 1.5f, 0}, 1), Box({0, 0, 0}, {1, 1, 1}), c));
    CHECK(Near(c.normal.y, -1, 1e-4f));
    // Sphere centre inside the box: still pushed out the nearest face.
    CHECK(Collide(Box({0, 0, 0}, {2, 1, 2}), Sphere({0, 0.8f, 0}, 0.5f), c));
    CHECK(Near(c.normal.y, 1, 1e-4f) && Near(c.depth, 0.7f, 1e-4f));

    CHECK(Collide(Box({0, 0, 0}, {1, 1, 1}), Box({0, 1.8f, 0}, {1, 1, 1}), c));
    CHECK(Near(c.depth, 0.2f, 1e-4f) && Near(c.normal.y, 1, 1e-4f));
    CHECK(!Collide(Box({0, 0, 0}, {1, 1, 1}), Box({2.5f, 0, 0}, {1, 1, 1}), c));
    // A box turned 45° about Y: its corner reaches x = 1 + sqrt(2).
    PhysicsShape turned = Box({2.3f, 0, 0}, {1, 1, 1});
    turned.axes = glm::mat3(glm::rotate(glm::mat4(1.0f), glm::radians(45.0f), {0, 1, 0}));
    CHECK(Collide(Box({0, 0, 0}, {1, 1, 1}), turned, c));
    CHECK(c.normal.x > 0.9f);

    // Upright capsule standing into a floor; lying capsule beside a wall.
    CHECK(Collide(Box({0, -0.5f, 0}, {5, 0.5f, 5}), Capsule({0, 0.9f, 0}, 0.3f, 0.7f), c));
    CHECK(Near(c.normal.y, 1, 1e-4f) && Near(c.depth, 0.1f, 1e-4f));
    CHECK(Collide(Capsule({0, 0, 0}, 0.5f, 1.0f), Capsule({0.8f, 0.5f, 0}, 0.5f, 1.0f), c));
    CHECK(Near(c.normal.x, 1, 1e-4f) && Near(c.depth, 0.2f, 1e-4f));
  }

  // 2. World shapes follow the object's transform and scale.
  {
    ColliderComponent col;
    col.enabled = true;
    col.center = {0, 0.5f, 0};
    col.size = {1, 1, 1};
    glm::mat4 M = glm::translate(glm::mat4(1.0f), {1, 2, 3});
    M = glm::scale(M, {2, 3, 4});
    PhysicsShape s = MakeWorldShape(col, M);
    CHECK(Near(s.center.y, 3.5f, 1e-4f) && Near(s.center.x, 1, 1e-4f));
    CHECK(Near(s.halfExtents.x, 1, 1e-4f) && Near(s.halfExtents.y, 1.5f, 1e-4f) &&
          Near(s.halfExtents.z, 2, 1e-4f));
    col.shape = ColliderShape::Capsule;
    col.radius = 0.5f;
    col.height = 2.0f;
    s = MakeWorldShape(col, M);
    CHECK(Near(s.radius, 2.0f, 1e-4f));               // max(sx, sz) * r
    CHECK(Near(s.halfSegment, 1.0f, 1e-4f));          // 2 * 0.5 * 3 - 2
    glm::vec3 lo, hi;
    ShapeBounds(s, lo, hi);
    CHECK(Near(hi.y - lo.y, 6.0f, 1e-4f));
  }

  // 3. Fitting: a box takes the bounds; a flat plane gets thickness below.
  {
    ColliderComponent col;
    FitColliderToBounds(col, {-1, 0, -2}, {1, 2, 2});
    CHECK(col.center == glm::vec3(0, 1, 0) && col.size == glm::vec3(2, 2, 4));
    FitColliderToBounds(col, {-5, 0, -5}, {5, 0, 5});
    CHECK(Near(col.center.y + col.size.y * 0.5f, 0.0f, 1e-5f)); // top = surface
    CHECK(col.size.y > 0.05f);
    col.shape = ColliderShape::Capsule;
    FitColliderToBounds(col, {-0.25f, 0, -0.25f}, {0.25f, 1.8f, 0.25f});
    CHECK(Near(col.radius, 0.25f, 1e-5f) && Near(col.height, 1.8f, 1e-5f));
    col.friction = NAN;
    col.size = {-2, 1, 1};
    col.Clamp();
    CHECK(col.friction == ColliderComponent().friction && col.size.x == 2.0f);
  }

  // 3b. A character's capsule follows the body, not the arms of its pose.
  {
    // Vertices of a 1.5 tall person: legs + torso 0.3 wide, head, and arms
    // reaching from the shoulders to `handX`, `handY`.
    const auto person = [](float handX, float handY) {
      std::vector<glm::vec3> v;
      const auto ring = [&](glm::vec3 c, float rx, float rz) {
        for (int k = 0; k < 12; ++k) {
          const float a = glm::radians(30.0f * k);
          v.push_back(c + glm::vec3(std::cos(a) * rx, 0, std::sin(a) * rz));
        }
      };
      for (float y = 0.0f; y <= 1.3f; y += 0.02f) ring({0, y, 0}, 0.15f, 0.1f);
      for (float y = 1.3f; y <= 1.5f; y += 0.02f) ring({0, y, 0}, 0.1f, 0.1f);
      for (int side : {-1, 1})
        for (float t = 0; t <= 1.0f; t += 0.01f)
          ring({side * glm::mix(0.15f, handX, t), glm::mix(1.22f, handY, t), 0}, 0.03f, 0.03f);
      return v;
    };
    for (const auto &[handX, handY] : {std::pair{0.55f, 1.22f}, {0.5f, 0.85f}}) { // T, A
      const auto points = person(handX, handY);
      glm::vec3 lo(1e9f), hi(-1e9f);
      for (const auto &p : points) lo = glm::min(lo, p), hi = glm::max(hi, p);
      CHECK(LooksUpright(lo, hi));
      ColliderComponent col;
      col.shape = ColliderShape::Capsule;
      FitColliderToBounds(col, lo, hi);
      CHECK(col.radius > 0.45f); // the box fit alone is as wide as the arms
      FitCapsuleToCharacter(col, points);
      CHECK(Near(col.radius, 0.15f, 0.02f));
      CHECK(Near(col.height, 1.5f, 0.03f) && Near(col.center.y, 0.75f, 0.02f));
      CHECK(Near(col.center.x, 0.0f, 0.01f) && Near(col.center.z, 0.0f, 0.01f));
    }
    // Other shapes and empty meshes are left alone; animals are not people.
    ColliderComponent box;
    FitCapsuleToCharacter(box, person(0.5f, 1.2f));
    CHECK(box.size == ColliderComponent().size && box.radius == ColliderComponent().radius);
    ColliderComponent none;
    none.shape = ColliderShape::Capsule;
    FitCapsuleToCharacter(none, {});
    CHECK(none.radius == ColliderComponent().radius);
    CHECK(!LooksUpright({-0.3f, 0, -1.0f}, {0.3f, 1.0f, 1.0f}));
  }

  // 3c. A Mesh collider built with the drawn transform (object * autoFit)
  // is the size the model is drawn at, whatever units its file used.
  {
    const std::vector<glm::vec3> file = {{-5, 0, 0}, {5, 0, 0}, {0, 15, 0}, {0, 0, 2}};
    const std::vector<uint32_t> tris = {0, 1, 2, 0, 1, 3};
    const glm::mat4 object = glm::translate(glm::mat4(1.0f), {3, 1, 0});
    const glm::mat4 autoFit = glm::scale(glm::mat4(1.0f), glm::vec3(0.1f));
    TriangleMeshCollider mesh;
    mesh.Build(file, tris, object * autoFit);
    CHECK(Near(mesh.Max().y - mesh.Min().y, 1.5f, 1e-4f));
    CHECK(Near(mesh.Min().x, 2.5f, 1e-4f) && Near(mesh.Max().x, 3.5f, 1e-4f));
  }

  // 4. A dropped ball lands on the floor and rests there, grounded.
  {
    PhysicsWorld world;
    world.bodies = {Floor(), Body(1, BodyType::Dynamic, Sphere({0, 3, 0}, 0.5f))};
    Run(world, 3.0f);
    const PhysicsBody &ball = world.bodies[1];
    CHECK(Near(ball.shape.center.y, 0.5f));
    CHECK(std::fabs(ball.velocity.y) < 0.05f);
    CHECK(ball.grounded);
    CHECK(world.Collisions().size() == 1);
    CHECK(world.Collisions()[0].first == 0 && world.Collisions()[0].second == 1);
    CHECK(world.bodies[0].shape.center.y == -0.5f); // static never moves
  }

  // 5. Box stacks rest on each other.
  {
    PhysicsWorld world;
    world.bodies = {Floor(), Body(1, BodyType::Dynamic, Box({0, 1, 0}, {0.5f, 0.5f, 0.5f})),
                    Body(2, BodyType::Dynamic, Box({0.1f, 2.5f, 0}, {0.5f, 0.5f, 0.5f}))};
    Run(world, 3.0f);
    CHECK(Near(world.bodies[1].shape.center.y, 0.5f, 0.03f));
    CHECK(Near(world.bodies[2].shape.center.y, 1.5f, 0.05f));
  }

  // 6. Bounciness sends a ball back up; zero bounciness does not.
  {
    PhysicsWorld world;
    PhysicsBody ball = Body(1, BodyType::Dynamic, Sphere({0, 3, 0}, 0.5f));
    ball.bounciness = 0.8f;
    world.bodies = {Floor(), ball};
    bool wentUp = false;
    for (int i = 0; i < 120; ++i) {
      world.Step(1.0f / 60.0f);
      if (world.bodies[1].velocity.y > 2.0f) wentUp = true;
    }
    CHECK(wentUp);
    PhysicsWorld dull;
    dull.bodies = {Floor(), Body(1, BodyType::Dynamic, Sphere({0, 3, 0}, 0.5f))};
    bool dullUp = false;
    for (int i = 0; i < 120; ++i) {
      dull.Step(1.0f / 60.0f);
      if (dull.bodies[1].velocity.y > 0.5f) dullUp = true;
    }
    CHECK(!dullUp);
  }

  // 7. Friction slows a sliding box; no friction keeps it sliding.
  {
    const auto slide = [](float friction) {
      PhysicsWorld world;
      PhysicsBody floor = Floor();
      floor.friction = friction;
      PhysicsBody box = Body(1, BodyType::Dynamic, Box({0, 0.5f, 0}, {0.5f, 0.5f, 0.5f}));
      box.friction = friction;
      box.velocity = {5, 0, 0};
      world.bodies = {floor, box};
      Run(world, 1.0f);
      return world.bodies[1].velocity.x;
    };
    CHECK(slide(0.0f) > 4.9f);
    CHECK(slide(1.0f) < 0.5f);
  }

  // 8. A character walked into a wall is pushed back out, not grounded;
  //    standing on a box it is grounded.
  {
    PhysicsWorld world;
    world.bodies = {Body(0, BodyType::Static, Box({1.0f, 1, 0}, {0.5f, 1, 2})),
                    Body(1, BodyType::Character, Capsule({0.3f, 0.9f, 0}, 0.3f, 0.6f))};
    world.Step(1.0f / 60.0f);
    const PhysicsBody &c = world.bodies[1];
    CHECK(c.shape.center.x <= 0.2f + 0.01f);
    CHECK(Near(c.displacement.y, 0.0f, 1e-4f));
    CHECK(!c.grounded);

    PhysicsWorld top;
    top.bodies = {Body(0, BodyType::Static, Box({0, 0.5f, 0}, {1, 0.5f, 1})),
                  Body(1, BodyType::Character, Capsule({0, 1.85f, 0}, 0.3f, 0.6f))};
    top.Step(1.0f / 60.0f);
    CHECK(top.bodies[1].grounded);
    CHECK(Near(top.bodies[1].shape.center.y, 1.9f, 0.01f));
  }

  // 9. Kinematic pushes dynamic; heavy dynamic barely moves for light one.
  {
    PhysicsWorld world;
    PhysicsBody crate = Body(1, BodyType::Dynamic, Box({0.8f, 0, 0}, {0.5f, 0.5f, 0.5f}));
    crate.gravity = glm::vec3(0.0f);
    world.bodies = {Body(0, BodyType::Kinematic, Box({0, 0, 0}, {0.5f, 0.5f, 0.5f})), crate};
    world.Step(1.0f / 60.0f);
    CHECK(world.bodies[0].shape.center.x == 0.0f);
    CHECK(world.bodies[1].shape.center.x >= 0.99f);

    PhysicsWorld split;
    PhysicsBody heavy = Body(0, BodyType::Dynamic, Sphere({0, 0, 0}, 0.5f));
    PhysicsBody light = Body(1, BodyType::Dynamic, Sphere({0.8f, 0, 0}, 0.5f));
    heavy.gravity = light.gravity = glm::vec3(0.0f);
    heavy.inverseMass = 1.0f / 9.0f;
    light.inverseMass = 1.0f;
    split.bodies = {heavy, light};
    split.Step(1.0f / 60.0f);
    const float heavyMove = -split.bodies[0].displacement.x;
    const float lightMove = split.bodies[1].displacement.x;
    CHECK(heavyMove > 0.0f && Near(lightMove / heavyMove, 9.0f, 0.1f));
  }

  // 10. Triggers report overlaps and never push; static-static is ignored.
  {
    PhysicsWorld world;
    PhysicsBody zone = Body(0, BodyType::Static, Box({0, 0, 0}, {1, 1, 1}));
    zone.trigger = true;
    PhysicsBody player = Body(1, BodyType::Character, Sphere({0.5f, 0, 0}, 0.5f));
    PhysicsBody prop = Body(2, BodyType::Static, Sphere({-0.5f, 0, 0}, 0.3f));
    world.bodies = {zone, player, prop};
    world.Step(1.0f / 60.0f);
    CHECK(world.Triggers().size() == 1);
    CHECK(world.Triggers()[0].first == 0 && world.Triggers()[0].second == 1);
    CHECK(world.Collisions().empty());
    CHECK(world.bodies[1].displacement == glm::vec3(0.0f));
  }

  // 11. ignorePair (object + its own child) skips the pair.
  {
    PhysicsWorld world;
    world.bodies = {Floor(7), Body(8, BodyType::Dynamic, Sphere({0, 0.2f, 0}, 0.5f))};
    world.bodies[1].gravity = glm::vec3(0.0f);
    world.ignorePair = [](size_t a, size_t b) { return a + b == 15; };
    world.Step(1.0f / 60.0f);
    CHECK(world.bodies[1].displacement == glm::vec3(0.0f));
  }

  // 12. Wireframes: 12 box edges; round shapes produce closed line lists.
  {
    std::vector<glm::vec3> lines;
    AppendShapeWireframe(Box({0, 0, 0}, {1, 1, 1}), lines);
    CHECK(lines.size() == 24);
    lines.clear();
    AppendShapeWireframe(Capsule({0, 0, 0}, 0.5f, 1.0f), lines);
    CHECK(!lines.empty() && lines.size() % 2 == 0);
  }

  // 13. Mesh collider: a floor quad (y = 0) plus a thin wall quad at x = 2,
  //     like a guard post's floor and wall in one model.
  {
    const std::vector<glm::vec3> pos = {
        {-10, 0, -10}, {10, 0, -10}, {10, 0, 10}, {-10, 0, 10}, // floor
        {2, 0, -5},    {2, 0, 5},    {2, 3, 5},   {2, 3, -5}};  // wall
    const std::vector<uint32_t> idx = {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7};
    TriangleMeshCollider tris;
    tris.Build(pos, idx, glm::mat4(1.0f));
    CHECK(tris.TriangleCount() == 4);
    CHECK(Near(tris.Min().x, -10) && Near(tris.Max().y, 3));
    const PhysicsShape mesh = MakeMeshShape(tris);
    CHECK(mesh.shape == ColliderShape::Mesh && mesh.mesh == &tris);

    Contact c;
    // Sphere sunk 0.1 into the floor: pushed up.
    CHECK(Collide(mesh, Sphere({0, 0.4f, 0}, 0.5f), c));
    CHECK(Near(c.normal.y, 1) && Near(c.depth, 0.1f));
    // Reversed order flips the normal.
    CHECK(Collide(Sphere({0, 0.4f, 0}, 0.5f), mesh, c) && Near(c.normal.y, -1));
    // Capsule standing on the floor and pressing into the wall from -x.
    const PhysicsShape walker = Capsule({1.7f, 1.0f, 0}, 0.4f, 0.5f);
    CHECK(Collide(mesh, walker, c));
    // Only sideways contacts (what MoveAndSlide uses on level moves).
    CHECK(CollideMesh(mesh, walker, c, 0.0f, [](const Contact &k) {
      return std::fabs(k.normal.y) < 0.7f;
    }));
    CHECK(Near(c.normal.x, -1) && Near(c.depth, 0.1f));
    // Box against the wall from the other side: pushed to +x.
    CHECK(Collide(mesh, Box({2.4f, 1.5f, 0}, {0.5f, 0.5f, 0.5f}), c));
    CHECK(Near(c.normal.x, 1) && Near(c.depth, 0.1f));
    // Far away: nothing.
    CHECK(!Collide(mesh, Sphere({0, 5, 0}, 0.5f), c));
    // Two meshes never collide with each other.
    CHECK(!Collide(mesh, mesh, c));

    // A dynamic box falls onto the mesh floor and rests there.
    PhysicsWorld world;
    world.bodies = {Body(1, BodyType::Static, mesh),
                    Body(2, BodyType::Dynamic, Box({-3, 2, 0}, {0.5f, 0.5f, 0.5f}))};
    Run(world, 2.0f);
    CHECK(Near(world.bodies[1].shape.center.y, 0.5f, 0.03f));
    CHECK(world.bodies[1].grounded);

    // A character walking into the wall stops in front of it.
    PhysicsWorld walk;
    walk.bodies = {Body(1, BodyType::Static, mesh),
                   Body(2, BodyType::Character, Capsule({0, 0.9f, 0}, 0.4f, 0.5f))};
    for (int i = 0; i < 120; ++i) {
      walk.bodies[1].shape.center.x += 0.05f; // 3 m/s
      walk.Step(1.0f / 60.0f);
    }
    CHECK(walk.bodies[1].shape.center.x < 2.0f - 0.35f);
    CHECK(walk.bodies[1].shape.center.x > 1.0f);

    // Wireframe: three edges per triangle.
    std::vector<glm::vec3> lines;
    AppendShapeWireframe(mesh, lines);
    CHECK(lines.size() == 4 * 6);

    // Transformed build (scaled x2, moved up 1).
    TriangleMeshCollider moved;
    moved.Build(pos, idx,
                glm::scale(glm::translate(glm::mat4(1.0f), {0, 1, 0}), glm::vec3(2.0f)));
    CHECK(Near(moved.Max().y, 7) && Near(moved.Min().x, -20));
    // Degenerate triangles and bad indices are dropped.
    TriangleMeshCollider bad;
    bad.Build(pos, {0, 0, 1, 0, 1, 99}, glm::mat4(1.0f));
    CHECK(bad.Empty());

    // Mesh shape keeps the fitted box (used without geometry) and clamps.
    ColliderComponent cc;
    cc.shape = ColliderShape::Mesh;
    FitColliderToBounds(cc, {-1, 0, -2}, {1, 4, 2});
    CHECK(Near(cc.size.x, 2) && Near(cc.size.y, 4) && Near(cc.center.y, 2));
    CHECK(MakeWorldShape(cc, glm::mat4(1.0f)).shape == ColliderShape::Box);
    cc.Clamp();
    CHECK(cc.shape == ColliderShape::Mesh);
  }

  std::printf("TestPhysics: %d/%d checks passed\n", g_checks - g_failures,
              g_checks);
  return g_failures == 0 ? 0 : 1;
}
