#pragma once
// Named settings. A settings struct lists its fields once:
//
//   template <class S, class V> static void Fields(S &s, V &&v) {
//     v("vignette", s.vignette, 0.0f, 1.0f);   // name, field, min, max
//     v("loop", s.loop);                        // bool / string: no range
//   }
//
// and that list drives everything that needs the fields by name: the scene
// file (v1.25 block), undo history, MCP tools and script fades
// (ParamFader.hpp). Names are saved in scene files: never rename one.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <glm/glm.hpp>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace ilmeee {

// A number setting as up to 4 floats (bool = 0/1, int rounded).
struct ParamValue {
  std::array<float, 4> v{};
  int count = 0; // 0 = not a number setting
  float min = 0.0f, max = 1.0f;
  bool stepped = false; // bool/int: switches instead of fading
  bool logarithmic = false; // filter cutoffs (Hz): fade by ratio
};

// Passes `v` on with "prefix." in front of every name.
template <class V> auto Prefixed(std::string prefix, V &&v) {
  return [prefix = std::move(prefix) + ".", &v](std::string_view name,
                                                auto &field, auto... range) {
    v(std::string_view(prefix + std::string(name)), field, range...);
  };
}

namespace params {

template <class T> ParamValue ToValue(const T &field) {
  ParamValue out;
  if constexpr (std::is_same_v<T, bool> || std::is_same_v<T, int> ||
                std::is_enum_v<T>) {
    out.v[0] = (float)field;
    out.count = 1;
    out.stepped = true;
  } else if constexpr (std::is_same_v<T, float>) {
    out.v[0] = field;
    out.count = 1;
  } else if constexpr (std::is_same_v<T, glm::vec3> ||
                       std::is_same_v<T, glm::vec4>) {
    out.count = T::length();
    for (int c = 0; c < out.count; ++c)
      out.v[(size_t)c] = field[c];
  }
  return out;
}

// Writes `values` clamped to the range. False: wrong count or not finite.
template <class T>
bool FromValues(T &field, const float *values, int count, float lo = 0.0f,
                float hi = 1.0f) {
  const ParamValue shape = ToValue(field);
  if (shape.count == 0 || count != shape.count)
    return false;
  for (int c = 0; c < count; ++c)
    if (!std::isfinite(values[c]))
      return false;
  if constexpr (std::is_same_v<T, bool>) {
    field = values[0] >= 0.5f;
  } else if constexpr (std::is_same_v<T, int>) {
    field = (int)std::lround(std::clamp(values[0], lo, hi));
  } else if constexpr (std::is_enum_v<T>) {
    field = static_cast<T>(std::lround(std::clamp(values[0], lo, hi)));
  } else if constexpr (std::is_same_v<T, float>) {
    field = std::clamp(values[0], lo, hi);
  } else if constexpr (!std::is_same_v<T, std::string> &&
                       !std::is_same_v<T, uint64_t>) {
    for (int c = 0; c < count; ++c)
      field[c] = std::clamp(values[c], lo, hi);
  }
  return true;
}

// Text form in scene files: numbers separated by spaces, strings as is.
template <class T> std::string ToText(const T &field) {
  if constexpr (std::is_same_v<T, std::string>) {
    return field;
  } else if constexpr (std::is_same_v<T, uint64_t>) {
    return std::to_string(field);
  } else {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(9);
    const ParamValue value = ToValue(field);
    for (int c = 0; c < value.count; ++c)
      out << (c ? " " : "") << value.v[(size_t)c];
    return out.str();
  }
}
template <class T, class... Range>
bool FromText(T &field, const std::string &text, Range... range) {
  if constexpr (std::is_same_v<T, std::string>) {
    field = text;
    return true;
  } else if constexpr (std::is_same_v<T, uint64_t>) {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    uint64_t v = 0;
    if (!(in >> v))
      return false;
    field = v;
    return true;
  } else {
    std::istringstream in(text);
    in.imbue(std::locale::classic());
    float values[4];
    int count = 0;
    while (count < 4 && in >> values[count])
      ++count;
    return FromValues(field, values, count, range...);
  }
}

} // namespace params

// `visit(visitor)` walks the fields, e.g.
//   [&](auto &&v) { AudioFx::Fields(fx, v); }

template <class Visit>
bool GetParam(Visit &&visit, std::string_view name, ParamValue &out) {
  bool found = false;
  visit([&](std::string_view n, auto &field, auto... range) {
    if (found || n != name)
      return;
    out = params::ToValue(field);
    if constexpr (sizeof...(range) == 2) {
      const float r[] = {(float)range...};
      out.min = r[0];
      out.max = r[1];
    }
    out.logarithmic = n.ends_with("Pass");
    found = out.count > 0;
  });
  return found;
}
template <class Visit>
bool SetParam(Visit &&visit, std::string_view name, const float *values,
              int count) {
  bool done = false;
  visit([&](std::string_view n, auto &field, auto... range) {
    if (!done && n == name)
      done = params::FromValues(field, values, count, (float)range...);
  });
  return done;
}
template <class Visit>
bool SetParamText(Visit &&visit, std::string_view name,
                  const std::string &text) {
  bool done = false;
  visit([&](std::string_view n, auto &field, auto... range) {
    if (!done && n == name)
      done = params::FromText(field, text, (float)range...);
  });
  return done;
}

struct ParamText {
  std::string name, value;
  bool operator==(const ParamText &) const = default;
};
// Every field whose value differs from the same field of the defaults.
template <class Visit, class VisitDefaults>
std::vector<ParamText> ChangedParams(Visit &&visit,
                                     VisitDefaults &&visitDefaults) {
  std::vector<std::string> defaults;
  visitDefaults([&](std::string_view, auto &field, auto...) {
    defaults.push_back(params::ToText(field));
  });
  std::vector<ParamText> out;
  size_t i = 0;
  visit([&](std::string_view name, auto &field, auto...) {
    std::string text = params::ToText(field);
    if (text != defaults[i++])
      out.push_back({std::string(name), std::move(text)});
  });
  return out;
}

} // namespace ilmeee
