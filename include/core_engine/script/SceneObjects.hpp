#pragma once
// Typed views over GameObject for objects carrying an engine component.
// Each keeps the GameObject transform API; IsValid() is also false when the
// object lacks the component. Get one with gameObject.As<AudioGameObject>()
// or expose ObjectRef<AudioGameObject> as an Inspector field.
#include "GameObject.hpp"

namespace ilmeee::script {
// API 13: sound effects shared by AudioGameObject and AudioBus. Each ...To
// glides there over `seconds` of real time (it goes on while the game is
// paused); a new call on the same setting takes over from where it is. In
// the editor everything returns to the saved values when Play stops.
template <class Owner> class AudioControls {
public:
  using Easing = ilmeee::script::Easing;
  // Speed and pitch together: 1 normal, 0.5 half speed and an octave lower,
  // 0 stopped (holds its place), up to 4. No effect on video sound.
  bool SetPitch(float pitch) const { return PitchTo(pitch, 0.0f); }
  bool PitchTo(float pitch, float seconds,
               Easing easing = Easing::Linear) const {
    return Fade("pitch", pitch, seconds, easing);
  }
  float GetPitch() const { return Read("pitch"); }
  bool VolumeTo(float volume, float seconds,
                Easing easing = Easing::Linear) const {
    return Fade("volume", volume, seconds, easing);
  }
  // Cuts everything above `hz`: 500 = underwater / behind a wall, 20000 = off.
  bool SetLowPass(float hz, float seconds = 0.0f) const {
    return Fade("lowPass", hz, seconds, Easing::Linear);
  }
  float GetLowPass() const { return Read("lowPass"); }
  // Cuts everything below `hz`: 1000 = telephone / radio, 20 = off.
  bool SetHighPass(float hz, float seconds = 0.0f) const {
    return Fade("highPass", hz, seconds, Easing::Linear);
  }
  float GetHighPass() const { return Read("highPass"); }
  // Echo of a room: 0 none .. 1 mostly echo.
  bool SetReverb(float amount, float seconds = 0.0f) const {
    return Fade("reverb", amount, seconds, Easing::Linear);
  }
  float GetReverb() const { return Read("reverb"); }
  // 0 small room .. 1 cathedral.
  bool SetReverbSize(float size, float seconds = 0.0f) const {
    return Fade("reverbSize", size, seconds, Easing::Linear);
  }
  // Pitch, both filters and reverb back to "no effect".
  bool ClearEffects(float seconds = 0.0f) const {
    const bool pitch = PitchTo(1.0f, seconds);
    const bool low = SetLowPass(20000.0f, seconds);
    const bool high = SetHighPass(20.0f, seconds);
    return SetReverb(0.0f, seconds) && pitch && low && high;
  }

private:
  bool Fade(const char *name, float value, float seconds, Easing easing) const {
    const auto *self = static_cast<const Owner *>(this);
    return self->AudioSettings().Fade(self->AudioPrefix() + name, value,
                                      seconds, easing);
  }
  float Read(const char *name) const {
    const auto *self = static_cast<const Owner *>(this);
    return self->AudioSettings().Get(self->AudioPrefix() + name);
  }
};

// A mixer bus: GetAudioBus("Music") in a Component. Changes every sound on
// it; "Master" changes everything that is heard.
class AudioBus : public AudioControls<AudioBus> {
public:
  AudioBus() = default;
  AudioBus(const HostApi *host, const std::string &name)
      : settings_(host, 0), prefix_("audio." + name + ".") {
    for (char &c : prefix_)
      if (c >= 'A' && c <= 'Z')
        c = static_cast<char>(c - 'A' + 'a');
  }
  bool SetVolume(float volume) const { return VolumeTo(volume, 0.0f); }
  float GetVolume() const { return settings_.Get(prefix_ + "volume"); }
  Settings AudioSettings() const { return settings_; }
  std::string AudioPrefix() const { return prefix_; }

private:
  Settings settings_;
  std::string prefix_ = "audio.master.";
};

// Scene-wide post-processing: GetPostProcess() in a Component (API 13).
// Every Set*(value, seconds) / ...To glides smoothly over game time; a new
// call on the same setting takes over from where it is. In the editor Stop
// returns every value to what was saved in the scene.
class PostProcess {
public:
  using Easing = ilmeee::script::Easing;
  PostProcess() = default;
  explicit PostProcess(const HostApi *host) : settings_(host, 0) {}

  bool IsEnabled() const { return settings_.Get("post.enabled") >= 0.5f; }
  bool SetEnabled(bool enabled) const {
    return settings_.Set("post.enabled", enabled ? 1.0f : 0.0f);
  }

  // Desaturation / saturation: 0 grayscale .. 1 normal .. 2 vivid.
  float GetSaturation() const { return settings_.Get("post.saturation"); }
  bool SetSaturation(float value, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return settings_.Fade("post.saturation", value, seconds, easing);
  }
  bool SaturationTo(float value, float seconds,
                    Easing easing = Easing::Linear) const {
    return SetSaturation(value, seconds, easing);
  }

  // Color grading: contrast (0..2, 1 normal), brightness (-1..1, 0 normal),
  // temperature (-1 cool .. +1 warm), tint (RGB 0..2, {1,1,1} unchanged).
  float GetContrast() const { return settings_.Get("post.contrast"); }
  bool SetContrast(float value, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return settings_.Fade("post.contrast", value, seconds, easing);
  }
  float GetBrightness() const { return settings_.Get("post.brightness"); }
  bool SetBrightness(float value, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return settings_.Fade("post.brightness", value, seconds, easing);
  }
  float GetTemperature() const { return settings_.Get("post.temperature"); }
  bool SetTemperature(float value, float seconds = 0.0f,
                      Easing easing = Easing::Linear) const {
    return settings_.Fade("post.temperature", value, seconds, easing);
  }
  Vec3 GetTint() const { return settings_.GetVec3("post.tint"); }
  bool SetTint(Vec3 rgb, float seconds = 0.0f,
               Easing easing = Easing::Linear) const {
    return settings_.Fade("post.tint", rgb, seconds, easing);
  }

