// Creates a sample game with one scene per horror feature. Each scene runs
// by itself, explains on screen what happens, and its script logs
// <NAME>_DEMO_OK once everything it asked for really happened.
//   MakeHorrorDemo <empty folder> [start scene: audio | post | env | particles | dialog]
//   IlmeeePlayer --game <folder>         or    GameEngineSDL --project <folder>
// N opens the next scene.
#include "core_engine/IlmeeeScene.hpp"
#include "core_engine/NativeScripts.hpp"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace fs = std::filesystem;
using namespace ilmeee;

static void Write(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << text;
}

// Eight seconds of a slow music box, loops without a seam.
static void WriteMusic(const fs::path &path) {
  constexpr int kRate = 48000, kSeconds = 8;
  std::vector<float> mix((size_t)(kRate * kSeconds), 0.0f);
  const float notes[] = {440.0f, 523.25f, 659.26f, 880.0f, 830.61f, 659.26f, 523.25f, 493.88f};
  for (int n = 0; n < 16; ++n)
    for (int i = 0; i < kRate * 2; ++i) {
      const float t = (float)i / kRate;
      const float w = 6.2831853f * notes[n % 8] * t;
      const float tone = std::sin(w) + 0.5f * std::sin(w * 2.0f) + 0.35f * std::sin(w * 5.0f);
      mix[((size_t)n * kRate / 2 + (size_t)i) % mix.size()] +=
          0.16f * tone * std::exp(-2.5f * t) * std::min(1.0f, t * 400.0f);
    }
  fs::create_directories(path.parent_path());
  std::ofstream f(path, std::ios::binary);
  const auto u32 = [&](uint32_t v) { f.write((const char *)&v, 4); };
  const auto u16 = [&](uint16_t v) { f.write((const char *)&v, 2); };
  const uint32_t bytes = (uint32_t)mix.size() * 2;
  f.write("RIFF", 4); u32(36 + bytes); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1);
  u32(kRate); u32(kRate * 2); u16(2); u16(16); f.write("data", 4); u32(bytes);
  for (const float s : mix)
    u16((uint16_t)(int16_t)std::lround(std::clamp(s, -1.0f, 1.0f) * 32767.0f));
}

struct Builder {
  IlmeeeScene scene;
  uint64_t id = 1;
  SceneEntity &Add(const std::string &name, PrimitiveKind kind, glm::vec3 position,
                   glm::vec3 scale = glm::vec3(1.0f), glm::vec3 tint = glm::vec3(1.0f)) {
    SceneEntity e;
    e.objectId = id++;
    e.name = name;
    e.kind = kind;
    e.position = position;
    e.scale = scale;
    e.tint = tint;
    scene.entities.push_back(e);
    return scene.entities.back();
  }
  // Camera, light and a corridor with coloured doors, the same in every scene.
  Builder() {
    scene.backgroundColor = {0.05f, 0.06f, 0.08f, 1.0f};
    Add("Camera", PrimitiveKind::Camera, {0, 1.5f, 3.2f}).rotationEuler = {-3, 0, 0};
    SceneEntity &light = Add("Light", PrimitiveKind::Light, {0, 2.6f, 0});
    light.lightType = 1;
    light.lightRange = 14;
    light.lightIntensity = 1.3f;
    Add("Floor", PrimitiveKind::Cube, {0, -0.05f, -6}, {4, 0.1f, 20}, {0.50f, 0.46f, 0.42f});
    Add("Ceiling", PrimitiveKind::Cube, {0, 3.05f, -6}, {4, 0.1f, 20}, {0.70f, 0.70f, 0.66f});
    const glm::vec3 doors[] = {{0.85f, 0.25f, 0.20f}, {0.20f, 0.55f, 0.80f}, {0.90f, 0.75f, 0.20f}};
    for (const float x : {-2.05f, 2.05f}) {
      Add("Wall", PrimitiveKind::Cube, {x, 1.5f, -6}, {0.1f, 3, 20}, {0.72f, 0.72f, 0.62f});
      for (int d = 0; d < 3; ++d)
        Add("Door", PrimitiveKind::Cube, {x * 0.97f, 1.05f, -1.0f - 4.0f * (float)d},
            {0.08f, 2.1f, 1.1f}, doors[x < 0 ? d : 2 - d]);
    }
  }
  void Text(const std::string &name, const std::string &text, float y, float size) {
    SceneEntity &e = Add(name, PrimitiveKind::UiText, {0, 0, 0});
    e.parent = canvas;
    e.uiText = text;
    e.uiAnchor = 5; // top centre
    e.uiY = y;
    e.uiWidth = 1100;
    e.uiHeight = size * 1.5f;
    e.uiFontSize = size;
    e.uiBackground = glm::vec4(0.0f);
  }
  void Canvas(const std::string &title) {
    SceneEntity &e = Add("Canvas", PrimitiveKind::Canvas, {0, 0, 0});
    e.uiWidth = 1280;
    e.uiHeight = 720;
    canvas = (int)scene.entities.size() - 1;
    Text("Judul", title, 24, 30);
    Text("Status", "", 70, 24);
  }
  void Script(SceneEntity &e, const std::string &name) {
    e.scripts.push_back({"assets/scripts/" + name + ".cpp", name, true, {}});
  }
  int canvas = -1;
};

