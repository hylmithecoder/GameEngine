// Chat + voice of the realtime collab room: Windows > Collab Chat & Voice.
//
// Text chat is kept by the server per room (it survives reconnects and
// restarts), voice is relayed live (core_engine/VoiceChat.hpp). Both work on
// the online server and on a LAN server alike, since both run
// server/realtime. The connection itself is the one from the Realtime Collab
// window (CollabPanel.cpp); this file only adds the room's conversation.
#include "../../../include/ui/MainWindow.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <ctime>

using namespace ImGui;

namespace {

struct PttKey {
  const char *name;
  ImGuiKey key;
};
constexpr PttKey kPttKeys[] = {
    {"` (backtick)", ImGuiKey_GraveAccent}, {"Caps Lock", ImGuiKey_CapsLock},
    {"V", ImGuiKey_V},                      {"Right Ctrl", ImGuiKey_RightCtrl},
    {"Mouse button 4", ImGuiKey_MouseX1},   {"Mouse button 5", ImGuiKey_MouseX2},
};
constexpr int kPttKeyCount = (int)(sizeof kPttKeys / sizeof kPttKeys[0]);

const PttKey &PttKeyAt(int i) { return kPttKeys[std::clamp(i, 0, kPttKeyCount - 1)]; }

ImVec4 ColorOf(uint32_t c) {
  return ImVec4(((c >> 16) & 0xff) / 255.0f, ((c >> 8) & 0xff) / 255.0f, (c & 0xff) / 255.0f,
                1.0f);
}

std::string ClockTime(uint64_t secs) {
  const std::time_t t = (std::time_t)secs;
  std::tm tm{};
#ifdef _WIN32
  localtime_s(&tm, &t);
#else
  localtime_r(&t, &tm);
#endif
  const std::time_t now = std::time(nullptr);
  char buf[32];
  // Today: just the time; older: the date too.
  std::strftime(buf, sizeof buf, now - t < 20 * 3600 ? "%H:%M" : "%d %b %H:%M", &tm);
  return buf;
}

bool Blank(const char *s) {
  for (; *s; ++s)
    if (!std::isspace((unsigned char)*s))
      return false;
  return true;
}

const ImVec4 kGreen(0.3f, 0.9f, 0.4f, 1.0f);
const ImVec4 kGrey(0.6f, 0.6f, 0.6f, 1.0f);
const ImVec4 kWarn(1.0f, 0.65f, 0.3f, 1.0f);

} // namespace

// ---- settings ----------------------------------------------------------------

void MainWindow::LoadCollabVoiceSettings(const ilmeee::net::json &root) {
  auto it = root.find("voice");
  if (it == root.end() || !it->is_object())
    return;
  const auto &j = *it;
  auto &c = collabVoiceCfg;
  c.mode = (ilmeee::VoiceChat::Mode)std::clamp(j.value("mode", 0), 0, 2);
  c.thresholdDb = std::clamp(j.value("threshold_db", c.thresholdDb), -80.0f, 0.0f);
  c.inputGain = std::clamp(j.value("input_gain", c.inputGain), 0.0f, 4.0f);
  c.outputVolume = std::clamp(j.value("output_volume", c.outputVolume), 0.0f, 2.0f);
  c.inputDevice = j.value("input_device", std::string());
  c.outputDevice = j.value("output_device", std::string());
  collabPttKey = std::clamp(j.value("ptt_key", 0), 0, kPttKeyCount - 1);
  collabVoiceMuted = j.value("muted", false);
}

void MainWindow::SaveCollabVoiceSettings(ilmeee::net::json &root) const {
  const auto &c = collabVoiceCfg;
  root["voice"] = {
      {"mode", (int)c.mode},          {"threshold_db", c.thresholdDb},
      {"input_gain", c.inputGain},    {"output_volume", c.outputVolume},
      {"input_device", c.inputDevice}, {"output_device", c.outputDevice},
      {"ptt_key", collabPttKey},      {"muted", collabVoiceMuted},
  };
}