  // Vignette: 0 off .. 1 heavy frame; smoothness 0.05..1; color RGB 0..1.
  float GetVignette() const { return settings_.Get("post.vignette"); }
  bool SetVignette(float value, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return settings_.Fade("post.vignette", value, seconds, easing);
  }
  bool VignetteTo(float value, float seconds,
                  Easing easing = Easing::Linear) const {
    return SetVignette(value, seconds, easing);
  }
  float GetVignetteSmoothness() const {
    return settings_.Get("post.vignetteSmoothness");
  }
  bool SetVignetteSmoothness(float value, float seconds = 0.0f,
                             Easing easing = Easing::Linear) const {
    return settings_.Fade("post.vignetteSmoothness", value, seconds, easing);
  }
  Vec3 GetVignetteColor() const {
    return settings_.GetVec3("post.vignetteColor");
  }
  bool SetVignetteColor(Vec3 rgb, float seconds = 0.0f,
                        Easing easing = Easing::Linear) const {
    return settings_.Fade("post.vignetteColor", rgb, seconds, easing);
  }

  // Film grain: 0 off .. 1 heavy animated noise; grainSize 0.5..4.
  float GetGrain() const { return settings_.Get("post.grain"); }
  bool SetGrain(float value, float seconds = 0.0f,
                Easing easing = Easing::Linear) const {
    return settings_.Fade("post.grain", value, seconds, easing);
  }
  bool GrainTo(float value, float seconds,
               Easing easing = Easing::Linear) const {
    return SetGrain(value, seconds, easing);
  }
  float GetGrainSize() const { return settings_.Get("post.grainSize"); }
  bool SetGrainSize(float value, float seconds = 0.0f,
                    Easing easing = Easing::Linear) const {
    return settings_.Fade("post.grainSize", value, seconds, easing);
  }

  // Chromatic aberration: 0 off .. 1 radial RGB split.
  float GetChromaticAberration() const {
    return settings_.Get("post.chromaticAberration");
  }
  bool SetChromaticAberration(float value, float seconds = 0.0f,
                              Easing easing = Easing::Linear) const {
    return settings_.Fade("post.chromaticAberration", value, seconds, easing);
  }
  bool ChromaticAberrationTo(float value, float seconds,
                             Easing easing = Easing::Linear) const {
    return SetChromaticAberration(value, seconds, easing);
  }

  // VHS tape distortion (0..1) and CRT scanlines (0..1).
  float GetVhs() const { return settings_.Get("post.vhs"); }
  bool SetVhs(float value, float seconds = 0.0f,
              Easing easing = Easing::Linear) const {
    return settings_.Fade("post.vhs", value, seconds, easing);
  }
  bool VhsTo(float value, float seconds,
             Easing easing = Easing::Linear) const {
    return SetVhs(value, seconds, easing);
  }
  float GetScanlines() const { return settings_.Get("post.scanlines"); }
  bool SetScanlines(float value, float seconds = 0.0f,
                    Easing easing = Easing::Linear) const {
    return settings_.Fade("post.scanlines", value, seconds, easing);
  }

  // Fades every effect back to neutral.
  bool ClearEffects(float seconds = 0.0f,
                    Easing easing = Easing::Linear) const {
    bool ok = true;
    ok = SetSaturation(1.0f, seconds, easing) && ok;
    ok = SetContrast(1.0f, seconds, easing) && ok;
    ok = SetBrightness(0.0f, seconds, easing) && ok;
    ok = SetTemperature(0.0f, seconds, easing) && ok;
    ok = SetTint({1.0f, 1.0f, 1.0f}, seconds, easing) && ok;
    ok = SetVignette(0.0f, seconds, easing) && ok;
    ok = SetVignetteSmoothness(0.5f, seconds, easing) && ok;
    ok = SetVignetteColor({0.0f, 0.0f, 0.0f}, seconds, easing) && ok;
    ok = SetGrain(0.0f, seconds, easing) && ok;
    ok = SetGrainSize(1.5f, seconds, easing) && ok;
    ok = SetChromaticAberration(0.0f, seconds, easing) && ok;
    ok = SetVhs(0.0f, seconds, easing) && ok;
    ok = SetScanlines(0.0f, seconds, easing) && ok;
    return ok;
  }

private:
  Settings settings_;
};

// Scene-wide lighting and atmosphere: GetEnvironment() in a Component (API 13).
// Drives background/sky colour, sun light, fog, bloom and NPR (toon) shading;
// continuous fields glide smoothly over game time and return to the scene's
// saved values when Play stops in the editor.
class Environment {
public:
  using Easing = ilmeee::script::Easing;
  enum class FogMode { Linear = 0, Exponential = 1, ExponentialSquared = 2 };
  Environment() = default;
  explicit Environment(const HostApi *host) : settings_(host, 0) {}

  // --- Background / sky colour (RGB 0..1) ---
  Vec3 GetBackground() const { return settings_.GetVec3("background"); }
  bool SetBackground(Vec3 rgb, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return settings_.Fade("background", rgb, seconds, easing);
  }
  bool BackgroundTo(Vec3 rgb, float seconds,
                    Easing easing = Easing::Linear) const {
    return SetBackground(rgb, seconds, easing);
  }

  // --- Sun (directional fallback light when the scene has no Light object) ---
  Vec3 GetSunDirection() const { return settings_.GetVec3("sun.direction"); }
  bool SetSunDirection(Vec3 towardLight, float seconds = 0.0f,
                       Easing easing = Easing::Linear) const {
    return settings_.Fade("sun.direction", towardLight, seconds, easing);
  }
  bool SunDirectionTo(Vec3 towardLight, float seconds,
                      Easing easing = Easing::Linear) const {
    return SetSunDirection(towardLight, seconds, easing);
  }
  Vec3 GetSunColor() const { return settings_.GetVec3("sun.color"); }
  bool SetSunColor(Vec3 rgb, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return settings_.Fade("sun.color", rgb, seconds, easing);
  }
  bool SunColorTo(Vec3 rgb, float seconds,
                  Easing easing = Easing::Linear) const {
    return SetSunColor(rgb, seconds, easing);
  }
  float GetSunIntensity() const { return settings_.Get("sun.intensity"); }
  bool SetSunIntensity(float value, float seconds = 0.0f,
                       Easing easing = Easing::Linear) const {
    return settings_.Fade("sun.intensity", value, seconds, easing);
  }
  bool SunIntensityTo(float value, float seconds,
                      Easing easing = Easing::Linear) const {
    return SetSunIntensity(value, seconds, easing);
  }

