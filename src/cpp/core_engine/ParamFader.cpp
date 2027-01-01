#include "../../../include/core_engine/ParamFader.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"

namespace ilmeee {
namespace {

template <class Renderer> auto FindMesh(Renderer &renderer, uint64_t id) {
  for (auto &mesh : renderer.meshes3d)
    if (mesh.objectId == id)
      return &mesh;
  return decltype(&renderer.meshes3d[0])(nullptr);
}

bool Write(SceneRenderer &renderer, uint64_t object, std::string_view name,
           const float *values, int count) {
  if (object) {
    auto *mesh = FindMesh(renderer, object);
    return mesh && SetParam([&](auto &&v) { ParamFader::VisitObject(*mesh, v); }, name,
                            values, count);
  }
  SceneEnvironment env = renderer.GetEnvironment();
  if (!SetParam([&](auto &&v) { SceneEnvironment::Fields(env, v); }, name,
                values, count))
    return false;
  renderer.SetEnvironment(env);
  return true;
}

} // namespace

bool ParamFader::Get(const SceneRenderer &renderer, uint64_t object,
                     std::string_view name, ParamValue &out) const {
  if (object) {
    const auto *mesh = FindMesh(renderer, object);
    return mesh &&
           GetParam([&](auto &&v) { ParamFader::VisitObject(*mesh, v); }, name, out);
  }
  const SceneEnvironment env = renderer.GetEnvironment();
  return GetParam([&](auto &&v) { SceneEnvironment::Fields(env, v); }, name,
                  out);
}

void ParamFader::Cancel(uint64_t object, std::string_view name) {
  std::erase_if(running_, [&](const Running &r) {
    return r.object == object && r.name == name;
  });
}

void ParamFader::Touch(const SceneRenderer &renderer, uint64_t object,
                       const std::string &name) {
  ParamValue now;
  if (!original_.contains({object, name}) && Get(renderer, object, name, now))
    original_[{object, name}] = now;
  Cancel(object, name);
}

bool ParamFader::Fade(SceneRenderer &renderer, uint64_t object,
                      const std::string &name, const float *values, int count,
                      float duration, FaceEasing easing) {
  Running fade;
  if (!values || !Get(renderer, object, name, fade.from) ||
      count != fade.from.count)
    return false;
  fade.to = fade.from;
  for (int c = 0; c < count; ++c) {
    if (!std::isfinite(values[c]))
      return false;
    fade.to.v[(size_t)c] = fade.from.stepped && fade.from.max <= 1.0f
                               ? values[c]
                               : std::clamp(values[c], fade.from.min, fade.from.max);
  }
  if (object == 0 && name == "sun.direction") {
    const glm::vec3 dir(fade.to.v[0], fade.to.v[1], fade.to.v[2]);
    const float len2 = glm::dot(dir, dir);
    if (!(len2 > 1e-10f))
      return false;
    const glm::vec3 unit = dir / std::sqrt(len2);
    fade.to.v[0] = unit.x;
    fade.to.v[1] = unit.y;
    fade.to.v[2] = unit.z;
  }
  Touch(renderer, object, name);
  // On/off and whole numbers have no in-between: they switch right away.
  if (!(duration > 0.0f) || fade.from.stepped)
    return Write(renderer, object, name, fade.to.v.data(), count);
  fade.object = object;
  fade.name = name;
  fade.duration = duration;
  fade.easing = easing;
  running_.push_back(std::move(fade));
  return true;
}

bool ParamFader::IsFading(uint64_t object, std::string_view name) const {
  return std::any_of(running_.begin(), running_.end(), [&](const Running &r) {
    return r.object == object && r.name == name;
  });
}

void ParamFader::Update(SceneRenderer &renderer, float gameDelta,
                        float realDelta) {
  std::erase_if(running_, [&](Running &r) {
    r.time += r.name.starts_with("audio.") ? realDelta : gameDelta;
    const bool over = r.time >= r.duration;
    const float t = over ? 1.0f : ApplyFaceEasing(r.easing, r.time / r.duration);
    float now[4];
    if (r.object == 0 && r.name == "sun.direction" && !over) {
      // Sweep the sun along a unit-sphere arc so opposite directions never
      // pass through zero and snap.
      const glm::vec3 a = glm::normalize(glm::vec3(r.from.v[0], r.from.v[1], r.from.v[2]));
      const glm::vec3 b = glm::normalize(glm::vec3(r.to.v[0], r.to.v[1], r.to.v[2]));
      const float d = std::clamp(glm::dot(a, b), -1.0f, 1.0f);
      glm::vec3 dir;
      if (d > 0.9999f) {
        dir = b;
      } else if (d < -0.9999f) {
        glm::vec3 axis = glm::cross(a, glm::vec3(0.0f, 1.0f, 0.0f));
        if (glm::dot(axis, axis) < 1e-6f)
          axis = glm::cross(a, glm::vec3(1.0f, 0.0f, 0.0f));
        axis = glm::normalize(axis);
        const float angle = 3.14159265f * t;
        dir = a * std::cos(angle) + glm::cross(axis, a) * std::sin(angle);
      } else {
        const float theta = std::acos(d);
        const float invSin = 1.0f / std::sin(theta);
        dir = a * (std::sin((1.0f - t) * theta) * invSin) +
              b * (std::sin(t * theta) * invSin);
      }
      dir = glm::normalize(dir);
      now[0] = dir.x;
      now[1] = dir.y;
      now[2] = dir.z;
    } else {
      for (size_t c = 0; c < (size_t)r.to.count; ++c) {
        const float a = r.from.v[c], b = r.to.v[c];
        // Ears hear cutoffs by ratio: 20000 -> 500 Hz would otherwise stay
        // inaudible until the very end.
        now[c] = over ? b
                 : r.from.logarithmic && a > 0.0f && b > 0.0f
                     ? a * std::pow(b / a, t)
                     : a + (b - a) * t;
      }
    }
    return !Write(renderer, r.object, r.name, now, r.to.count) || over;
  });
}

void ParamFader::Forget() {
  running_.clear();
  original_.clear();
}

void ParamFader::Restore(SceneRenderer &renderer) {
  for (const auto &[key, value] : original_)
    Write(renderer, key.first, key.second, value.v.data(), value.count);
  Forget();
}

} // namespace ilmeee