struct DemoScript { const char *name, *code; };

static const DemoScript kScripts[] = {
{"NextScene", R"cpp(
// Tombol N membuka scene contoh berikutnya.
class NextScene : public Component {
public:
  void Update(float) override {
    if (!IsKeyPressed("N")) return;
    const char *const urutan[] = {"audio", "post", "env", "particles", "dialog"};
    const int jumlah = sizeof(urutan) / sizeof(urutan[0]);
    for (int i = 0; i < jumlah; ++i)
      if (CurrentScene().find(urutan[i]) != std::string::npos) {
        LoadScene(urutan[(i + 1) % jumlah]);
        return;
      }
  }
};
)cpp"},
{"AudioDemo", R"cpp(
// Musik normal -> melambat dan terdengar dari bawah air -> normal lagi,
// lalu hal yang sama untuk seluruh bus Music.
class AudioDemo : public Component {
public:
  void Start() override { StartCoroutine(Adegan()); }

private:
  void Status(const std::string &teks) {
    gameObject.Find("Status").As<UiGameObject>().SetText(teks);
    Log(teks);
  }
  Coroutine Adegan() {
    auto musik = gameObject.Find("Musik").As<AudioGameObject>();
    if (!musik.IsValid()) { LogError("Object Musik tidak ada"); co_return; }
    Status("Musik normal");
    co_await WaitForSeconds(3);

    Status("PitchTo(0.5) + low-pass 450 Hz + reverb, 2 detik: di bawah air");
    musik.PitchTo(0.5f, 2, Easing::EaseInOut);
    musik.SetLowPass(450, 2);
    musik.SetReverb(0.35f, 2);
    co_await WaitForSeconds(1);
    const bool tengah = musik.GetPitch() < 0.95f && musik.GetPitch() > 0.55f;
    co_await WaitForSeconds(3);
    const bool sampai = musik.GetPitch() == 0.5f && musik.GetLowPass() == 450.0f;

    Status("ClearEffects(1.5): kembali normal");
    musik.ClearEffects(1.5f);
    co_await WaitForSeconds(3);

    Status("Bus Music: suara telepon (high-pass 1200 Hz)");
    auto bus = GetAudioBus("Music");
    bus.SetHighPass(1200, 0.5f);
    co_await WaitForSeconds(3);
    bus.SetHighPass(20, 0.5f);
    bus.PitchTo(0.0f, 2);
    Status("Bus Music: PitchTo(0), kaset berhenti");
    co_await WaitForSeconds(2.5f);
    const bool berhenti = bus.GetPitch() == 0.0f && musik.IsPlaying();
    bus.PitchTo(1.0f, 1);
    Status("Selesai. N = scene berikutnya");
    if (tengah && sampai && berhenti) Log("AUDIO_DEMO_OK");
    else LogError("AUDIO_DEMO_FAIL");
  }
  using Easing = ilmeee::script::Easing;
};
)cpp"},
{"PostDemo", R"cpp(
// Normal -> desaturasi dingin -> vignette + grain + aberasi kromatik ->
// VHS + scanlines -> kembali netral.
class PostDemo : public Component {
public:
  void Start() override { StartCoroutine(Adegan()); }

private:
  void Status(const std::string &teks) {
    gameObject.Find("Status").As<UiGameObject>().SetText(teks);
    Log(teks);
  }
  Coroutine Adegan() {
    auto post = GetPostProcess();
    Status("Normal (post-process netral)");
    co_await WaitForSeconds(2);

    Status("Desaturasi + color grading dingin (2 detik)");
    post.SetSaturation(0.15f, 2, Easing::EaseInOut);
    post.SetTemperature(-0.45f, 2, Easing::EaseInOut);
    post.SetContrast(1.25f, 2, Easing::EaseInOut);
    co_await WaitForSeconds(1);
    const bool tengah = post.GetSaturation() < 0.9f && post.GetSaturation() > 0.2f;
    co_await WaitForSeconds(2);
    const bool dingin = post.GetSaturation() == 0.15f && post.GetTemperature() == -0.45f;

    Status("Vignette merah + film grain + aberasi kromatik (1.5 detik)");
    post.SetVignette(0.65f, 1.5f);
    post.SetVignetteColor({0.3f, 0.0f, 0.0f}, 1.5f);
    post.SetGrain(0.28f, 1.5f);
    post.SetChromaticAberration(0.55f, 1.5f);
    co_await WaitForSeconds(2.5f);

    Status("VHS tape + scanlines (1.5 detik)");
    post.SetSaturation(0.7f, 1.5f);
    post.SetTemperature(0.0f, 1.5f);
    post.SetVignetteColor({0.0f, 0.0f, 0.0f}, 1.5f);
    post.SetVhs(0.85f, 1.5f);
    post.SetScanlines(0.5f, 1.5f);
    co_await WaitForSeconds(3);
    const bool vhsAktif = post.GetVhs() == 0.85f && post.GetScanlines() == 0.5f;

    Status("ClearEffects(1.5): kembali normal");
    post.ClearEffects(1.5f);
    co_await WaitForSeconds(2);
    const bool bersih = post.GetSaturation() == 1.0f && post.GetVhs() == 0.0f &&
                        post.GetVignette() == 0.0f;
    Status("Selesai. N = scene berikutnya");
    if (tengah && dingin && vhsAktif && bersih) Log("POST_DEMO_OK");
    else LogError("POST_DEMO_FAIL");
  }
  using Easing = ilmeee::script::Easing;
};
)cpp"},
{"EnvDemo", R"cpp(
// Siang -> senja & malam (sun + background) -> kabut + bloom -> toon/NPR.
class EnvDemo : public Component {
public:
  void Start() override { StartCoroutine(Adegan()); }

private:
  void Status(const std::string &teks) {
    gameObject.Find("Status").As<UiGameObject>().SetText(teks);
    Log(teks);
  }
  Coroutine Adegan() {
    auto env = GetEnvironment();
    auto orb = gameObject.Find("Orb");
    Status("Siang: langit cerah dan matahari tinggi");
    co_await WaitForSeconds(1.5f);

    Status("Senja -> malam: fade background, arah/warna/intensitas sun (2 detik)");
    env.SetBackground({0.03f, 0.02f, 0.06f}, 2.0f, Easing::EaseInOut);
    env.SetSunDirection({-0.75f, 0.18f, 0.25f}, 2.0f, Easing::EaseInOut);
    env.SetSunColor({1.0f, 0.30f, 0.14f}, 2.0f, Easing::EaseInOut);
    env.SetSunIntensity(0.45f, 2.0f, Easing::EaseInOut);
    orb.TintTo({2.5f, 0.6f, 0.35f}, 2.0f, Easing::EaseInOut);
    co_await WaitForSeconds(1.0f);
    const float midSun = env.GetSunIntensity();
    const bool tengah = midSun < 1.05f && midSun > 0.50f;
    co_await WaitForSeconds(1.5f);
    const bool malam = env.GetSunIntensity() == 0.45f &&
                       env.GetBackground().z < 0.08f;

    Status("Kabut pekat + height fog + bloom (1.5 detik)");
    env.SetFogEnabled(true);
    env.SetFogColor({0.08f, 0.06f, 0.11f}, 1.5f);
    env.SetFogDensity(0.11f, 1.5f);
    env.SetHeightFogEnabled(true);
    env.SetHeightFogDensity(0.32f, 1.5f);
    env.SetBloomEnabled(true);
    env.SetBloomThreshold(0.50f, 1.5f);
    env.SetBloomIntensity(1.6f, 1.5f);
    env.SetBloomTint({1.0f, 0.35f, 0.25f}, 1.5f);
    co_await WaitForSeconds(2.0f);
    const bool kabutBloom = env.IsFogEnabled() && env.GetFogDensity() == 0.11f &&
                            env.IsBloomEnabled() && env.GetBloomIntensity() == 1.6f;

    Status("NPR (Toon): bayangan ungu, rim merah, garis tinta (1.5 detik)");
    env.SetNprEnabled(true);
    env.SetNprShadowColor({0.18f, 0.12f, 0.28f}, 1.5f);
    env.SetNprRimColor({1.0f, 0.20f, 0.20f}, 1.5f);
    env.SetNprRimStrength(1.5f, 1.5f);
    env.SetNprOutlineColor({0.0f, 0.0f, 0.0f}, 1.5f);
    env.SetNprOutlineWidth(3.0f, 1.5f);
    co_await WaitForSeconds(2.0f);
    const bool nprOk = env.IsNprEnabled() && env.GetNprOutlineWidth() == 3.0f &&
                       env.GetNprRimStrength() == 1.5f;

    Status("Selesai. N = scene berikutnya");
    if (tengah && malam && kabutBloom && nprOk) Log("ENV_DEMO_OK");
    else LogError("ENV_DEMO_FAIL");
  }
  using Easing = ilmeee::script::Easing;
};
)cpp"},
{"ParticlesDemo", R"cpp(
// Debu melayang + asap naik + kabut tipis di lantai, lalu rate & burst dari script.
class ParticlesDemo : public Component {
public:
  void Start() override { StartCoroutine(Adegan()); }

private:
  void Status(const std::string &teks) {
    gameObject.Find("Status").As<UiGameObject>().SetText(teks);
    Log(teks);
  }
  Coroutine Adegan() {
    auto debu = gameObject.Find("Debu").As<ParticleGameObject>();
    auto asap = gameObject.Find("Asap").As<ParticleGameObject>();
    auto kabut = gameObject.Find("Kabut").As<ParticleGameObject>();
    if (!debu.IsValid() || !asap.IsValid() || !kabut.IsValid()) {
      LogError("Emitter tidak ditemukan");
      co_return;
    }
    Status("Debu melayang, asap naik, dan kabut tipis (prewarm)");
    co_await WaitForSeconds(2.0f);

    Status("Kabut menebal (RateTo 36, 1.5 detik) + semburan debu Emit(45)");
    kabut.RateTo(36.0f, 1.5f, Easing::EaseInOut);
    kabut.SetTurbulence(0.55f, 1.5f);
    debu.Emit(45);
    co_await WaitForSeconds(0.8f);
    const bool tengah = kabut.GetRate() > 16.0f && kabut.GetRate() < 35.0f;
    co_await WaitForSeconds(1.5f);
    const bool tebal = kabut.GetRate() == 36.0f;

    Status("Asap berhenti spawn (Stop), partikel lama memudar alami");
    asap.Stop();
    co_await WaitForSeconds(1.5f);
    const bool berhenti = !asap.IsPlaying();
    asap.Play();

    Status("Selesai. N = scene berikutnya");
    if (tengah && tebal && berhenti) Log("PARTICLES_DEMO_OK");
    else LogError("PARTICLES_DEMO_FAIL");
  }
  using Easing = ilmeee::script::Easing;
};
)cpp"},
{"DialogDemo", R"cpp(
// Dialog bercabang dengan pilihan, flag [punya_kunci], dan event horor ke script.
class DialogDemo : public Component {
public:
  void Start() override { StartCoroutine(Adegan()); }

  void OnMessage(const std::string &msg, const std::string &arg,
                 GameObject) override {
    if (msg == "horor_kaget") {
      gotScare = (arg == "merah");
      auto post = GetPostProcess();
      post.SetVignette(0.7f, 0.4f);
      post.SetVignetteColor({0.35f, 0.0f, 0.0f}, 0.4f);
      post.SetVhs(0.7f, 0.4f);
      post.SetChromaticAberration(0.45f, 0.4f);
    } else if (msg == "horor_aman") {
      gotSafe = true;
      GetPostProcess().ClearEffects(0.6f);
    } else if (msg == "DialogEnded") {
      gotEnded = true;
    }
  }

private:
  bool gotScare = false;
  bool gotSafe = false;
  bool gotEnded = false;

  void Status(const std::string &teks) {
    gameObject.Find("Status").As<UiGameObject>().SetText(teks);
    Log(teks);
  }
  Coroutine Adegan() {
    auto dlg = gameObject.As<DialogGameObject>();
    if (!dlg.IsValid()) { LogError("Dialog tidak valid"); co_return; }
    Status("Memulai dialog bercabang...");
    dlg.StartDialog();
    co_await WaitForSeconds(0.8f);

    // Awal: belum punya kunci -> 2 pilihan aktif (Intip, Lari)
    const bool awalOk = dlg.HasChoices() && dlg.GetChoiceCount() == 2 &&
                        dlg.GetChoiceText(0) == "Intip ke dalam";
    Status("Pilih 1: Intip ke dalam -> memicu event horor & flag lihat_hantu");
    co_await WaitForSeconds(1.0f);
    dlg.Choose(0);
    co_await WaitForSeconds(1.2f);
    const bool intipOk = dlg.GetCurrentLabel() == "intip" &&
                         dlg.HasFlag("lihat_hantu") && gotScare;

    Status("Lanjut ke @ulang -> dapat flag punya_kunci, opsi terkunci terbuka");
    dlg.Choose(0); // Kembali ke pintu -> @ulang -> @pilih_lagi
    co_await WaitForSeconds(1.0f);
    const bool kunciTerbuka = dlg.HasFlag("punya_kunci") &&
                              dlg.GetChoiceCount() == 1 &&
                              dlg.GetChoiceText(0) == "Kunci pintunya rapat-rapat";

    Status("Pilih 1: Kunci pintunya rapat-rapat -> efek horor mereda");
    dlg.Choose(0);
    co_await WaitForSeconds(1.2f);
    dlg.Next(); // tutup dialog (@end)
    co_await WaitForSeconds(0.4f);

    Status("Selesai. N = scene berikutnya");
    if (awalOk && intipOk && kunciTerbuka && gotSafe && gotEnded && !dlg.IsTalking())
      Log("DIALOG_DEMO_OK");
    else
      LogError("DIALOG_DEMO_FAIL");
  }
};
)cpp"},
};

