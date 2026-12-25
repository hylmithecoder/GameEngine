#pragma once
// Debug::Log colours its output with ANSI escapes ("\x1b[1;32m"), which only a
// terminal understands. Text shown in ImGui or written to a report is stripped.

#include <cstddef>
#include <string>

namespace ilmeee {

inline std::string StripAnsi(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] != '\x1b') {
      out.push_back(s[i]);
    } else if (i + 1 < s.size() && s[i + 1] == '[') {
      // Skip to the final byte of the sequence; the loop steps over it.
      for (i += 2; i < s.size() && !(s[i] >= 0x40 && s[i] <= 0x7e);)
        ++i;
    }
  }
  return out;
}

} // namespace ilmeee
