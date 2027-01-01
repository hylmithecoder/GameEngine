// Dockable AI Agent (ACP) panel: Windows > AI Agent (ACP).
//
// Connects IlmeeeEditor as an ACP v1 client (via vendored dunkbing/acpp) to
// Claude Code, Antigravity, Codex, or OpenCode, automatically attaching the engine's
// local loopback MCP server so the agent can inspect and edit the live scene,
// scripts, animations, UI, physics, and viewport vision directly.
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/core_engine/net/Protocol.hpp"
#include "../../../include/ui/MainWindow.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace ImGui;
namespace fs = std::filesystem;

namespace {

fs::path AcpSettingsPath() { return ilmeee::UserDataRoot() / "acp.json"; }

fs::path AcpSessionsPath(const std::string &projectRoot) {
  if (!projectRoot.empty())
    return fs::path(projectRoot) / ".ilmeee" / "acp-sessions.json";
  return ilmeee::UserDataRoot() / "acp-sessions.json";
}

// Unity Pro Neutral Dark Gray harmonized ACP palette (matches EditorTheme.cpp)
const ImVec4 kColGreen(0.44f, 0.84f, 0.54f, 1.0f);
const ImVec4 kColYellow(0.94f, 0.76f, 0.36f, 1.0f);
const ImVec4 kColRed(0.92f, 0.42f, 0.40f, 1.0f);
const ImVec4 kColAccent(0.42f, 0.70f, 0.96f, 1.0f);
const ImVec4 kColHeading(0.92f, 0.94f, 0.97f, 1.0f);
const ImVec4 kColSubHeading(0.66f, 0.81f, 0.96f, 1.0f);
const ImVec4 kColBold(0.96f, 0.96f, 0.96f, 1.0f);
const ImVec4 kColText(0.85f, 0.85f, 0.85f, 1.0f);
const ImVec4 kColItalic(0.75f, 0.77f, 0.80f, 1.0f);
const ImVec4 kColInlineCode(0.95f, 0.80f, 0.50f, 1.0f);
const ImVec4 kColCodeBlock(0.87f, 0.89f, 0.92f, 1.0f);
const ImVec4 kColMuted(0.60f, 0.60f, 0.60f, 1.0f);
const ImVec4 kColLink(0.44f, 0.73f, 0.98f, 1.0f);

const char *StateLabel(ilmeee::net::AcpState s) {
  switch (s) {
  case ilmeee::net::AcpState::Disconnected:
    return "Disconnected";
  case ilmeee::net::AcpState::Connecting:
    return "Connecting...";
  case ilmeee::net::AcpState::Ready:
    return "Ready";
  case ilmeee::net::AcpState::Prompting:
    return "Thinking...";
  case ilmeee::net::AcpState::Error:
    return "Error";
  }
  return "Unknown";
}

ImVec4 StateColor(ilmeee::net::AcpState s) {
  switch (s) {
  case ilmeee::net::AcpState::Ready:
    return kColGreen;
  case ilmeee::net::AcpState::Connecting:
  case ilmeee::net::AcpState::Prompting:
    return kColYellow;
  case ilmeee::net::AcpState::Error:
    return kColRed;
  case ilmeee::net::AcpState::Disconnected:
  default:
    return kColMuted;
  }
}

ImVec4 ToolStatusColor(const std::string &status) {
  if (status == "completed")
    return kColGreen;
  if (status == "failed")
    return kColRed;
  if (status == "in_progress")
    return kColYellow;
  return kColMuted;
}

const char *ToolStatusBadge(const std::string &status) {
  if (status == "completed")
    return "DONE";
  if (status == "failed")
    return "FAIL";
  if (status == "in_progress")
    return "RUN";
  return "WAIT";
}

bool IsBlankString(const char *s) {
  for (; *s; ++s)
    if (!std::isspace(static_cast<unsigned char>(*s)))
      return false;
  return true;
}

std::string TrimSpaces(const std::string &s) {
  size_t a = 0;
  while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a])))
    ++a;
  size_t b = s.size();
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
    --b;
  return s.substr(a, b - a);
}

std::string TrimRightCr(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n'))
    s.pop_back();
  return s;
}

std::string FirstNonEmptyLine(const std::string &text, size_t maxLen = 160) {
  std::istringstream iss(text);
  std::string line;
  while (std::getline(iss, line)) {
    std::string out = TrimSpaces(TrimRightCr(line));
    if (!out.empty()) {
      if (out.size() > maxLen) {
        out.resize(maxLen);
        out += "...";
      }
      return out;
    }
  }
  return {};
}

std::string FormatTokenCount(long long n) {
  char buf[32];
  if (n >= 1000000) {
    std::snprintf(buf, sizeof(buf), "%.1fM", static_cast<double>(n) / 1e6);
  } else if (n >= 1000) {
    std::snprintf(buf, sizeof(buf), "%.1fk", static_cast<double>(n) / 1e3);
  } else {
    std::snprintf(buf, sizeof(buf), "%lld", n);
  }
  return buf;
}

std::string CurrentTimestamp() {
  std::time_t now = std::time(nullptr);
  std::tm tmv{};
#ifdef _WIN32
  localtime_s(&tmv, &now);
#else
  localtime_r(&now, &tmv);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tmv);
  return buf;
}

// ---- Project-Scoped Local ACP Session Archive --------------------------------

struct AcpSavedSession {
  std::string sessionId;
  std::string providerId;
  std::string agentName;
  std::string title;
  std::string updatedAt;
  std::vector<ilmeee::net::AcpMessageEntry> messages;
};

struct AcpPanelLocalState {
  std::string loadedProjectRoot;
  bool loaded = false;
  std::vector<AcpSavedSession> savedSessions;
  bool showSessionsDrawer = false;
  std::string renamingSessionId;
  char renameBuf[128] = {};
  size_t lastSavedDigest = 0;
  std::string lastSavedSessionId;
  std::vector<ilmeee::net::AcpMessageEntry> offlineMessages;
  std::string offlineTitle;
};

AcpPanelLocalState &LocalAcpState(const MainWindow *mw) {
  static std::unordered_map<const MainWindow *, AcpPanelLocalState> states;
  return states[mw];
}

void EraseLocalAcpState(const MainWindow *mw) {
  // Keep saved sessions on disk; only clear in-memory map entry if desired.
  auto &st = LocalAcpState(mw);
  st.renamingSessionId.clear();
}

const char *RoleToStr(ilmeee::net::AcpMessageEntry::Role r) {
  using R = ilmeee::net::AcpMessageEntry::Role;
  switch (r) {
  case R::User:
    return "user";
  case R::Assistant:
    return "assistant";
  case R::Error:
    return "error";
  case R::System:
  default:
    return "system";
  }
}

ilmeee::net::AcpMessageEntry::Role StrToRole(const std::string &s) {
  using R = ilmeee::net::AcpMessageEntry::Role;
  if (s == "user")
    return R::User;
  if (s == "assistant")
    return R::Assistant;
  if (s == "error")
    return R::Error;
  return R::System;
}

void LoadSavedSessions(AcpPanelLocalState &st, const std::string &projectRoot) {
  if (st.loaded && st.loadedProjectRoot == projectRoot)
    return;
  st.loaded = true;
  st.loadedProjectRoot = projectRoot;
  st.savedSessions.clear();

  std::ifstream in(AcpSessionsPath(projectRoot));
  if (!in)
    return;
  ilmeee::net::json root = ilmeee::net::json::parse(in, nullptr, false);
  if (!root.is_object() || !root.contains("sessions") ||
      !root["sessions"].is_array())
    return;

  for (const auto &sj : root["sessions"]) {
    if (!sj.is_object())
      continue;
    AcpSavedSession rec;
    rec.sessionId = sj.value("sessionId", std::string{});
    if (rec.sessionId.empty())
      continue;
    rec.providerId = sj.value("provider", std::string{});
    rec.agentName = sj.value("agentName", std::string{});
    rec.title = sj.value("title", std::string{});
    rec.updatedAt = sj.value("updatedAt", std::string{});
    if (auto it = sj.find("messages"); it != sj.end() && it->is_array()) {
      for (const auto &mj : *it) {
        if (!mj.is_object())
          continue;
        ilmeee::net::AcpMessageEntry m;
        m.role = StrToRole(mj.value("role", std::string{"system"}));
        m.text = mj.value("text", std::string{});
        m.thought = mj.value("thought", std::string{});
        if (auto tit = mj.find("toolCalls");
            tit != mj.end() && tit->is_array()) {
          for (const auto &tj : *tit) {
            if (!tj.is_object())
              continue;
            m.toolCalls.push_back({
                tj.value("id", std::string{}),
                tj.value("title", std::string{}),
                tj.value("kind", std::string{}),
                tj.value("status", std::string{}),
                tj.value("outputPreview", std::string{}),
            });
          }
        }
        rec.messages.push_back(std::move(m));
      }
    }
    st.savedSessions.push_back(std::move(rec));
  }
}

void PersistSavedSessions(const AcpPanelLocalState &st,
                          const std::string &projectRoot) {
  ilmeee::net::json arr = ilmeee::net::json::array();
  constexpr size_t kMaxSavedSessions = 40;
  const size_t count = std::min(st.savedSessions.size(), kMaxSavedSessions);
  for (size_t i = 0; i < count; ++i) {
    const auto &rec = st.savedSessions[i];
    ilmeee::net::json msgs = ilmeee::net::json::array();
    // Keep up to the most recent 100 messages per session on disk.
    const size_t startMsg =
        rec.messages.size() > 100 ? rec.messages.size() - 100 : 0;
    for (size_t mIdx = startMsg; mIdx < rec.messages.size(); ++mIdx) {
      const auto &m = rec.messages[mIdx];
      ilmeee::net::json tcs = ilmeee::net::json::array();
      for (const auto &tc : m.toolCalls) {
        tcs.push_back({{"id", tc.id},
                       {"title", tc.title},
                       {"kind", tc.kind},
                       {"status", tc.status},
                       {"outputPreview", tc.outputPreview}});
      }
      msgs.push_back({{"role", RoleToStr(m.role)},
                      {"text", m.text},
                      {"thought", m.thought},
                      {"toolCalls", std::move(tcs)}});
    }
    arr.push_back({{"sessionId", rec.sessionId},
                   {"provider", rec.providerId},
                   {"agentName", rec.agentName},
                   {"title", rec.title},
                   {"updatedAt", rec.updatedAt},
                   {"messages", std::move(msgs)}});
  }
  const ilmeee::net::json root = {{"version", 1}, {"sessions", std::move(arr)}};
  std::error_code ec;
  const fs::path path = AcpSessionsPath(projectRoot);
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  if (out)
    out << root.dump(2) << '\n';
}