  // --- Fog (distance + optional floor height fog) ---
  bool IsFogEnabled() const { return settings_.Get("fog.enabled") >= 0.5f; }
  bool SetFogEnabled(bool enabled) const {
    return settings_.Set("fog.enabled", enabled ? 1.0f : 0.0f);
  }
  FogMode GetFogMode() const {
    return static_cast<FogMode>(static_cast<int>(settings_.Get("fog.mode")));
  }
  bool SetFogMode(FogMode mode) const {
    return settings_.Set("fog.mode", static_cast<float>(mode));
  }
  Vec3 GetFogColor() const { return settings_.GetVec3("fog.color"); }
  bool SetFogColor(Vec3 rgb, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return settings_.Fade("fog.color", rgb, seconds, easing);
  }
  bool FogColorTo(Vec3 rgb, float seconds,
                  Easing easing = Easing::Linear) const {
    return SetFogColor(rgb, seconds, easing);
  }
  float GetFogDensity() const { return settings_.Get("fog.density"); }
  bool SetFogDensity(float value, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return settings_.Fade("fog.density", value, seconds, easing);
  }
  bool FogDensityTo(float value, float seconds,
                    Easing easing = Easing::Linear) const {
    return SetFogDensity(value, seconds, easing);
  }
  float GetFogStart() const { return settings_.Get("fog.start"); }
  float GetFogEnd() const { return settings_.Get("fog.end"); }
  bool SetFogRange(float start, float end, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    const bool a = settings_.Fade("fog.start", start, seconds, easing);
    return settings_.Fade("fog.end", end, seconds, easing) && a;
  }
  bool IsHeightFogEnabled() const {
    return settings_.Get("fog.heightFog") >= 0.5f;
  }
  bool SetHeightFogEnabled(bool enabled) const {
    return settings_.Set("fog.heightFog", enabled ? 1.0f : 0.0f);
  }
  float GetHeightFogDensity() const {
    return settings_.Get("fog.heightDensity");
  }
  bool SetHeightFogDensity(float value, float seconds = 0.0f,
                           Easing easing = Easing::Linear) const {
    return settings_.Fade("fog.heightDensity", value, seconds, easing);
  }
  float GetHeightFogBase() const { return settings_.Get("fog.heightBase"); }
  bool SetHeightFogBase(float worldY, float seconds = 0.0f,
                        Easing easing = Easing::Linear) const {
    return settings_.Fade("fog.heightBase", worldY, seconds, easing);
  }
  float GetHeightFogFalloff() const {
    return settings_.Get("fog.heightFalloff");
  }
  bool SetHeightFogFalloff(float value, float seconds = 0.0f,
                           Easing easing = Easing::Linear) const {
    return settings_.Fade("fog.heightFalloff", value, seconds, easing);
  }

  // --- Bloom ---
  bool IsBloomEnabled() const { return settings_.Get("bloom.enabled") >= 0.5f; }
  bool SetBloomEnabled(bool enabled) const {
    return settings_.Set("bloom.enabled", enabled ? 1.0f : 0.0f);
  }
  float GetBloomThreshold() const { return settings_.Get("bloom.threshold"); }
  bool SetBloomThreshold(float value, float seconds = 0.0f,
                         Easing easing = Easing::Linear) const {
    return settings_.Fade("bloom.threshold", value, seconds, easing);
  }
  float GetBloomSoftKnee() const { return settings_.Get("bloom.softKnee"); }
  bool SetBloomSoftKnee(float value, float seconds = 0.0f,
                        Easing easing = Easing::Linear) const {
    return settings_.Fade("bloom.softKnee", value, seconds, easing);
  }
  float GetBloomIntensity() const { return settings_.Get("bloom.intensity"); }
  bool SetBloomIntensity(float value, float seconds = 0.0f,
                         Easing easing = Easing::Linear) const {
    return settings_.Fade("bloom.intensity", value, seconds, easing);
  }
  bool BloomIntensityTo(float value, float seconds,
                        Easing easing = Easing::Linear) const {
    return SetBloomIntensity(value, seconds, easing);
  }
  float GetBloomRadius() const { return settings_.Get("bloom.radius"); }
  bool SetBloomRadius(float value, float seconds = 0.0f,
                      Easing easing = Easing::Linear) const {
    return settings_.Fade("bloom.radius", value, seconds, easing);
  }
  Vec3 GetBloomTint() const { return settings_.GetVec3("bloom.tint"); }
  bool SetBloomTint(Vec3 rgb, float seconds = 0.0f,
                    Easing easing = Easing::Linear) const {
    return settings_.Fade("bloom.tint", rgb, seconds, easing);
  }
  int GetBloomIterations() const {
    return static_cast<int>(settings_.Get("bloom.iterations"));
  }
  bool SetBloomIterations(int iterations) const {
    return settings_.Set("bloom.iterations", static_cast<float>(iterations));
  }

