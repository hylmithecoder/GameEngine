// Lighting menu + window: scene-wide NPR (toon / cel) lighting, fog and bloom.
#include "../../../include/ui/MainWindow.hpp"

using namespace ImGui;

namespace {

struct NprPreset {
  const char *name;
  const char *tooltip;
  ilmeee::NprSettings settings;
};

ilmeee::NprSettings AnimeCel() {
  ilmeee::NprSettings s;
  s.enabled = true;
  return s; // the defaults are tuned for this look
}

ilmeee::NprSettings SoftToon() {
  ilmeee::NprSettings s;
  s.enabled = true;
  s.bands = 3;
  s.softness = 0.2f;
  s.shadowColor = {0.70f, 0.68f, 0.78f};
  s.rimWidth = 0.3f;
  s.rimStrength = 0.35f;
  s.specular = false;
  s.outlineColor = {0.25f, 0.20f, 0.22f};
  s.outlineWidth = 1.0f;
  return s;
}

ilmeee::NprSettings ComicInk() {
  ilmeee::NprSettings s;
  s.enabled = true;
  s.softness = 0.0f;
  s.shadowColor = {0.35f, 0.35f, 0.40f};
  s.rim = false;
  s.specularSize = 0.03f;
  s.specularStrength = 0.8f;
  s.outlineColor = {0.0f, 0.0f, 0.0f};
  s.outlineWidth = 3.0f;
  return s;
}

const NprPreset kPresets[] = {
    {"Anime Cel", "Two hard bands, purple shadows, rim, thin ink lines",
     AnimeCel()},
    {"Soft Toon", "Three soft bands, no highlight, light brown lines",
     SoftToon()},
    {"Comic Ink", "Hard dark shadows and thick black outlines", ComicInk()},
};

// Bloom section, shared by the Lighting window. True when edited.
bool BloomEditor(ilmeee::BloomSettings &bloom, bool available, bool &done) {
  bool changed = false;
  const auto track = [&](bool edited) {
    changed |= edited;
    done |= IsItemDeactivatedAfterEdit();
  };
  const auto pick = [&](bool edited) {
    changed |= edited;
    done |= edited;
  };
  pick(Checkbox("Bloom", &bloom.enabled));
  SameLine();
  TextDisabled("(?)");
  if (IsItemHovered())
    SetTooltip("Glow around bright pixels (lamps, neon, sky, highlights).\n"
               "Shown in the Game tab and the built game; tick 'Scene View'\n"
               "to see it while editing too. Saved with the scene.");
  if (!available && bloom.enabled)
    TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                "Bloom shaders unavailable (see Console)");
  for (size_t i = 0; i < std::size(ilmeee::kBloomPresets); ++i) {
    if (i)
      SameLine();
    const auto &p = ilmeee::kBloomPresets[i];
    PushID(p.id);
    if (SmallButton(p.label)) {
      ilmeee::ApplyBloomPreset(bloom, p);
      changed = done = true;
    }
    PopID();
    if (IsItemHovered())
      SetTooltip("%s", p.tooltip);
  }
  BeginDisabled(!bloom.enabled);
  track(SliderFloat("Threshold", &bloom.threshold, 0.0f, 1.5f, "%.2f"));
  if (IsItemHovered())
    SetTooltip("Brightness where glow starts (lower = more things glow)");
  track(SliderFloat("Soft Knee", &bloom.softKnee, 0.0f, 1.0f, "%.2f"));
  track(SliderFloat("Intensity", &bloom.intensity, 0.0f, 5.0f, "%.2f"));
  track(SliderFloat("Radius", &bloom.radius, 0.1f, 1.0f, "%.2f"));
  if (IsItemHovered())
    SetTooltip("How far the glow spreads");
  track(SliderInt("Iterations", &bloom.iterations, 1,
                  ilmeee::BloomSettings::kMaxIterations));
  track(ColorEdit3("Tint", &bloom.tint.x,
                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR));
  pick(Checkbox("Scene View", &bloom.sceneView));
  if (IsItemHovered())
    SetTooltip("Also apply bloom to the editor's Scene view");
  EndDisabled();
  return changed;
}

