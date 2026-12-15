#include "../../../../include/core_engine/core_editor/EditorTheme.hpp"

#include <imgui.h>

namespace Ilmeee {

namespace {

void ApplyCommonStyle(ImGuiStyle &style) {
  // Unity Editor inspired crisp, compact layout metrics
  style.WindowPadding = ImVec2(8, 8);
  style.FramePadding = ImVec2(7, 4);
  style.CellPadding = ImVec2(6, 4);
  style.ItemSpacing = ImVec2(6, 5);
  style.ItemInnerSpacing = ImVec2(5, 4);
  style.IndentSpacing = 16.0f;
  style.ScrollbarSize = 11.0f;
  style.GrabMinSize = 10.0f;

  // Crisp subtle rounding matching Unity 2021+ UI Toolkit
  style.WindowRounding = 3.0f;
  style.ChildRounding = 3.0f;
  style.FrameRounding = 3.0f;
  style.PopupRounding = 4.0f;
  style.ScrollbarRounding = 5.0f;
  style.GrabRounding = 2.0f;
  style.TabRounding = 3.0f;

  // Crisp 1px dark hairline borders separating panels and inputs
  style.WindowBorderSize = 1.0f;
  style.ChildBorderSize = 1.0f;
  style.FrameBorderSize = 1.0f;
  style.TabBorderSize = 0.0f;
  style.TabBarBorderSize = 1.0f;
  style.TabBarOverlineSize = 2.0f;
  style.PopupBorderSize = 1.0f;

  style.WindowTitleAlign = ImVec2(0.0f, 0.5f);
  style.WindowMenuButtonPosition = ImGuiDir_Right;
  style.ColorButtonPosition = ImGuiDir_Left;

  style.DockingSeparatorSize = 2.0f;
}

void ApplyDarkColors(ImGuiStyle &style) {
  ImGui::StyleColorsDark();
  ImVec4 *c = style.Colors;

  // Authentic Unity Pro Neutral Dark Gray Palette (zero color cast)
  const ImVec4 bgGutter    = ImVec4(0.125f, 0.125f, 0.125f, 1.00f); // #202020 menu bar / dock gutter
  const ImVec4 bgTabIdle   = ImVec4(0.165f, 0.165f, 0.165f, 1.00f); // #2A2A2A inactive tab
  const ImVec4 bgPanel     = ImVec4(0.220f, 0.220f, 0.220f, 1.00f); // #383838 main panel body (Unity standard)
  const ImVec4 bgChild     = ImVec4(0.180f, 0.180f, 0.180f, 1.00f); // #2E2E2E recessed child well
  const ImVec4 bgInput     = ImVec4(0.165f, 0.165f, 0.165f, 1.00f); // #2A2A2A recessed text/numeric input
  const ImVec4 bgButton    = ImVec4(0.325f, 0.325f, 0.325f, 1.00f); // #535353 neutral button
  const ImVec4 bgHover     = ImVec4(0.380f, 0.380f, 0.380f, 1.00f); // #616161 hover surface
  const ImVec4 bgActive    = ImVec4(0.275f, 0.275f, 0.275f, 1.00f); // #464646 pressed neutral button
  const ImVec4 borderDark  = ImVec4(0.137f, 0.137f, 0.137f, 1.00f); // #232323 crisp Unity hairline border
  const ImVec4 accent      = ImVec4(0.227f, 0.447f, 0.690f, 1.00f); // #3A72B0 classic Unity Pro blue
  const ImVec4 accentSel   = ImVec4(0.173f, 0.365f, 0.529f, 0.72f); // #2C5D87 selected row / header
  const ImVec4 textMain    = ImVec4(0.847f, 0.847f, 0.847f, 1.00f); // #D8D8D8 clean light neutral text
  const ImVec4 textDim     = ImVec4(0.600f, 0.600f, 0.600f, 1.00f); // #999999 secondary label text

  c[ImGuiCol_Text] = textMain;
  c[ImGuiCol_TextDisabled] = textDim;
  c[ImGuiCol_WindowBg] = bgPanel;
  c[ImGuiCol_ChildBg] = bgChild;
  c[ImGuiCol_PopupBg] = ImVec4(0.192f, 0.192f, 0.192f, 0.98f); // #313131
  c[ImGuiCol_Border] = borderDark;
  c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);

  c[ImGuiCol_FrameBg] = bgInput;
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.196f, 0.196f, 0.196f, 1.00f); // #323232
  c[ImGuiCol_FrameBgActive] = ImVec4(0.145f, 0.145f, 0.145f, 1.00f);  // #252525

  c[ImGuiCol_TitleBg] = bgGutter;
  c[ImGuiCol_TitleBgActive] = bgGutter;
  c[ImGuiCol_TitleBgCollapsed] = bgGutter;
  c[ImGuiCol_MenuBarBg] = bgGutter;

  c[ImGuiCol_ScrollbarBg] = ImVec4(0.14f, 0.14f, 0.14f, 0.50f);
  c[ImGuiCol_ScrollbarGrab] = ImVec4(0.36f, 0.36f, 0.36f, 0.90f);
  c[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.45f, 0.45f, 0.45f, 0.95f);
  c[ImGuiCol_ScrollbarGrabActive] = ImVec4(0.55f, 0.55f, 0.55f, 1.00f);

  // Crisp neutral checkbox mark & slider handle (Unity 2021 style)
  c[ImGuiCol_CheckMark] = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
  c[ImGuiCol_SliderGrab] = ImVec4(0.56f, 0.56f, 0.56f, 1.00f);
  c[ImGuiCol_SliderGrabActive] = accent;