static IlmeeeScene AudioScene() {
  Builder b;
  SceneEntity &music = b.Add("Musik", PrimitiveKind::AudioSource, {0, 1.5f, 0});
  music.audio.enabled = true;
  music.audio.clip = "assets/audio/musicbox.wav";
  music.audio.loop = true;
  music.audio.spatial = false;
  music.audio.bus = (int)AudioBus::Music;
  b.Script(music, "AudioDemo");
  b.Script(music, "NextScene");
  b.Canvas("Audio realtime: pitch, filter, reverb");
  return b.scene;
}

static IlmeeeScene PostScene() {
  Builder b;
  SceneEntity &driver = b.Add("Director", PrimitiveKind::Cube, {0, -5, 0}, {0.1f, 0.1f, 0.1f});
  driver.visible = false;
  b.Script(driver, "PostDemo");
  b.Script(driver, "NextScene");
  b.Canvas("Post-process: desaturasi, grading, vignette, grain, CA, VHS");
  return b.scene;
}

static IlmeeeScene EnvScene() {
  Builder b;
  // Open courtyard without a Light object so SunSettings drives lighting.
  b.scene.entities.clear();
  b.id = 1;
  b.scene.backgroundColor = {0.42f, 0.62f, 0.88f, 1.0f};
  b.scene.sun.direction = glm::normalize(glm::vec3(0.55f, 0.85f, 0.30f));
  b.scene.sun.color = {1.0f, 0.96f, 0.88f};
  b.scene.sun.intensity = 1.1f;
  b.Add("Camera", PrimitiveKind::Camera, {0, 1.8f, 5.2f}).rotationEuler = {-7, 0, 0};
  b.Add("Ground", PrimitiveKind::Cube, {0, -0.05f, -4}, {18, 0.1f, 24}, {0.48f, 0.50f, 0.45f});
  for (int i = 0; i < 4; ++i) {
    const float z = -1.0f - 3.5f * (float)i;
    b.Add("PillarL", PrimitiveKind::Cube, {-2.6f, 1.5f, z}, {0.55f, 3.0f, 0.55f}, {0.78f, 0.76f, 0.72f});
    b.Add("PillarR", PrimitiveKind::Cube, {2.6f, 1.5f, z}, {0.55f, 3.0f, 0.55f}, {0.78f, 0.76f, 0.72f});
  }
  b.Add("Pedestal", PrimitiveKind::Cube, {0, 0.45f, -2.5f}, {1.2f, 0.9f, 1.2f}, {0.62f, 0.60f, 0.58f});
  b.Add("Orb", PrimitiveKind::Sphere, {0, 1.65f, -2.5f}, {1.1f, 1.1f, 1.1f}, {0.95f, 0.92f, 0.85f});
  SceneEntity &driver = b.Add("Director", PrimitiveKind::Cube, {0, -5, 0}, {0.1f, 0.1f, 0.1f});
  driver.visible = false;
  b.Script(driver, "EnvDemo");
  b.Script(driver, "NextScene");
  b.Canvas("Environment runtime: sun, background, fog, bloom, NPR");
  return b.scene;
}

