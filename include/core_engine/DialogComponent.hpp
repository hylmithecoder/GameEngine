#pragma once
// Dialog component: a character (any Mesh3D) you talk to. Plain data like
// the media components; DialogSystem runs it during Play. The UI links are
// objectIds of Canvas elements, so one dialog box can serve every character.
//
// Dialog script, one line per entry (backwards-compatible linear + branching):
//   Sakura: Halo!              speaker "Sakura"
//   Apa kabar?                 no "Name:" prefix: speaker is the object's name
//   : Angin bertiup.           empty name: narration, the name element is hidden
//   # comment                  ignored, like empty lines
//   @label                     branch target label ("@end" ends the dialog)
//   ? Teks pilihan -> @label   player choice attached to the previous line
//   ? [flag] Teks -> @label    choice shown only when `flag` is set (`[!flag]` = unset)
//   -> @label                  jump to label (or `-> @end`, `-> [flag] @label`)
//   !set flag / !clear flag    set or clear a dialog flag (kept during Play)
//   ! event_name argumen       sends OnMessage(event_name, argumen, dialogObj)
// "\n" inside a line is a line break. The prefix only counts as a name when
// it is followed by ": " and is at most 40 bytes, so "Jam 10:30" stays text.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ilmeee {

inline constexpr int kMaxDialogChoices = 4;

enum class DialogTrigger : uint32_t {
  Interact = 0,   // E / Enter / an "Interact" button near the character
  OnStart = 1,    // opens when Play starts
  ScriptOnly = 2, // only DialogGameObject::StartDialog()
};
inline constexpr const char *kDialogTriggerNames =
    "Interact\0On Start\0Script Only\0";

struct DialogComponent {
  bool enabled = false;
  uint64_t box = 0;     // panel shown while talking
  uint64_t text = 0;    // element receiving the line
  uint64_t speaker = 0; // optional element receiving the speaker's name
  uint64_t prompt = 0;  // optional hint shown while the player is in range
  // Optional Canvas Button objectIds for branching choices (saved in v1.25
  // named settings block; runtime auto-creates buttons if left unassigned).
  std::array<uint64_t, kMaxDialogChoices> choices{};
  std::string lines;    // inline dialog script
  std::string file;     // project-relative text file; replaces `lines`
  DialogTrigger trigger = DialogTrigger::Interact;
  float range = 2.5f;           // interact distance to the player
  float charsPerSecond = 40.0f; // typewriter speed, 0 = whole line at once
  bool repeatable = true;       // can be talked to again after the end
  bool freezePlayer = true;     // movement input is ignored while talking

  // Named fields saved in v1.25 block (only non-zero choice UI links).
  template <class S, class V> static void NamedFields(S &s, V &&v) {
    v("choice0", s.choices[0]);
    v("choice1", s.choices[1]);
    v("choice2", s.choices[2]);
    v("choice3", s.choices[3]);
  }
};

struct DialogLine {
  std::string speaker;
  std::string text;
};

struct DialogCondition {
  std::string flag; // empty = always true
  bool negate = false;

  bool Matches(const std::unordered_set<std::string> &flags) const {
    if (flag.empty())
      return true;
    const bool has = flags.count(flag) != 0;
    return negate ? !has : has;
  }
};

struct DialogChoice {
  std::string text;
  std::string target; // lowercase label, "end", or empty (continue next)
  DialogCondition condition;
};

struct DialogNode {
  enum class Kind { Line, Jump, SetFlag, ClearFlag, Event };
  Kind kind = Kind::Line;
  DialogLine line;
  std::vector<DialogChoice> choices;
  std::string target; // label / flag / event name
  std::string arg;    // event argument
  DialogCondition condition;
};

struct DialogScript {
  std::vector<DialogNode> nodes;
  std::unordered_map<std::string, size_t> labels; // lowercase label -> node index
};

namespace dialog_detail {
inline std::string Trim(std::string s) {
  const size_t first = s.find_first_not_of(" \t\r");
  if (first == std::string::npos)
    return {};
  s.erase(0, first);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
    s.pop_back();
  return s;
}
inline std::string Lower(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c - 'A' + 'a');
  return s;
}
inline std::string CleanLabel(std::string s) {
  s = Trim(std::move(s));
  if (!s.empty() && s[0] == '@')
    s.erase(0, 1);
  return Lower(Trim(std::move(s)));
}
// Consumes leading "[flag]" or "[!flag]" if present.
inline DialogCondition ParseConditionPrefix(std::string &rest) {
  DialogCondition cond;
  rest = Trim(std::move(rest));
  if (rest.empty() || rest[0] != '[')
    return cond;
  const size_t close = rest.find(']');
  if (close == std::string::npos || close <= 1)
    return cond;
  std::string inside = Trim(rest.substr(1, close - 1));
  if (!inside.empty() && inside[0] == '!') {
    cond.negate = true;
    inside = Trim(inside.substr(1));
  }
  cond.flag = Lower(std::move(inside));
  rest = Trim(rest.substr(close + 1));
  return cond;
}
} // namespace dialog_detail