void UpsertActiveSessionRecord(AcpPanelLocalState &st,
                               const ilmeee::net::AcpSessionSnapshot &snap,
                               const std::string &projectRoot) {
  if (snap.sessionId.empty())
    return;
  // Don't persist empty brand-new sessions that have only the system banner.
  bool hasUserOrAgentMsg = false;
  for (const auto &m : snap.messages) {
    if (m.role == ilmeee::net::AcpMessageEntry::Role::User ||
        m.role == ilmeee::net::AcpMessageEntry::Role::Assistant) {
      hasUserOrAgentMsg = true;
      break;
    }
  }
  if (!hasUserOrAgentMsg)
    return;

  std::string title = snap.sessionTitle;
  if (title.empty()) {
    for (const auto &m : snap.messages) {
      if (m.role == ilmeee::net::AcpMessageEntry::Role::User && !m.text.empty()) {
        title = FirstNonEmptyLine(m.text, 56);
        break;
      }
    }
  }
  if (title.empty())
    title = "Session " + snap.sessionId.substr(0, std::min<size_t>(8, snap.sessionId.size()));

  AcpSavedSession rec;
  rec.sessionId = snap.sessionId;
  rec.providerId = ilmeee::net::AcpProviderId(snap.provider);
  rec.agentName = snap.agentName;
  rec.title = title;
  rec.updatedAt = CurrentTimestamp();
  rec.messages = snap.messages;

  // Preserve custom user-renamed title if already stored and agent didn't change it.
  auto it = std::find_if(st.savedSessions.begin(), st.savedSessions.end(),
                         [&](const AcpSavedSession &s) {
                           return s.sessionId == snap.sessionId;
                         });
  if (it != st.savedSessions.end()) {
    if (!it->title.empty() && snap.sessionTitle.empty())
      rec.title = it->title;
    st.savedSessions.erase(it);
  }
  st.savedSessions.insert(st.savedSessions.begin(), std::move(rec));
  PersistSavedSessions(st, projectRoot);
}

// ---- Native ImGui Markdown Renderer (with GFM Tables & Nested Code in Bold) --

enum class MdSpanKind { Normal, Bold, Italic, Code, Link };

struct MdSpan {
  MdSpanKind kind = MdSpanKind::Normal;
  std::string text;
  std::string url;
  bool bold = false;
};

// Parse `code` tokens inside a bold span so `**Foo `bar` baz**` renders cleanly.
void AppendBoldWithNestedCode(std::vector<MdSpan> &out,
                              const std::string &inner) {
  size_t pos = 0;
  while (pos < inner.size()) {
    size_t tick = inner.find('`', pos);
    if (tick == std::string::npos) {
      out.push_back({MdSpanKind::Bold, inner.substr(pos), {}, true});
      break;
    }
    size_t endTick = inner.find('`', tick + 1);
    if (endTick == std::string::npos || endTick == tick + 1) {
      out.push_back({MdSpanKind::Bold, inner.substr(pos), {}, true});
      break;
    }
    if (tick > pos)
      out.push_back({MdSpanKind::Bold, inner.substr(pos, tick - pos), {}, true});
    out.push_back(
        {MdSpanKind::Code, inner.substr(tick + 1, endTick - tick - 1), {}, true});
    pos = endTick + 1;
  }
}

std::vector<MdSpan> ParseInlineMarkdown(const std::string &line) {
  std::vector<MdSpan> out;
  std::string plain;
  auto flushPlain = [&]() {
    if (!plain.empty()) {
      out.push_back({MdSpanKind::Normal, std::move(plain), {}, false});
      plain.clear();
    }
  };

  const size_t n = line.size();
  size_t i = 0;
  while (i < n) {
    // Inline code: `...`
    if (line[i] == '`') {
      size_t end = line.find('`', i + 1);
      if (end != std::string::npos && end > i + 1) {
        flushPlain();
        out.push_back(
            {MdSpanKind::Code, line.substr(i + 1, end - i - 1), {}, false});
        i = end + 1;
        continue;
      }
    }
    // Bold: **...** or __...__ (supports nested `inline code` inside!)
    if (i + 1 < n && ((line[i] == '*' && line[i + 1] == '*') ||
                      (line[i] == '_' && line[i + 1] == '_'))) {
      const std::string delim = line.substr(i, 2);
      size_t end = line.find(delim, i + 2);
      if (end != std::string::npos && end > i + 2) {
        flushPlain();
        AppendBoldWithNestedCode(out, line.substr(i + 2, end - i - 2));
        i = end + 2;
        continue;
      }
    }
    // Link: [label](url)
    if (line[i] == '[') {
      size_t closeBracket = line.find(']', i + 1);
      if (closeBracket != std::string::npos && closeBracket + 1 < n &&
          line[closeBracket + 1] == '(') {
        size_t closeParen = line.find(')', closeBracket + 2);
        if (closeParen != std::string::npos) {
          flushPlain();
          out.push_back(
              {MdSpanKind::Link,
               line.substr(i + 1, closeBracket - i - 1),
               line.substr(closeBracket + 2, closeParen - closeBracket - 2),
               false});
          i = closeParen + 1;
          continue;
        }
      }
    }
    // Italic: *...*
    if (line[i] == '*' && i + 1 < n && line[i + 1] != ' ' &&
        line[i + 1] != '*') {
      size_t end = line.find('*', i + 1);
      if (end != std::string::npos && end > i + 1 && line[end - 1] != ' ') {
        flushPlain();
        out.push_back(
            {MdSpanKind::Italic, line.substr(i + 1, end - i - 1), {}, false});
        i = end + 1;
        continue;
      }
    }
    plain.push_back(line[i]);
    ++i;
  }
  flushPlain();
  return out;
}

void RenderInlineMarkdown(const std::string &line, ImFont *boldFont,
                          float indentX = 0.0f,
                          const ImVec4 *baseColorOverride = nullptr,
                          bool forceBold = false) {
  const float availW = std::max(32.0f, GetContentRegionAvail().x - indentX);
  ImFont *regularFont = GetFont();
  const float fontSize = GetFontSize();
  const float lineH = GetTextLineHeight() + 3.0f;

  const ImVec2 origin = GetCursorScreenPos();
  const float startX = origin.x + indentX;
  const float maxX = startX + availW;
  float curX = startX;
  float curY = origin.y;

  ImDrawList *dl = GetWindowDrawList();
  auto sanitizeGlyphs = [](std::string s) {
    static const std::pair<const char *, const char *> kRepl[] = {
        {"\xEF\xB8\x8F", ""},       // U+FE0F variation selector-16
        {"\xE2\x80\x8B", ""},       // U+200B zero-width space
        {"\xE2\x86\x94", "<->"},    // ↔
        {"\xE2\x87\x92", "=>"},     // ⇒
        {"\xE2\x9C\x97", "x"},      // ✗
        {"\xE2\x9C\x98", "x"},      // ✘
        {"\xE2\x9A\xA0", "[!]"},    // ⚠
        {"\xE2\x9C\x85", "[OK]"},   // ✅
        {"\xE2\x9D\x8C", "[X]"},    // ❌
        {"\xE2\x84\xB9", "[i]"},    // ℹ
    };
    for (const auto &[from, to] : kRepl) {
      const size_t fromLen = std::strlen(from);
      const size_t toLen = std::strlen(to);
      size_t pos = 0;
      while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, fromLen, to, toLen);
        pos += toLen;
      }
    }
    return s;
  };
  const std::string cleanLine = sanitizeGlyphs(line);
  const auto spans = ParseInlineMarkdown(cleanLine);
  const ImVec4 defaultCol = baseColorOverride ? *baseColorOverride : kColText;
  const ImU32 codeBgCol =
      ColorConvertFloat4ToU32(ImVec4(0.145f, 0.145f, 0.145f, 0.96f));
  const ImU32 codeBorderCol =
      ColorConvertFloat4ToU32(ImVec4(0.28f, 0.28f, 0.28f, 0.85f));

  std::string hoveredLinkUrl;

  auto measure = [&](ImFont *f, const std::string &s) -> float {
    if (s.empty())
      return 0.0f;
    return f->CalcTextSizeA(fontSize, FLT_MAX, 0.0f, s.c_str(),
                            s.c_str() + s.size())
        .x;
  };

  auto emitChunk = [&](const std::string &chunk, ImFont *font, ImU32 col,
                       bool isCode, const std::string &linkUrl) {
    if (chunk.empty())
      return;
    const float padX = isCode ? 4.0f : 0.0f;
    const float textW = measure(font, chunk);
    const float boxW = textW + padX * 2.0f;

    if (curX > startX && curX + boxW > maxX) {
      curX = startX;
      curY += lineH;
      if (!isCode && chunk.size() == 1 && chunk[0] == ' ')
        return;
    }

    if (curX == startX && boxW > availW && chunk.size() > 1) {
      size_t pos = 0;
      auto advanceChar = [&](size_t idx) -> size_t {
        unsigned char c = static_cast<unsigned char>(chunk[idx]);
        if ((c & 0x80) == 0) return 1;
        if ((c & 0xE0) == 0xC0) return std::min<size_t>(2, chunk.size() - idx);
        if ((c & 0xF0) == 0xE0) return std::min<size_t>(3, chunk.size() - idx);
        return std::min<size_t>(4, chunk.size() - idx);
      };
      while (pos < chunk.size()) {
        size_t len = advanceChar(pos);
        while (pos + len < chunk.size()) {
          size_t step = advanceChar(pos + len);
          std::string test = chunk.substr(pos, len + step);
          if (measure(font, test) + padX * 2.0f > availW)
            break;
          len += step;
        }
        std::string piece = chunk.substr(pos, len);
        const float pw = measure(font, piece);
        if (isCode) {
          ImVec2 rMin(curX, curY - 1.0f);
          ImVec2 rMax(curX + pw + padX * 2.0f, curY + fontSize + 2.0f);
          dl->AddRectFilled(rMin, rMax, codeBgCol, 3.0f);
          dl->AddRect(rMin, rMax, codeBorderCol, 3.0f);
        }
        dl->AddText(font, fontSize, ImVec2(curX + padX, curY), col,
                    piece.c_str(), piece.c_str() + piece.size());
        pos += len;
        if (pos < chunk.size()) {
          curX = startX;
          curY += lineH;
        } else {
          curX += pw + padX * 2.0f;
        }
      }
      return;
    }

    if (isCode) {
      ImVec2 rMin(curX, curY - 1.0f);
      ImVec2 rMax(curX + boxW, curY + fontSize + 2.0f);
      dl->AddRectFilled(rMin, rMax, codeBgCol, 3.0f);
      dl->AddRect(rMin, rMax, codeBorderCol, 3.0f);
    }

    dl->AddText(font, fontSize, ImVec2(curX + padX, curY), col, chunk.c_str(),
                chunk.c_str() + chunk.size());

    if (!linkUrl.empty()) {
      dl->AddLine(ImVec2(curX, curY + fontSize + 1.0f),
                  ImVec2(curX + textW, curY + fontSize + 1.0f), col, 1.0f);
      if (IsMouseHoveringRect(ImVec2(curX, curY),
                              ImVec2(curX + textW, curY + lineH))) {
        hoveredLinkUrl = linkUrl;
      }
    }

    curX += boxW;
  };

  for (const auto &span : spans) {
    const bool useBold = forceBold || span.bold || span.kind == MdSpanKind::Bold;
    ImFont *font = (useBold && boldFont) ? boldFont : regularFont;
    ImVec4 col = defaultCol;
    if (span.kind == MdSpanKind::Bold)
      col = baseColorOverride ? *baseColorOverride : kColBold;
    else if (span.kind == MdSpanKind::Italic)
      col = kColItalic;
    else if (span.kind == MdSpanKind::Code)
      col = kColInlineCode;
    else if (span.kind == MdSpanKind::Link)
      col = kColLink;

    const ImU32 u32Col = ColorConvertFloat4ToU32(col);

    if (span.kind == MdSpanKind::Code) {
      emitChunk(span.text, font, u32Col, true, {});
      continue;
    }

    const std::string &s = span.text;
    size_t pos = 0;
    while (pos < s.size()) {
      if (s[pos] == ' ') {
        emitChunk(" ", font, u32Col, false, span.url);
        ++pos;
      } else {
        size_t end = s.find(' ', pos);
        if (end == std::string::npos)
          end = s.size();
        emitChunk(s.substr(pos, end - pos), font, u32Col, false, span.url);
        pos = end;
      }
    }
  }

  const float totalH = (curY - origin.y) + lineH;
  Dummy(ImVec2(indentX + availW, totalH));
  if (!hoveredLinkUrl.empty()) {
    SetTooltip("%s", hoveredLinkUrl.c_str());
  }
}