static IlmeeeScene ParticlesScene() {
  Builder b;
  b.scene.backgroundColor = {0.04f, 0.05f, 0.07f, 1.0f};
  b.scene.fog.enabled = true;
  b.scene.fog.color = {0.05f, 0.06f, 0.08f};
  b.scene.fog.density = 0.06f;

  // Floating dust motes filling the corridor.
  SceneEntity &dust = b.Add("Debu", PrimitiveKind::Cube, {0, 1.6f, -1.5f}, {0.2f, 0.2f, 0.2f});
  dust.visible = false;
  ApplyParticlePreset(dust.particle, "dust");
  dust.particle.rate = 38.0f;
  dust.particle.sizeStart = 0.055f;
  dust.particle.sizeEnd = 0.065f;

  // Rising dark smoke column on the left side.
  SceneEntity &smoke = b.Add("Asap", PrimitiveKind::Cube, {-0.8f, 0.2f, -2.2f}, {0.2f, 0.2f, 0.2f});
  smoke.visible = false;
  ApplyParticlePreset(smoke.particle, "smoke");
  smoke.particle.rate = 26.0f;
  smoke.particle.colorStart = {0.42f, 0.42f, 0.46f, 0.55f};

  // Thin drifting floor mist across the corridor.
  SceneEntity &mist = b.Add("Kabut", PrimitiveKind::Cube, {0.2f, 0.35f, -2.5f}, {0.2f, 0.2f, 0.2f});
  mist.visible = false;
  ApplyParticlePreset(mist.particle, "mist");
  mist.particle.boxSize = {3.6f, 0.4f, 6.0f};
  mist.particle.colorStart = {0.75f, 0.80f, 0.86f, 0.26f};

  b.Script(dust, "ParticlesDemo");
  b.Script(dust, "NextScene");
  b.Canvas("Particle: debu, asap, kabut tipis");
  return b.scene;
}