  c[ImGuiCol_Button] = bgButton;
  c[ImGuiCol_ButtonHovered] = bgHover;
  c[ImGuiCol_ButtonActive] = bgActive;

  // Headers (CollapsingHeader, Selectable, TreeNode selected)
  c[ImGuiCol_Header] = accentSel;
  c[ImGuiCol_HeaderHovered] = ImVec4(0.215f, 0.425f, 0.620f, 0.85f);
  c[ImGuiCol_HeaderActive] = accent;

  c[ImGuiCol_Separator] = borderDark;
  c[ImGuiCol_SeparatorHovered] = ImVec4(accent.x, accent.y, accent.z, 0.55f);
  c[ImGuiCol_SeparatorActive] = accent;

  c[ImGuiCol_ResizeGrip] = ImVec4(0.50f, 0.50f, 0.50f, 0.16f);
  c[ImGuiCol_ResizeGripHovered] = ImVec4(accent.x, accent.y, accent.z, 0.60f);
  c[ImGuiCol_ResizeGripActive] = accent;

  // Tab Bar: seamless panel-connected active tab (#383838) + subtle Unity blue overline
  c[ImGuiCol_Tab] = bgTabIdle;
  c[ImGuiCol_TabHovered] = ImVec4(0.265f, 0.265f, 0.265f, 1.00f);
  c[ImGuiCol_TabSelected] = bgPanel;
  c[ImGuiCol_TabSelectedOverline] = accent;
  c[ImGuiCol_TabDimmed] = bgTabIdle;
  c[ImGuiCol_TabDimmedSelected] = bgPanel;
  c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0.35f, 0.35f, 0.35f, 0.80f);

  c[ImGuiCol_TableHeaderBg] = ImVec4(0.245f, 0.245f, 0.245f, 1.00f); // #3E3E3E
  c[ImGuiCol_TableBorderStrong] = borderDark;
  c[ImGuiCol_TableBorderLight] = ImVec4(0.175f, 0.175f, 0.175f, 0.90f);
  c[ImGuiCol_TableRowBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.025f);

  c[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.45f);
  c[ImGuiCol_DockingEmptyBg] = bgGutter;

  c[ImGuiCol_NavHighlight] = accent;
  c[ImGuiCol_NavWindowingHighlight] = ImVec4(1.0f, 1.0f, 1.0f, 0.70f);
  c[ImGuiCol_NavWindowingDimBg] = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
  c[ImGuiCol_ModalWindowDimBg] = ImVec4(0.05f, 0.05f, 0.05f, 0.58f);
}

void ApplyLightColors(ImGuiStyle &style) {
  ImGui::StyleColorsLight();
  ImVec4 *c = style.Colors;

  // Classic Unity Light Theme (pure neutral light gray + Unity blue accent)
  const ImVec4 bgGutter = ImVec4(0.78f, 0.78f, 0.78f, 1.00f);
  const ImVec4 bgPanel  = ImVec4(0.86f, 0.86f, 0.86f, 1.00f);
  const ImVec4 bgInput  = ImVec4(0.95f, 0.95f, 0.95f, 1.00f);
  const ImVec4 bgBtn    = ImVec4(0.89f, 0.89f, 0.89f, 1.00f);
  const ImVec4 accent   = ImVec4(0.227f, 0.447f, 0.690f, 1.00f);

  c[ImGuiCol_WindowBg] = bgPanel;
  c[ImGuiCol_ChildBg] = ImVec4(0.83f, 0.83f, 0.83f, 1.00f);
  c[ImGuiCol_MenuBarBg] = bgGutter;
  c[ImGuiCol_TitleBg] = bgGutter;
  c[ImGuiCol_TitleBgActive] = bgGutter;
  c[ImGuiCol_FrameBg] = bgInput;
  c[ImGuiCol_Border] = ImVec4(0.65f, 0.65f, 0.65f, 0.95f);
  c[ImGuiCol_Button] = bgBtn;
  c[ImGuiCol_ButtonHovered] = ImVec4(0.93f, 0.93f, 0.93f, 1.00f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.80f, 0.80f, 0.80f, 1.00f);
  c[ImGuiCol_Header] = ImVec4(accent.x, accent.y, accent.z, 0.25f);
  c[ImGuiCol_HeaderHovered] = ImVec4(accent.x, accent.y, accent.z, 0.40f);
  c[ImGuiCol_HeaderActive] = ImVec4(accent.x, accent.y, accent.z, 0.60f);
  c[ImGuiCol_Tab] = bgGutter;
  c[ImGuiCol_TabHovered] = ImVec4(0.82f, 0.82f, 0.82f, 1.00f);
  c[ImGuiCol_TabSelected] = bgPanel;
  c[ImGuiCol_TabSelectedOverline] = accent;
  c[ImGuiCol_TabDimmed] = bgGutter;
  c[ImGuiCol_TabDimmedSelected] = bgPanel;
  c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(accent.x, accent.y, accent.z, 0.45f);
  c[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.40f);
  c[ImGuiCol_CheckMark] = accent;
  c[ImGuiCol_SliderGrab] = accent;
  c[ImGuiCol_SliderGrabActive] = accent;
}

} // namespace

void EditorTheme::Apply(Variant v) {
  ImGuiStyle &style = ImGui::GetStyle();
  ApplyCommonStyle(style);
  if (v == Variant::Dark) {
    ApplyDarkColors(style);
  } else {
    ApplyLightColors(style);
  }
}

} // namespace Ilmeee