bool ParseNumberedListPrefix(const std::string &trimmed, std::string &marker,
                             std::string &rest) {
  size_t i = 0;
  while (i < trimmed.size() &&
         std::isdigit(static_cast<unsigned char>(trimmed[i])))
    ++i;
  if (i == 0 || i > 4 || i + 1 >= trimmed.size())
    return false;
  if ((trimmed[i] == '.' || trimmed[i] == ')') && trimmed[i + 1] == ' ') {
    marker = trimmed.substr(0, i + 1);
    rest = trimmed.substr(i + 2);
    return true;
  }
  return false;
}

bool IsHorizontalRule(const std::string &trimmed) {
  if (trimmed.size() < 3)
    return false;
  const char ch = trimmed[0];
  if (ch != '-' && ch != '*' && ch != '_')
    return false;
  int count = 0;
  for (char c : trimmed) {
    if (c == ch)
      ++count;
    else if (c != ' ')
      return false;
  }
  return count >= 3;
}

// Split a GFM table row into cells, ignoring `|` inside inline code or escaped `\|`.
std::vector<std::string> SplitTableCells(const std::string &rawLine) {
  std::string line = TrimSpaces(rawLine);
  if (!line.empty() && line.front() == '|')
    line.erase(line.begin());
  if (!line.empty() && line.back() == '|')
    line.pop_back();

  std::vector<std::string> cells;
  std::string cur;
  bool inCode = false;
  for (size_t i = 0; i < line.size(); ++i) {
    const char c = line[i];
    if (c == '\\' && i + 1 < line.size() && line[i + 1] == '|') {
      cur.push_back('|');
      ++i;
      continue;
    }
    if (c == '`') {
      inCode = !inCode;
      cur.push_back(c);
      continue;
    }
    if (c == '|' && !inCode) {
      cells.push_back(TrimSpaces(cur));
      cur.clear();
      continue;
    }
    cur.push_back(c);
  }
  cells.push_back(TrimSpaces(cur));
  return cells;
}

bool LooksLikeTableRow(const std::string &line) {
  const std::string t = TrimSpaces(line);
  return t.size() >= 3 && t.find('|') != std::string::npos;
}

bool IsTableSeparatorRow(const std::string &line) {
  if (!LooksLikeTableRow(line))
    return false;
  const auto cells = SplitTableCells(line);
  if (cells.empty())
    return false;
  for (const auto &cell : cells) {
    if (cell.empty())
      return false;
    int dashes = 0;
    for (char c : cell) {
      if (c == '-')
        ++dashes;
      else if (c != ':' && c != ' ')
        return false;
    }
    if (dashes < 2)
      return false;
  }
  return true;
}

void RenderMarkdownTable(const std::vector<std::string> &headers,
                         const std::vector<std::vector<std::string>> &rows,
                         ImFont *boldFont, int tableId) {
  const int colCount = std::clamp(static_cast<int>(headers.size()), 1, 16);

  // Estimate column stretch weights from header + body content length so narrow
  // columns (like "Index") stay compact and wide columns ("Isi") get breathing room.
  std::vector<float> weights(static_cast<size_t>(colCount), 8.0f);
  for (int c = 0; c < colCount; ++c) {
    float maxScore = static_cast<float>(headers[c].size());
    float sumScore = maxScore;
    int samples = 1;
    for (const auto &row : rows) {
      if (c < static_cast<int>(row.size())) {
        const float len = static_cast<float>(row[c].size());
        maxScore = std::max(maxScore, len);
        sumScore += len;
        ++samples;
      }
    }
    const float avg = sumScore / static_cast<float>(samples);
    weights[c] = std::clamp(avg * 0.7f + maxScore * 0.3f, 6.0f, 52.0f);
  }

  PushID(tableId);
  Dummy(ImVec2(0.0f, 3.0f));
  const ImGuiTableFlags flags =
      ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg |
      ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp |
      ImGuiTableFlags_NoSavedSettings;

  if (BeginTable("MdTable", colCount, flags)) {
    for (int c = 0; c < colCount; ++c) {
      char colId[32];
      std::snprintf(colId, sizeof(colId), "##col%d", c);
      TableSetupColumn(colId, ImGuiTableColumnFlags_WidthStretch, weights[c]);
    }

    // Header row
    TableNextRow(ImGuiTableRowFlags_Headers);
    for (int c = 0; c < colCount; ++c) {
      TableSetColumnIndex(c);
      RenderInlineMarkdown(headers[c], boldFont, 0.0f, &kColHeading, true);
    }

    // Body rows
    for (const auto &row : rows) {
      TableNextRow();
      for (int c = 0; c < colCount; ++c) {
        TableSetColumnIndex(c);
        if (c < static_cast<int>(row.size()) && !row[c].empty()) {
          RenderInlineMarkdown(row[c], boldFont, 0.0f);
        } else {
          Dummy(ImVec2(4.0f, GetTextLineHeight()));
        }
      }
    }

    EndTable();
  }
  Dummy(ImVec2(0.0f, 4.0f));
  PopID();
}

void RenderCodeBlockCard(const std::string &lang, const std::string &code,
                         int blockId) {
  PushID(blockId);
  PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.135f, 0.135f, 0.135f, 0.98f));
  PushStyleColor(ImGuiCol_Border, ImVec4(0.25f, 0.25f, 0.25f, 0.90f));
  PushStyleVar(ImGuiStyleVar_ChildRounding, 5.0f);
  PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 6.0f));

  int lineCount = 1;
  for (char c : code)
    if (c == '\n')
      ++lineCount;
  const float lineH = GetTextLineHeightWithSpacing();
  const float headerH = GetFrameHeight() + 4.0f;
  const float bodyH = std::min(260.0f, std::max(1, lineCount) * lineH + 14.0f);

  BeginChild("CodeCard", ImVec2(-1.0f, headerH + bodyH), true,
             ImGuiWindowFlags_HorizontalScrollbar);

  TextColored(kColMuted, "%s", lang.empty() ? "code" : lang.c_str());
  const float copyW = 72.0f;
  SameLine(std::max(80.0f, GetWindowContentRegionMax().x - copyW));
  PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 1.0f));
  if (SmallButton(LC_COPY " Copy")) {
    SetClipboardText(code.c_str());
  }
  PopStyleVar();
  Separator();
  PushStyleColor(ImGuiCol_Text, kColCodeBlock);
  TextUnformatted(code.c_str());
  PopStyleColor();

  EndChild();
  PopStyleVar(2);
  PopStyleColor(2);
  PopID();
  Dummy(ImVec2(0.0f, 3.0f));
}

