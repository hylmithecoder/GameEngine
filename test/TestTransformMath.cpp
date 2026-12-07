// Round-trip tests for ComposeTRS / DecomposeTRS — the math behind
// "reparent but keep the object where it is" in the scene hierarchy.
//
//   cmake --build build --target TestTransformMath && ./build/bin/TestTransformMath

#include "../include/core_engine/EditorCamera.hpp"
#include "../include/core_engine/TransformMath.hpp"
#include <cstdio>
#include <random>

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

static bool Near(const glm::mat4 &a, const glm::mat4 &b, float eps = 1e-3f) {
  for (int c = 0; c < 4; ++c)
    for (int r = 0; r < 4; ++r)
      if (std::fabs(a[c][r] - b[c][r]) > eps)
        return false;
  return true;
}

int main() {
  std::mt19937 rng(1234);
  std::uniform_real_distribution<float> pos(-50.0f, 50.0f);
  std::uniform_real_distribution<float> rot(-180.0f, 180.0f);
  std::uniform_real_distribution<float> scl(0.2f, 4.0f);

  // 1. Any TRS decomposes back to the same matrix (angles may differ by an
  //    equivalent representation, so compare matrices, not angles).
  int roundTripFails = 0;
  for (int i = 0; i < 2000; ++i) {
    glm::vec3 p(pos(rng), pos(rng), pos(rng));
    glm::vec3 r(rot(rng), rot(rng), rot(rng));
    glm::vec3 s(scl(rng), scl(rng), scl(rng));
    glm::mat4 M = ComposeTRS(p, r, s);
    glm::vec3 p2, r2, s2;
    DecomposeTRS(M, p2, r2, s2);
    if (!Near(M, ComposeTRS(p2, r2, s2)))
      ++roundTripFails;
  }
  CHECK(roundTripFails == 0);

  // 2. Exact values come back for a plain transform.
  {
    glm::vec3 p, r, s;
    DecomposeTRS(ComposeTRS({1, 2, 3}, {10, 20, 30}, {2, 2, 2}), p, r, s);
    CHECK(glm::length(p - glm::vec3(1, 2, 3)) < 1e-4f);
    CHECK(glm::length(r - glm::vec3(10, 20, 30)) < 1e-3f);
    CHECK(glm::length(s - glm::vec3(2, 2, 2)) < 1e-4f);
  }

  // 3. Gimbal lock (y = ±90) still reproduces the matrix.
  for (float y : {90.0f, -90.0f}) {
    glm::mat4 M = ComposeTRS({0, 0, 0}, {35, y, 50}, {1, 1, 1});
    glm::vec3 p, r, s;
    DecomposeTRS(M, p, r, s);
    CHECK(Near(M, ComposeTRS(p, r, s)));
  }

  // 4. Reparent with keep-world, uniform parent scale: child world is
  //    unchanged after local = inverse(parentWorld) * childWorld.
  int reparentFails = 0;
  for (int i = 0; i < 1000; ++i) {
    float k = scl(rng);
    glm::mat4 parent = ComposeTRS({pos(rng), pos(rng), pos(rng)},
                                  {rot(rng), rot(rng), rot(rng)}, {k, k, k});
    glm::mat4 world = ComposeTRS({pos(rng), pos(rng), pos(rng)},
                                 {rot(rng), rot(rng), rot(rng)},
                                 {scl(rng), scl(rng), scl(rng)});
    glm::vec3 p, r, s;
    DecomposeTRS(glm::inverse(parent) * world, p, r, s);
    if (!Near(parent * ComposeTRS(p, r, s), world, 5e-3f))
      ++reparentFails;
  }
  CHECK(reparentFails == 0);

  // 5. Mirrored (negative scale) survives.
  {
    glm::mat4 M = ComposeTRS({0, 0, 0}, {0, 30, 0}, {-1, 1, 1});
    glm::vec3 p, r, s;
    DecomposeTRS(M, p, r, s);
    CHECK(Near(M, ComposeTRS(p, r, s)));
  }

  // 6. Scene view camera: 2D <-> 3D, rays, pan, zoom.
  {
    const auto close = [](const glm::vec3 &a, const glm::vec3 &b,
                          float eps = 2e-3f) {
      return glm::all(glm::lessThan(glm::abs(a - b), glm::vec3(eps)));
    };
    const float W = 1600.0f, H = 900.0f;
    // World point -> panel pixel through the matrices the renderer uses.
    const auto pixel = [&](const EditorCamera &c, const glm::vec3 &p) {
      const glm::vec4 q = c.Proj(W / H) * c.View() * glm::vec4(p, 1.0f);
      return glm::vec3((q.x / q.w * 0.5f + 0.5f) * W,
                       (0.5f - q.y / q.w * 0.5f) * H, q.z / q.w);
    };
    EditorCamera cam;
    cam.position = {3.0f, 8.0f, 12.0f};
    cam.yaw = -110.0f;
    cam.pitch = -35.0f;
    const EditorCamera before = cam;

    for (ViewPlane plane : {ViewPlane::Front, ViewPlane::Top, ViewPlane::Side}) {
      cam = before;
      cam.Enter2D(plane, {0, 1, 0});
      CHECK(cam.ortho && close(cam.Forward(), -ViewPlaneNormal(plane)));
      CHECK(std::fabs(cam.position.y) < 1e-3f); // looked-at ground point
      const glm::vec3 c = pixel(cam, cam.position);
      CHECK(std::fabs(c.x - W / 2) < 0.1f && std::fabs(c.y - H / 2) < 0.1f);
      // Everything near the plane is inside Vulkan's 0..1 depth range.
      for (float d : {-900.0f, -1.0f, 1.0f, 900.0f}) {
        const float z = pixel(cam, cam.position + cam.Forward() * d).z;
        CHECK(z > 0.0f && z < 1.0f);
      }
      // A flat object turned to the plane faces the viewer, upright.
      const glm::mat4 R = ComposeTRS({0, 0, 0}, ViewPlaneFacing(plane), {1, 1, 1});
      CHECK(close(glm::vec3(R[2]), ViewPlaneNormal(plane)));
      CHECK(close(glm::vec3(R[1]), cam.Up()));
      // And back to the exact 3D view we came from.
      cam.Enter3D();
      CHECK(!cam.ortho && close(cam.position, before.position));
      CHECK(cam.yaw == before.yaw && cam.pitch == before.pitch);
    }

    // Rays pass through the pixel they were made from, in both views.
    for (int mode = 0; mode < 2; ++mode) {
      cam = before;
      if (mode)
        cam.Enter2D(ViewPlane::Top, {0, 1, 0});
      glm::vec3 o, d;
      cam.Ray(321.0f, 654.0f, W, H, o, d);
      const glm::vec3 p = pixel(cam, o + d * (mode ? 1000.0f : 10.0f));
      CHECK(std::fabs(p.x - 321.0f) < 0.2f && std::fabs(p.y - 654.0f) < 0.2f);
    }

    // Panning carries the content with the mouse; zoom holds the cursor.
    cam = before;
    cam.Enter2D(ViewPlane::Front, {0, 1, 0});
    const glm::vec3 mark = cam.position + glm::vec3(1.0f, 0.5f, 0.0f);
    glm::vec3 a = pixel(cam, mark);
    cam.Pan(40.0f, -25.0f, H);
    glm::vec3 b = pixel(cam, mark);
    CHECK(std::fabs(b.x - a.x - 40.0f) < 0.1f);
    CHECK(std::fabs(b.y - a.y + 25.0f) < 0.1f);
    cam.ZoomAt(3.0f, b.x, b.y, W, H);
    const glm::vec3 z = pixel(cam, mark);
    CHECK(std::fabs(z.x - b.x) < 0.2f && std::fabs(z.y - b.y) < 0.2f);

    // Framing fits the box in both views.
    for (int mode = 0; mode < 2; ++mode) {
      cam = before;
      if (mode)
        cam.Enter2D(ViewPlane::Top, {0, 1, 0});
      const glm::vec3 lo(-20, 0, 5), hi(30, 4, 15);
      cam.Frame(lo, hi, W / H);
      bool inside = true;
      for (int k = 0; k < 8; ++k) {
        const glm::vec3 p = pixel(cam, {k & 1 ? hi.x : lo.x, k & 2 ? hi.y : lo.y,
                                        k & 4 ? hi.z : lo.z});
        inside &= p.x >= 0 && p.x <= W && p.y >= 0 && p.y <= H;
      }
      CHECK(inside);
    }
  }

  std::printf("%d/%d checks passed\n", g_checks - g_failures, g_checks);
  return g_failures == 0 ? 0 : 1;
}
