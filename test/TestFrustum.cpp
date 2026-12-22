#include "core_engine/Frustum.hpp"
#include <cstdio>
#include <cstdlib>
#include <glm/gtc/matrix_transform.hpp>

namespace {

int gFailures = 0;

void Check(bool cond, const char *msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++gFailures;
  }
}

void TestPerspective() {
  const glm::mat4 view =
      glm::lookAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
                  glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 proj =
      glm::perspective(glm::radians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
  const ilmeee::Frustum f = ilmeee::Frustum::FromViewProj(proj * view);
  Check(f.valid, "perspective frustum valid");

  const glm::vec3 unitMin(-0.5f), unitMax(0.5f);
  // Center in view
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, -10}), unitMin,
                        unitMax),
        "perspective: box in front is visible");
  // Behind camera
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, 5}), unitMin,
                         unitMax),
        "perspective: box behind camera is culled");
  // Beyond far plane
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, -105}), unitMin,
                         unitMax),
        "perspective: box beyond far plane is culled");
  // Far left / right / top / bottom
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {-50, 0, -10}),
                         unitMin, unitMax),
        "perspective: box far left is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {50, 0, -10}), unitMin,
                         unitMax),
        "perspective: box far right is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 50, -10}), unitMin,
                         unitMax),
        "perspective: box far above is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, -50, -10}),
                         unitMin, unitMax),
        "perspective: box far below is culled");
  // Straddling near plane (0..1 Vulkan depth)
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, -0.2f}),
                        glm::vec3(-1.0f), glm::vec3(1.0f)),
        "perspective: box straddling near plane is visible");
  // Straddling right frustum edge (at z=-10, half-width ~ 10*tan(30)*16/9 ~ 10.26)
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {10.5f, 0, -10}),
                        unitMin, unitMax),
        "perspective: box straddling right edge is visible");
  // Flat quad (zero Z thickness, like Sprite / WorldText)
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, -5}),
                        {-0.5f, -0.5f, 0.0f}, {0.5f, 0.5f, 0.0f}),
        "perspective: flat quad in view is visible");
  // Rotated & scaled box reaching into view
  glm::mat4 rotated = glm::translate(glm::mat4(1.0f), {12.0f, 0.0f, -10.0f});
  rotated = glm::rotate(rotated, glm::radians(45.0f), {0, 0, 1});
  rotated = glm::scale(rotated, {4.0f, 1.0f, 1.0f});
  Check(f.IntersectsOBB(rotated, unitMin, unitMax),
        "perspective: rotated/scaled OBB reaching into view is visible");

  // Spheres (point/spot lights)
  Check(f.IntersectsSphere({0, 0, -10}, 1.0f),
        "perspective: sphere inside is visible");
  Check(f.IntersectsSphere({0, 0, 2.0f}, 3.0f),
        "perspective: sphere behind camera reaching past near is visible");
  Check(!f.IntersectsSphere({0, 0, 5.0f}, 1.0f),
        "perspective: sphere completely behind camera is culled");
  Check(!f.IntersectsSphere({20.0f, 0, -10.0f}, 2.0f),
        "perspective: sphere far right is culled");
  Check(f.IntersectsSphere({12.0f, 0, -10.0f}, 3.0f),
        "perspective: sphere overlapping right edge is visible");
}

void TestOrtho() {
  const glm::mat4 view =
      glm::lookAt(glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3(0.0f, 0.0f, -1.0f),
                  glm::vec3(0.0f, 1.0f, 0.0f));
  const glm::mat4 proj =
      glm::orthoRH_ZO(-10.0f, 10.0f, -5.0f, 5.0f, -50.0f, 50.0f);
  const ilmeee::Frustum f = ilmeee::Frustum::FromViewProj(proj * view);
  Check(f.valid, "ortho frustum valid");

  const glm::vec3 unitMin(-0.5f), unitMax(0.5f);
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, 0}), unitMin,
                        unitMax),
        "ortho: box at origin is visible");
  Check(f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {9.8f, 0, 0}), unitMin,
                        unitMax),
        "ortho: box straddling right edge is visible");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {12.0f, 0, 0}),
                         unitMin, unitMax),
        "ortho: box outside right edge is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 7.0f, 0}), unitMin,
                         unitMax),
        "ortho: box above top is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, -60.0f}),
                         unitMin, unitMax),
        "ortho: box beyond far is culled");
  Check(!f.IntersectsOBB(glm::translate(glm::mat4(1.0f), {0, 0, 60.0f}),
                         unitMin, unitMax),
        "ortho: box before near is culled");
}

} // namespace

int main() {
  TestPerspective();
  TestOrtho();
  if (gFailures == 0) {
    std::printf("TestFrustum: ALL PASSED\n");
    return 0;
  }
  std::fprintf(stderr, "TestFrustum: %d failure(s)\n", gFailures);
  return 1;
}
