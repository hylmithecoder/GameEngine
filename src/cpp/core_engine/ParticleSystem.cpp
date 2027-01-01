#include "../../../include/core_engine/ParticleSystem.hpp"
#include <algorithm>
#include <cmath>

namespace ilmeee {
namespace {

float Rand01(uint32_t &state) {
  if (state == 0)
    state = 0x9E3779B9u;
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return static_cast<float>(state & 0x00FFFFFFu) * (1.0f / 16777216.0f);
}

float RandSigned(uint32_t &state) { return Rand01(state) * 2.0f - 1.0f; }

void SpawnOne(const ParticleEmitterComponent &cfg, ParticleRuntime &rt,
              const glm::vec3 &origin) {
  if ((int)rt.particles.size() >= cfg.maxParticles)
    return;
  Particle p;
  p.pos = origin + glm::vec3(RandSigned(rt.rng) * cfg.boxSize.x * 0.5f,
                             RandSigned(rt.rng) * cfg.boxSize.y * 0.5f,
                             RandSigned(rt.rng) * cfg.boxSize.z * 0.5f);
  p.vel = cfg.velocity + glm::vec3(RandSigned(rt.rng), RandSigned(rt.rng),
                                   RandSigned(rt.rng)) *
                             cfg.velocitySpread;
  const float var = 1.0f + RandSigned(rt.rng) * cfg.lifetimeVariance;
  p.lifetime = std::max(0.05f, cfg.lifetime * var);
  p.age = 0.0f;
  p.angle = Rand01(rt.rng) * 6.2831853f;
  p.spin = cfg.spin * (0.4f + 0.6f * Rand01(rt.rng)) *
           (Rand01(rt.rng) < 0.5f ? -1.0f : 1.0f);
  p.seed = Rand01(rt.rng) * 100.0f;
  rt.particles.push_back(p);
}

void Integrate(const ParticleEmitterComponent &cfg, ParticleRuntime &rt,
               const glm::vec3 &origin, float dt) {
  if (cfg.playing && cfg.rate > 0.0f) {
    rt.spawnAccum += cfg.rate * dt;
    const int toSpawn = std::min((int)rt.spawnAccum, 128);
    rt.spawnAccum -= (float)toSpawn;
    for (int i = 0; i < toSpawn; ++i)
      SpawnOne(cfg, rt, origin);
  }
  const float turb = cfg.turbulence;
  size_t write = 0;
  for (size_t i = 0; i < rt.particles.size(); ++i) {
    Particle &p = rt.particles[i];
    p.age += dt;
    if (p.age >= p.lifetime)
      continue;
    p.vel.y += cfg.gravity * dt;
    glm::vec3 wander(0.0f);
    if (turb > 0.0f) {
      const float phase = p.age * 1.4f + p.seed;
      wander = glm::vec3(std::sin(phase * 1.13f + p.pos.y * 0.7f),
                         std::cos(phase * 0.87f + p.pos.x * 0.6f) * 0.5f,
                         std::cos(phase * 1.29f + p.pos.z * 0.7f)) *
               turb;
    }
    p.pos += (p.vel + wander) * dt;
    p.angle += p.spin * dt;
    if (write != i)
      rt.particles[write] = p;
    ++write;
  }
  rt.particles.resize(write);
}

} // namespace

void StepParticleEmitter(const ParticleEmitterComponent &input,
                         ParticleRuntime &rt, const glm::vec3 &origin,
                         float dt, uint64_t objectId) {
  if (!input.enabled) {
    if (!rt.particles.empty() || rt.prewarmed)
      rt.Reset(objectId);
    return;
  }
  ParticleEmitterComponent cfg = input;
  cfg.Clamp();
  if ((int)rt.particles.size() > cfg.maxParticles)
    rt.particles.resize((size_t)cfg.maxParticles);

  if (!rt.prewarmed) {
    rt.prewarmed = true;
    if (objectId && rt.rng == 0x9E3779B9u)
      rt.Reset(objectId);
    rt.prewarmed = true;
    if (cfg.prewarm && cfg.playing && cfg.rate > 0.0f) {
      const float total = std::min(cfg.lifetime, 6.0f);
      constexpr float kStep = 1.0f / 20.0f;
      const int steps = std::min(120, (int)std::ceil(total / kStep));
      for (int s = 0; s < steps; ++s)
        Integrate(cfg, rt, origin, kStep);
    }
  }
  if (!(dt > 0.0f))
    return;
  const float clamped = std::min(dt, 0.25f);
  Integrate(cfg, rt, origin, clamped);
}

void BurstParticleEmitter(const ParticleEmitterComponent &input,
                          ParticleRuntime &rt, const glm::vec3 &origin,
                          int count, uint64_t objectId) {
  if (!input.enabled || count <= 0)
    return;
  ParticleEmitterComponent cfg = input;
  cfg.Clamp();
  if (objectId && !rt.prewarmed && rt.rng == 0x9E3779B9u)
    rt.Reset(objectId);
  rt.prewarmed = true;
  const int n = std::min(count, cfg.maxParticles);
  for (int i = 0; i < n; ++i)
    SpawnOne(cfg, rt, origin);
}

void BuildParticleBillboards(const ParticleEmitterComponent &input,
                             const ParticleRuntime &rt,
                             const glm::vec3 &camPos,
                             const glm::vec3 &camRight,
                             const glm::vec3 &camUp,
                             const glm::vec3 &camForward,
                             std::vector<ParticleVertex> &outAlpha,
                             std::vector<ParticleVertex> &outAdditive) {
  if (!input.enabled || rt.particles.empty())
    return;
  ParticleEmitterComponent cfg = input;
  cfg.Clamp();
  auto &out = cfg.additive ? outAdditive : outAlpha;

  struct Item {
    size_t idx;
    float depth;
  };
  std::vector<Item> order;
  order.reserve(rt.particles.size());
  for (size_t i = 0; i < rt.particles.size(); ++i) {
    const float d = glm::dot(rt.particles[i].pos - camPos, camForward);
    if (d > 0.05f) // in front of camera
      order.push_back({i, d});
  }
  if (!cfg.additive) {
    std::sort(order.begin(), order.end(),
              [](const Item &a, const Item &b) { return a.depth > b.depth; });
  }

  out.reserve(out.size() + order.size() * 6);
  for (const Item &item : order) {
    const Particle &p = rt.particles[item.idx];
    const float t = std::clamp(p.age / p.lifetime, 0.0f, 1.0f);
    // Smooth fade-in over the first 15% so particles never pop into view.
    const float fadeIn = std::clamp(t / 0.15f, 0.0f, 1.0f);
    glm::vec4 color = glm::mix(cfg.colorStart, cfg.colorEnd, t);
    color.a *= fadeIn;
    if (color.a <= 1e-4f)
      continue;

    const float halfSize = 0.5f * glm::mix(cfg.sizeStart, cfg.sizeEnd, t);
    const float cs = std::cos(p.angle) * halfSize;
    const float sn = std::sin(p.angle) * halfSize;
    const glm::vec3 rx = camRight * cs + camUp * sn;
    const glm::vec3 ry = -camRight * sn + camUp * cs;

    const glm::vec3 p0 = p.pos - rx - ry;
    const glm::vec3 p1 = p.pos + rx - ry;
    const glm::vec3 p2 = p.pos + rx + ry;
    const glm::vec3 p3 = p.pos - rx + ry;
    const glm::vec2 params(cfg.softness, p.seed);

    out.push_back({p0, {-1.0f, -1.0f}, color, params});
    out.push_back({p1, {1.0f, -1.0f}, color, params});
    out.push_back({p2, {1.0f, 1.0f}, color, params});
    out.push_back({p0, {-1.0f, -1.0f}, color, params});
    out.push_back({p2, {1.0f, 1.0f}, color, params});
    out.push_back({p3, {-1.0f, 1.0f}, color, params});
  }
}

} // namespace ilmeee
