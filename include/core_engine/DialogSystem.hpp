#pragma once
// Runs Dialog components during Play, shared by the editor's Game tab and
// IlmeeePlayer. Supports both linear and branching scripts (@label, ? choice,
// -> jump, ! event, !set/!clear flags). One dialog is open at a time.

#include "DialogComponent.hpp"
#include "MovementScript.hpp"
#include <array>
#include <filesystem>
#include <functional>
#include <string>
#include <unordered_set>
#include <vector>

class SceneRenderer;

namespace ilmeee {
struct GameUI;

struct DialogEvent {
  uint64_t sender = 0;
  std::string name;
  std::string arg;
};

class DialogSystem {
public:
  std::function<void(const std::string &)> log;
  void SetProjectRoot(const std::filesystem::path &root) { root_ = root; }

  // Play started: hides every element a dialog uses and opens the first
  // On Start dialog. Call before scripts Start so they may override it.
  void Start(SceneRenderer &renderer, GameUI &ui);
  // Interaction (E / Enter / "Interact" button, edge-triggered), typing,
  // branching choices (click/tap or keys 1..4), and advancing.
  void Update(SceneRenderer &renderer, GameUI &ui, const MovementInput &input,
              float deltaSeconds);
  // Play stopped: forgets the open dialog, flags, and who was already talked to.
  void Stop();

  bool Begin(SceneRenderer &renderer, GameUI &ui, size_t meshIndex);
  // Completes the typing line, else shows the next line or closes. No-op while
  // waiting for the player to pick a branching choice.
  bool Next(SceneRenderer &renderer, GameUI &ui);
  // Selects active choice `choiceIndex` (0..activeChoices-1).
  bool Choose(SceneRenderer &renderer, GameUI &ui, int choiceIndex);
  // Jumps the currently open dialog to `@label` (or `@end` to close).
  bool JumpTo(SceneRenderer &renderer, GameUI &ui, const std::string &label);
  void End(SceneRenderer &renderer, GameUI &ui);

  bool IsTalking() const { return owner_ != 0; }
  uint64_t Owner() const { return owner_; }
  int LineIndex() const { return owner_ ? line_ : -1; }
  const DialogLine *CurrentLine() const;
  const std::string &CurrentLabel() const { return currentLabel_; }
  // Active (condition-passing) choices on the current line.
  const std::vector<DialogChoice> &ActiveChoices() const {
    return activeChoices_;
  }
  bool ChoicesVisible() const { return choicesVisible_ && !activeChoices_.empty(); }

  // Play-session dialog flags (shared across dialogs and readable by scripts).
  void SetFlag(const std::string &flag);
  void ClearFlag(const std::string &flag);
  bool HasFlag(const std::string &flag) const;
  const std::unordered_set<std::string> &Flags() const { return flags_; }

  // Drains script events triggered by `! event`, choice picks, or dialog end.
  std::vector<DialogEvent> TakeEvents();

  // Movement input should be ignored (freezePlayer of the open dialog).
  bool FreezesPlayer() const { return owner_ != 0 && freeze_; }

private:
  void EnterNode(SceneRenderer &renderer, GameUI &ui, size_t startIndex);
  void ShowLine(SceneRenderer &renderer, GameUI &ui);
  void ShowChoices(SceneRenderer &renderer, GameUI &ui);
  void HideChoices(SceneRenderer &renderer, GameUI &ui);
  int FindOwner(const SceneRenderer &renderer) const;

  std::filesystem::path root_;
  uint64_t owner_ = 0;
  DialogScript script_;
  int line_ = -1; // index into script_.nodes of current Kind::Line
  std::string currentLabel_;
  std::vector<DialogChoice> activeChoices_;
  std::array<uint64_t, kMaxDialogChoices> resolvedChoices_{};
  bool choicesVisible_ = false;
  float typed_ = 0.0f; // code points shown of the current line
  bool freeze_ = false;
  bool wasDown_ = false;
  std::array<bool, kMaxDialogChoices> wasChoiceKey_{};
  std::unordered_set<uint64_t> finished_;
  std::unordered_set<std::string> flags_;
  std::vector<DialogEvent> events_;
};

// Input with movement (WASD, jump, joysticks) cleared; camera look kept.
MovementInput FrozenMovementInput(const MovementInput &input);

} // namespace ilmeee