void RenderAcpMarkdown(const std::string &md, ImFont *boldFont) {
  std::vector<std::string> lines;
  {
    std::istringstream iss(md);
    std::string raw;
    while (std::getline(iss, raw))
      lines.push_back(TrimRightCr(raw));
  }

  bool inCode = false;
  std::string codeLang;
  std::string codeBuf;
  int codeBlockId = 0;
  int tableBlockId = 0;

  for (size_t idx = 0; idx < lines.size(); ++idx) {
    const std::string &line = lines[idx];
    size_t leadSpaces = 0;
    while (leadSpaces < line.size() && line[leadSpaces] == ' ')
      ++leadSpaces;
    const std::string trimmed = line.substr(leadSpaces);

    // Fenced code block start/end (``` or ~~~)
    if (trimmed.rfind("```", 0) == 0 || trimmed.rfind("~~~", 0) == 0) {
      if (!inCode) {
        inCode = true;
        codeLang = TrimSpaces(trimmed.substr(3));
        codeBuf.clear();
      } else {
        inCode = false;
        RenderCodeBlockCard(codeLang, codeBuf, codeBlockId++);
        codeLang.clear();
        codeBuf.clear();
      }
      continue;
    }

    if (inCode) {
      if (!codeBuf.empty())
        codeBuf.push_back('\n');
      codeBuf += line;
      continue;
    }

    if (trimmed.empty()) {
      Dummy(ImVec2(0.0f, 5.0f));
      continue;
    }

    // GFM Table block: header row + separator row (+ 0 or more body rows)
    // Also tolerate an accidental blank line between header and separator.
    if (LooksLikeTableRow(trimmed)) {
      size_t sepIdx = idx + 1;
      if (sepIdx < lines.size() && TrimSpaces(lines[sepIdx]).empty())
        ++sepIdx;
      if (sepIdx < lines.size() && IsTableSeparatorRow(lines[sepIdx])) {
        const auto headers = SplitTableCells(trimmed);
        std::vector<std::vector<std::string>> rows;
        size_t k = sepIdx + 1;
        while (k < lines.size()) {
          if (TrimSpaces(lines[k]).empty()) {
            // Stop at blank line unless the immediately next line continues the table.
            if (k + 1 < lines.size() && LooksLikeTableRow(lines[k + 1]) &&
                !IsTableSeparatorRow(lines[k + 1])) {
              ++k;
              continue;
            }
            break;
          }
          if (!LooksLikeTableRow(lines[k]) || IsTableSeparatorRow(lines[k]))
            break;
          rows.push_back(SplitTableCells(lines[k]));
          ++k;
        }
        RenderMarkdownTable(headers, rows, boldFont, tableBlockId++);
        idx = k - 1;
        continue;
      }
    }

    if (IsHorizontalRule(trimmed)) {
      Spacing();
      Separator();
      Spacing();
      continue;
    }

    // Headings (# .. ####)
    if (trimmed[0] == '#') {
      size_t level = 0;
      while (level < trimmed.size() && level < 4 && trimmed[level] == '#')
        ++level;
      if (level < trimmed.size() && trimmed[level] == ' ') {
        Dummy(ImVec2(0.0f, 4.0f));
        const ImVec4 headCol = level <= 2 ? kColHeading : kColSubHeading;
        RenderInlineMarkdown(trimmed.substr(level + 1), boldFont, 0.0f,
                             &headCol, true);
        if (level <= 2) {
          ImVec2 p = GetCursorScreenPos();
          GetWindowDrawList()->AddLine(
              ImVec2(p.x, p.y - 2.0f),
              ImVec2(p.x + GetContentRegionAvail().x, p.y - 2.0f),
              ColorConvertFloat4ToU32(ImVec4(0.32f, 0.52f, 0.74f, 0.45f)),
              1.0f);
          Dummy(ImVec2(0.0f, 2.0f));
        }
        continue;
      }
    }

    // Blockquote (> ...)
    if (trimmed[0] == '>' &&
        (trimmed.size() == 1 || trimmed[1] == ' ')) {
      const std::string body =
          trimmed.size() > 2 ? trimmed.substr(2) : std::string{};
      const ImVec2 p0 = GetCursorScreenPos();
      RenderInlineMarkdown(body, boldFont, 12.0f, &kColMuted, false);
      const ImVec2 p1 = GetCursorScreenPos();
      GetWindowDrawList()->AddRectFilled(
          ImVec2(p0.x + 2.0f, p0.y), ImVec2(p0.x + 5.0f, p1.y - 2.0f),
          ColorConvertFloat4ToU32(ImVec4(0.30f, 0.58f, 0.85f, 0.78f)), 1.0f);
      continue;
    }

    // Bullet list (- / * / +)
    if ((trimmed[0] == '-' || trimmed[0] == '*' || trimmed[0] == '+') &&
        trimmed.size() >= 2 && trimmed[1] == ' ') {
      const float nestedIndent = std::min(48.0f, (leadSpaces / 2) * 12.0f);
      const ImVec2 pos = GetCursorScreenPos();
      const float bulletX = pos.x + nestedIndent + 6.0f;
      const float bulletY = pos.y + GetFontSize() * 0.52f;
      GetWindowDrawList()->AddCircleFilled(
          ImVec2(bulletX, bulletY), 2.5f, ColorConvertFloat4ToU32(kColAccent));
      RenderInlineMarkdown(trimmed.substr(2), boldFont, nestedIndent + 16.0f);
      continue;
    }

    // Numbered list (1. ...)
    std::string numMarker, numBody;
    if (ParseNumberedListPrefix(trimmed, numMarker, numBody)) {
      const float nestedIndent = std::min(48.0f, (leadSpaces / 2) * 12.0f);
      const ImVec2 pos = GetCursorScreenPos();
      ImFont *f = boldFont ? boldFont : GetFont();
      GetWindowDrawList()->AddText(
          f, GetFontSize(), ImVec2(pos.x + nestedIndent, pos.y),
          ColorConvertFloat4ToU32(kColAccent), numMarker.c_str(),
          numMarker.c_str() + numMarker.size());
      const float markerW =
          f->CalcTextSizeA(GetFontSize(), FLT_MAX, 0.0f, numMarker.c_str(),
                           numMarker.c_str() + numMarker.size())
              .x +
          6.0f;
      RenderInlineMarkdown(numBody, boldFont, nestedIndent + markerW);
      continue;
    }

    RenderInlineMarkdown(line, boldFont, 0.0f);
  }

  if (inCode && !codeBuf.empty()) {
    RenderCodeBlockCard(codeLang, codeBuf, codeBlockId++);
  }
}

} // namespace

// ---- settings ----------------------------------------------------------------

void MainWindow::LoadAcpSettings() {
  if (acpSettingsLoaded)
    return;
  acpSettingsLoaded = true;
  std::ifstream in(AcpSettingsPath());
  if (!in)
    return;
  ilmeee::net::json j = ilmeee::net::json::parse(in, nullptr, false);
  if (!j.is_object())
    return;
  if (auto prov = ilmeee::net::AcpProviderFromId(j.value("provider", "")))
    acpProviderIndex = static_cast<int>(*prov);
  acpAttachMcp = j.value("attach_mcp", true);
  acpIncludeContext = j.value("include_context", true);
  acpAutoApproveSafe = j.value("auto_approve_safe", false);
  acpAntigravityYolo = j.value("antigravity_yolo", true);
  if (auto it = j.find("commands"); it != j.end() && it->is_object()) {
    for (int i = 0; i < ilmeee::net::kAcpProviderCount; ++i) {
      const char *id =
          ilmeee::net::AcpProviderId(static_cast<ilmeee::net::AcpProvider>(i));
      const std::string cmd = it->value(id, std::string{});
      std::snprintf(acpCustomCommands[i], sizeof(acpCustomCommands[i]), "%s",
                    cmd.c_str());
    }
  }
}

void MainWindow::SaveAcpSettings() const {
  ilmeee::net::json cmds = ilmeee::net::json::object();
  for (int i = 0; i < ilmeee::net::kAcpProviderCount; ++i) {
    const char *id =
        ilmeee::net::AcpProviderId(static_cast<ilmeee::net::AcpProvider>(i));
    cmds[id] = std::string(acpCustomCommands[i]);
  }
  const ilmeee::net::json root = {
      {"provider",
       ilmeee::net::AcpProviderId(
           static_cast<ilmeee::net::AcpProvider>(acpProviderIndex))},
      {"attach_mcp", acpAttachMcp},
      {"include_context", acpIncludeContext},
      {"auto_approve_safe", acpAutoApproveSafe},
      {"antigravity_yolo", acpAntigravityYolo},
      {"commands", std::move(cmds)},
  };
  std::error_code ec;
  const fs::path path = AcpSettingsPath();
  fs::create_directories(path.parent_path(), ec);
  std::ofstream out(path, std::ios::trunc);
  if (out)
    out << root.dump(2) << '\n';
}

// ---- MCP bridge & rich live editor context -----------------------------------

ilmeee::net::AcpMcpEndpoint MainWindow::EnsureMcpEndpointForAcp() {
  ilmeee::net::AcpMcpEndpoint ep;
  if (!acpAttachMcp)
    return ep;

  if (mcpServer && mcpServer->IsRunning()) {
    ep.name = "ilmeee-engine";
    ep.url = mcpServer->Url();
    ep.token = mcpServer->Token();
    return ep;
  }

  if (!acpOwnedMcpServer || !acpOwnedMcpServer->IsRunning()) {
    acpOwnedMcpServer = std::make_unique<ilmeee::net::McpServer>(
        [this](const std::string &name, const ilmeee::net::json &arguments,
               ilmeee::net::McpServer::AsyncReply reply) {
          HandleMcpToolAsync(name, arguments, std::move(reply));
        });
    acpOwnedMcpServer->SetResourceHandlers(
        [this]() { return HandleMcpResourceList(); },
        [this](const std::string &uri) { return HandleMcpResourceRead(uri); });
    std::string err;
    const std::string token = ilmeee::net::proto::GenerateToken();
    if (!acpOwnedMcpServer->StartEphemeral(token, err)) {
      PushMessage("[ERROR] ACP internal MCP server failed: " + err);
      acpOwnedMcpServer.reset();
      return ep;
    }
    PushMessage("[ACP] Engine MCP bridge listening on " +
                acpOwnedMcpServer->Url());
  }

  ep.name = "ilmeee-engine";
  ep.url = acpOwnedMcpServer->Url();
  ep.token = acpOwnedMcpServer->Token();
  return ep;
}