  // --- NPR (Toon / cel shading) ---
  bool IsNprEnabled() const { return settings_.Get("npr.enabled") >= 0.5f; }
  bool SetNprEnabled(bool enabled) const {
    return settings_.Set("npr.enabled", enabled ? 1.0f : 0.0f);
  }
  int GetNprBands() const {
    return static_cast<int>(settings_.Get("npr.bands"));
  }
  bool SetNprBands(int bands) const {
    return settings_.Set("npr.bands", static_cast<float>(bands));
  }
  float GetNprSoftness() const { return settings_.Get("npr.softness"); }
  bool SetNprSoftness(float value, float seconds = 0.0f,
                      Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.softness", value, seconds, easing);
  }
  Vec3 GetNprShadowColor() const { return settings_.GetVec3("npr.shadowColor"); }
  bool SetNprShadowColor(Vec3 rgb, float seconds = 0.0f,
                         Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.shadowColor", rgb, seconds, easing);
  }
  bool IsNprRimEnabled() const { return settings_.Get("npr.rim") >= 0.5f; }
  bool SetNprRimEnabled(bool enabled) const {
    return settings_.Set("npr.rim", enabled ? 1.0f : 0.0f);
  }
  Vec3 GetNprRimColor() const { return settings_.GetVec3("npr.rimColor"); }
  bool SetNprRimColor(Vec3 rgb, float seconds = 0.0f,
                      Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.rimColor", rgb, seconds, easing);
  }
  float GetNprRimWidth() const { return settings_.Get("npr.rimWidth"); }
  bool SetNprRimWidth(float value, float seconds = 0.0f,
                      Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.rimWidth", value, seconds, easing);
  }
  float GetNprRimStrength() const { return settings_.Get("npr.rimStrength"); }
  bool SetNprRimStrength(float value, float seconds = 0.0f,
                         Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.rimStrength", value, seconds, easing);
  }
  bool IsNprSpecularEnabled() const {
    return settings_.Get("npr.specular") >= 0.5f;
  }
  bool SetNprSpecularEnabled(bool enabled) const {
    return settings_.Set("npr.specular", enabled ? 1.0f : 0.0f);
  }
  float GetNprSpecularSize() const { return settings_.Get("npr.specularSize"); }
  bool SetNprSpecularSize(float value, float seconds = 0.0f,
                          Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.specularSize", value, seconds, easing);
  }
  float GetNprSpecularStrength() const {
    return settings_.Get("npr.specularStrength");
  }
  bool SetNprSpecularStrength(float value, float seconds = 0.0f,
                              Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.specularStrength", value, seconds, easing);
  }
  bool IsNprOutlineEnabled() const {
    return settings_.Get("npr.outline") >= 0.5f;
  }
  bool SetNprOutlineEnabled(bool enabled) const {
    return settings_.Set("npr.outline", enabled ? 1.0f : 0.0f);
  }
  Vec3 GetNprOutlineColor() const {
    return settings_.GetVec3("npr.outlineColor");
  }
  bool SetNprOutlineColor(Vec3 rgb, float seconds = 0.0f,
                          Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.outlineColor", rgb, seconds, easing);
  }
  float GetNprOutlineWidth() const { return settings_.Get("npr.outlineWidth"); }
  bool SetNprOutlineWidth(float value, float seconds = 0.0f,
                          Easing easing = Easing::Linear) const {
    return settings_.Fade("npr.outlineWidth", value, seconds, easing);
  }

private:
  Settings settings_;
};

class AudioGameObject : public GameObject,
                        public AudioControls<AudioGameObject> {
public:
  AudioGameObject() = default;
  explicit AudioGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Audio);
  }
  // Play restarts the clip from the beginning. Play mode only.
  bool Play() const { return Run(Command::AudioPlay); }
  bool Stop() const { return Run(Command::AudioStop); }
  bool IsPlaying() const { return GetBool(Prop::AudioPlaying); }
  bool IsEnabled() const { return GetBool(Prop::AudioEnabled); }
  bool SetEnabled(bool value) const {
    return SetBool(Prop::AudioEnabled, value);
  }
  // Takes effect on the next Play().
  std::string GetClip() const { return GetString(Prop::AudioClip); }
  bool SetClip(const std::string &path) const {
    return SetString(Prop::AudioClip, path);
  }
  float GetVolume() const { return GetFloat(Prop::AudioVolume); }
  bool SetVolume(float value) const {
    return SetFloat(Prop::AudioVolume, value);
  }
  // Takes effect on the next Play().
  bool GetLoop() const { return GetBool(Prop::AudioLoop); }
  bool SetLoop(bool value) const { return SetBool(Prop::AudioLoop, value); }
  bool GetSpatial() const { return GetBool(Prop::AudioSpatial); }
  bool SetSpatial(bool value) const {
    return SetBool(Prop::AudioSpatial, value);
  }
  float GetMinDistance() const { return GetFloat(Prop::AudioMinDistance); }
  bool SetMinDistance(float value) const {
    return SetFloat(Prop::AudioMinDistance, value);
  }
  float GetMaxDistance() const { return GetFloat(Prop::AudioMaxDistance); }
  bool SetMaxDistance(float value) const {
    return SetFloat(Prop::AudioMaxDistance, value);
  }
  // API 13: mixer bus, "Music", "Sfx", "Voice" or "Ambience".
  bool SetBus(const std::string &bus) const {
    static constexpr const char *kNames[] = {"music", "sfx", "voice",
                                             "ambience"};
    std::string name = bus;
    for (char &c : name)
      if (c >= 'A' && c <= 'Z')
        c = static_cast<char>(c - 'A' + 'a');
    for (int i = 0; i < 4; ++i)
      if (name == kNames[i])
        return GetSettings().Set("audio.bus", static_cast<float>(i + 1));
    return false;
  }
  Settings AudioSettings() const { return GetSettings(); }
  std::string AudioPrefix() const { return "audio."; }
};

class VideoPlayerGameObject : public GameObject {
public:
  VideoPlayerGameObject() = default;
  explicit VideoPlayerGameObject(const GameObject &object)
      : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Video);
  }
  // Play restarts the video from the beginning; Stop blanks the screen.
  // Play mode only.
  bool Play() const { return Run(Command::VideoPlay); }
  bool Stop() const { return Run(Command::VideoStop); }
  bool IsPlaying() const { return GetBool(Prop::VideoPlaying); }
  bool IsEnabled() const { return GetBool(Prop::VideoEnabled); }
  bool SetEnabled(bool value) const {
    return SetBool(Prop::VideoEnabled, value);
  }
  // Changing clip or loop while playing reloads the video.
  std::string GetClip() const { return GetString(Prop::VideoClip); }
  bool SetClip(const std::string &path) const {
    return SetString(Prop::VideoClip, path);
  }
  bool GetLoop() const { return GetBool(Prop::VideoLoop); }
  bool SetLoop(bool value) const { return SetBool(Prop::VideoLoop, value); }
  float GetVolume() const { return GetFloat(Prop::VideoVolume); }
  bool SetVolume(float value) const {
    return SetFloat(Prop::VideoVolume, value);
  }
  bool GetUnlit() const { return GetBool(Prop::VideoUnlit); }
  bool SetUnlit(bool value) const { return SetBool(Prop::VideoUnlit, value); }
};