inline DialogScript ParseBranchingDialogScript(const std::string &source,
                                               const std::string &defaultSpeaker) {
  using namespace dialog_detail;
  DialogScript script;
  size_t start = 0;
  while (start <= source.size()) {
    size_t end = source.find('\n', start);
    if (end == std::string::npos)
      end = source.size();
    std::string row = Trim(source.substr(start, end - start));
    start = end + 1;

    if (row.empty() || row[0] == '#') {
      if (end == source.size())
        break;
      continue;
    }

    if (row[0] == '@') {
      const std::string label = CleanLabel(row);
      if (!label.empty() && label != "end")
        script.labels[label] = script.nodes.size();
    } else if (row.rfind("->", 0) == 0) {
      std::string rest = Trim(row.substr(2));
      DialogNode node;
      node.kind = DialogNode::Kind::Jump;
      node.condition = ParseConditionPrefix(rest);
      node.target = CleanLabel(rest);
      if (node.target.empty())
        node.target = "end";
      script.nodes.push_back(std::move(node));
    } else if (row[0] == '!') {
      std::string rest = Trim(row.substr(1));
      if (!rest.empty()) {
        const size_t sp = rest.find_first_of(" \t");
        const std::string cmd =
            sp == std::string::npos ? rest : rest.substr(0, sp);
        const std::string arg =
            sp == std::string::npos ? std::string() : Trim(rest.substr(sp + 1));
        const std::string cmdLower = Lower(cmd);
        DialogNode node;
        if (cmdLower == "set" && !arg.empty()) {
          node.kind = DialogNode::Kind::SetFlag;
          node.target = Lower(arg);
          script.nodes.push_back(std::move(node));
        } else if ((cmdLower == "clear" || cmdLower == "unset") && !arg.empty()) {
          node.kind = DialogNode::Kind::ClearFlag;
          node.target = Lower(arg);
          script.nodes.push_back(std::move(node));
        } else {
          node.kind = DialogNode::Kind::Event;
          node.target = cmd;
          node.arg = arg;
          script.nodes.push_back(std::move(node));
        }
      }
    } else if (row[0] == '?') {
      std::string rest = Trim(row.substr(1));
      DialogChoice choice;
      choice.condition = ParseConditionPrefix(rest);
      const size_t arrow = rest.rfind("->");
      if (arrow != std::string::npos) {
        choice.target = CleanLabel(rest.substr(arrow + 2));
        rest = Trim(rest.substr(0, arrow));
      }
      choice.text = std::move(rest);
      if (!choice.text.empty()) {
        if (script.nodes.empty() ||
            script.nodes.back().kind != DialogNode::Kind::Line) {
          DialogNode holder;
          holder.kind = DialogNode::Kind::Line;
          script.nodes.push_back(std::move(holder));
        }
        script.nodes.back().choices.push_back(std::move(choice));
      }
    } else {
      DialogLine line{defaultSpeaker, row};
      if (row[0] == ':') {
        line.speaker.clear();
        line.text = row.substr(1);
      } else {
        const size_t colon = row.find(": ");
        if (colon != std::string::npos && colon <= 40) {
          line.speaker = row.substr(0, colon);
          line.text = row.substr(colon + 2);
        }
      }
      line.text = Trim(std::move(line.text));
      for (size_t at = 0; (at = line.text.find("\\n", at)) != std::string::npos;)
        line.text.replace(at, 2, "\n"), ++at;
      if (!line.text.empty()) {
        DialogNode node;
        node.kind = DialogNode::Kind::Line;
        node.line = std::move(line);
        script.nodes.push_back(std::move(node));
      }
    }

    if (end == source.size())
      break;
  }
  return script;
}

inline std::vector<DialogLine> ParseDialogScript(const std::string &source,
                                                 const std::string &defaultSpeaker) {
  const DialogScript parsed = ParseBranchingDialogScript(source, defaultSpeaker);
  std::vector<DialogLine> lines;
  for (const auto &node : parsed.nodes)
    if (node.kind == DialogNode::Kind::Line && !node.line.text.empty())
      lines.push_back(node.line);
  return lines;
}

// Code points in a UTF-8 string, and its first `count` code points; used by
// the typewriter so multi-byte characters are never cut in half.
inline size_t Utf8Length(const std::string &text) {
  size_t count = 0;
  for (unsigned char c : text)
    count += (c & 0xC0) != 0x80;
  return count;
}
inline std::string Utf8Prefix(const std::string &text, size_t count) {
  size_t i = 0;
  for (; i < text.size(); ++i)
    if ((static_cast<unsigned char>(text[i]) & 0xC0) != 0x80 && count-- == 0)
      break;
  return text.substr(0, i);
}

} // namespace ilmeee