// ---- lifecycle -----------------------------------------------------------------

void MainWindow::StartCollabVoice() {
  if (!collab || !CollabJoined())
    return;
  if (!collabVoice)
    collabVoice = std::make_unique<ilmeee::VoiceChat>();
  collabVoice->Config() = collabVoiceCfg;
  collabVoice->SetMuted(collabVoiceMuted);
  collabVoice->SetDeafened(false);
  collabVoiceDeafened = false;
  if (!collabVoice->Start(*collab)) {
    PushMessage("[ERROR] Voice chat: " + collabVoice->LastError());
    return;
  }
  if (!collabVoice->LastError().empty())
    PushMessage("[WARNING] Voice chat: " + collabVoice->LastError());
  PushMessage("Voice chat: joined (" +
              std::string(collabVoice->MicOpen() ? "microphone on" : "listen only") + ")");
}

void MainWindow::StopCollabVoice() {
  if (collabVoice && collabVoice->Active())
    collabVoice->Stop();
}

void MainWindow::UpdateCollabVoice() {
  if (!collabVoice || !collabVoice->Active())
    return;
  bool ptt = false;
  if (collabVoiceCfg.mode == ilmeee::VoiceChat::Mode::PushToTalk) {
    const PttKey &k = PttKeyAt(collabPttKey);
    const bool mouse = k.key == ImGuiKey_MouseX1 || k.key == ImGuiKey_MouseX2;
    // Typing in a text field must not open the mic (except on mouse buttons).
    ptt = IsKeyDown(k.key) && (mouse || !GetIO().WantTextInput);
  }
  collabVoice->SyncPeers();
  collabVoice->Update(ptt);
  if (!collabVoice->Active())
    PushMessage("[WARNING] Voice chat ended: " + collabVoice->LastError());
}

void MainWindow::CollabOnChat(const ilmeee::net::CollabChatMessage &msg) {
  if (!collab || msg.from == collab->Self())
    return;
  if (!showCollabChat) {
    std::string text = msg.text;
    std::replace(text.begin(), text.end(), '\n', ' ');
    if (text.size() > 160)
      text = text.substr(0, 157) + "...";
    PushMessage("[Chat] " + msg.name + ": " + text);
  }
}

size_t MainWindow::CollabUnreadChat() const {
  if (!collab)
    return 0;
  size_t n = 0;
  const auto &chat = collab->Chat();
  for (auto it = chat.rbegin(); it != chat.rend() && it->id > collabChatSeenId; ++it)
    if (it->from != collab->Self())
      ++n;
  return n;
}

// ---- window --------------------------------------------------------------------