class LightGameObject : public GameObject {
public:
  enum class Type { Directional = 0, Point = 1, Spot = 2 };
  LightGameObject() = default;
  explicit LightGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Light);
  }
  Vec3 GetColor() const { return GetVec3(Prop::LightColor); }
  bool SetColor(Vec3 rgb) const { return SetVec3(Prop::LightColor, rgb); }
  float GetIntensity() const { return GetFloat(Prop::LightIntensity); }
  bool SetIntensity(float value) const {
    return SetFloat(Prop::LightIntensity, value);
  }
  float GetRange() const { return GetFloat(Prop::LightRange); }
  bool SetRange(float value) const { return SetFloat(Prop::LightRange, value); }
  float GetSpotAngle() const { return GetFloat(Prop::LightSpotAngle); }
  bool SetSpotAngle(float degrees) const {
    return SetFloat(Prop::LightSpotAngle, degrees);
  }
  Type GetType() const {
    return static_cast<Type>(static_cast<int>(GetFloat(Prop::LightType)));
  }
  bool SetType(Type type) const {
    return SetFloat(Prop::LightType, static_cast<float>(type));
  }
  // API 13: smooth fades (restored on Stop).
  using Easing = ilmeee::script::Easing;
  bool ColorTo(Vec3 rgb, float seconds, Easing easing = Easing::Linear) const {
    return GetSettings().Fade("light.color", rgb, seconds, easing);
  }
  bool IntensityTo(float value, float seconds,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("light.intensity", value, seconds, easing);
  }
  bool RangeTo(float value, float seconds,
               Easing easing = Easing::Linear) const {
    return GetSettings().Fade("light.range", value, seconds, easing);
  }
  bool SpotAngleTo(float degrees, float seconds,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("light.spotAngle", degrees, seconds, easing);
  }
};

class CameraGameObject : public GameObject {
public:
  CameraGameObject() = default;
  explicit CameraGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Camera);
  }
  bool IsOrthographic() const { return GetBool(Prop::CameraOrthographic); }
  bool SetOrthographic(bool value) const {
    return SetBool(Prop::CameraOrthographic, value);
  }
  float GetFov() const { return GetFloat(Prop::CameraFov); }
  bool SetFov(float degrees) const {
    return SetFloat(Prop::CameraFov, degrees);
  }
  float GetOrthoSize() const { return GetFloat(Prop::CameraOrthoSize); }
  bool SetOrthoSize(float value) const {
    return SetFloat(Prop::CameraOrthoSize, value);
  }
  float GetNear() const { return GetFloat(Prop::CameraNear); }
  bool SetNear(float value) const { return SetFloat(Prop::CameraNear, value); }
  float GetFar() const { return GetFloat(Prop::CameraFar); }
  bool SetFar(float value) const { return SetFloat(Prop::CameraFar, value); }
};
// An element of the game Canvas (Text, Image, Button, Joystick). Its
// GetPosition/SetPosition/Translate move it in reference pixels from its
// anchor (z is ignored). Changes last until Stop, like transforms.
class UiGameObject : public GameObject {
public:
  UiGameObject() = default;
  explicit UiGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const { return GameObject::IsValid() && Is(ObjectKind::Ui); }
  std::string GetText() const { return GetString(Prop::UiText); }
  bool SetText(const std::string &text) const {
    return SetString(Prop::UiText, text);
  }
  // Image elements: path relative to the project, e.g. assets/ui/face.png.
  std::string GetImage() const { return GetString(Prop::UiImage); }
  bool SetImage(const std::string &path) const {
    return SetString(Prop::UiImage, path);
  }
  std::string GetAction() const { return GetString(Prop::UiAction); }
  bool SetAction(const std::string &action) const {
    return SetString(Prop::UiAction, action);
  }
  bool IsVisible() const { return GetBool(Prop::UiVisible); }
  bool SetVisible(bool value) const { return SetBool(Prop::UiVisible, value); }
  bool Show() const { return SetVisible(true); }
  bool Hide() const { return SetVisible(false); }
  // x, y in reference pixels from the element's anchor (z unused).
  Vec3 GetPosition() const { return GetVec3(Prop::UiPosition); }
  bool SetPosition(Vec3 position) const {
    return SetVec3(Prop::UiPosition, position);
  }
  bool SetPosition(float x, float y) const { return SetPosition({x, y, 0}); }
  // x = width, y = height (reference pixels, >= 1).
  Vec3 GetSize() const { return GetVec3(Prop::UiSize); }
  bool SetSize(Vec3 size) const { return SetVec3(Prop::UiSize, size); }
  float GetFontSize() const { return GetFloat(Prop::UiFontSize); }
  bool SetFontSize(float value) const {
    return SetFloat(Prop::UiFontSize, value);
  }
  // Text / image tint / knob colour and its alpha, RGB 0..1.
  Vec3 GetColor() const { return GetVec3(Prop::UiColor); }
  bool SetColor(Vec3 rgb) const { return SetVec3(Prop::UiColor, rgb); }
  float GetAlpha() const { return GetFloat(Prop::UiAlpha); }
  bool SetAlpha(float value) const { return SetFloat(Prop::UiAlpha, value); }
  Vec3 GetBackground() const { return GetVec3(Prop::UiBackground); }
  bool SetBackground(Vec3 rgb) const {
    return SetVec3(Prop::UiBackground, rgb);
  }
  float GetBackgroundAlpha() const {
    return GetFloat(Prop::UiBackgroundAlpha);
  }
  bool SetBackgroundAlpha(float value) const {
    return SetFloat(Prop::UiBackgroundAlpha, value);
  }
  // Clicked or tapped since the previous Update. Any visible element counts,
  // not only buttons.
  bool WasClicked() const { return GetBool(Prop::UiClicked); }
};

// Stricter Canvas views; UiGameObject still supports every element kind.
class UiTextGameObject : public UiGameObject {
public:
  UiTextGameObject() = default;
  explicit UiTextGameObject(const GameObject &o) : UiGameObject(o) {}
  bool IsValid() const { return UiGameObject::IsValid() && Is(ObjectKind::UiText); }
};
class UiImageGameObject : public UiGameObject {
public:
  UiImageGameObject() = default;
  explicit UiImageGameObject(const GameObject &o) : UiGameObject(o) {}
  bool IsValid() const { return UiGameObject::IsValid() && Is(ObjectKind::UiImage); }
};
class UiButtonGameObject : public UiGameObject {
public:
  UiButtonGameObject() = default;
  explicit UiButtonGameObject(const GameObject &o) : UiGameObject(o) {}
  bool IsValid() const { return UiGameObject::IsValid() && Is(ObjectKind::UiButton); }
};
class TextGameObject : public GameObject {
public:
  enum class Alignment { Left, Center, Right };
  TextGameObject() = default;
  explicit TextGameObject(const GameObject &o) : GameObject(o) {}
  bool IsValid() const { return GameObject::IsValid() && Is(ObjectKind::WorldText); }
  std::string GetText() const { return GetString(Prop::TextContent); }
  bool SetText(const std::string &text) const { return SetString(Prop::TextContent, text); }
  float GetFontSize() const { return GetFloat(Prop::TextSize); }
  bool SetFontSize(float size) const { return SetFloat(Prop::TextSize, size); }
  Vec3 GetColor() const { return GetVec3(Prop::TextColor); }
  bool SetColor(Vec3 rgb) const { return SetVec3(Prop::TextColor, rgb); }
  float GetAlpha() const { return GetFloat(Prop::TextAlpha); }
  bool SetAlpha(float alpha) const { return SetFloat(Prop::TextAlpha, alpha); }
  bool IsVisible() const { return GetBool(Prop::TextVisible); }
  bool SetVisible(bool visible) const { return SetBool(Prop::TextVisible, visible); }
  bool Show() const { return SetVisible(true); }
  bool Hide() const { return SetVisible(false); }
  Alignment GetAlignment() const { return static_cast<Alignment>(static_cast<int>(GetFloat(Prop::TextAlignment))); }
  bool SetAlignment(Alignment alignment) const { return SetFloat(Prop::TextAlignment, static_cast<float>(alignment)); }
};