// Post-processing section (color grading, desaturation, vignette, grain,
// chromatic aberration, VHS). True when edited; `done` when an edit finishes.
bool PostProcessEditor(ilmeee::PostProcessSettings &post, bool available,
                       bool &done) {
  bool changed = false;
  const auto track = [&](bool edited) {
    changed |= edited;
    done |= IsItemDeactivatedAfterEdit();
  };
  const auto pick = [&](bool edited) {
    changed |= edited;
    done |= edited;
  };
  pick(Checkbox("Color & Screen Effects##post_enabled", &post.enabled));
  SameLine();
  TextDisabled("(?)");
  if (IsItemHovered())
    SetTooltip("Desaturation, color grading, vignette, film grain, chromatic\n"
               "aberration and VHS distortion. Applied to the Game tab, built\n"
               "player and VR; tick 'Scene View' to preview while editing.\n"
               "All effects can be faded from scripts with GetPostProcess().");
  if (!available && post.Active())
    TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f),
                "Post-process shader unavailable (see Console)");

  for (size_t i = 0; i < std::size(ilmeee::kPostProcessPresets); ++i) {
    if (i)
      SameLine();
    const auto &p = ilmeee::kPostProcessPresets[i];
    PushID(p.id);
    if (SmallButton(p.label)) {
      ilmeee::ApplyPostProcessPreset(post, p);
      changed = done = true;
    }
    PopID();
    if (IsItemHovered())
      SetTooltip("%s", p.tooltip);
  }

  BeginDisabled(!post.enabled);
  if (CollapsingHeader("Color Grading##post", ImGuiTreeNodeFlags_DefaultOpen)) {
    track(SliderFloat("Saturation##post", &post.saturation, 0.0f, 2.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    if (IsItemHovered())
      SetTooltip("0 = black & white (desaturated), 1 = normal, 2 = vivid");
    track(SliderFloat("Contrast##post", &post.contrast, 0.0f, 2.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    track(SliderFloat("Brightness##post", &post.brightness, -1.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    track(SliderFloat("Temperature##post", &post.temperature, -1.0f, 1.0f,
                      "%.2f", ImGuiSliderFlags_AlwaysClamp));
    if (IsItemHovered())
      SetTooltip("Negative = cold blue, positive = warm amber");
    track(ColorEdit3("Tint##post", &post.tint.x,
                     ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR));
  }
  if (CollapsingHeader("Vignette##post", ImGuiTreeNodeFlags_DefaultOpen)) {
    track(SliderFloat("Vignette##post_amt", &post.vignette, 0.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    BeginDisabled(post.vignette <= 0.0f);
    track(SliderFloat("Smoothness##post_vig", &post.vignetteSmoothness, 0.05f,
                      1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp));
    track(ColorEdit3("Vignette Color##post", &post.vignetteColor.x));
    EndDisabled();
  }
  if (CollapsingHeader("Grain & Lens##post", ImGuiTreeNodeFlags_DefaultOpen)) {
    track(SliderFloat("Film Grain##post", &post.grain, 0.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    BeginDisabled(post.grain <= 0.0f);
    track(SliderFloat("Grain Size##post", &post.grainSize, 0.5f, 4.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    EndDisabled();
    track(SliderFloat("Chromatic Aberration##post", &post.chromaticAberration,
                      0.0f, 1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp));
    if (IsItemHovered())
      SetTooltip("Radial red/blue lens split toward the screen edges");
  }
  if (CollapsingHeader("VHS & CRT##post", ImGuiTreeNodeFlags_DefaultOpen)) {
    track(SliderFloat("VHS##post", &post.vhs, 0.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
    if (IsItemHovered())
      SetTooltip("Tape wobble, rolling tracking bar, chroma bleed and static");
    track(SliderFloat("Scanlines##post", &post.scanlines, 0.0f, 1.0f, "%.2f",
                      ImGuiSliderFlags_AlwaysClamp));
  }
  pick(Checkbox("Scene View##post_scene", &post.sceneView));
  if (IsItemHovered())
    SetTooltip("Also apply post-processing to the editor's Scene view");
  EndDisabled();
  return changed;
}

// Fog section. True when edited; `done` when an edit is finished (a slider was
// released), which is when Undo gets its entry.
bool FogEditor(ilmeee::FogSettings &fog, bool &done) {
  using ilmeee::FogMode;
  bool changed = false;
  const auto track = [&](bool edited) {
    changed |= edited;
    done |= IsItemDeactivatedAfterEdit();
  };
  // Checkboxes and combos are finished the moment they change.
  const auto pick = [&](bool edited) {
    changed |= edited;
    done |= edited;
  };
  pick(Checkbox("Fog##enabled", &fog.enabled));
  SameLine();
  TextDisabled("(?)");
  if (IsItemHovered())
    SetTooltip("Everything fades into one colour with distance, and the sky\n"
               "takes that colour too, so the scene has no visible end.\n"
               "Saved with the scene; applies in the editor and the game.");
  BeginDisabled(!fog.enabled);
  track(ColorEdit3("Fog Color", &fog.color.x));
  if (BeginCombo("Mode", ilmeee::kFogModes[(int)fog.mode].label)) {
    for (int i = 0; i < ilmeee::kFogModeCount; ++i)
      if (Selectable(ilmeee::kFogModes[i].label, (int)fog.mode == i)) {
        fog.mode = (FogMode)i;
        changed = done = true;
      }
    EndCombo();
  }
  if (fog.mode == FogMode::Linear) {
    track(DragFloat("Start", &fog.start, 0.1f, 0.0f, 10000.0f, "%.1f"));
    if (IsItemHovered())
      SetTooltip("Distance from the camera where the fog begins");
    track(DragFloat("End", &fog.end, 0.1f, 0.0f, 10000.0f, "%.1f"));
    if (IsItemHovered())
      SetTooltip("Distance where nothing but fog is left");
  } else {
    track(SliderFloat("Density", &fog.density, 0.0f, 1.0f, "%.4f",
                      ImGuiSliderFlags_Logarithmic));
    if (IsItemHovered())
      SetTooltip("Higher = thicker. Exponential Squared keeps the area near\n"
                 "the camera clearer than Exponential.");
  }
  pick(Checkbox("Height Fog", &fog.heightFog));
  if (IsItemHovered())
    SetTooltip("An extra layer that lies on the floor and thins out upward");
  BeginDisabled(!fog.heightFog);
  track(SliderFloat("Height Density", &fog.heightDensity, 0.0f, 3.0f, "%.3f",
                    ImGuiSliderFlags_Logarithmic));
  track(DragFloat("Floor Height", &fog.heightBase, 0.05f, -1000.0f, 1000.0f,
                  "%.2f"));
  if (IsItemHovered())
    SetTooltip("World Y of the floor; the layer is thickest here and below");
  track(SliderFloat("Height Falloff", &fog.heightFalloff, 0.01f, 10.0f, "%.2f",
                    ImGuiSliderFlags_Logarithmic));
  if (IsItemHovered())
    SetTooltip("How fast it thins out with height (higher = flatter layer)");
  EndDisabled();
  EndDisabled();
  return changed;
}

} // namespace

void MainWindow::RenderLightingMenu() {
  if (!BeginMenu("Lighting"))
    return;
  if (!sceneRenderer) {
    TextDisabled("No scene renderer");
    ImGui::EndMenu();
    return;
  }
  ilmeee::NprSettings npr = sceneRenderer->GetNpr();
  bool changed = MenuItem(LC_BRUSH " NPR (Toon) Lighting", nullptr, &npr.enabled);
  if (BeginMenu(LC_PALETTE " Presets")) {
    for (const auto &preset : kPresets) {
      if (MenuItem(preset.name)) {
        npr = preset.settings;
        changed = true;
      }
      if (IsItemHovered())
        SetTooltip("%s", preset.tooltip);
    }
    ImGui::EndMenu();
  }
  ilmeee::BloomSettings bloom = sceneRenderer->GetBloom();
  if (MenuItem(LC_SPARKLES " Bloom", nullptr, &bloom.enabled)) {
    sceneRenderer->SetBloom(bloom);
    RecordEditorHistory();
  }
  ilmeee::PostProcessSettings post = sceneRenderer->GetPostProcess();
  if (MenuItem(LC_EYE " Post Processing", nullptr, &post.enabled)) {
    sceneRenderer->SetPostProcess(post);
    RecordEditorHistory();
  }
  ilmeee::FogSettings fog = sceneRenderer->GetFog();
  if (MenuItem(LC_WIND " Fog", nullptr, &fog.enabled)) {
    sceneRenderer->SetFog(fog);
    RecordEditorHistory();
  }
  Separator();
  MenuItem(LC_SETTINGS_2 " Lighting Settings...", nullptr, &showLighting);
  if (changed) {
    sceneRenderer->SetNpr(npr);
    RecordEditorHistory();
  }
  ImGui::EndMenu();
}

void MainWindow::RenderLightingWindow() {
  SetNextWindowSize(ImVec2(360, 0), ImGuiCond_FirstUseEver);
  if (!Begin(ICON_UI_LIGHTING " Lighting###Lighting", &showLighting)) {
    End();
    return;
  }
  if (!sceneRenderer) {
    TextDisabled("No scene renderer");
    End();
    return;
  }

  SeparatorText("Sky & Sun");
  {
    bool envDone = false;
    glm::vec4 bg = sceneRenderer->GetBackgroundColor();
    if (ColorEdit3("Background##env", &bg.x))
      sceneRenderer->SetBackgroundColor(bg.r, bg.g, bg.b, bg.a);
    envDone |= IsItemDeactivatedAfterEdit();

    ilmeee::SunSettings sun = sceneRenderer->sunLight;
    bool sunChanged = false;
    if (DragFloat3("Sun Direction##env", &sun.direction.x, 0.02f, -1.0f, 1.0f,
                   "%.2f")) {
      sun.Clamp();
      sun.direction = glm::normalize(sun.direction);
      sunChanged = true;
    }
    envDone |= IsItemDeactivatedAfterEdit();
    if (IsItemHovered())
      SetTooltip("Direction toward the sun (used when the scene has no Light object)");
    if (ColorEdit3("Sun Color##env", &sun.color.x,
                   ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR))
      sunChanged = true;
    envDone |= IsItemDeactivatedAfterEdit();
    if (SliderFloat("Sun Intensity##env", &sun.intensity, 0.0f, 5.0f, "%.2f",
                    ImGuiSliderFlags_AlwaysClamp))
      sunChanged = true;
    envDone |= IsItemDeactivatedAfterEdit();
    if (SmallButton("Reset Sun")) {
      sun = ilmeee::SunSettings{};
      sunChanged = envDone = true;
    }
    if (sunChanged)
      sceneRenderer->sunLight = sun;
    if (envDone)
      RecordEditorHistory();
  }

  SeparatorText(LC_BRUSH " NPR (Toon) Lighting");
  ilmeee::NprSettings npr = sceneRenderer->GetNpr();
  bool changed = false, nprDone = false;
  const auto nprTrack = [&](bool edited) {
    changed |= edited;
    nprDone |= IsItemDeactivatedAfterEdit();
  };
  const auto nprPick = [&](bool edited) {
    changed |= edited;
    nprDone |= edited;
  };
  nprPick(Checkbox("NPR (Toon) Lighting", &npr.enabled));
  SameLine();
  TextDisabled("(?)");
  if (IsItemHovered())
    SetTooltip("Non-photorealistic rendering: cel-shaded light bands, rim\n"
               "light and ink outlines, for an anime / cartoon look.\n"
               "Saved with the scene; applies in the editor and the game.");

  for (size_t i = 0; i < std::size(kPresets); ++i) {
    if (i)
      SameLine();
    if (SmallButton(kPresets[i].name)) {
      npr = kPresets[i].settings;
      changed = nprDone = true;
    }
    if (IsItemHovered())
      SetTooltip("%s", kPresets[i].tooltip);
  }

  BeginDisabled(!npr.enabled);
  SeparatorText(LC_CONTRAST " Shading");
  nprTrack(SliderInt("Bands", &npr.bands, 2, 5));
  nprTrack(SliderFloat("Softness", &npr.softness, 0.0f, 0.5f, "%.2f"));
  nprTrack(ColorEdit3("Shadow Color", &npr.shadowColor.x));

  SeparatorText("Rim Light");
  nprPick(Checkbox("Rim##enabled", &npr.rim));
  BeginDisabled(!npr.rim);
  nprTrack(ColorEdit3("Rim Color", &npr.rimColor.x));
  nprTrack(SliderFloat("Rim Width", &npr.rimWidth, 0.0f, 1.0f, "%.2f"));
  nprTrack(SliderFloat("Rim Strength", &npr.rimStrength, 0.0f, 2.0f, "%.2f"));
  EndDisabled();

  SeparatorText("Highlight");
  nprPick(Checkbox("Specular##enabled", &npr.specular));
  BeginDisabled(!npr.specular);
  nprTrack(SliderFloat("Size", &npr.specularSize, 0.0f, 0.5f, "%.2f"));
  nprTrack(SliderFloat("Strength", &npr.specularStrength, 0.0f, 2.0f, "%.2f"));
  EndDisabled();

  SeparatorText(LC_PENCIL " Outline");
  nprPick(Checkbox("Outline##enabled", &npr.outline));
  BeginDisabled(!npr.outline);
  nprTrack(ColorEdit3("Outline Color", &npr.outlineColor.x));
  nprTrack(SliderFloat("Width", &npr.outlineWidth, 0.0f, 10.0f, "%.1f px"));
  EndDisabled();
  EndDisabled();

  Spacing();
  TextDisabled("Light direction and colour come from the scene's first "
               "Light object.");
  if (changed)
    sceneRenderer->SetNpr(npr);
  if (nprDone)
    RecordEditorHistory();

  SeparatorText(LC_WIND " Fog");
  ilmeee::FogSettings fog = sceneRenderer->GetFog();
  bool fogDone = false;
  if (FogEditor(fog, fogDone))
    sceneRenderer->SetFog(fog); // keeps End after Start, values in range
  if (fogDone)
    RecordEditorHistory();

  SeparatorText("Post Processing");
  ilmeee::BloomSettings bloom = sceneRenderer->GetBloom();
  bool bloomDone = false;
  if (BloomEditor(bloom, sceneRenderer->BloomAvailable(), bloomDone))
    sceneRenderer->SetBloom(bloom);
  if (bloomDone)
    RecordEditorHistory();
  Spacing();
  Separator();
  Spacing();
  ilmeee::PostProcessSettings post = sceneRenderer->GetPostProcess();
  bool postDone = false;
  if (PostProcessEditor(post, sceneRenderer->PostProcessAvailable(), postDone))
    sceneRenderer->SetPostProcess(post);
  if (postDone)
    RecordEditorHistory();
  End();
}
