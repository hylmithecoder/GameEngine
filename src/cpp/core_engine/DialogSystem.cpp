#include "../../../include/core_engine/DialogSystem.hpp"
#include "../../../include/core_engine/GameUI.hpp"
#include "../../../include/core_engine/SceneRenderer.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <limits>
#include <sstream>

namespace ilmeee {
namespace {
void SetVisible(GameUI &ui, uint64_t id, bool visible) {
  if (UiElement *e = FindUiElement(ui, id))
    e->visible = visible;
}
void SetText(GameUI &ui, uint64_t id, const std::string &text) {
  if (UiElement *e = FindUiElement(ui, id))
    e->text = text;
}
void HideAll(GameUI &ui, const DialogComponent &d) {
  for (uint64_t id : {d.box, d.text, d.speaker, d.prompt})
    SetVisible(ui, id, false);
  for (uint64_t id : d.choices)
    SetVisible(ui, id, false);
}
bool Pressed(const MovementInput &input, uint64_t id) {
  return id && std::find(input.uiPressed.begin(), input.uiPressed.end(), id) !=
                   input.uiPressed.end();
}
bool KeyDown(const MovementInput &input, const char *name) {
  for (int slot : InputKeySlots(name))
    if (slot >= 0 && slot < (int)input.keys.size() && input.keys.test((size_t)slot))
      return true;
  return false;
}
// Where interaction distance is measured from: the first movable object
// (the player), else the game camera.
bool PlayerPosition(const SceneRenderer &renderer, glm::vec3 &out,
                    int &player) {
  player = -1;
  for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
    if (renderer.meshes3d[i].movable &&
        !renderer.meshes3d[i].movementScript.empty()) {
      out = renderer.GetMesh3DWorldPosition(i);
      player = static_cast<int>(i);
      return true;
    }
  glm::vec3 right, forward;
  return renderer.GetPlayerCameraPose(out, right, forward);
}
// Resolves choice slot `k` (0..3): linked button -> "Dialog Choice N" in Canvas
// -> runtime-created button neatly stacked above the dialog box.
uint64_t ResolveChoiceButton(GameUI &ui, const DialogComponent &d, int k) {
  if (k < 0 || k >= kMaxDialogChoices)
    return 0;
  if (d.choices[(size_t)k] && FindUiElement(ui, d.choices[(size_t)k]))
    return d.choices[(size_t)k];
  const std::string want = "Dialog Choice " + std::to_string(k + 1);
  for (const auto &e : ui.elements)
    if (e.id == want)
      return e.objectId;
  UiElement btn;
  btn.id = want;
  btn.kind = UiKind::Button;
  btn.anchor = UiAnchor::BottomRight;
  btn.x = 40.0f;
  btn.y = 236.0f + static_cast<float>((kMaxDialogChoices - 1 - k) * 54);
  btn.width = std::min(560.0f, std::max(260.0f, ui.referenceWidth * 0.45f));
  btn.height = 46.0f;
  btn.fontSize = 22.0f;
  btn.color = ImVec4(0.95f, 0.95f, 0.98f, 1.0f);
  btn.background = ImVec4(0.08f, 0.10f, 0.16f, 0.90f);
  btn.visible = false;
  const uint64_t id = btn.objectId;
  ui.elements.push_back(std::move(btn));
  return id;
}
} // namespace

MovementInput FrozenMovementInput(const MovementInput &input) {
  MovementInput frozen;
  frozen.look = input.look;
  frozen.lookDelta = input.lookDelta;
  return frozen;
}

int DialogSystem::FindOwner(const SceneRenderer &renderer) const {
  for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
    if (renderer.meshes3d[i].objectId == owner_)
      return static_cast<int>(i);
  return -1;
}

const DialogLine *DialogSystem::CurrentLine() const {
  if (!owner_ || line_ < 0 || line_ >= static_cast<int>(script_.nodes.size()))
    return nullptr;
  const auto &node = script_.nodes[static_cast<size_t>(line_)];
  return node.kind == DialogNode::Kind::Line ? &node.line : nullptr;
}

void DialogSystem::SetFlag(const std::string &flag) {
  const std::string clean = dialog_detail::Lower(dialog_detail::Trim(flag));
  if (!clean.empty())
    flags_.insert(clean);
}

void DialogSystem::ClearFlag(const std::string &flag) {
  const std::string clean = dialog_detail::Lower(dialog_detail::Trim(flag));
  flags_.erase(clean);
}

bool DialogSystem::HasFlag(const std::string &flag) const {
  const std::string clean = dialog_detail::Lower(dialog_detail::Trim(flag));
  return !clean.empty() && flags_.count(clean) != 0;
}

std::vector<DialogEvent> DialogSystem::TakeEvents() {
  std::vector<DialogEvent> out = std::move(events_);
  events_.clear();
  return out;
}

void DialogSystem::Start(SceneRenderer &renderer, GameUI &ui) {
  Stop();
  for (const auto &mesh : renderer.meshes3d)
    if (mesh.dialog.enabled)
      HideAll(ui, mesh.dialog);
  for (int k = 0; k < kMaxDialogChoices; ++k) {
    const std::string want = "Dialog Choice " + std::to_string(k + 1);
    for (auto &e : ui.elements)
      if (e.id == want)
        e.visible = false;
  }
  for (size_t i = 0; i < renderer.meshes3d.size(); ++i)
    if (renderer.meshes3d[i].dialog.enabled &&
        renderer.meshes3d[i].dialog.trigger == DialogTrigger::OnStart &&
        Begin(renderer, ui, i))
      break;
}

void DialogSystem::Stop() {
  owner_ = 0;
  script_ = {};
  line_ = -1;
  currentLabel_.clear();
  activeChoices_.clear();
  resolvedChoices_.fill(0);
  choicesVisible_ = false;
  typed_ = 0.0f;
  freeze_ = false;
  wasDown_ = false;
  wasChoiceKey_.fill(false);
  finished_.clear();
  flags_.clear();
  events_.clear();
}

void DialogSystem::HideChoices(SceneRenderer &renderer, GameUI &ui) {
  choicesVisible_ = false;
  for (uint64_t id : resolvedChoices_)
    SetVisible(ui, id, false);
  const int index = FindOwner(renderer);
  if (index >= 0)
    for (uint64_t id : renderer.meshes3d[(size_t)index].dialog.choices)
      SetVisible(ui, id, false);
}

void DialogSystem::ShowChoices(SceneRenderer &renderer, GameUI &ui) {
  const int index = FindOwner(renderer);
  if (index < 0 || activeChoices_.empty()) {
    HideChoices(renderer, ui);
    return;
  }
  const DialogComponent &d = renderer.meshes3d[(size_t)index].dialog;
  const int count =
      std::min<int>((int)activeChoices_.size(), kMaxDialogChoices);
  for (int k = 0; k < kMaxDialogChoices; ++k) {
    if (k < count) {
      const uint64_t id = ResolveChoiceButton(ui, d, k);
      resolvedChoices_[(size_t)k] = id;
      SetText(ui, id,
              std::to_string(k + 1) + ". " + activeChoices_[(size_t)k].text);
      SetVisible(ui, id, true);
    } else {
      SetVisible(ui, resolvedChoices_[(size_t)k], false);
      SetVisible(ui, d.choices[(size_t)k], false);
    }
  }
  choicesVisible_ = true;
}

void DialogSystem::EnterNode(SceneRenderer &renderer, GameUI &ui,
                             size_t startIndex) {
  HideChoices(renderer, ui);
  activeChoices_.clear();

  size_t cursor = startIndex;
  for (int guard = 0; guard < 256; ++guard) {
    if (cursor >= script_.nodes.size()) {
      End(renderer, ui);
      return;
    }
    // Track label name if one points at this node.
    for (const auto &[label, idx] : script_.labels)
      if (idx == cursor) {
        currentLabel_ = label;
        break;
      }

    const DialogNode &node = script_.nodes[cursor];
    switch (node.kind) {
    case DialogNode::Kind::SetFlag:
      SetFlag(node.target);
      ++cursor;
      continue;
    case DialogNode::Kind::ClearFlag:
      ClearFlag(node.target);
      ++cursor;
      continue;
    case DialogNode::Kind::Event:
      events_.push_back({owner_, node.target, node.arg});
      ++cursor;
      continue;
    case DialogNode::Kind::Jump:
      if (!node.condition.Matches(flags_)) {
        ++cursor;
        continue;
      }
      if (node.target == "end") {
        End(renderer, ui);
        return;
      }
      if (const auto it = script_.labels.find(node.target);
          it != script_.labels.end()) {
        currentLabel_ = node.target;
        cursor = it->second;
      } else {
        if (log)
          log("[WARNING] [Dialog] Unknown label @" + node.target);
        End(renderer, ui);
        return;
      }
      continue;
    case DialogNode::Kind::Line: {
      activeChoices_.clear();
      for (const auto &c : node.choices)
        if (c.condition.Matches(flags_))
          activeChoices_.push_back(c);
      // Choice-only holder whose conditional choices all filtered out -> skip.
      if (node.line.text.empty() && activeChoices_.empty()) {
        ++cursor;
        continue;
      }
      line_ = static_cast<int>(cursor);
      typed_ = 0.0f;
      ShowLine(renderer, ui);
      return;
    }
    }
  }
  if (log)
    log("[WARNING] [Dialog] Stopped after 256 jumps (possible label loop)");
  End(renderer, ui);
}

bool DialogSystem::Begin(SceneRenderer &renderer, GameUI &ui, size_t index) {
  if (owner_ || index >= renderer.meshes3d.size())
    return false;
  const auto &mesh = renderer.meshes3d[index];
  const DialogComponent &d = mesh.dialog;
  if (!d.enabled)
    return false;
  std::string source = d.lines;
  if (!d.file.empty()) {
    const std::filesystem::path path(d.file);
    std::ifstream file(path.is_absolute() ? path : root_ / path,
                       std::ios::binary);
    if (!file) {
      if (log)
        log("[ERROR] [Dialog] " + mesh.displayName + ": cannot open " + d.file);
      return false;
    }
    std::ostringstream text;
    text << file.rdbuf();
    source = text.str();
  }
  script_ = ParseBranchingDialogScript(source, mesh.displayName);
  if (script_.nodes.empty()) {
    if (log)
      log("[WARNING] [Dialog] " + mesh.displayName + " has no dialog lines");
    return false;
  }
  if (!FindUiElement(ui, d.text) && log)
    log("[WARNING] [Dialog] " + mesh.displayName +
        ": no Text element selected, lines are not shown");
  owner_ = mesh.objectId;
  freeze_ = d.freezePlayer;
  line_ = -1;
  currentLabel_.clear();
  activeChoices_.clear();
  resolvedChoices_.fill(0);
  choicesVisible_ = false;
  typed_ = 0.0f;
  SetVisible(ui, d.prompt, false);
  SetVisible(ui, d.box, true);
  SetVisible(ui, d.text, true);
  EnterNode(renderer, ui, 0);
  return owner_ != 0;
}

void DialogSystem::ShowLine(SceneRenderer &renderer, GameUI &ui) {
  const int index = FindOwner(renderer);
  const DialogLine *line = CurrentLine();
  if (index < 0 || !line)
    return;
  const DialogComponent &d = renderer.meshes3d[static_cast<size_t>(index)].dialog;
  const float length = static_cast<float>(Utf8Length(line->text));
  if (d.charsPerSecond <= 0.0f || length <= 0.0f)
    typed_ = length;
  SetText(ui, d.text, Utf8Prefix(line->text, static_cast<size_t>(typed_)));
  SetText(ui, d.speaker, line->speaker);
  // The name plate is hidden for narration lines.
  SetVisible(ui, d.speaker, !line->speaker.empty());
  if (typed_ >= length && !activeChoices_.empty())
    ShowChoices(renderer, ui);
  else
    HideChoices(renderer, ui);
}

bool DialogSystem::Next(SceneRenderer &renderer, GameUI &ui) {
  const DialogLine *line = CurrentLine();
  if (!line)
    return false;
  const float length = static_cast<float>(Utf8Length(line->text));
  if (typed_ < length) {
    typed_ = length;
    ShowLine(renderer, ui);
    return true;
  }
  if (!activeChoices_.empty())
    return false; // player must pick a choice
  EnterNode(renderer, ui, static_cast<size_t>(line_ + 1));
  return true;
}

bool DialogSystem::Choose(SceneRenderer &renderer, GameUI &ui,
                          int choiceIndex) {
  if (!owner_ || choiceIndex < 0 ||
      choiceIndex >= static_cast<int>(activeChoices_.size()))
    return false;
  const DialogChoice picked = activeChoices_[static_cast<size_t>(choiceIndex)];
  HideChoices(renderer, ui);
  activeChoices_.clear();
  events_.push_back(
      {owner_, "DialogChoice", picked.target.empty() ? picked.text : picked.target});
  if (picked.target.empty()) {
    EnterNode(renderer, ui, static_cast<size_t>(line_ + 1));
    return true;
  }
  return JumpTo(renderer, ui, picked.target);
}

bool DialogSystem::JumpTo(SceneRenderer &renderer, GameUI &ui,
                          const std::string &label) {
  if (!owner_)
    return false;
  const std::string target = dialog_detail::CleanLabel(label);
  if (target == "end") {
    End(renderer, ui);
    return true;
  }
  const auto it = script_.labels.find(target);
  if (it == script_.labels.end()) {
    if (log)
      log("[WARNING] [Dialog] Unknown label @" + target);
    return false;
  }
  currentLabel_ = target;
  EnterNode(renderer, ui, it->second);
  return true;
}

void DialogSystem::End(SceneRenderer &renderer, GameUI &ui) {
  if (!owner_)
    return;
  const uint64_t endedOwner = owner_;
  HideChoices(renderer, ui);
  const int index = FindOwner(renderer);
  if (index >= 0)
    HideAll(ui, renderer.meshes3d[static_cast<size_t>(index)].dialog);
  finished_.insert(endedOwner);
  events_.push_back({endedOwner, "DialogEnded", ""});
  owner_ = 0;
  script_ = {};
  line_ = -1;
  currentLabel_.clear();
  activeChoices_.clear();
  resolvedChoices_.fill(0);
  choicesVisible_ = false;
  typed_ = 0.0f;
  freeze_ = false;
}

void DialogSystem::Update(SceneRenderer &renderer, GameUI &ui,
                          const MovementInput &input, float deltaSeconds) {
  const bool down = input.interact || input.submit;
  const bool pressed = down && !wasDown_;
  wasDown_ = down;

  if (owner_) {
    const int index = FindOwner(renderer);
    if (index < 0 || !renderer.meshes3d[static_cast<size_t>(index)].dialog.enabled) {
      // The character was removed or switched off mid-dialog.
      if (index >= 0)
        End(renderer, ui);
      else
        owner_ = 0, line_ = -1, freeze_ = false, activeChoices_.clear(),
        choicesVisible_ = false;
      return;
    }
    const DialogComponent &d = renderer.meshes3d[static_cast<size_t>(index)].dialog;

    // Handle branching choice selection (button click/tap or keys 1..4).
    if (ChoicesVisible()) {
      static constexpr const char *kChoiceKeys[kMaxDialogChoices] = {"1", "2",
                                                                     "3", "4"};
      const int count =
          std::min<int>((int)activeChoices_.size(), kMaxDialogChoices);
      for (int k = 0; k < count; ++k) {
        const bool keyDown = KeyDown(input, kChoiceKeys[k]);
        const bool keyPressed = keyDown && !wasChoiceKey_[(size_t)k];
        wasChoiceKey_[(size_t)k] = keyDown;
        if (keyPressed || Pressed(input, resolvedChoices_[(size_t)k])) {
          Choose(renderer, ui, k);
          return;
        }
      }
      for (int k = count; k < kMaxDialogChoices; ++k)
        wasChoiceKey_[(size_t)k] = false;
      return;
    }
    wasChoiceKey_.fill(false);

    if (pressed || Pressed(input, d.box) || Pressed(input, d.text)) {
      Next(renderer, ui);
      return;
    }
    const DialogLine *line = CurrentLine();
    const float length = line ? static_cast<float>(Utf8Length(line->text)) : 0.0f;
    if (line && typed_ < length && std::isfinite(deltaSeconds) && deltaSeconds > 0) {
      const size_t before = static_cast<size_t>(typed_);
      typed_ = std::min(length, typed_ + d.charsPerSecond * deltaSeconds);
      if (static_cast<size_t>(typed_) != before)
        SetText(ui, d.text, Utf8Prefix(line->text, static_cast<size_t>(typed_)));
      if (typed_ >= length && !activeChoices_.empty())
        ShowChoices(renderer, ui);
    }
    return;
  }

  wasChoiceKey_.fill(false);

  // Closest character in range that can be talked to.
  glm::vec3 player(0.0f);
  int playerIndex = -1;
  const bool hasPlayer = PlayerPosition(renderer, player, playerIndex);
  int nearest = -1;
  float best = std::numeric_limits<float>::max();
  for (size_t i = 0; i < renderer.meshes3d.size(); ++i) {
    const auto &mesh = renderer.meshes3d[i];
    const DialogComponent &d = mesh.dialog;
    if (!d.enabled || d.trigger != DialogTrigger::Interact ||
        static_cast<int>(i) == playerIndex ||
        (!d.repeatable && finished_.count(mesh.objectId)))
      continue;
    const float distance =
        hasPlayer ? glm::length(renderer.GetMesh3DWorldPosition(i) - player)
                  : 0.0f;
    if (distance <= d.range && distance < best) {
      best = distance;
      nearest = static_cast<int>(i);
    }
  }
  // Prompts: only the nearest character's hint shows. Characters may share a
  // prompt element, so hide them all first.
  for (const auto &mesh : renderer.meshes3d)
    if (mesh.dialog.enabled)
      SetVisible(ui, mesh.dialog.prompt, false);
  if (nearest >= 0)
    SetVisible(ui, renderer.meshes3d[static_cast<size_t>(nearest)].dialog.prompt,
               true);
  if (pressed && nearest >= 0)
    Begin(renderer, ui, static_cast<size_t>(nearest));
}

} // namespace ilmeee
