#pragma once
// Lightweight 3D particle emitter component for horror atmospheres: floating
// dust motes, rising smoke, low-lying drifting mist, and falling ash/embers.
// Saved per entity via SceneParams v1.25 ("particle.*"), so any GameObject can
// carry an emitter without bumping the binary scene version, and every numeric
// property can be faded at runtime by scripts or MCP.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <string_view>
#include <vector>

namespace ilmeee {

struct ParticleEmitterComponent {
  bool enabled = false;
  bool playing = true;  // spawns new particles while true
  bool prewarm = true;  // pre-simulates on start so mist/dust is present on frame 1
  bool additive = false; // false = alpha blend (smoke/mist), true = glow (dust/embers)

  float rate = 20.0f;            // particles per second (0..500)
  int maxParticles = 256;        // cap per emitter (1..2048)
  float lifetime = 4.0f;         // seconds (0.1..30)
  float lifetimeVariance = 0.35f; // +/- fraction (0..0.9)

  glm::vec3 boxSize{3.0f, 2.0f, 3.0f}; // spawn box extents in world units
  glm::vec3 velocity{0.0f, 0.35f, 0.0f};
  float velocitySpread = 0.25f;
  float gravity = 0.0f;          // world units / s^2
  float turbulence = 0.25f;      // smooth wandering drift

  float sizeStart = 0.12f;       // billboard diameter at birth
  float sizeEnd = 0.24f;         // billboard diameter at death
  glm::vec4 colorStart{0.85f, 0.85f, 0.82f, 0.35f};
  glm::vec4 colorEnd{0.75f, 0.75f, 0.75f, 0.0f};
  float softness = 0.75f;        // 0.05 crisp mote .. 1.0 soft cloud puff
  float spin = 0.3f;             // billboard rotation speed (rad/s)

  template <class S, class V> static void Fields(S &s, V &&v) {
    v("enabled", s.enabled);
    v("playing", s.playing);
    v("prewarm", s.prewarm);
    v("additive", s.additive);
    v("rate", s.rate, 0.0f, 500.0f);
    v("maxParticles", s.maxParticles, 1.0f, 2048.0f);
    v("lifetime", s.lifetime, 0.1f, 30.0f);
    v("lifetimeVariance", s.lifetimeVariance, 0.0f, 0.9f);
    v("boxSize", s.boxSize, 0.0f, 100.0f);
    v("velocity", s.velocity, -50.0f, 50.0f);
    v("velocitySpread", s.velocitySpread, 0.0f, 50.0f);
    v("gravity", s.gravity, -30.0f, 30.0f);
    v("turbulence", s.turbulence, 0.0f, 10.0f);
    v("sizeStart", s.sizeStart, 0.005f, 20.0f);
    v("sizeEnd", s.sizeEnd, 0.005f, 20.0f);
    v("colorStart", s.colorStart, 0.0f, 2.0f);
    v("colorEnd", s.colorEnd, 0.0f, 2.0f);
    v("softness", s.softness, 0.05f, 1.0f);
    v("spin", s.spin, -10.0f, 10.0f);
  }

  void Clamp() {
    const ParticleEmitterComponent def;
    const auto fix = [](float &v, float lo, float hi, float fb) {
      v = std::isfinite(v) ? glm::clamp(v, lo, hi) : fb;
    };
    fix(rate, 0.0f, 500.0f, def.rate);
    maxParticles = std::clamp(maxParticles, 1, 2048);
    fix(lifetime, 0.1f, 30.0f, def.lifetime);
    fix(lifetimeVariance, 0.0f, 0.9f, def.lifetimeVariance);
    for (int c = 0; c < 3; ++c) {
      fix(boxSize[c], 0.0f, 100.0f, def.boxSize[c]);
      fix(velocity[c], -50.0f, 50.0f, def.velocity[c]);
    }
    fix(velocitySpread, 0.0f, 50.0f, def.velocitySpread);
    fix(gravity, -30.0f, 30.0f, def.gravity);
    fix(turbulence, 0.0f, 10.0f, def.turbulence);
    fix(sizeStart, 0.005f, 20.0f, def.sizeStart);
    fix(sizeEnd, 0.005f, 20.0f, def.sizeEnd);
    for (int c = 0; c < 3; ++c) {
      fix(colorStart[c], 0.0f, 2.0f, def.colorStart[c]);
      fix(colorEnd[c], 0.0f, 2.0f, def.colorEnd[c]);
    }
    fix(colorStart.a, 0.0f, 1.0f, def.colorStart.a);
    fix(colorEnd.a, 0.0f, 1.0f, def.colorEnd.a);
    fix(softness, 0.05f, 1.0f, def.softness);
    fix(spin, -10.0f, 10.0f, def.spin);
  }