// An object with the engine's Dialog component (a character you talk to).
// The component shows its dialog box, types the lines into the text element
// and advances on E / Enter / a tap on the box; these let a script drive it.
class DialogGameObject : public GameObject {
public:
  DialogGameObject() = default;
  explicit DialogGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Dialog);
  }
  // Opens the dialog from its first line. False when another dialog is open,
  // the script has no lines, or the component is disabled. Play mode only.
  bool StartDialog() const { return Run(Command::DialogStart); }
  // Finishes the typing line, otherwise goes to the next line (or closes).
  bool Next() const { return Run(Command::DialogNext); }
  bool StopDialog() const { return Run(Command::DialogStop); }
  bool IsTalking() const { return GetBool(Prop::DialogTalking); }
  // 0-based line shown now, -1 when the dialog is closed.
  int GetLineIndex() const {
    return static_cast<int>(GetFloat(Prop::DialogLineIndex));
  }
  std::string GetSpeaker() const { return GetString(Prop::DialogSpeaker); }
  std::string GetLine() const { return GetString(Prop::DialogLine); }
  // Dialog text in the Inspector format ("Name: line", one per line). Used
  // from the next StartDialog(); a Dialog File set in the Inspector wins.
  std::string GetScript() const { return GetString(Prop::DialogScript); }
  bool SetScript(const std::string &text) const {
    return SetString(Prop::DialogScript, text);
  }
  bool IsEnabled() const { return GetBool(Prop::DialogEnabled); }
  bool SetEnabled(bool value) const {
    return SetBool(Prop::DialogEnabled, value);
  }
  float GetRange() const { return GetFloat(Prop::DialogRange); }
  bool SetRange(float value) const { return SetFloat(Prop::DialogRange, value); }
  float GetSpeed() const { return GetFloat(Prop::DialogSpeed); }
  bool SetSpeed(float charsPerSecond) const {
    return SetFloat(Prop::DialogSpeed, charsPerSecond);
  }
  // API 13: branching dialog choices, labels and flags.
  int GetChoiceCount() const {
    return static_cast<int>(GetFloat(Prop::DialogChoiceCount));
  }
  bool HasChoices() const { return GetChoiceCount() > 0; }
  std::string GetChoiceText(int index) const {
    if (index == 0) return GetString(Prop::DialogChoice0);
    if (index == 1) return GetString(Prop::DialogChoice1);
    if (index == 2) return GetString(Prop::DialogChoice2);
    if (index == 3) return GetString(Prop::DialogChoice3);
    return {};
  }
  // Selects active choice `index` (0..GetChoiceCount()-1).
  bool Choose(int index) const {
    return SetFloat(Prop::DialogChoose, static_cast<float>(index));
  }
  // Jumps the currently open dialog to `@label` (or `"end"` to close).
  bool JumpTo(const std::string &label) const {
    return SetString(Prop::DialogLabel, label);
  }
  std::string GetCurrentLabel() const { return GetString(Prop::DialogLabel); }
  // Play-session dialog flags shared across dialogs (`!set`/`!clear`/`[flag]`).
  bool SetFlag(const std::string &flag) const {
    return GetSettings().Set("dialog.flag." + flag, 1.0f);
  }
  bool ClearFlag(const std::string &flag) const {
    return GetSettings().Set("dialog.flag." + flag, 0.0f);
  }
  bool HasFlag(const std::string &flag) const {
    return GetSettings().Get("dialog.flag." + flag) >= 0.5f;
  }
};

// An object with a Physics Body component (gravity, velocity, forces) or a
// character driven by a Movement Script (IsGrounded).
class PhysicsGameObject : public GameObject {
public:
  PhysicsGameObject() = default;
  explicit PhysicsGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Physics);
  }
  bool IsEnabled() const { return GetBool(Prop::PhysicsEnabled); }
  bool SetEnabled(bool value) const {
    return SetBool(Prop::PhysicsEnabled, value);
  }
  bool GetUseGravity() const { return GetBool(Prop::PhysicsUseGravity); }
  bool SetUseGravity(bool value) const {
    return SetBool(Prop::PhysicsUseGravity, value);
  }
  bool IsKinematic() const { return GetBool(Prop::PhysicsKinematic); }
  bool SetKinematic(bool value) const {
    return SetBool(Prop::PhysicsKinematic, value);
  }
  float GetMass() const { return GetFloat(Prop::PhysicsMass); }
  bool SetMass(float value) const {
    return SetFloat(Prop::PhysicsMass, value);
  }
  float GetDrag() const { return GetFloat(Prop::PhysicsDrag); }
  bool SetDrag(float value) const {
    return SetFloat(Prop::PhysicsDrag, value);
  }
  float GetGravityY() const { return GetFloat(Prop::PhysicsGravityY); }
  bool SetGravityY(float value) const {
    return SetFloat(Prop::PhysicsGravityY, value);
  }
  Vec3 GetVelocity() const { return GetVec3(Prop::PhysicsVelocity); }
  bool SetVelocity(Vec3 velocity) const {
    return SetVec3(Prop::PhysicsVelocity, velocity);
  }
  // Instant velocity change (impulse / mass) on a non-kinematic Dynamic body.
  bool AddImpulse(Vec3 impulse) const {
    return SetVec3(Prop::PhysicsImpulse, impulse);
  }
  // Force integrated on the next physics step (force / mass * dt).
  bool AddForce(Vec3 force) const { return SetVec3(Prop::PhysicsForce, force); }
  bool IsGrounded() const { return GetBool(Prop::PhysicsGrounded); }
};