void MainWindow::RenderCollabVoiceSection() {
  SeparatorText(LC_HEADPHONES " Voice");
  if (!collab->VoiceSupported()) {
    TextDisabled("This server has no voice chat yet (update ilmeee-realtime / ilmeee-cloud).");
    return;
  }
  size_t inVoice = 0;
  for (const auto &p : collab->Peers())
    inVoice += p.voice.inVoice ? 1 : 0;
  const bool active = collabVoice && collabVoice->Active();
  bool settingsChanged = false, devicesChanged = false;

  if (!active) {
    if (Button(LC_PHONE " Join voice"))
      StartCollabVoice();
    SameLine();
    TextDisabled("%zu in voice (max %zu)", inVoice, collab->VoiceMax());
    if (collabVoice && !collabVoice->LastError().empty())
      TextColored(kWarn, "%s", collabVoice->LastError().c_str());
    for (const auto &p : collab->Peers())
      if (p.voice.inVoice) {
        TextColored(ColorOf(p.color), "  %s", p.name.c_str());
        if (p.voice.muted) {
          SameLine();
          TextDisabled("(muted)");
        }
      }
  } else {
    auto &v = *collabVoice;
    if (Button(v.Muted() ? LC_MIC " Unmute" : LC_MIC_OFF " Mute")) {
      collabVoiceMuted = !v.Muted();
      v.SetMuted(collabVoiceMuted);
      settingsChanged = true;
    }
    SameLine();
    if (Button(v.Deafened() ? LC_HEADPHONES " Undeafen" : LC_HEADPHONE_OFF " Deafen")) {
      collabVoiceDeafened = !v.Deafened();
      v.SetDeafened(collabVoiceDeafened);
    }
    SetItemTooltip("Hear nobody and send nothing");
    SameLine();
    if (Button(LC_PHONE_OFF " Leave voice"))
      StopCollabVoice();

    // Microphone level, with the voice-activity threshold as a tick.
    const float lvl = std::clamp((v.InputLevelDb() + 60.0f) / 60.0f, 0.0f, 1.0f);
    PushStyleColor(ImGuiCol_PlotHistogram, v.Transmitting() ? kGreen : kGrey);
    ProgressBar(lvl, ImVec2(-1.0f, 6.0f), "");
    PopStyleColor();
    if (collabVoiceCfg.mode == ilmeee::VoiceChat::Mode::VoiceActivity) {
      const ImVec2 a = GetItemRectMin(), b = GetItemRectMax();
      const float t = std::clamp((collabVoiceCfg.thresholdDb + 60.0f) / 60.0f, 0.0f, 1.0f);
      const float x = a.x + (b.x - a.x) * t;
      GetWindowDrawList()->AddLine(ImVec2(x, a.y - 2), ImVec2(x, b.y + 2),
                                   IM_COL32(255, 200, 60, 255), 2.0f);
    }
    if (!v.MicOpen())
      TextColored(kWarn, "No microphone: listen only");
    else if (v.Deafened())
      TextDisabled("Deafened");
    else if (v.Muted())
      TextDisabled("Muted");
    else if (v.Transmitting())
      TextColored(kGreen, "Talking");
    else if (collabVoiceCfg.mode == ilmeee::VoiceChat::Mode::PushToTalk)
      TextDisabled("Hold %s to talk", PttKeyAt(collabPttKey).name);
    else
      TextDisabled("Listening");
    SameLine();
    TextDisabled("  %s%s", ilmeee::voice::CodecName(v.SendCodec()),
                 v.SendCodec() == ilmeee::voice::Codec::Opus ? " 24 kbit/s" : " 64 kbit/s");
    if (!v.LastError().empty())
      TextColored(kWarn, "%s", v.LastError().c_str());

    // People in voice, with a talking light and a local volume each.
    TextColored(v.Transmitting() ? kGreen : kGrey, "%s", v.Transmitting() ? LC_AUDIO_LINES : LC_MIC);
    SameLine();
    Text("%s (you)", collabName);
    for (const auto &p : collab->Peers()) {
      if (!p.voice.inVoice)
        continue;
      PushID((int)p.id);
      const bool talking = v.PeerSpeaking(p.id);
      TextColored(talking ? kGreen : kGrey, "%s", talking ? LC_AUDIO_LINES : LC_MIC);
      SameLine();
      TextColored(ColorOf(p.color), "%s", p.name.c_str());
      const auto st = v.Stats(p.id);
      SetItemTooltip("%s frames received, %s lost, %s late", std::to_string(st.received).c_str(),
                     std::to_string(st.lost).c_str(), std::to_string(st.late).c_str());
      if (p.voice.muted || p.voice.deafened) {
        SameLine();
        TextDisabled("%s", p.voice.deafened ? "(deafened)" : "(muted)");
      }
      if (!st.decodable) {
        SameLine();
        TextColored(kWarn, "(codec %s not in this build)", ilmeee::voice::CodecName(st.codec));
      }
      SameLine();
      float pct = v.PeerVolume(p.id) * 100.0f;
      SetNextItemWidth(110);
      if (SliderFloat("##vol", &pct, 0.0f, 200.0f, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
        v.SetPeerVolume(p.id, pct / 100.0f);
      SetItemTooltip("Volume of %s, for you only", p.name.c_str());
      PopID();
    }
  }

  if (TreeNode(LC_SETTINGS_2 " Voice settings")) {
    auto &c = collabVoiceCfg;
    int mode = (int)c.mode;
    const char *modes[] = {"Voice activity", "Push to talk", "Always on"};
    if (Combo("Mode", &mode, modes, 3)) {
      c.mode = (ilmeee::VoiceChat::Mode)mode;
      settingsChanged = true;
    }
    if (c.mode == ilmeee::VoiceChat::Mode::PushToTalk) {
      if (BeginCombo("Talk key", PttKeyAt(collabPttKey).name)) {
        for (int i = 0; i < kPttKeyCount; ++i)
          if (Selectable(kPttKeys[i].name, i == collabPttKey)) {
            collabPttKey = i;
            settingsChanged = true;
          }
        EndCombo();
      }
    } else if (c.mode == ilmeee::VoiceChat::Mode::VoiceActivity) {
      SliderFloat("Threshold", &c.thresholdDb, -70.0f, -10.0f, "%.0f dB");
      settingsChanged |= IsItemDeactivatedAfterEdit();
      SetItemTooltip("The mic opens above this level (the yellow tick on the meter).");
    }
    SliderFloat("Mic gain", &c.inputGain, 0.0f, 4.0f, "%.2fx");
    settingsChanged |= IsItemDeactivatedAfterEdit();
    SliderFloat("Volume", &c.outputVolume, 0.0f, 2.0f, "%.2fx");
    settingsChanged |= IsItemDeactivatedAfterEdit();

    if (!collabDevicesListed || SmallButton(LC_REFRESH_CW " Refresh devices")) {
      collabInputDevices = ilmeee::VoiceChat::InputDevices();
      collabOutputDevices = ilmeee::VoiceChat::OutputDevices();
      collabDevicesListed = true;
    }
    auto deviceCombo = [&](const char *label, std::string &cur,
                           const std::vector<std::string> &list) {
      if (!BeginCombo(label, cur.empty() ? "System default" : cur.c_str()))
        return;
      if (Selectable("System default", cur.empty())) {
        cur.clear();
        devicesChanged = true;
      }
      for (const auto &d : list)
        if (Selectable(d.c_str(), d == cur)) {
          cur = d;
          devicesChanged = true;
        }
      EndCombo();
    };
    deviceCombo("Microphone", c.inputDevice, collabInputDevices);
    deviceCombo("Speakers", c.outputDevice, collabOutputDevices);
    Checkbox("Hear myself (mic test)", &c.loopback);
    TextDisabled("No echo cancellation: use headphones, or push to talk.");
    TreePop();
  }

  if (collabVoice) {
    // Live values (sliders apply while dragging; saved when released).
    collabVoice->Config() = collabVoiceCfg;
    collabVoice->ApplyVolumes();
    if (devicesChanged)
      collabVoice->ReopenDevices();
  }
  if (settingsChanged || devicesChanged)
    SaveCollabSettings();
}

void MainWindow::RenderCollabChatWindow() {
  if (!collabSettingsLoaded)
    LoadCollabSettings();
  SetNextWindowSize(ImVec2(380, 520), ImGuiCond_FirstUseEver);
  const size_t unread = CollabUnreadChat();
  const std::string title = unread ? LC_MESSAGES_SQUARE " Collab Chat (" + std::to_string(unread) + ")###CollabChat"
                                   : std::string(LC_MESSAGES_SQUARE " Collab Chat###CollabChat");
  if (!Begin(title.c_str(), &showCollabChat)) {
    End();
    return;
  }
  if (!CollabJoined()) {
    TextWrapped("Join a room first (Windows > Realtime Collab). Chat and voice work on the "
                "online server and on a LAN server.");
    if (Button(LC_USERS " Open Realtime Collab"))
      showCollab = true;
    End();
    return;
  }

  RenderCollabVoiceSection();

  SeparatorText((LC_MESSAGES_SQUARE " Chat - " + collab->Options().room).c_str());
  if (!collab->ChatSupported()) {
    TextDisabled("This server has no chat yet (update ilmeee-realtime / ilmeee-cloud).");
    End();
    return;
  }

  const auto &chat = collab->Chat();
  const float footer = GetFrameHeightWithSpacing() + GetTextLineHeight() * 3.4f +
                       GetStyle().ItemSpacing.y * 3;
  if (BeginChild("##chatlog", ImVec2(0, -footer), ImGuiChildFlags_Borders)) {
    // Measured before this frame's content: true while the user is at the
    // bottom, false once they scrolled up to read.
    const bool atBottom = GetScrollY() >= GetScrollMaxY() - 2.0f;
    if (collab->ChatHasMore()) {
      if (collab->ChatLoadingOlder())
        TextDisabled("Loading...");
      else if (SmallButton(LC_HISTORY " Load older messages"))
        collab->LoadOlderChat();
    }
    if (chat.empty())
      TextDisabled("No messages yet.");
    const ilmeee::net::CollabChatMessage *prev = nullptr;
    for (const auto &m : chat) {
      const bool grouped = prev && prev->from == m.from && prev->name == m.name &&
                           m.unixTime - prev->unixTime < 300;
      if (!grouped) {
        if (prev)
          Spacing();
        TextColored(ColorOf(m.color), "%s%s", m.name.c_str(),
                    m.from == collab->Self() ? " (you)" : "");
        SameLine();
        TextDisabled("%s", ClockTime(m.unixTime).c_str());
      }
      PushTextWrapPos(0.0f);
      TextUnformatted(m.text.c_str());
      PopTextWrapPos();
      prev = &m;
    }
    if (atBottom || collabChatStick) {
      SetScrollHereY(1.0f);
      collabChatStick = false;
      if (!chat.empty())
        collabChatSeenId = std::max(collabChatSeenId, chat.back().id);
    }
  }
  EndChild();

  // Who is typing (one line, kept even when empty so the layout does not jump).
  std::string typing;
  for (auto id : collab->TypingPeers())
    if (const auto *p = collab->FindPeer(id))
      typing += (typing.empty() ? "" : ", ") + p->name;
  if (typing.empty())
    TextDisabled(" ");
  else
    TextDisabled("%s typing...", typing.c_str());

  if (collabChatFocusInput) {
    SetKeyboardFocusHere();
    collabChatFocusInput = false;
  }
  const float sendWidth = 76.0f;
  const bool enter = InputTextMultiline(
      "##msg", collabChatInput, sizeof collabChatInput,
      ImVec2(-sendWidth - GetStyle().ItemSpacing.x, GetTextLineHeight() * 2.6f),
      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CtrlEnterForNewLine);
  if (IsItemEdited() && !Blank(collabChatInput))
    collab->NotifyTyping();
  SameLine();
  const bool click = Button(LC_SEND " Send", ImVec2(sendWidth, GetTextLineHeight() * 2.6f));
  if ((enter || click) && !Blank(collabChatInput)) {
    collabChatError.clear();
    collab->SendChat(collabChatInput, [this](bool ok, const std::string &error) {
      if (!ok)
        collabChatError = error;
    });
    collabChatInput[0] = '\0';
    collabChatStick = true;
  }
  if (enter || click)
    collabChatFocusInput = true;
  if (!collabChatError.empty())
    TextColored(kWarn, "%s", collabChatError.c_str());
  else
    TextDisabled("Enter to send, Ctrl+Enter for a new line");
  End();
}
