// Windows > Audio Mixer, and the effect rows shared with the Inspector.
#include "../../../include/ui/MainWindow.hpp"
#include <cmath>

using namespace ImGui;

namespace {
bool CutoffSlider(const char *label, float &hz, float off, const char *tip) {
  char text[32];
  if (hz == off)
    std::snprintf(text, sizeof text, "Off");
  else
    std::snprintf(text, sizeof text, hz >= 1000.0f ? "%.1f kHz" : "%.0f Hz",
                  hz >= 1000.0f ? hz / 1000.0f : hz);
  const bool changed = SliderFloat(label, &hz, 20.0f, 20000.0f, text,
                                   ImGuiSliderFlags_Logarithmic |
                                       ImGuiSliderFlags_AlwaysClamp |
                                       ImGuiSliderFlags_NoRoundToFormat);
  if (IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    SetTooltip("%s", tip);
  return changed;
}
} // namespace

bool AudioFxEditor(ilmeee::AudioFx &fx, bool &done) {
  bool changed = false;
  const auto after = [&](bool edited) {
    changed |= edited;
    done |= IsItemDeactivatedAfterEdit();
  };
  after(SliderFloat("Pitch", &fx.pitch, 0.0f, 4.0f, "%.2f x",
                    ImGuiSliderFlags_AlwaysClamp));
  if (IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    SetTooltip("Speed and pitch together: 0.5 = half speed, 0 = stopped");
  after(CutoffSlider("Low-pass", fx.lowPass, ilmeee::AudioFx::kLowPassOff,
                     "Cuts the highs above this: 500 Hz sounds underwater"));
  after(CutoffSlider("High-pass", fx.highPass, ilmeee::AudioFx::kHighPassOff,
                     "Cuts the lows below this: 1 kHz sounds like a telephone"));
  after(SliderFloat("Reverb", &fx.reverb, 0.0f, 1.0f, "%.2f",
                    ImGuiSliderFlags_AlwaysClamp));
  BeginDisabled(fx.reverb <= 0.0f);
  after(SliderFloat("Room Size", &fx.reverbSize, 0.0f, 1.0f, "%.2f",
                    ImGuiSliderFlags_AlwaysClamp));
  EndDisabled();
  const struct {
    const char *name;
    ilmeee::AudioFx fx;
  } presets[] = {
      {"None", {}},
      {"Underwater", {.pitch = 0.85f, .lowPass = 500.0f, .reverb = 0.25f}},
      {"Radio", {.lowPass = 3500.0f, .highPass = 700.0f}},
      {"Big Hall", {.reverb = 0.5f, .reverbSize = 0.85f}},
  };
  for (const auto &p : presets) {
    if (&p != presets)
      SameLine();
    if (SmallButton(p.name)) {
      fx = p.fx;
      changed = done = true;
    }
  }
  return changed;
}

void MainWindow::RenderAudioMixerWindow() {
  SetNextWindowSize(ImVec2(380, 0), ImGuiCond_FirstUseEver);
  if (!Begin(LC_VOLUME_2 " Audio Mixer###AudioMixer", &showAudioMixer) ||
      !sceneRenderer) {
    End();
    return;
  }
  TextDisabled("Every Audio Source plays on one bus; all buses go through");
  TextDisabled("Master. Saved with the scene, heard in Play mode.");
  ilmeee::AudioMixSettings mix = sceneRenderer->GetAudioMix();
  bool changed = false, done = false;
  for (int b = 0; b < ilmeee::kAudioBusCount; ++b) {
    auto &bus = mix.bus[(size_t)b];
    PushID(b);
    const bool active = !(bus == ilmeee::AudioBusSettings{});
    char label[64];
    std::snprintf(label, sizeof label, "%s%s###bus", ilmeee::kAudioBusLabels[b],
                  active ? " *" : "");
    if (CollapsingHeader(label, b < 2 ? ImGuiTreeNodeFlags_DefaultOpen : 0)) {
      changed |= SliderFloat("Volume", &bus.volume, 0.0f, 2.0f, "%.2f",
                             ImGuiSliderFlags_AlwaysClamp);
      done |= IsItemDeactivatedAfterEdit();
      changed |= AudioFxEditor(bus.fx, done);
    }
    PopID();
  }
  if (changed)
    sceneRenderer->SetAudioMix(mix);
  if (done)
    RecordEditorHistory();
  End();
}