// An object with a Collider component (Box, Sphere, Capsule, or trigger zone).
class ColliderGameObject : public GameObject {
public:
  // Mesh (API 10): the object's own triangles; exact for objects that
  // don't move by physics.
  enum class Shape { Box = 0, Sphere = 1, Capsule = 2, Mesh = 3 };
  ColliderGameObject() = default;
  explicit ColliderGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Collider);
  }
  bool IsEnabled() const { return GetBool(Prop::ColliderEnabled); }
  bool SetEnabled(bool value) const {
    return SetBool(Prop::ColliderEnabled, value);
  }
  bool IsTrigger() const { return GetBool(Prop::ColliderTrigger); }
  bool SetTrigger(bool value) const {
    return SetBool(Prop::ColliderTrigger, value);
  }
  Shape GetShape() const {
    return static_cast<Shape>(static_cast<int>(GetFloat(Prop::ColliderShape)));
  }
  bool SetShape(Shape shape) const {
    return SetFloat(Prop::ColliderShape, static_cast<float>(shape));
  }
  Vec3 GetCenter() const { return GetVec3(Prop::ColliderCenter); }
  bool SetCenter(Vec3 center) const {
    return SetVec3(Prop::ColliderCenter, center);
  }
  Vec3 GetSize() const { return GetVec3(Prop::ColliderSize); }
  bool SetSize(Vec3 size) const { return SetVec3(Prop::ColliderSize, size); }
  float GetRadius() const { return GetFloat(Prop::ColliderRadius); }
  bool SetRadius(float radius) const {
    return SetFloat(Prop::ColliderRadius, radius);
  }
  float GetHeight() const { return GetFloat(Prop::ColliderHeight); }
  bool SetHeight(float height) const {
    return SetFloat(Prop::ColliderHeight, height);
  }
  float GetFriction() const { return GetFloat(Prop::ColliderFriction); }
  bool SetFriction(float value) const {
    return SetFloat(Prop::ColliderFriction, value);
  }
  float GetBounciness() const { return GetFloat(Prop::ColliderBounciness); }
  bool SetBounciness(float value) const {
    return SetFloat(Prop::ColliderBounciness, value);
  }
  bool FitToMesh() const { return Run(Command::ColliderFit); }
};

// A model with blend shapes (facial morphs) and/or bones: PMX, glTF, VRM
// (API 12). Face and body are separate layers: the face keeps changing while
// the body walks. Nothing set here is saved; Stop brings the scene back.
class CharacterGameObject : public GameObject {
public:
  using Easing = ilmeee::script::Easing;
  CharacterGameObject() = default;
  explicit CharacterGameObject(const GameObject &object)
      : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Character);
  }

  // --- Face: blend shapes. Names are the model's own (PMX: the Japanese
  // name, e.g. "びっくり"); weights are 0..1. ---
  std::vector<std::string> ListBlendShapes() const { return Names(false); }
  // 0 when the model has no such blend shape.
  float GetBlendShape(const std::string &name) const {
    float weight = 0;
    if (Host() && Host()->getBlendShape)
      Host()->getBlendShape(Host()->context, Id(), name.c_str(), &weight);
    return weight;
  }
  // At once. False when the model has no such blend shape.
  bool SetBlendShape(const std::string &name, float weight) const {
    return BlendShapeTo(name, weight, 0.0f, Easing::Linear);
  }
  // Smoothly, from the weight shown now. Returns immediately.
  bool BlendShapeTo(const std::string &name, float weight, float duration,
                    Easing easing = Easing::EaseInOut) const {
    return Host() && Host()->setBlendShape &&
           Host()->setBlendShape(Host()->context, Id(), name.c_str(), weight,
                                duration, static_cast<int>(easing));
  }

  // --- Face: expression presets made in the Character panel. ---
  std::vector<std::string> ListExpressions() const { return Names(true); }
  // Blends to the preset over `duration` seconds. Blend shapes only set with
  // SetBlendShape/BlendShapeTo (lip sync, blinking) keep their weight. False
  // (logged) when the object has no such preset.
  bool SetExpression(const std::string &name, float duration = 0.25f,
                     Easing easing = Easing::EaseInOut) const {
    return Host() && Host()->setExpression &&
           Host()->setExpression(Host()->context, Id(), name.c_str(), duration,
                                static_cast<int>(easing));
  }
  // Every blend shape back to the face saved in the scene.
  bool ClearExpression(float duration = 0.25f,
                       Easing easing = Easing::EaseInOut) const {
    return Host() && Host()->setExpression &&
           Host()->setExpression(Host()->context, Id(), nullptr, duration,
                                static_cast<int>(easing));
  }
  std::string GetExpression() const {
    return GetString(Prop::CharacterExpression);
  }

  // --- Body: clips. `clip` is a name under assets/animations/ ("scream") or
  // a project-relative .ilmeeeanim / .vmd path. It plays over the object's
  // Animation component (Idle/Walk/Run controller included) until Stop.
  // Without loop it holds its last frame and the object's scripts get
  // OnAnimationFinished(clip). False (logged) when the clip cannot play. ---
  // Starts at once. A clip that plays already just goes on.
  bool PlayAnimation(const std::string &clip, bool loop = true) const {
    return CrossFade(clip, 0.0f, loop);
  }
  // Blends from the current pose over `duration` seconds.
  bool CrossFade(const std::string &clip, float duration = 0.25f,
                 bool loop = true) const {
    return Host() && Host()->playAnimation &&
           Host()->playAnimation(Host()->context, Id(), clip.c_str(), loop,
                                duration);
  }
  // Ends the clip; the Animation component takes over again (rest pose
  // without one).
  bool Stop(float duration = 0.25f) const {
    return Host() && Host()->playAnimation &&
           Host()->playAnimation(Host()->context, Id(), nullptr, false, duration);
  }
  // False once a clip without loop is over.
  bool IsPlaying() const { return GetBool(Prop::CharacterPlaying); }
  // The clip as given to PlayAnimation/CrossFade, else what the Animation
  // component plays.
  std::string GetAnimation() const {
    return GetString(Prop::CharacterAnimation);
  }
  float GetAnimationTime() const { return GetFloat(Prop::CharacterTime); }
  float GetAnimationLength() const { return GetFloat(Prop::CharacterLength); }
  // 1 = normal, 0 = frozen, up to 10. Applies to whatever plays.
  float GetAnimationSpeed() const { return GetFloat(Prop::CharacterSpeed); }
  bool SetAnimationSpeed(float speed) const {
    return SetFloat(Prop::CharacterSpeed, speed);
  }