  bool operator==(const ParticleEmitterComponent &) const = default;
};

struct ParticlePreset {
  const char *id;
  const char *label;
  const char *tooltip;
  ParticleEmitterComponent settings;
};

inline constexpr ParticlePreset kParticlePresets[] = {
    {"dust",
     "Dust",
     "Slow floating dust motes catching the light",
     {.enabled = true,
      .playing = true,
      .prewarm = true,
      .additive = true,
      .rate = 26.0f,
      .maxParticles = 220,
      .lifetime = 6.0f,
      .lifetimeVariance = 0.4f,
      .boxSize = {4.0f, 2.5f, 4.0f},
      .velocity = {0.03f, 0.02f, 0.02f},
      .velocitySpread = 0.06f,
      .gravity = 0.0f,
      .turbulence = 0.18f,
      .sizeStart = 0.045f,
      .sizeEnd = 0.05f,
      .colorStart = {0.98f, 0.94f, 0.84f, 0.65f},
      .colorEnd = {0.95f, 0.90f, 0.80f, 0.0f},
      .softness = 0.40f,
      .spin = 0.2f}},
    {"smoke",
     "Smoke",
     "Rising billowing dark smoke (vents, candles, fire)",
     {.enabled = true,
      .playing = true,
      .prewarm = true,
      .additive = false,
      .rate = 20.0f,
      .maxParticles = 180,
      .lifetime = 3.8f,
      .lifetimeVariance = 0.3f,
      .boxSize = {0.5f, 0.15f, 0.5f},
      .velocity = {0.0f, 0.85f, 0.0f},
      .velocitySpread = 0.22f,
      .gravity = 0.08f,
      .turbulence = 0.45f,
      .sizeStart = 0.38f,
      .sizeEnd = 1.65f,
      .colorStart = {0.30f, 0.30f, 0.33f, 0.45f},
      .colorEnd = {0.22f, 0.22f, 0.25f, 0.0f},
      .softness = 0.92f,
      .spin = 0.5f}},
    {"mist",
     "Thin Mist",
     "Low-lying drifting mist / kabut tipis over the floor",
     {.enabled = true,
      .playing = true,
      .prewarm = true,
      .additive = false,
      .rate = 14.0f,
      .maxParticles = 140,
      .lifetime = 7.0f,
      .lifetimeVariance = 0.35f,
      .boxSize = {6.0f, 0.45f, 6.0f},
      .velocity = {0.22f, 0.03f, 0.08f},
      .velocitySpread = 0.12f,
      .gravity = 0.0f,
      .turbulence = 0.22f,
      .sizeStart = 1.8f,
      .sizeEnd = 3.2f,
      .colorStart = {0.72f, 0.76f, 0.80f, 0.20f},
      .colorEnd = {0.68f, 0.72f, 0.76f, 0.0f},
      .softness = 0.98f,
      .spin = 0.15f}},
    {"ash",
     "Ash",
     "Drifting grey ash flakes falling through the air",
     {.enabled = true,
      .playing = true,
      .prewarm = true,
      .additive = false,
      .rate = 32.0f,
      .maxParticles = 240,
      .lifetime = 5.5f,
      .lifetimeVariance = 0.35f,
      .boxSize = {5.0f, 3.5f, 5.0f},
      .velocity = {0.15f, -0.32f, 0.05f},
      .velocitySpread = 0.18f,
      .gravity = -0.05f,
      .turbulence = 0.45f,
      .sizeStart = 0.055f,
      .sizeEnd = 0.035f,
      .colorStart = {0.92f, 0.88f, 0.82f, 0.70f},
      .colorEnd = {0.60f, 0.56f, 0.52f, 0.0f},
      .softness = 0.32f,
      .spin = 1.4f}},
};

inline bool ApplyParticlePreset(ParticleEmitterComponent &out,
                                std::string_view id) {
  for (const auto &p : kParticlePresets)
    if (id == p.id) {
      out = p.settings;
      return true;
    }
  return false;
}

// Runtime simulation state (one per Mesh3D, never serialized).
struct Particle {
  glm::vec3 pos{0.0f};
  glm::vec3 vel{0.0f};
  float age = 0.0f;
  float lifetime = 1.0f;
  float angle = 0.0f;
  float spin = 0.0f;
  float seed = 0.0f;
};

struct ParticleRuntime {
  std::vector<Particle> particles;
  float spawnAccum = 0.0f;
  bool prewarmed = false;
  uint32_t rng = 0x9E3779B9u;

  void Reset(uint64_t objectId = 0) {
    particles.clear();
    spawnAccum = 0.0f;
    prewarmed = false;
    rng = static_cast<uint32_t>(objectId ^ (objectId >> 32)) * 2654435761u;
    if (rng == 0)
      rng = 0x9E3779B9u;
  }
};

// Vertex layout for camera-facing particle billboards (44 bytes).
struct ParticleVertex {
  glm::vec3 pos;
  glm::vec2 uv;     // [-1, +1]
  glm::vec4 color;  // RGBA
  glm::vec2 params; // x = softness, y = per-particle seed
};

// Advances one emitter by `dt` seconds at `origin` (world position).
void StepParticleEmitter(const ParticleEmitterComponent &cfg,
                         ParticleRuntime &rt, const glm::vec3 &origin,
                         float dt, uint64_t objectId = 0);

// Spawns `count` particles immediately (clamped by maxParticles).
void BurstParticleEmitter(const ParticleEmitterComponent &cfg,
                          ParticleRuntime &rt, const glm::vec3 &origin,
                          int count, uint64_t objectId = 0);

// Builds camera-facing billboard quads into `outVerts` (alpha particles sorted
// back-to-front along `camForward`).
void BuildParticleBillboards(const ParticleEmitterComponent &cfg,
                             const ParticleRuntime &rt,
                             const glm::vec3 &camPos,
                             const glm::vec3 &camRight,
                             const glm::vec3 &camUp,
                             const glm::vec3 &camForward,
                             std::vector<ParticleVertex> &outAlpha,
                             std::vector<ParticleVertex> &outAdditive);

} // namespace ilmeee