std::string MainWindow::BuildAcpEditorContext() const {
  if (!acpIncludeContext)
    return {};
  std::ostringstream ss;
  ss << std::fixed << std::setprecision(2);
  ss << "[IlmeeeEditor Live Context]\n";
  ss << "- Project: "
     << (projectHandler.projectPath.empty() ? "(standalone/no project)"
                                            : projectHandler.projectPath)
     << '\n';
  if (!projectHandler.currentScenePath.empty()) {
    ss << "- Scene: " << projectHandler.currentScenePath;
    if (!projectHandler.currentSceneName.empty())
      ss << " (" << projectHandler.currentSceneName << ")";
    ss << '\n';
  }
  const char *playState = builder.IsPlaying()  ? "playing (scene structure locked)"
                          : builder.IsPaused() ? "paused (scene structure locked)"
                                               : "stopped (editable)";
  ss << "- Editor Mode: " << playState << '\n';

  if (CollabJoined()) {
    ss << "- Realtime Collab: ACTIVE (some objects may be locked by peers)\n";
  }

  const auto sources = nativeScripts.Sources();
  int failedScripts = 0;
  std::vector<std::string> compileErrLines;
  for (const auto &src : sources) {
    if (!nativeScripts.Ready(src)) {
      const std::string diag = nativeScripts.Diagnostics(src);
      if (!diag.empty()) {
        ++failedScripts;
        if (compileErrLines.size() < 4) {
          compileErrLines.push_back(src + ": " + FirstNonEmptyLine(diag, 140));
        }
      }
    }
  }
  ss << "- Scripts: " << sources.size() << " total";
  if (nativeScripts.IsCompiling())
    ss << ", compiling...";
  else if (failedScripts > 0)
    ss << ", " << failedScripts << " compile error(s)";
  else if (!sources.empty())
    ss << ", all compiled OK";
  const auto tc = nativeScripts.ToolchainStatus();
  if (!tc.summary.empty())
    ss << " | Toolchain: " << tc.summary;
  ss << '\n';
  for (const auto &ce : compileErrLines)
    ss << "  * Compile Error: " << ce << '\n';

  if (sceneRenderer) {
    ss << "- Scene Objects: " << sceneRenderer->GetMesh3DCount() << '\n';
    const int sel = SelectedMeshIndex();
    if (sel >= 0 && (size_t)sel < sceneRenderer->meshes3d.size()) {
      const auto &m = sceneRenderer->meshes3d[(size_t)sel];
      const glm::vec3 wp = sceneRenderer->GetMesh3DWorldPosition((size_t)sel);
      ss << "- Selected Object: #" << sel << " \"" << m.displayName << "\""
         << " worldPos=[" << wp.x << ", " << wp.y << ", " << wp.z << "]"
         << " rot=[" << m.userRotation.x << ", " << m.userRotation.y << ", "
         << m.userRotation.z << "]"
         << " scale=[" << m.userScale.x << ", " << m.userScale.y << ", "
         << m.userScale.z << "]"
         << " visible=" << (m.visible ? "true" : "false");
      if (m.parent >= 0 && (size_t)m.parent < sceneRenderer->meshes3d.size()) {
        ss << " parent=#" << m.parent << "(\""
           << sceneRenderer->meshes3d[(size_t)m.parent].displayName << "\")";
      }
      if (CollabJoined() && CollabLockedByOther((size_t)sel))
        ss << " [LOCKED_BY_COLLAB_PEER]";
      ss << '\n';

      std::vector<std::string> comps;
      if (m.movable || !m.movementScript.empty()) {
        std::string c = "movement";
        if (!m.movementScript.empty())
          c += "(" + m.movementScript + ")";
        comps.push_back(std::move(c));
      }
      if (m.hasPhysics) {
        std::string c = "physics(";
        c += m.isKinematic ? "kinematic" : "dynamic";
        c += m.useGravity ? ",gravity" : ",no-gravity";
        c += ")";
        comps.push_back(std::move(c));
      }
      if (m.collider.enabled)
        comps.push_back(m.collider.isTrigger ? "collider(trigger)" : "collider");
      if (m.animation.enabled || !m.animation.clip.empty() ||
          !m.animation.controller.empty())
        comps.push_back("animation");
      if (m.springBones.enabled)
        comps.push_back("springBones");
      if (m.audio.enabled || m.isAudioEmitter)
        comps.push_back("audio");
      if (m.video.enabled)
        comps.push_back("video");
      if (m.dialog.enabled)
        comps.push_back("dialog");
      if (m.isLight)
        comps.push_back("light");
      if (m.isCamera)
        comps.push_back("camera");
      if (m.isSprite)
        comps.push_back("sprite");
      if (m.isWorldText)
        comps.push_back("worldText");
      if (!comps.empty()) {
        ss << "  * Components: ";
        for (size_t ci = 0; ci < comps.size(); ++ci) {
          if (ci > 0)
            ss << ", ";
          ss << comps[ci];
        }
        ss << '\n';
      }
      if (!m.scripts.empty()) {
        ss << "  * Attached Scripts: ";
        for (size_t si = 0; si < m.scripts.size(); ++si) {
          if (si > 0)
            ss << ", ";
          const auto &b = m.scripts[si];
          ss << b.className << " (" << b.source << ", "
             << (nativeScripts.Ready(b.source) ? "OK" : "ERR/UNCOMPILED")
             << ")";
        }
        ss << '\n';
      }
    }
  }

  if (selectedUiElement >= 0 &&
      (size_t)selectedUiElement < gameUi.elements.size()) {
    ss << "- Selected UI Element: \""
       << gameUi.elements[(size_t)selectedUiElement].id << "\"\n";
  }

  std::vector<std::string> recentIssues;
  {
    std::lock_guard<std::mutex> lock(const_cast<std::mutex &>(messagesMutex));
    for (auto it = messages.rbegin();
         it != messages.rend() && recentIssues.size() < 5; ++it) {
      const std::string &line = *it;
      if (line.rfind("[ACP]", 0) == 0)
        continue;
      if (line.find("[ERROR]") != std::string::npos ||
          line.find("error:") != std::string::npos ||
          line.find("Exception") != std::string::npos ||
          line.find("[WARNING]") != std::string::npos) {
        recentIssues.push_back(line.size() > 160 ? line.substr(0, 160) + "..."
                                                 : line);
      }
    }
  }
  if (!recentIssues.empty()) {
    std::reverse(recentIssues.begin(), recentIssues.end());
    ss << "- Recent Console Errors/Warnings (" << recentIssues.size() << "):\n";
    for (const auto &issue : recentIssues)
      ss << "  * " << issue << '\n';
  }

  ss << "Use the attached 'ilmeee-engine' MCP tools to inspect/edit the scene, "
        "scripts, animations, UI, play mode, and viewport vision.\n";
  return ss.str();
}

// ---- lifecycle ---------------------------------------------------------------

void MainWindow::StartAcpAgent() {
  LoadAcpSettings();
  SaveAcpSettings();
  auto &local = LocalAcpState(this);
  LoadSavedSessions(local, projectHandler.projectPath);
  if (acpClient) {
    UpsertActiveSessionRecord(local, acpClient->Snapshot(),
                              projectHandler.projectPath);
  }
  local.offlineMessages.clear();
  local.offlineTitle.clear();

  if (!acpClient)
    acpClient = std::make_unique<ilmeee::net::AcpClient>();

  const auto provider = static_cast<ilmeee::net::AcpProvider>(
      std::clamp(acpProviderIndex, 0, ilmeee::net::kAcpProviderCount - 1));

  const bool isAntigravityYolo =
      (provider == ilmeee::net::AcpProvider::Antigravity) && acpAntigravityYolo;

  ilmeee::net::AcpConnectOptions opts;
  opts.provider = provider;
  opts.providerConfig.customCommand = acpCustomCommands[acpProviderIndex];
  opts.providerConfig.yoloMode = isAntigravityYolo;
  opts.projectRoot = projectHandler.projectPath;
  opts.attachMcp = acpAttachMcp;
  opts.enableFsTools = !projectHandler.projectPath.empty();
  opts.autoApproveSafeTools = acpAutoApproveSafe;
  opts.autoApproveAllTools = isAntigravityYolo;
  opts.mcpEndpoint = EnsureMcpEndpointForAcp();
  opts.onProjectFileWritten = [this](const std::string &relPath) {
    PushMessage("[ACP] Agent updated file: " + relPath);
    projectHandler.isOpenedProject = true;
    if (relPath.rfind("assets/scripts/", 0) == 0 && builder.IsStopped())
      nativeScripts.CompileAll();
  };

  acpConnectedProjectRoot = projectHandler.projectPath;
  acpStickToBottom = true;

  std::string err;
  if (!acpClient->Connect(opts, err)) {
    PushMessage("[ERROR] ACP: " + err);
  }
}

void MainWindow::StopAcpAgent() {
  auto &local = LocalAcpState(this);
  if (acpClient) {
    LoadSavedSessions(local, projectHandler.projectPath);
    UpsertActiveSessionRecord(local, acpClient->Snapshot(),
                              projectHandler.projectPath);
    acpClient->Disconnect();
    acpClient.reset();
  }
  if (acpOwnedMcpServer) {
    acpOwnedMcpServer->Stop();
    acpOwnedMcpServer.reset();
  }
  acpConnectedProjectRoot.clear();
  EraseLocalAcpState(this);
}

void MainWindow::UpdateAcp() {
  if (acpOwnedMcpServer && acpOwnedMcpServer->IsRunning())
    acpOwnedMcpServer->Poll();
  if (acpClient)
    acpClient->Poll();
}

// ---- UI panel ----------------------------------------------------------------