static IlmeeeScene DialogScene() {
  Builder b;
  b.Canvas("Dialog bercabang: pilihan, flag kondisi, event horor");

  // Dialog Box + Text + Speaker + 4 Choice Buttons on the Canvas.
  const auto addUi = [&](const std::string &name, PrimitiveKind kind,
                         uint8_t anchor, float x, float y, float w, float h,
                         float fontSize, glm::vec4 bg) -> uint64_t {
    SceneEntity &e = b.Add(name, kind, {0, 0, 0});
    e.parent = b.canvas;
    e.uiAnchor = anchor;
    e.uiX = x;
    e.uiY = y;
    e.uiWidth = w;
    e.uiHeight = h;
    e.uiFontSize = fontSize;
    e.uiBackground = bg;
    e.uiVisible = false;
    return e.objectId;
  };
  // Anchor enum: 10 = StretchBottom, 2 = BottomLeft, 3 = BottomRight
  const uint64_t boxId = addUi("Dialog Box", PrimitiveKind::UiImage, 10, 40, 28,
                               1200, 175, 24, {0.05f, 0.06f, 0.10f, 0.88f});
  const uint64_t textId = addUi("Dialog Text", PrimitiveKind::UiText, 10, 64, 44,
                                1152, 140, 26, {0, 0, 0, 0});
  const uint64_t spkId = addUi("Dialog Name", PrimitiveKind::UiText, 2, 40, 212,
                               260, 44, 24, {0.20f, 0.30f, 0.50f, 0.92f});

  SceneEntity &door = b.Add("PintuHoror", PrimitiveKind::Cube, {0, 1.1f, -3.5f},
                            {1.3f, 2.2f, 0.15f}, {0.35f, 0.18f, 0.16f});
  door.dialog.enabled = true;
  door.dialog.trigger = DialogTrigger::ScriptOnly;
  door.dialog.charsPerSecond = 0.0f; // instant so demo choices appear crisply
  door.dialog.box = boxId;
  door.dialog.text = textId;
  door.dialog.speaker = spkId;
  for (int k = 0; k < kMaxDialogChoices; ++k) {
    door.dialog.choices[(size_t)k] =
        addUi("Dialog Choice " + std::to_string(k + 1), PrimitiveKind::UiButton,
              3, 40, 224.0f + (float)(kMaxDialogChoices - 1 - k) * 52.0f, 520,
              44, 22, {0.08f, 0.10f, 0.16f, 0.92f});
  }
  door.dialog.lines =
      ": Pintu ruang bawah tanah sedikit terbuka. Ada suara langkah di dalam.\n"
      "? Intip ke dalam -> @intip\n"
      "? [punya_kunci] Kunci pintunya rapat-rapat -> @kunci\n"
      "? Lari menjauh -> @end\n"
      "\n"
      "@intip\n"
      "! horor_kaget merah\n"
      "!set lihat_hantu\n"
      "Sosok Gelap: Kau melihatku...\n"
      "? Kembali ke pintu -> @ulang\n"
      "? Tutup mata -> @end\n"
      "\n"
      "@ulang\n"
      "!set punya_kunci\n"
      "-> @pilih_lagi\n"
      "\n"
      "@pilih_lagi\n"
      ": Kamu menemukan kunci tua di sakumu. Pintu masih berderit.\n"
      "? [punya_kunci] Kunci pintunya rapat-rapat -> @kunci\n"
      "? [!punya_kunci] Paksa tutup -> @end\n"
      "\n"
      "@kunci\n"
      "! horor_aman\n"
      ": Ceklek. Suara langkah itu berhenti tepat di balik pintu.\n"
      "-> @end\n";

  b.Script(door, "DialogDemo");
  b.Script(door, "NextScene");
  return b.scene;
}