private:
  std::vector<std::string> Names(bool expressions) const {
    std::vector<std::string> names;
    if (Host() && Host()->characterName)
      while (const char *name =
                 Host()->characterName(Host()->context, Id(), expressions,
                                      static_cast<int>(names.size())))
        names.push_back(name);
    return names;
  }
};

// An object carrying a Particle Emitter component (dust, smoke, thin mist,
// ash; API 13). Continuous properties glide smoothly over game time and return
// to the scene's saved values when Play stops in the editor.
class ParticleGameObject : public GameObject {
public:
  using Easing = ilmeee::script::Easing;
  ParticleGameObject() = default;
  explicit ParticleGameObject(const GameObject &object) : GameObject(object) {}
  bool IsValid() const {
    return GameObject::IsValid() && Is(ObjectKind::Particle);
  }

  bool IsEnabled() const { return GetSettings().Get("particle.enabled") >= 0.5f; }
  bool SetEnabled(bool enabled) const {
    return GetSettings().Set("particle.enabled", enabled ? 1.0f : 0.0f);
  }
  bool IsPlaying() const { return GetSettings().Get("particle.playing") >= 0.5f; }
  bool Play() const { return GetSettings().Set("particle.playing", 1.0f); }
  bool Stop() const { return GetSettings().Set("particle.playing", 0.0f); }
  // Removes all live particles immediately (spawning continues if playing).
  bool Clear() const { return Run(Command::ParticleClear); }
  // Spawns `count` particles at once (clamped to maxParticles).
  bool Emit(int count) const {
    return GetSettings().Set("particle.burst", static_cast<float>(count));
  }

  float GetRate() const { return GetSettings().Get("particle.rate"); }
  bool SetRate(float rate, float seconds = 0.0f,
               Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.rate", rate, seconds, easing);
  }
  bool RateTo(float rate, float seconds, Easing easing = Easing::Linear) const {
    return SetRate(rate, seconds, easing);
  }

  float GetLifetime() const { return GetSettings().Get("particle.lifetime"); }
  bool SetLifetime(float value, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.lifetime", value, seconds, easing);
  }

  Vec3 GetBoxSize() const { return GetSettings().GetVec3("particle.boxSize"); }
  bool SetBoxSize(Vec3 size, float seconds = 0.0f,
                  Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.boxSize", size, seconds, easing);
  }

  Vec3 GetVelocity() const { return GetSettings().GetVec3("particle.velocity"); }
  bool SetVelocity(Vec3 vel, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.velocity", vel, seconds, easing);
  }
  float GetGravity() const { return GetSettings().Get("particle.gravity"); }
  bool SetGravity(float value, float seconds = 0.0f,
                  Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.gravity", value, seconds, easing);
  }
  float GetTurbulence() const {
    return GetSettings().Get("particle.turbulence");
  }
  bool SetTurbulence(float value, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.turbulence", value, seconds, easing);
  }

  float GetSizeStart() const { return GetSettings().Get("particle.sizeStart"); }
  float GetSizeEnd() const { return GetSettings().Get("particle.sizeEnd"); }
  bool SetSize(float start, float end, float seconds = 0.0f,
               Easing easing = Easing::Linear) const {
    const bool a = GetSettings().Fade("particle.sizeStart", start, seconds, easing);
    return GetSettings().Fade("particle.sizeEnd", end, seconds, easing) && a;
  }

  Vec3 GetColorStart() const {
    return GetSettings().GetVec3("particle.colorStart");
  }
  bool SetColorStart(Vec3 rgb, float seconds = 0.0f,
                     Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.colorStart", rgb, seconds, easing);
  }
  Vec3 GetColorEnd() const { return GetSettings().GetVec3("particle.colorEnd"); }
  bool SetColorEnd(Vec3 rgb, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.colorEnd", rgb, seconds, easing);
  }
  float GetSoftness() const { return GetSettings().Get("particle.softness"); }
  bool SetSoftness(float value, float seconds = 0.0f,
                   Easing easing = Easing::Linear) const {
    return GetSettings().Fade("particle.softness", value, seconds, easing);
  }
  bool IsAdditive() const {
    return GetSettings().Get("particle.additive") >= 0.5f;
  }
  bool SetAdditive(bool additive) const {
    return GetSettings().Set("particle.additive", additive ? 1.0f : 0.0f);
  }
};
} // namespace ilmeee::script

// Short names for project scripts only; engine code has its own GameObject.
#ifdef ILMEEE_SCRIPT_BUILD
using Vec3 = ilmeee::script::Vec3;
using Transform = ilmeee::script::Transform;
using GameObject = ilmeee::script::GameObject;
using AudioGameObject = ilmeee::script::AudioGameObject;
using VideoPlayerGameObject = ilmeee::script::VideoPlayerGameObject;
using LightGameObject = ilmeee::script::LightGameObject;
using CameraGameObject = ilmeee::script::CameraGameObject;
using UiGameObject = ilmeee::script::UiGameObject;
using UiTextGameObject = ilmeee::script::UiTextGameObject;
using UiImageGameObject = ilmeee::script::UiImageGameObject;
using UiButtonGameObject = ilmeee::script::UiButtonGameObject;
using TextGameObject = ilmeee::script::TextGameObject;
using DialogGameObject = ilmeee::script::DialogGameObject;
using PhysicsGameObject = ilmeee::script::PhysicsGameObject;
using ColliderGameObject = ilmeee::script::ColliderGameObject;
using CharacterGameObject = ilmeee::script::CharacterGameObject;
using ParticleGameObject = ilmeee::script::ParticleGameObject;
using PostProcess = ilmeee::script::PostProcess;
using Environment = ilmeee::script::Environment;
template <class T> using ObjectRef = ilmeee::script::ObjectRef<T>;
template <class T> using AssetRef = ilmeee::script::AssetRef<T>;
using PrefabRef = ilmeee::script::PrefabRef;
using RaycastHit = ilmeee::script::RaycastHit;
#endif