void MainWindow::RenderAcpWindow() {
  LoadAcpSettings();
  if (!showAcpAgent)
    return;

  auto &local = LocalAcpState(this);
  LoadSavedSessions(local, projectHandler.projectPath);

  SetNextWindowSize(ImVec2(580, 680), ImGuiCond_FirstUseEver);
  if (!Begin(LC_BOT " AI Agent (ACP)###AcpAgent", &showAcpAgent)) {
    End();
    return;
  }

  const ilmeee::net::AcpSessionSnapshot snap =
      acpClient ? acpClient->Snapshot() : ilmeee::net::AcpSessionSnapshot{};
  const bool busy = snap.state == ilmeee::net::AcpState::Connecting ||
                    snap.state == ilmeee::net::AcpState::Prompting;
  const bool connected = snap.state == ilmeee::net::AcpState::Ready ||
                         snap.state == ilmeee::net::AcpState::Prompting;

  // Auto-save active session transcript whenever content settles in Ready state.
  const size_t currentDigest =
      snap.messages.size() * 1315423911u +
      (snap.messages.empty()
           ? 0
           : snap.messages.back().text.size() +
                 snap.messages.back().thought.size() * 3 +
                 snap.messages.back().toolCalls.size() * 17);
  if (snap.state == ilmeee::net::AcpState::Ready && !snap.sessionId.empty() &&
      (currentDigest != local.lastSavedDigest ||
       snap.sessionId != local.lastSavedSessionId)) {
    UpsertActiveSessionRecord(local, snap, projectHandler.projectPath);
    local.lastSavedDigest = currentDigest;
    local.lastSavedSessionId = snap.sessionId;
  }

  auto sendPromptNow = [&](const std::string &promptText) {
    if (!acpClient || snap.state != ilmeee::net::AcpState::Ready ||
        IsBlankString(promptText.c_str()))
      return;
    std::string err;
    const std::string ctx = BuildAcpEditorContext();
    if (acpClient->SendPrompt(promptText, ctx, err)) {
      acpStickToBottom = true;
      acpScrollToBottomNext = true;
    } else {
      PushMessage("[ERROR] ACP: " + err);
    }
  };

  // ---- Top bar: provider + connection + sessions controls ------------------
  const char *providerNames[ilmeee::net::kAcpProviderCount] = {
      ilmeee::net::AcpProviderDisplayName(ilmeee::net::AcpProvider::ClaudeCode),
      ilmeee::net::AcpProviderDisplayName(
          ilmeee::net::AcpProvider::Antigravity),
      ilmeee::net::AcpProviderDisplayName(ilmeee::net::AcpProvider::Codex),
      ilmeee::net::AcpProviderDisplayName(ilmeee::net::AcpProvider::OpenCode),
  };

  SetNextItemWidth(124.0f);
  BeginDisabled(connected || snap.state == ilmeee::net::AcpState::Connecting);
  if (Combo("##AcpProvider", &acpProviderIndex, providerNames,
            ilmeee::net::kAcpProviderCount)) {
    SaveAcpSettings();
  }
  EndDisabled();

  SameLine();
  if (!connected && snap.state != ilmeee::net::AcpState::Connecting) {
    if (Button(LC_PLUG " Connect"))
      StartAcpAgent();
  } else {
    if (Button(LC_UNPLUG " Disconnect")) {
      if (acpClient) {
        UpsertActiveSessionRecord(local, snap, projectHandler.projectPath);
        acpClient->Disconnect();
      }
    }
  }

  // Count merged unique sessions for badge
  std::unordered_set<std::string> uniqueSessionIds;
  for (const auto &rs : snap.remoteSessions)
    uniqueSessionIds.insert(rs.sessionId);
  for (const auto &ls : local.savedSessions)
    uniqueSessionIds.insert(ls.sessionId);

  SameLine();
  char sessBtnLabel[48];
  std::snprintf(sessBtnLabel, sizeof(sessBtnLabel), LC_HISTORY " Sessions (%zu)###AcpSessBtn",
                uniqueSessionIds.size());
  const bool sessionsOpenBefore = local.showSessionsDrawer;
  if (sessionsOpenBefore) {
    PushStyleColor(ImGuiCol_Button, ImVec4(0.227f, 0.447f, 0.690f, 0.95f));
    PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
  }
  if (Button(sessBtnLabel)) {
    local.showSessionsDrawer = !local.showSessionsDrawer;
    if (local.showSessionsDrawer && connected && snap.canListSessions &&
        acpClient) {
      std::string err;
      acpClient->ListSessions(err);
    }
  }
  if (sessionsOpenBefore)
    PopStyleColor(2);

  SameLine();
  BeginDisabled(snap.state != ilmeee::net::AcpState::Ready);
  if (Button(LC_PLUS " New")) {
    UpsertActiveSessionRecord(local, snap, projectHandler.projectPath);
    std::string err;
    if (acpClient && !acpClient->NewSession(err))
      PushMessage("[WARNING] ACP: " + err);
  }
  if (IsItemHovered())
    SetTooltip("Start a fresh ACP session");
  EndDisabled();

  SameLine();
  if (Button(LC_ERASER " Clear")) {
    if (acpClient)
      acpClient->ClearTranscript();
    local.offlineMessages.clear();
    local.offlineTitle.clear();
  }

  if (editorSessionHistory.CanUndo() && builder.IsStopped()) {
    SameLine();
    if (Button(LC_UNDO_2 " Undo"))
      UndoEditor();
    if (IsItemHovered())
      SetTooltip("Undo last scene edit (Ctrl+Z)");
  }

  // Status line + MCP badge + Context usage
  TextColored(StateColor(snap.state), "%s", StateLabel(snap.state));
  if (!snap.agentName.empty() && connected) {
    SameLine();
    TextColored(kColMuted, "(%s%s%s)", snap.agentName.c_str(),
                snap.agentVersion.empty() ? "" : " ",
                snap.agentVersion.c_str());
  }
  SameLine();
  if (snap.mcpAttached) {
    TextColored(kColGreen, "| MCP: ON");
  } else if (acpAttachMcp) {
    TextColored(kColMuted, "| MCP: Standby");
  } else {
    TextColored(kColMuted, "| MCP: OFF");
  }
  if (connected && acpClient && acpClient->AutoApproveAllTools()) {
    SameLine();
    TextColored(kColYellow, "| YOLO");
    if (IsItemHovered())
      SetTooltip("Auto-approving all tool permission requests");
  }
  if (snap.contextSize > 0) {
    SameLine();
    const float pct =
        std::clamp(100.0f * static_cast<float>(snap.contextUsed) /
                       static_cast<float>(snap.contextSize),
                   0.0f, 100.0f);
    const ImVec4 uCol = pct > 85.0f ? kColRed
                        : pct > 65.0f ? kColYellow
                                      : kColMuted;
    TextColored(uCol, "| Ctx: %s/%s (%.0f%%)",
                FormatTokenCount(snap.contextUsed).c_str(),
                FormatTokenCount(snap.contextSize).c_str(), pct);
  }

  // ---- ACP Session Controls (Mode & Config Options like Model/Reasoning) ----
  if (connected &&
      (!snap.availableModes.empty() || !snap.configOptions.empty())) {
    bool firstControl = true;
    if (!snap.availableModes.empty()) {
      std::string curModeLabel = snap.currentModeId;
      for (const auto &m : snap.availableModes) {
        if (m.id == snap.currentModeId) {
          curModeLabel = m.name;
          break;
        }
      }
      TextColored(kColMuted, "Mode:");
      SameLine();
      SetNextItemWidth(135.0f);
      if (BeginCombo("##AcpModeCombo", curModeLabel.c_str())) {
        for (const auto &m : snap.availableModes) {
          const bool selected = (m.id == snap.currentModeId);
          if (Selectable(m.name.c_str(), selected) && !selected && acpClient) {
            std::string err;
            if (!acpClient->SetSessionMode(m.id, err))
              PushMessage("[WARNING] ACP: " + err);
          }
          if (!m.description.empty() && IsItemHovered())
            SetTooltip("%s", m.description.c_str());
        }
        EndCombo();
      }
      firstControl = false;
    }

    for (size_t ci = 0; ci < snap.configOptions.size(); ++ci) {
      const auto &opt = snap.configOptions[ci];
      if (opt.type != "select" || opt.options.empty())
        continue;
      if (opt.category == "mode" && !snap.availableModes.empty())
        continue;
      if (!firstControl)
        SameLine();
      firstControl = false;

      std::string curVal = opt.currentValue.is_string()
                               ? opt.currentValue.get<std::string>()
                               : opt.currentValue.dump();
      std::string curLabel = curVal;
      for (const auto &ch : opt.options) {
        if (ch.value == curVal) {
          curLabel = ch.name;
          break;
        }
      }

      PushID(static_cast<int>(ci));
      TextColored(kColMuted, "%s:", opt.name.c_str());
      SameLine();
      SetNextItemWidth(145.0f);
      if (BeginCombo("##AcpCfgOpt", curLabel.c_str())) {
        for (const auto &ch : opt.options) {
          const bool selected = (ch.value == curVal);
          if (Selectable(ch.name.c_str(), selected) && !selected && acpClient) {
            std::string err;
            if (!acpClient->SetConfigOption(opt.id, ch.value, err))
              PushMessage("[WARNING] ACP: " + err);
          }
          if (!ch.description.empty() && IsItemHovered())
            SetTooltip("%s", ch.description.c_str());
        }
        EndCombo();
      }
      PopID();
    }
  }

  // ---- Project switch warning banner ---------------------------------------
  if (connected && acpConnectedProjectRoot != projectHandler.projectPath) {
    PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.28f, 0.18f, 0.08f, 0.92f));
    BeginChild("AcpProjectMismatch", ImVec2(-1.0f, 36.0f), true,
               ImGuiWindowFlags_NoScrollbar);
    TextColored(kColYellow, "Active project changed since ACP connected.");
    SameLine();
    if (SmallButton(LC_PLUG " Reconnect to Project")) {
      StartAcpAgent();
    }
    EndChild();
    PopStyleColor();
  }

  // ---- Sessions Manager Drawer ---------------------------------------------
  if (local.showSessionsDrawer) {
    PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.180f, 0.180f, 0.180f, 0.98f));
    BeginChild("AcpSessionsDrawer", ImVec2(-1.0f, 175.0f), true);

    if (editorBoldFont) PushFont(editorBoldFont);
    TextColored(kColHeading, "Project Sessions");
    if (editorBoldFont) PopFont();
    SameLine();
    TextColored(kColMuted, "(%s)",
                projectHandler.projectPath.empty()
                    ? "standalone"
                    : fs::path(projectHandler.projectPath).filename().string().c_str());

    if (connected && snap.canListSessions) {
      SameLine(std::max(160.0f, GetWindowContentRegionMax().x - 164.0f));
      if (SmallButton(LC_REFRESH_CW " Refresh")) {
        std::string err;
        if (acpClient)
          acpClient->ListSessions(err);
      }
      SameLine();
    } else {
      SameLine(std::max(160.0f, GetWindowContentRegionMax().x - 80.0f));
    }
    if (SmallButton(LC_X " Close"))
      local.showSessionsDrawer = false;

    Separator();

    // Merge remote & local sessions, deduplicated by sessionId.
    struct MergedSession {
      std::string sessionId;
      std::string title;
      std::string updatedAt;
      std::string subtitle;
      bool isRemote = false;
      bool isLocal = false;
      size_t localMsgCount = 0;
      const AcpSavedSession *localRec = nullptr;
    };
    std::vector<MergedSession> merged;
    std::unordered_map<std::string, size_t> idToIdx;

    for (const auto &ls : local.savedSessions) {
      MergedSession ms;
      ms.sessionId = ls.sessionId;
      ms.title = ls.title;
      ms.updatedAt = ls.updatedAt;
      ms.subtitle = ls.agentName.empty() ? ls.providerId : ls.agentName;
      ms.isLocal = true;
      ms.localMsgCount = ls.messages.size();
      ms.localRec = &ls;
      idToIdx[ms.sessionId] = merged.size();
      merged.push_back(std::move(ms));
    }
    for (const auto &rs : snap.remoteSessions) {
      auto it = idToIdx.find(rs.sessionId);
      if (it != idToIdx.end()) {
        auto &ms = merged[it->second];
        ms.isRemote = true;
        if (ms.title.empty() && !rs.title.empty())
          ms.title = rs.title;
        if (ms.updatedAt.empty() && !rs.updatedAt.empty())
          ms.updatedAt = rs.updatedAt;
      } else {
        MergedSession ms;
        ms.sessionId = rs.sessionId;
        ms.title = rs.title.empty()
                       ? ("Session " +
                          rs.sessionId.substr(0, std::min<size_t>(8, rs.sessionId.size())))
                       : rs.title;
        ms.updatedAt = rs.updatedAt;
        ms.subtitle = snap.agentName;
        ms.isRemote = true;
        idToIdx[ms.sessionId] = merged.size();
        merged.push_back(std::move(ms));
      }
    }

    if (merged.empty()) {
      TextColored(kColMuted,
                  "Belum ada sesi tersimpan untuk project ini. Mulai chat "
                  "untuk menyimpan sesi otomatis.");
    }

    std::string deleteSessionId;
    bool deleteWasRemote = false;
    std::string commitRenameId;
    std::string commitRenameVal;

    for (size_t si = 0; si < merged.size(); ++si) {
      const auto &ms = merged[si];
      const bool isActive = connected && !snap.sessionId.empty() &&
                            snap.sessionId == ms.sessionId;
      PushID(static_cast<int>(si));

      if (local.renamingSessionId == ms.sessionId) {
        SetNextItemWidth(std::max(120.0f, GetContentRegionAvail().x - 132.0f));
        const bool enter =
            InputText("##RenameSess", local.renameBuf, sizeof(local.renameBuf),
                      ImGuiInputTextFlags_EnterReturnsTrue);
        SameLine();
        if (SmallButton(LC_CHECK " Save") || enter) {
          commitRenameId = ms.sessionId;
          commitRenameVal = TrimSpaces(local.renameBuf);
          local.renamingSessionId.clear();
        }
        SameLine();
        if (SmallButton("Esc"))
          local.renamingSessionId.clear();
      } else {
        if (isActive) {
          TextColored(kColAccent, "[Active]");
          SameLine();
        }
        if (editorBoldFont) PushFont(editorBoldFont);
        TextColored(isActive ? kColHeading : kColText, "%s", ms.title.c_str());
        if (editorBoldFont) PopFont();

        // Metadata line
        std::string meta = ms.subtitle;
        if (!ms.updatedAt.empty()) {
          if (!meta.empty()) meta += " · ";
          meta += ms.updatedAt;
        }
        if (ms.isLocal && ms.localMsgCount > 0) {
          meta += " · " + std::to_string(ms.localMsgCount) + " msgs";
        }
        meta += ms.isRemote ? (ms.isLocal ? " · Live+Saved" : " · Live")
                            : " · Local";
        TextColored(kColMuted, "  %s", meta.c_str());

        // Action buttons
        const bool canLiveSwitch =
            connected && snap.state == ilmeee::net::AcpState::Ready &&
            (snap.canLoadSession || snap.canResumeSession);
        if (!isActive) {
          if (canLiveSwitch && ms.isRemote) {
            if (SmallButton(snap.canLoadSession ? "Load" : "Resume") &&
                acpClient) {
              UpsertActiveSessionRecord(local, snap, projectHandler.projectPath);
              std::vector<ilmeee::net::AcpMessageEntry> fallback =
                  ms.localRec ? ms.localRec->messages
                              : std::vector<ilmeee::net::AcpMessageEntry>{};
              std::string err;
              if (!acpClient->LoadOrResumeSession(ms.sessionId, fallback, err))
                PushMessage("[WARNING] ACP: " + err);
            }
            SameLine();
          } else if (ms.localRec && !ms.localRec->messages.empty()) {
            if (SmallButton(connected ? "View Transcript" : "Open Archive")) {
              if (acpClient && connected) {
                acpClient->RestoreLocalTranscript(ms.localRec->messages,
                                                  ms.title);
              } else {
                local.offlineMessages = ms.localRec->messages;
                local.offlineTitle = ms.title;
              }
            }
            SameLine();
          }
        }

        if (ms.isLocal) {
          if (SmallButton(LC_PENCIL " Rename")) {
            local.renamingSessionId = ms.sessionId;
            std::snprintf(local.renameBuf, sizeof(local.renameBuf), "%s",
                          ms.title.c_str());
          }
          SameLine();
        }

        if (!isActive) {
          if (SmallButton(LC_TRASH_2 " Delete")) {
            deleteSessionId = ms.sessionId;
            deleteWasRemote = ms.isRemote;
          }
        }
      }

      Separator();
      PopID();
    }

    if (!commitRenameId.empty() && !commitRenameVal.empty()) {
      for (auto &ls : local.savedSessions) {
        if (ls.sessionId == commitRenameId) {
          ls.title = commitRenameVal;
          PersistSavedSessions(local, projectHandler.projectPath);
          break;
        }
      }
    }

    if (!deleteSessionId.empty()) {
      auto &ss = local.savedSessions;
      ss.erase(std::remove_if(ss.begin(), ss.end(),
                              [&](const AcpSavedSession &s) {
                                return s.sessionId == deleteSessionId;
                              }),
               ss.end());
      PersistSavedSessions(local, projectHandler.projectPath);
      if (deleteWasRemote && connected && snap.canDeleteSession && acpClient) {
        std::string err;
        acpClient->DeleteRemoteSession(deleteSessionId, err);
      }
    }

    EndChild();
    PopStyleColor();
  }

  // ---- Collapsible Settings & Stderr ---------------------------------------
  if (CollapsingHeader(LC_SETTINGS_2 " Provider & Engine Tools Settings")) {
    const auto prov = static_cast<ilmeee::net::AcpProvider>(acpProviderIndex);
    ilmeee::net::AcpProviderConfig cfg;
    cfg.customCommand = acpCustomCommands[acpProviderIndex];
    cfg.yoloMode =
        (prov == ilmeee::net::AcpProvider::Antigravity) && acpAntigravityYolo;
    const auto resolved = ilmeee::net::ResolveAcpProviderLaunch(prov, cfg);
    TextColored(kColMuted, "Resolved command: %s",
                resolved.description.c_str());

    SetNextItemWidth(-1.0f);
    if (InputTextWithHint("##AcpCustomCmd",
                          "Custom command override (optional, e.g. /path/to/bin)",
                          acpCustomCommands[acpProviderIndex],
                          sizeof(acpCustomCommands[acpProviderIndex]))) {
      SaveAcpSettings();
    }

    if (Checkbox("Auto-attach Ilmeee Engine MCP tools (56 scene/script/vision tools)",
                 &acpAttachMcp))
      SaveAcpSettings();
    if (Checkbox("Include rich live editor context (compile, logs, components, collab)",
                 &acpIncludeContext))
      SaveAcpSettings();
    if (Checkbox("Auto-approve read-only & engine inspection permissions",
                 &acpAutoApproveSafe)) {
      if (acpClient)
        acpClient->SetAutoApproveSafeTools(acpAutoApproveSafe);
      SaveAcpSettings();
    }
    if (Checkbox("Antigravity YOLO mode (auto-approve all tool calls)",
                 &acpAntigravityYolo)) {
      if (acpClient &&
          snap.provider == ilmeee::net::AcpProvider::Antigravity) {
        acpClient->SetAutoApproveAllTools(acpAntigravityYolo);
      }
      SaveAcpSettings();
    }
    if (IsItemHovered()) {
      SetTooltip(
          "Launches Antigravity with --dangerously-skip-permissions and "
          "auto-approves tool permission requests without prompting.");
    }

    if (!snap.stderrLines.empty() &&
        TreeNode("##AcpStderr", "Agent Stderr Log (%zu lines)",
                 snap.stderrLines.size())) {
      BeginChild("AcpStderrScroll", ImVec2(0, 110), true);
      for (const auto &line : snap.stderrLines)
        TextUnformatted(line.c_str());
      EndChild();
      TreePop();
    }
  }

  // ---- Agent Plan Checklist ------------------------------------------------
  if (!snap.plan.empty()) {
    Separator();
    if (TreeNodeEx("Agent Plan###AcpPlan", ImGuiTreeNodeFlags_DefaultOpen)) {
      for (const auto &item : snap.plan) {
        const char *mark = item.status == "completed"   ? "[x]"
                           : item.status == "in_progress" ? "[~]"
                                                          : "[ ]";
        const ImVec4 col = item.status == "completed"     ? kColGreen
                           : item.status == "in_progress" ? kColYellow
                                                          : kColMuted;
        TextColored(col, "%s", mark);
        SameLine();
        RenderInlineMarkdown(item.content, editorBoldFont, 0.0f);
      }
      TreePop();
    }
  }

  Separator();

  // Active messages to display (live session or opened offline archive)
  const bool viewingOfflineArchive =
      !connected && snap.messages.empty() && !local.offlineMessages.empty();
  const auto &displayMessages =
      viewingOfflineArchive ? local.offlineMessages : snap.messages;

  // Check compile error count for Quick Actions chip
  int compileErrCount = 0;
  for (const auto &src : nativeScripts.Sources()) {
    if (!nativeScripts.Ready(src) && !nativeScripts.Diagnostics(src).empty())
      ++compileErrCount;
  }

  const bool showSlashBar =
      connected && !snap.availableCommands.empty() && acpPromptInput[0] == '/';
  const float slashBarH = showSlashBar ? 30.0f : 0.0f;
  const float quickBarH = connected ? 28.0f : 0.0f;
  const float permHeight = snap.pendingPermissions.empty() ? 0.0f : 116.0f;
  const float composerHeight = 88.0f + quickBarH + slashBarH;
  const float transcriptHeight =
      std::max(140.0f, GetContentRegionAvail().y - permHeight - composerHeight);

  // ---- Transcript ----------------------------------------------------------
  PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.173f, 0.173f, 0.173f, 1.0f));
  PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f, 8.0f));
  BeginChild("AcpTranscript", ImVec2(0, transcriptHeight), true);

  if (viewingOfflineArchive) {
    TextColored(kColYellow, "Viewing saved session archive: %s (connect to continue)",
                local.offlineTitle.c_str());
    Separator();
    Spacing();
  }

  if (displayMessages.empty()) {
    TextColored(
        kColMuted,
        "Pilih provider (Claude Code / Antigravity / Codex / OpenCode) lalu klik "
        "Connect.\n56 Ilmeee Engine MCP tools, live context (compile/log/"
        "components), dan file sandbox project aktif otomatis terhubung.");
  }

  for (size_t i = 0; i < displayMessages.size(); ++i) {
    const auto &msg = displayMessages[i];
    PushID(static_cast<int>(i));

    const bool isUser = msg.role == ilmeee::net::AcpMessageEntry::Role::User;
    const bool isAssistant =
        msg.role == ilmeee::net::AcpMessageEntry::Role::Assistant;
    const bool isError = msg.role == ilmeee::net::AcpMessageEntry::Role::Error;

    const ImVec2 cardStart = GetCursorScreenPos();
    const float cardW = GetContentRegionAvail().x;

    if (isUser) {
      if (editorBoldFont) PushFont(editorBoldFont);
      TextColored(kColAccent, "You");
      if (editorBoldFont) PopFont();
    } else if (isAssistant) {
      if (editorBoldFont) PushFont(editorBoldFont);
      TextColored(kColGreen, "%s",
                  snap.agentName.empty() ? "Agent" : snap.agentName.c_str());
      if (editorBoldFont) PopFont();
    } else if (isError) {
      if (editorBoldFont) PushFont(editorBoldFont);
      TextColored(kColRed, "Error");
      if (editorBoldFont) PopFont();
    } else {
      TextColored(kColMuted, "System");
    }

    if (!msg.text.empty() && (isUser || isAssistant)) {
      SameLine(std::max(100.0f, cardW - 64.0f));
      PushStyleColor(ImGuiCol_Button, ImVec4(0.29f, 0.29f, 0.29f, 0.85f));
      PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 1.0f));
      if (SmallButton(LC_COPY " Copy")) {
        SetClipboardText(msg.text.c_str());
      }
      PopStyleVar();
      PopStyleColor();
    }

    Dummy(ImVec2(0.0f, 2.0f));

    if (isUser) {
      const ImVec2 p0 = GetCursorScreenPos();
      RenderAcpMarkdown(msg.text, editorBoldFont);
      const ImVec2 p1 = GetCursorScreenPos();
      GetWindowDrawList()->AddRectFilled(
          ImVec2(p0.x - 6.0f, cardStart.y),
          ImVec2(p0.x - 3.0f, p1.y - 2.0f),
          ColorConvertFloat4ToU32(ImVec4(0.28f, 0.56f, 0.84f, 0.80f)), 1.5f);
    } else if (isAssistant) {
      if (!msg.thought.empty()) {
        PushStyleColor(ImGuiCol_Text, kColMuted);
        if (TreeNode("##Thought", "Reasoning (%zu chars)", msg.thought.size())) {
          RenderAcpMarkdown(msg.thought, editorBoldFont);
          TreePop();
        }
        PopStyleColor();
        Dummy(ImVec2(0.0f, 2.0f));
      }

      if (!msg.toolCalls.empty()) {
        for (size_t t = 0; t < msg.toolCalls.size(); ++t) {
          const auto &tc = msg.toolCalls[t];
          PushID(static_cast<int>(t));
          const std::string status = tc.status.empty() ? "pending" : tc.status;
          const std::string label =
              tc.title.empty() ? (tc.kind.empty() ? "tool" : tc.kind) : tc.title;

          TextColored(ToolStatusColor(status), "[%s]",
                      ToolStatusBadge(status));
          SameLine();
          if (!tc.outputPreview.empty()) {
            if (TreeNode("##ToolOut", "%s", label.c_str())) {
              PushStyleColor(ImGuiCol_Text, kColMuted);
              TextWrapped("%s", tc.outputPreview.c_str());
              PopStyleColor();
              TreePop();
            }
          } else {
            TextColored(kColInlineCode, "%s", label.c_str());
          }
          PopID();
        }
        Dummy(ImVec2(0.0f, 3.0f));
      }

      if (!msg.text.empty()) {
        RenderAcpMarkdown(msg.text, editorBoldFont);
      }
    } else if (isError) {
      RenderInlineMarkdown(msg.text, editorBoldFont, 0.0f, &kColRed, false);
    } else {
      RenderInlineMarkdown(msg.text, editorBoldFont, 0.0f, &kColMuted, false);
    }

    Dummy(ImVec2(0.0f, 4.0f));
    Separator();
    Dummy(ImVec2(0.0f, 4.0f));
    PopID();
  }

  const float scrollY = GetScrollY();
  const float scrollMaxY = GetScrollMaxY();
  if (scrollMaxY > 0.0f) {
    acpStickToBottom = (scrollY >= scrollMaxY - 28.0f);
  } else {
    acpStickToBottom = true;
  }

  if (acpScrollToBottomNext || (currentDigest != acpLastDigest && acpStickToBottom)) {
    SetScrollHereY(1.0f);
    acpScrollToBottomNext = false;
  }
  acpLastDigest = currentDigest;

  EndChild();
  PopStyleVar();
  PopStyleColor();

  if (!acpStickToBottom && scrollMaxY > 40.0f) {
    SetCursorPosX(std::max(12.0f, GetWindowContentRegionMax().x - 100.0f));
    if (SmallButton(LC_ARROW_DOWN " Bottom")) {
      acpStickToBottom = true;
      acpScrollToBottomNext = true;
    }
  }

  // ---- Interactive Permission Card -----------------------------------------
  if (!snap.pendingPermissions.empty()) {
    const auto &perm = snap.pendingPermissions.front();
    PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.26f, 0.18f, 0.09f, 0.94f));
    BeginChild("AcpPermCard", ImVec2(0, permHeight - 6.0f), true);
    TextColored(kColYellow, "Permission Request (%zu pending)",
                snap.pendingPermissions.size());
    const std::string toolDesc =
        !perm.toolCall.title.empty() ? perm.toolCall.title : perm.toolCall.kind;
    TextWrapped("Tool: %s", toolDesc.c_str());
    Spacing();
    for (size_t k = 0; k < perm.options.size(); ++k) {
      if (k > 0)
        SameLine();
      const auto &opt = perm.options[k];
      std::string btnLabel =
          (opt.name.empty() ? opt.optionId : opt.name) + "##perm" +
          std::to_string(k);
      if (Button(btnLabel.c_str()) && acpClient) {
        acpClient->RespondPermission(perm.rpcId, opt.optionId);
      }
    }
    SameLine();
    if (Button(LC_X " Cancel##permCancel") && acpClient)
      acpClient->RespondPermission(perm.rpcId, "");
    EndChild();
    PopStyleColor();
  }

  // ---- Engine Quick-Action Chips -------------------------------------------
  if (connected) {
    const bool ready = snap.state == ilmeee::net::AcpState::Ready;
    BeginDisabled(!ready);
    PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 3.0f));

    if (compileErrCount > 0) {
      PushStyleColor(ImGuiCol_Button, ImVec4(0.58f, 0.20f, 0.18f, 0.95f));
      char label[48];
      std::snprintf(label, sizeof(label), "Fix Compile (%d)", compileErrCount);
      if (SmallButton(label)) {
        sendPromptNow(
            "Periksa semua compile error script saat ini dengan "
            "`get_compile_status`, perbaiki penyebabnya, lalu verifikasi "
            "ulang sampai compile bersih.");
      }
      PopStyleColor();
      SameLine();
    }

    const int sel = SelectedMeshIndex();
    BeginDisabled(sel < 0);
    if (SmallButton(LC_SEARCH_CHECK " Inspect Selected")) {
      sendPromptNow(
          "Inspeksi object yang sedang dipilih saat ini (transform, komponen, "
          "dan script yang terpasang), lalu rangkum status serta potensi "
          "masalahnya.");
    }
    EndDisabled();

    SameLine();
    if (SmallButton(LC_LAYERS " Audit Scene")) {
      sendPromptNow(
          "Audit scene aktif menggunakan `get_scene` dan `spectate_world`, "
          "lalu laporkan struktur scene, pencahayaan, dan hal yang bisa "
          "diperbaiki.");
    }

    SameLine();
    if (SmallButton(LC_BUG " Debug Log")) {
      sendPromptNow(
          "Cek `get_editor_log` (khusus error/warning terbaru) dan jelaskan "
          "akar masalah serta langkah perbaikannya.");
    }

    PopStyleVar();
    EndDisabled();
  }

  // ---- Slash Commands Suggestion Strip -------------------------------------
  if (showSlashBar) {
    const std::string prefix(acpPromptInput + 1);
    int shown = 0;
    for (const auto &cmd : snap.availableCommands) {
      if (!prefix.empty() && cmd.name.rfind(prefix, 0) != 0)
        continue;
      if (shown > 0)
        SameLine();
      const std::string btn = "/" + cmd.name + "##slash" + std::to_string(shown);
      if (SmallButton(btn.c_str())) {
        std::snprintf(acpPromptInput, sizeof(acpPromptInput), "/%s ",
                      cmd.name.c_str());
      }
      if (!cmd.description.empty() && IsItemHovered())
        SetTooltip("%s", cmd.description.c_str());
      if (++shown >= 6)
        break;
    }
    if (shown == 0) {
      TextColored(kColMuted, "No matching slash commands.");
    }
  }

  // ---- Prompt Composer -----------------------------------------------------
  const float btnWidth = 88.0f;
  const float inputWidth =
      std::max(100.0f, GetContentRegionAvail().x - btnWidth - 8.0f);

  InputTextMultiline("##AcpPromptInput", acpPromptInput,
                     sizeof(acpPromptInput), ImVec2(inputWidth, 72.0f));
  const bool ctrlEnterSend =
      IsItemFocused() && GetIO().KeyCtrl && IsKeyPressed(ImGuiKey_Enter, false);

  SameLine();
  BeginGroup();
  if (snap.state == ilmeee::net::AcpState::Prompting) {
    PushStyleColor(ImGuiCol_Button, ImVec4(0.62f, 0.22f, 0.20f, 1.0f));
    if (Button(LC_SQUARE " Stop", ImVec2(btnWidth, 34.0f)) && acpClient)
      acpClient->CancelTurn();
    PopStyleColor();
  } else {
    const bool canSend = snap.state == ilmeee::net::AcpState::Ready &&
                         !IsBlankString(acpPromptInput);
    BeginDisabled(!canSend);
    if ((Button(LC_SEND " Send", ImVec2(btnWidth, 34.0f)) || (canSend && ctrlEnterSend)) &&
        acpClient) {
      const std::string promptStr(acpPromptInput);
      acpPromptInput[0] = '\0';
      sendPromptNow(promptStr);
    }
    EndDisabled();
  }
  TextColored(kColMuted, "%s", busy ? "Running..." : "Ctrl+Enter");
  EndGroup();

  End();
}