int main(int argc, char **argv) {
  if (argc < 2 || argc > 3) return 2;
  const fs::path root = fs::absolute(argv[1]);
  const fs::path engine = ILMEEE_ENGINE_ROOT;
  const std::pair<const char *, IlmeeeScene (*)()> scenes[] = {
      {"audio", AudioScene},
      {"post", PostScene},
      {"env", EnvScene},
      {"particles", ParticlesScene},
      {"dialog", DialogScene},
  };
  const std::string start = argc > 2 ? argv[2] : scenes[0].first;
  fs::create_directories(root);
  if (!fs::is_empty(root)) { std::cerr << "Folder must be empty\n"; return 2; }

  WriteMusic(root / "assets/audio/musicbox.wav");
  Write(root / "game.json",
        R"({"name":"Horror Demo","startScene":"scenes/)" + start +
            R"(.ilmeeescene","window":{"width":960,"height":540}})");
  fs::create_directories(root / "scenes");
  for (const auto &[name, make] : scenes)
    if (!SaveScene((root / "scenes" / (std::string(name) + ".ilmeeescene")).string(), make())) return 1;
  fs::create_directories(root / "assets/shaders");
  fs::copy(engine / "assets/shaders/vulkan", root / "assets/shaders/vulkan", fs::copy_options::recursive);
  fs::create_directories(root / "assets/fonts");
  fs::copy_file(engine / "assets/fonts/MiSansLatin-Regular.ttf",
                root / "assets/fonts/MiSansLatin-Regular.ttf");

  auto options = DefaultScriptCompileOptions(root);
  options.sdkInclude = engine / "include";
  fs::create_directories(root / "lib");
  std::string list;
  for (const DemoScript &s : kScripts) {
    const std::string name = s.name, source = "assets/scripts/" + name + ".cpp";
    Write(root / "assets/scripts" / (name + ".hpp"),
          "#pragma once\n#include <core_engine/core/Component.hpp>\n" + std::string(s.code));
    Write(root / source, "#include \"" + name + ".hpp\"\n");
    const auto module = CompileNativeScript(options, source);
    if (!module.ok) { std::cerr << module.diagnostics; return 1; }
    const std::string library = "lib/" + name + module.library.extension().string();
    fs::copy_file(module.library, root / library);
    list += (list.empty() ? "" : ",") + ("{\"source\":\"" + source + "\",\"className\":\"" + name +
            "\",\"library\":\"" + library + "\"}");
  }
  Write(root / "native-scripts.json", "[" + list + "]");
  std::cout << root.string() << '\n';
}
