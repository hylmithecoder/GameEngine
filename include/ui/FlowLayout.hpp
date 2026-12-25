#pragma once
// Toolbars that wrap: call FlowNext(width of the next item) instead of
// SameLine(), so the item moves to a new line when the panel is too narrow.

#include <imgui.h>

namespace ilmeee::ui {

inline float ButtonWidth(const char *label) {
  return ImGui::CalcTextSize(label, nullptr, true).x +
         ImGui::GetStyle().FramePadding.x * 2.0f;
}

inline float CheckboxWidth(const char *label) {
  return ImGui::GetFrameHeight() + ImGui::GetStyle().ItemInnerSpacing.x +
         ImGui::CalcTextSize(label, nullptr, true).x;
}

inline void FlowNext(float width, float spacing = -1.0f) {
  if (spacing < 0.0f)
    spacing = ImGui::GetStyle().ItemSpacing.x;
  // The cursor is at the start of the next line here.
  const float right =
      ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  if (ImGui::GetItemRectMax().x + spacing + width <= right)
    ImGui::SameLine(0.0f, spacing);
}

} // namespace ilmeee::ui
