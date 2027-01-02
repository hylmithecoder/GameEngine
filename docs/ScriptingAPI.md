# Ilmeee Scripting API (C++ Native Script)

Script project adalah class C++ di `assets/scripts/` yang diturunkan dari
`Component`. Editor meng-compile tiap `.cpp` menjadi shared library dan
menjalankannya saat Play. Header SDK:

| Header | Isi |
|---|---|
| `core_engine/core/Component.hpp` | `Component`, `ScriptProperties` (include ini saja) |
| `core_engine/script/GameObject.hpp` | `Vec3`, `Transform`, `GameObject`, `GameObjectRef`, `ObjectRef<T>`, `AssetRef<T>`, `PrefabRef` |
| `core_engine/script/ScriptableObject.hpp` | `ScriptableObject`, `ILMEEE_SCRIPTABLE_OBJECT` (ikut ter-include lewat `Component.hpp`) |
| `core_engine/script/SceneObjects.hpp` | `AudioGameObject`, `VideoPlayerGameObject`, `LightGameObject`, `CameraGameObject`, `UiGameObject`, `UiTextGameObject`, `UiImageGameObject`, `UiButtonGameObject`, `TextGameObject`, `DialogGameObject`, `PhysicsGameObject`, `ColliderGameObject`, `CharacterGameObject` |

Versi API: `ilmeee::script::kApiVersion = 13`. Script yang di-compile untuk
versi lain ditolak, cukup tekan **Recompile**.

API 13 (01-01-2027): efek untuk game horor yang bisa di-fade saat game
berjalan. Lihat [Suara realtime](#suara-realtime-api-13),
[Post-process](#post-process-api-13),
[Environment runtime](#environment-runtime-api-13),
[ParticleGameObject](#particlegameobject-api-13), dan
[Dialog bercabang](#dialog-bercabang-api-13). Semua efek mati secara
default, jadi scene lama tidak berubah. Player Android perlu di-rebuild.

API 12 (01-01-2027): animasi dan ekspresi karakter langsung dari script
(`CharacterGameObject`) dan event `OnAnimationFinished`. Lihat
[CharacterGameObject](#charactergameobject-api-12). Player Android perlu
di-rebuild.

API 11 (25-12-2026): pindah scene (`LoadScene`, `ReloadScene`, `CurrentScene`)
dan cinematic (`PlayCinematic`, `StopCinematic`, `IsCinematicPlaying`). Lihat
[Scene dan cinematic](#scene-dan-cinematic-api-11). Player Android perlu
di-rebuild.

API 10 (14-12-2026): `GameObject::MoveAndSlide(delta)` (gerak NPC/musuh yang
tidak bisa menembus collider), bentuk collider `Mesh` (pakai polygon model
asli), dan centang **Collision** satu-klik di Inspector. `SetPosition` pada
karakter Movement Script kini berlaku sebagai teleport. Lihat
[Collision bawaan](#collision-bawaan-api-10).

API 9 (13-12-2026): pesan antar-script (`SendMessage`/`Broadcast`/`OnMessage`),
kursor (`SetCursorMode`), waktu (`SetTimeScale`/`PauseGame`/`QuitGame`),
`Raycast`/`LineCast`, PlayerPrefs (`Get/SetPref`, `DataPath`),
`GameObject::SetVisible`/`SetTint`, dan `UiGameObject::SetPosition`. Lihat
[Fitur game (API 9)](#fitur-game-api-9). Player Android perlu di-rebuild.

API 8 (22-11-2026): `Instantiate`/`Destroy`/`OnDestroy` dan `PrefabRef`
(lihat [Prefab](#prefab)); `AssetRef<T>::operator->` tidak pernah lagi
men-dereference null.

## Compiler script (Built-in Zig & Base Test Probe)

Editor dan `GameBuilder` menguji compiler C++ lewat **Base Test Program Probe**
(`ProbeScriptCompiler`) sebelum meng-compile skrip agar `.so`/`.dll` skrip
dijamin kompatibel ABI (`kApiVersion`, `kComponentAbi`, exception trampoline, dan
lifetime modul) dengan binary engine dan `IlmeeePlayer`:

- **Compiler tersedia & kompatibel**: jika `ILMEEE_SCRIPT_CXX`, compiler build
  host, Zig bawaan (`<app>/toolchain/zig/zig[.exe]`), atau compiler sistem
  lolos probe, hasilnya langsung dipakai dan di-cache di
  `~/.ilmeeeengine/cache/script-toolchain-probe.json`.
- **Zig built-in / auto-setup**: rilis desktop yang di-build dengan toolchain
  Zig (`libc++`) menyertakan Zig `0.16.0` langsung di `toolchain/zig/` (dibundel
  oleh workflow CI Linux & Windows). Bila folder bundel tidak ada di build dev
  `libc++`, `ResolveScriptToolchain` / `SetupZigToolchain` dapat mengunduh &
  memverifikasi SHA-256 arsip resmi Zig `0.16.0` secara otomatis ke
  `~/.ilmeeeengine/toolchains/zig/0.16.0/`.
- **Build lokal GCC (`libstdc++`)**: binary dev yang di-compile GCC mengharuskan
  compiler skrip ber-ABI `libstdc++` (mis. `g++`), karena Zig memakai `libc++`;
  probe mendeteksi ketidakcocokan ABI tersebut secara eksplisit.

## Kerangka script

```cpp
// assets/scripts/spherecontroller.hpp
#pragma once
#include <core_engine/core/Component.hpp>

class spherecontroller : public Component {
public:
    float speed = 3.0f;
    Vec3 tempat{0, 1, 0};
    GameObjectRef target;
    ObjectRef<AudioGameObject> musik;

    void DescribeProperties(ScriptProperties &properties) override;
    void Start() override;
    void Update(float deltaTime) override;
};
```

```cpp
// assets/scripts/spherecontroller.cpp
#include "spherecontroller.hpp"

void spherecontroller::DescribeProperties(ScriptProperties &properties) {
    properties.Field("Kecepatan", speed);
    properties.Field("Tempat", tempat);
    properties.Field("Tujuan", target);
    properties.Field("Musik", musik);
}

void spherecontroller::Start() {
    gameObject.SetPosition(tempat);
    if (musik.IsValid()) musik.Get().Play();
    Log("Mulai di " + gameObject.Name());
}

void spherecontroller::Update(float deltaTime) {
    if (IsKeyDown("W")) gameObject.Translate({0, 0, -speed * deltaTime});
}
```

## Component

| Anggota | Keterangan |
|---|---|
| `gameObject` | Object yang memasang script ini |
| `Awake()`, `Start()` | Dipanggil sekali saat Play dimulai |
| `Update(float deltaTime)` | Tiap frame selama Play (bukan saat Pause) |
| `OnEnable()`, `OnDisable()` | Saat script aktif / berhenti |
| `OnDestroy()` | Sekali, saat object-nya di-`Destroy` selama Play (bukan saat Stop) |
| `OnTriggerEnter(GameObject other)` | Saat mulai overlap dengan collider bertipe **Is Trigger** (dipanggil di kedua pihak) |
| `OnTriggerStay(GameObject other)` | Selama masih overlap dengan trigger |
| `OnTriggerExit(GameObject other)` | Saat keluar dari trigger |
| `OnCollisionEnter(GameObject other)` | Saat mulai bersentuhan antar collider solid (non-trigger) |
| `OnCollisionStay(GameObject other)` | Selama collider solid masih bersentuhan |
| `OnCollisionExit(GameObject other)` | Saat collider solid berpisah |
| `OnAnimationFinished(const std::string &clip)` | Klip animasi **tanpa loop** pada object ini selesai. Lihat [CharacterGameObject](#charactergameobject-api-12) |
| `DescribeProperties(ScriptProperties&)` | Daftar field yang tampil di Inspector |
| `Log(msg)` | Console > Output, awalan `[Script]` |
| `LogWarning(msg)` | Sama, dengan `[WARNING]` |
| `LogError(msg)` | Dengan `[ERROR]`, dan membuka Console di editor |
| `IsKeyDown(key)` | Selama tombol ditahan. **Semua tombol keyboard** (tidak peka huruf besar/kecil): `"A"`..`"Z"`, `"0"`..`"9"`, `"F1"`..`"F12"`, `"Space"`, `"Enter"`, `"Escape"`/`"Esc"`, `"Tab"`, `"Backspace"`, `"Shift"`/`"LeftShift"`/`"RightShift"`, `"Ctrl"`, `"Alt"`, `"Up"`/`"Down"`/`"Left"`/`"Right"`, `"Keypad0"`.., `"Minus"`, `"Equal"`, dst. Tombol mouse: `"Mouse0"` (kiri), `"Mouse1"` (kanan), `"Mouse2"` (tengah). `"Interact"` = E atau tombol UI Interact; W/A/S/D/Space juga mengikuti joystick layar |
| `IsKeyPressed(key)` | Hanya di frame pertama tombol ditekan (menu, dialog, interaksi). Menerima `std::string` juga, mis. field Inspector `toggleKey` |
| `Instantiate(prefab, pos, parent)` | Spawn salinan prefab, kembalikan root-nya (`GameObject`). Lihat [Prefab](#prefab) |
| `Destroy(obj)` | Hapus object + anak-anaknya di akhir frame (aman dipanggil di `Update`, juga untuk `gameObject` sendiri) |

`"E"` dan `"Interact"` sama: tombol E di keyboard, atau Button UI dengan
Action `Interact` (untuk Android). WASD ikut joystick UI.

## Coroutine (jeda tanpa memblok game)

Fungsi member yang mengembalikan `Coroutine` bisa berhenti sementara dengan
`co_await`, lalu lanjut di frame berikutnya / setelah waktu tertentu (mirip
`IEnumerator` + `yield return` di Unity, memakai coroutine C++20).

```cpp
class Lampu : public Component {
public:
    LightGameObject lampu;
    Coroutine Kedip() {
        for (int i = 0; i < 3; ++i) {
            lampu.SetIntensity(0);  co_await WaitForSeconds(0.5f);
            lampu.SetIntensity(5);  co_await WaitForSeconds(0.5f);
        }
        Log("selesai kedip");
    }
    Coroutine Intro() {
        Log("tunggu 2 detik...");
        co_await WaitForSeconds(2);
        co_await Kedip();                       // tunggu coroutine lain selesai
        co_await WaitUntil([this] { return IsKeyPressed("E"); });
        Log("E ditekan!");
    }
    void Start() override {
        lampu = gameObject.As<LightGameObject>();
        StartCoroutine(Intro());
    }
};
```

| API | Keterangan |
|---|---|
| `StartCoroutine(Fungsi())` | Jalan langsung sampai `co_await` pertama. Mengembalikan `CoroutineId` (0 kalau sudah selesai) |
| `StopCoroutine(id)` / `StopAllCoroutines()` | Hentikan. Aman dipanggil dari dalam coroutine (termasuk untuk dirinya sendiri) |
| `IsCoroutineRunning(id)` | `true` selama masih berjalan |
| `co_await WaitForSeconds(detik)` | Jeda dengan waktu game (deltaTime yang sama dengan `Update`) |
| `co_await WaitForNextFrame()` | Lanjut di frame berikutnya |
| `co_await WaitUntil(fungsi)` / `WaitWhile(fungsi)` | Dicek tiap frame; lanjut saat `true` / saat `false` |
| `co_await FungsiLain()` | Jalankan coroutine lain sampai selesai, lalu lanjut |
| `co_return;` | Selesai lebih awal |

Aturan:
- Coroutine maju sekali per frame, **setelah** `Update`. Coroutine yang dibuat
  di frame ini (termasuk dari `Start`) baru dilanjutkan frame berikutnya.
- Semua coroutine dihapus saat Play di-Stop (bersama component-nya).
- Pakai fungsi **member** (aman memakai `this`). Jangan jadikan lambda yang
  meng-capture sebagai coroutine: capture-nya hilang setelah `StartCoroutine`.
- Exception di dalam coroutine menghentikan script itu (pesan error muncul di
  Console), sama seperti exception di `Update`.

## Field Inspector (`ScriptProperties::Field`)

| Tipe C++ | Tampilan Inspector |
|---|---|
| `float` | DragFloat |
| `bool` | Checkbox |
| `std::string` | InputText (panjang bebas, maks. 65535 byte saat disimpan) |
| `Vec3` | DragFloat3 (X, Y, Z) |
| `GameObjectRef` | Pilihan object / drag dari Hierarchy |
| `ObjectRef<T>` | Sama seperti `GameObjectRef`, tapi `Get()` langsung bertipe `T` |
| `AssetRef<T>` | Pilihan file `.ilmeeeasset` (Data Asset) bertipe `T` / drag dari Explorer. Lihat [ScriptableObject](#scriptableobject-data-asset) |
| `PrefabRef` | Pilihan file `.ilmeeeprefab` / drag dari Explorer. Lihat [Prefab](#prefab) |
| `std::vector<T>` | List: tiap item pakai widget tipe `T`, tombol **X** (hapus), **+ Add** (salin item terakhir), **Clear** |

`T` di `std::vector<T>` boleh semua tipe di atas kecuali `std::vector` lagi
(list di dalam list tidak didukung). Maksimal 4096 item per list.

Nama field harus unik. Nilai default `float`/`Vec3` harus finite. Nilai dari
Inspector tersimpan di `.ilmeeescene` (Vec3 sejak format v1.10, `string` dan
`std::vector` sejak v1.14).

```cpp
class Spawner : public Component {
public:
    std::string judul = "Gelombang 1";
    std::vector<std::string> dialog{"Halo", "Siap?"};
    std::vector<Vec3> titik;
    std::vector<ObjectRef<AudioGameObject>> suara;

    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Judul", judul);
        p.Field("Dialog", dialog);
        p.Field("Titik Spawn", titik);
        p.Field("Suara", suara);
    }
    void Start() override {
        for (const auto &baris : dialog) Log(judul + ": " + baris);
        for (auto &s : suara) if (s.IsValid()) s.Get().Play();
    }
};
```

Tipe lain (mis. `int`) gagal compile dengan pesan *constraint not satisfied*
pada `Field`. Untuk menambah tipe baru di engine: tambah nilai di akhir
`ScriptValueType`, spesialisasi `ilmeee::script::FieldType<T>`, lalu
`ReadScalar`/`WriteScalar` (`NativeScripts.cpp`), widget Inspector, dan format
scene — `std::vector<T>` untuk tipe baru itu otomatis ikut jalan.

`Transform` tidak bisa jadi satu field. Kalau perlu, pakai tiga field
`Vec3` (posisi, rotasi, skala), lalu gabungkan:

```cpp
Vec3 pos, rot, skala{1, 1, 1};
// ...
gameObject.SetTransform({pos, rot, skala});
```

## ScriptableObject (Data Asset)

Data yang dipakai bareng banyak object, disimpan di file `.ilmeeeasset`,
bukan di object scene (padanan `ScriptableObject` di Unity). Contoh: data
karakter VN, item, stats musuh, konfigurasi level.

**1. Buat class-nya** di `assets/scripts/` (nama class = nama file, perlu
`.hpp` dan `.cpp` seperti script biasa):

```cpp
// assets/scripts/EnemyStats.hpp
#pragma once
#include <core_engine/core/Component.hpp>

class EnemyStats : public ScriptableObject {
    ILMEEE_SCRIPTABLE_OBJECT(EnemyStats)   // wajib, di awal body class
public:
    float maxHp = 100;
    std::string displayName = "Slime";
    std::vector<std::string> drops;
    AssetRef<EnemyStats> evolution;         // asset boleh menunjuk asset lain

    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Max HP", maxHp);
        p.Field("Nama", displayName);
        p.Field("Drop", drops);
        p.Field("Evolusi", evolution);
    }
    void OnLoad() override {}               // opsional, sekali per Play
    float HpAtLevel(int level) const { return maxHp * (1 + 0.1f * level); }
};
```

```cpp
// assets/scripts/EnemyStats.cpp
#include "EnemyStats.hpp"
```

**2. Buat asset-nya**: Explorer, klik kanan, lalu **Create > Data Asset >
EnemyStats**. Klik file `.ilmeeeasset` tersebut untuk mengedit field-nya di
Inspector (tersimpan otomatis setiap selesai edit). Satu class bisa punya
banyak asset, mis. `Slime.ilmeeeasset` dan `Goblin.ilmeeeasset`.

**3. Pakai dari component** lewat field `AssetRef<T>`:

```cpp
// assets/scripts/Enemy.hpp
#pragma once
#include <core_engine/core/Component.hpp>
#include "EnemyStats.hpp"

class Enemy : public Component {
public:
    AssetRef<EnemyStats> stats;
    float hp = 0;
    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Stats", stats);
    }
    void Start() override {
        const EnemyStats *s = stats.Get();      // null kalau kosong / salah
        if (!s) { LogWarning("Stats belum diisi"); return; }
        hp = s->maxHp;
        Log(s->displayName + " muncul, HP " + std::to_string(hp));
        if (stats->evolution.IsValid())
            Log("bisa berevolusi jadi " + stats->evolution->displayName);
    }
};
```

| API | Keterangan |
|---|---|
| `ScriptableObject` | Base class. Tanpa `gameObject`, `Update`, atau coroutine |
| `ILMEEE_SCRIPTABLE_OBJECT(Nama)` | Wajib. Nama harus sama dengan nama class/file (dicek saat compile) |
| `DescribeProperties(p)` | Sama seperti di Component; semua tipe field didukung |
| `OnLoad()` | Setelah nilai dari file diterapkan, sekali per sesi Play |
| `Log(msg)` | Ke Console > Output |
| `AssetRef<T>::Get()` | `const T*`, atau `nullptr` kalau kosong, file hilang, atau class-nya beda |
| `AssetRef<T>::IsValid()` | `Get() != nullptr` |
| `AssetRef<T>::operator->` | `stats->maxHp`. Kalau asset kosong/hilang/salah class: **tidak crash**, membaca nilai default `T` dan menulis satu `[ERROR]` per field ke Console. Tetap cek `IsValid()` kalau asset memang opsional |
| `AssetRef<T>::path`, `IsSet()` | Path relatif project yang tersimpan |

Aturan:
- **Read-only saat Play.** `Get()` mengembalikan `const T*`. Semua
  component yang menunjuk asset yang sama mendapat **instance yang sama**
  (di-load saat `Get()` pertama, dihapus saat Stop). Untuk state yang
  berubah (HP sekarang, dll.), salin ke field component seperti `hp` di atas.
  Perubahan di Inspector asset berlaku di Play berikutnya.
- Method yang dipanggil script lain harus **inline di header** (seperti
  `HpAtLevel` di atas): setiap script adalah shared library terpisah.
- `std::vector<AssetRef<T>>` didukung (mis. daftar item di toko).
- Inspector component hanya menawarkan asset dengan class yang cocok;
  drag asset dengan class lain ditolak.
- ScriptableObject tidak bisa dipasang sebagai component (tidak muncul di
  **Add Component**).
- Build Linux/Android ikut menyalin asset yang dipakai scene (termasuk
  asset yang ditunjuk asset lain) dan meng-compile class-nya.
- Format scene naik ke **v1.20** (tipe field Asset). Player Android lama
  menolak scene baru: rebuild player (`scripts/android/build-player.sh`),
  karena header SDK juga berubah.

## Prefab

Prefab (`.ilmeeeprefab`) adalah object + semua anaknya (komponen, script, nilai
field) yang disimpan ke file lalu di-spawn berkali-kali.

**Membuat:** klik kanan object di Hierarchy > **Create Prefab** (tersimpan di
`assets/prefabs/<Nama>.ilmeeeprefab`), atau drag object dari Hierarchy ke
folder di Explorer. Saat Play, menu ini nonaktif.

**Spawn di editor:** drag `.ilmeeeprefab` dari Explorer ke viewport (di titik
lantai), ke item Hierarchy (jadi anak item itu), atau ke node Scene (di root,
posisi asli prefab). Nama dibuat unik, bisa di-Undo.

**Spawn dari script:**

```cpp
class Spawner : public Component {
public:
    PrefabRef bullet;   // drag Bullet.ilmeeeprefab ke field ini
    float cooldown = 0;
    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Bullet", bullet);
    }
    void Update(float dt) override {
        cooldown -= dt;
        if (IsKeyPressed("Space") && cooldown <= 0) {
            cooldown = 0.3f;
            GameObject b = Instantiate(bullet, gameObject.GetPosition() + Vec3{0, 1, 0});
            if (!b.IsValid()) LogWarning("Bullet gagal di-spawn");
        }
    }
};

class Bullet : public Component {
public:
    float life = 2;
    void Update(float dt) override {
        gameObject.Translate({0, 0, 8 * dt});
        if ((life -= dt) <= 0) Destroy(gameObject);   // aman di Update
    }
    void OnTriggerEnter(GameObject) override { Destroy(gameObject); }
    void OnDestroy() override { Log("bullet hilang"); }
};
```

| API | Keterangan |
|---|---|
| `PrefabRef` | Field Inspector berisi path `.ilmeeeprefab`; `IsSet()` / `IsValid()`, `path` |
| `Instantiate(prefabRef, pos = {}, parent = {})` | Spawn salinan. `pos` = posisi dunia, atau lokal terhadap `parent` kalau `parent` valid. Kembalikan root baru; `IsValid()` false kalau gagal (log `[ERROR]` sekali per path) |
| `Instantiate("assets/prefabs/X.ilmeeeprefab", pos, parent)` | Sama, dengan path langsung (relatif project) |
| `Destroy(obj)` | Object + anak-anaknya hilang di **akhir frame**. Script-nya langsung mendapat `OnDisable` + `OnDestroy` dan berhenti di-`Update`. Memanggil dua kali aman |

Urutan lifecycle salinan: `Awake` + `OnEnable` langsung di dalam
`Instantiate`, `Start` di akhir frame itu, `Update` mulai frame berikutnya.

Aturan:
- **Unpacked (v1):** salinan tidak punya link ke file prefab. Mengubah
  prefab tidak mengubah salinan yang sudah ada di scene.
- Setiap salinan mendapat **objectId baru**. Referensi antar object di dalam
  prefab (field `GameObjectRef`/`ObjectRef`, termasuk item List) ikut
  menunjuk salinannya sendiri, jadi dua salinan tidak saling silang.
- Referensi ke object **di luar** prefab (mis. `Player`) disimpan apa adanya:
  valid lagi di scene yang punya object itu, invalid di scene lain. Editor
  menampilkan warning saat Create Prefab.
- Canvas/UI tidak ikut prefab. Komponen Dialog tetap menunjuk elemen UI
  scene (box/text/speaker) dengan id-nya.
- Di editor, **Stop** mengembalikan scene persis seperti sebelum Play: semua
  yang di-spawn dihapus, yang di-`Destroy` dikembalikan (id dan urutan sama).
- Build Linux/Android menyalin prefab yang ditunjuk field `PrefabRef` atau
  field `std::string` berisi path `.ilmeeeprefab` (beserta model, tekstur,
  script, data asset, dan prefab lain di dalamnya). Path yang hanya ditulis
  di kode C++ tidak terlacak: pakai field, atau centang **Include unused
  assets**.
- Header SDK berubah (API 8): player Android perlu di-rebuild.

## GameObject

Berlaku juga untuk semua object bertipe di bawah.

| Fungsi | Keterangan |
|---|---|
| `IsValid()` | Object masih ada di scene |
| `Id()`, `Name()` | Identitas dan nama di Hierarchy |
| `GetTransform()` / `SetTransform(Transform)` | `position`, `rotation` (euler, derajat), `scale` |
| `GetPosition()` / `SetPosition(Vec3)` | Posisi saja |
| `Translate(Vec3)` | Geser relatif dari posisi sekarang (menembus apa saja) |
| `MoveAndSlide(Vec3 delta)` | API 10: geser tapi **berhenti di collider solid** dan meluncur di sepanjang dinding; `true` bila tertahan. Untuk NPC/musuh |
| `Find(name)` | Cari object lain berdasarkan nama |
| `Is(ObjectKind)` | `Light`, `Camera`, `Audio`, `Video`, `Ui` (elemen Canvas), atau `Dialog`? |
| `As<T>()` | Pandangan bertipe, misalnya `As<AudioGameObject>()` |

Transform bersifat **local**, yaitu relatif ke parent. Untuk object di root,
nilainya sama dengan world.

`Vec3` mendukung `+`, `-`, dan `* float`.

API 9, berlaku untuk semua scene object (bukan elemen Canvas):

| Fungsi | Keterangan |
|---|---|
| `IsVisible()` / `SetVisible(bool)` | Sembunyikan mesh; tetap punya collider dan tetap di-update |
| `GetTint()` / `SetTint(Vec3)` | Pengali warna material, `{1,1,1}` = warna asli, maks. 8 |

## Fitur game (API 9)

Semua fungsi di bawah adalah method `Component` (dipanggil dari dalam script).

**Pesan antar-script** — tidak perlu lagi satu `GameManager` raksasa:

```cpp
// Enemy.cpp
void Enemy::Update(float) {
  if (SeesPlayer()) SendMessage(manager.Get(), "PlayerSpotted", Name());
}
// GameManager.cpp
void GameManager::OnMessage(const std::string &msg, const std::string &arg,
                            ilmeee::script::GameObject sender) {
  if (msg == "PlayerSpotted") alarm = true;
}
```

| Fungsi | Keterangan |
|---|---|
| `SendMessage(target, message, argument = "")` | Memanggil `OnMessage` di semua script object `target` **saat itu juga**; mengembalikan jumlah penerima |
| `Broadcast(message, argument = "")` | Sama, ke semua object ber-script (event bus) |
| `virtual OnMessage(message, argument, sender)` | Override untuk menerima |

**Kursor mouse**: `SetCursorMode(CursorMode::Locked)` untuk mouse-look
first-person (setiap gerakan mouse memutar kamera tanpa klik kanan),
`CursorMode::Hidden`, atau `CursorMode::Visible` (default, mis. saat membuka
menu yang perlu diklik). Di editor, **Esc** melepas kursor dan klik tab Game
mengunci lagi. Kembali ke Visible saat Stop.

**Waktu**: `SetTimeScale(float)` (0..10), `GetTimeScale()`, `PauseGame()` (=
time scale 0), `ResumeGame()`, `IsGamePaused()`. Saat 0, movement, physics,
animasi dan timer coroutine berhenti, tetapi `Update(dt)` tetap dipanggil
dengan `dt = 0`; pakai `UnscaledDeltaTime()` untuk menu/animasi UI.
`QuitGame()` menutup game hasil build (di editor: menghentikan Play).

**Raycast**: `Raycast(origin, direction, maxDistance, hit)` mengenai mesh
terlihat terdekat (melewati trigger, lampu/kamera, objek tersembunyi, dan
object ini sendiri beserta child-nya kecuali `ignoreSelf = false`).
`LineCast(from, to, hit)` untuk line-of-sight. `RaycastHit` berisi
`objectId`, `point`, `normal`, `distance`.

```cpp
ilmeee::script::RaycastHit hit;
const bool blocked = LineCast(eye, player.Get().GetPosition(), hit) &&
                     hit.objectId != player.Get().Id();
```

**PlayerPrefs**: `SetPref(key, value)`, `GetPref(key, fallback)`,
`HasPref`, `DeletePref`, `SetPrefFloat`/`GetPrefFloat`, `SavePrefs()`.
Otomatis disimpan saat game berhenti/Stop. `DataPath()` = folder tulis per
game (folder app-data SDL: Linux `~/.local/share/Ilmeee/<game>/`, macOS
`~/Library/Application Support/Ilmeee/<game>/`, Windows `%APPDATA%`, Android
penyimpanan internal app). Editor Play dan game hasil build memakai folder
yang sama (nama = nama folder project).

## Collision bawaan (API 10)

Setiap object 3D punya centang **Collision** di Inspector (di bawah
Visible/Tint). Centang = object jadi solid, tanpa perlu memilih komponen:

| Object | Bentuk otomatis |
|---|---|
| Model / polygon (glTF, FBX, PMX, mesh lain) | **Mesh**: segitiga model itu sendiri (dinding, rumah, pos ronda, pagar, tanah tidak rata) |
| Cube, sprite, object dengan Physics Body | **Box** sebesar mesh |
| Karakter: model ber-tulang yang berdiri tegak, atau object dengan Movement Script | **Capsule** seukuran badannya |

Capsule karakter diukur dari bentuk model yang tampil di scene. Lengan yang
terentang (T-pose/A-pose) tidak dihitung, jadi capsule-nya tidak melebar.
Karakter yang sudah terlanjur memakai collider Mesh bisa diganti lewat tombol
**Use Character Capsule** di Inspector. Tombol **Fit to Mesh** dan fungsi
`ColliderGameObject::FitToMesh()` memakai ukuran yang sama.

Model yang terdiri dari beberapa bagian (child) ikut dicentang semua.
Garis hijau di Scene view = collider; bentuk/ukuran bisa diubah di bagian
**Collider**. Collider **Mesh** akurat untuk object yang tidak digerakkan
physics (Static / Kinematic); jika object itu Dynamic atau Character, ia
memakai box di sekeliling mesh.

Yang tertahan oleh collider solid: player (Movement Script), Physics Body,
dan object yang digerakkan script dengan `MoveAndSlide`. `SetPosition` /
`Translate` tetap menembus (dipakai untuk teleport).

`MoveAndSlide(delta)` memakai collider object itu sendiri, atau capsule
seukuran mesh bila tidak punya. Gerakan dipecah menjadi langkah kecil
sehingga musuh yang cepat tidak bisa "loncat" menembus dinding tipis. Bila
`delta.y == 0` tinggi object dipertahankan (lantai/atap tidak mendorong).

### Contoh: sembunyi di pos ronda

Scene: model `Pos` dengan **Collision** dicentang (dinding jadi solid),
object `HideSpot` (cube kecil di dalam pos, Visible mati) dan `HideZone`
(cube di depan pintu dengan Collider **Is Trigger**).

```cpp
// PosRonda.hpp — dipasang di HideZone
#pragma once
#include <core_engine/core/Component.hpp>

class PosRonda : public Component {
public:
    GameObjectRef player, hideSpot;
    bool inZone = false, hiding = false;
    Vec3 outside;

    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Player", player);
        p.Field("Hide Spot", hideSpot);
    }
    void OnTriggerEnter(GameObject other) override {
        if (other.Id() == player.Get().Id()) inZone = true;
    }
    void OnTriggerExit(GameObject other) override {
        if (other.Id() == player.Get().Id()) inZone = false;
    }
    void Update(float) override {
        if (!IsKeyPressed("e")) return;
        if (!hiding && inZone) {
            outside = player.Get().GetPosition();
            player.Get().SetPosition(hideSpot.Get().GetPosition()); // teleport masuk
            hiding = true;
        } else if (hiding) {
            player.Get().SetPosition(outside); // keluar lagi
            hiding = false;
        } else {
            return;
        }
        Broadcast("PlayerHiding", hiding ? "1" : "0");
    }
};
```

```cpp
// Pocong.hpp — mengejar player, tapi tidak bisa menembus dinding pos
#pragma once
#include <cmath>
#include <core_engine/core/Component.hpp>

class Pocong : public Component {
public:
    GameObjectRef player;
    float speed = 2.0f;
    bool playerHiding = false;

    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Player", player);
        p.Field("Speed", speed);
    }
    void OnMessage(const std::string &msg, const std::string &arg,
                   GameObject) override {
        if (msg == "PlayerHiding") playerHiding = arg == "1";
    }
    void Update(float dt) override {
        const Vec3 me = gameObject.GetPosition();
        const Vec3 target = player.Get().GetPosition();
        Vec3 d = target - me;
        d.y = 0; // gerak datar: tinggi tetap
        const float dist = std::sqrt(d.x * d.x + d.z * d.z);
        if (dist > 0.01f)
            gameObject.MoveAndSlide(d * (speed * dt / dist)); // tertahan dinding

        // Jumpscare hanya bila player tidak sembunyi, dekat, dan terlihat.
        RaycastHit hit;
        const Vec3 eye{0, 1.5f, 0};
        const bool seen = !LineCast(me + eye, target + eye, hit) ||
                          hit.objectId == player.Get().Id();
        if (!playerHiding && dist < 1.2f && seen) Broadcast("Jumpscare");
    }
};
```

Saat player sembunyi, Pocong tetap mendekat tetapi tertahan dinding pos
(meluncur di sepanjang dinding) dan tidak memicu jumpscare. Kalau ingin
Pocong berhenti/berkeliaran saat player sembunyi, cek `playerHiding` sebelum
`MoveAndSlide`.

## Scene dan cinematic (API 11)

### Pindah scene

Satu project bisa punya banyak scene (`scenes/<nama>.ilmeeescene`). Di editor:
pilih atau buat scene dari daftar di atas **Hierarchy**, **File > Open Scene**,
atau klik dua kali file scene di Explorer. **Set as Start Scene** menentukan
scene pertama saat game dibuka (tersimpan di `.ilmeee/project.json`). Play
dimulai dari scene yang sedang dibuka; setelah Stop, scene itu kembali seperti
sebelum Play.

| Fungsi | Keterangan |
|---|---|
| `LoadScene("level2")` | Buka `scenes/level2.ilmeeescene` dengan fade hitam 0,4 detik. `false` kalau scene tidak ada |
| `LoadScene("level2", 0)` | Tanpa fade |
| `ReloadScene()` | Ulangi scene ini dari awal (mis. game over) |
| `CurrentScene()` | Path scene, mis. `"scenes/main.ilmeeescene"` |

Semua object dan script scene lama hilang saat pindah. Data yang perlu dibawa
disimpan dengan `SetPref` dan dibaca lagi dengan `GetPref` di scene berikutnya.
`SetTimeScale` dan `SetCursorMode` kembali ke bawaan.

```cpp
// Pintu ke scene lain: pasang di object dengan Collider "Is Trigger".
#pragma once
#include <core_engine/core/Component.hpp>

class Portal : public Component {
public:
    std::string scene = "level2";
    GameObjectRef player;

    void DescribeProperties(ScriptProperties &p) override {
        p.Field("Scene", scene);
        p.Field("Player", player);
    }
    void OnTriggerEnter(GameObject other) override {
        if (other == player.Get()) LoadScene(scene);
    }
};
```

Tanpa script: isi **Action** sebuah Button UI dengan `LoadScene:level2`,
`ReloadScene`, `PlayCinematic:intro`, atau `QuitGame` (ada di daftar
**Built-in actions**).

### Cinematic

**Windows > Cinematic** membuat cutscene di timeline, disimpan sebagai
`cinematics/<nama>.ilmeeecinematic`:

- **Camera shot**: arahkan Scene view, lalu **Add > Camera shot**. Tiap shot
  punya posisi awal dan akhir, ease, fov, roll, shake, **Glide in** (halus dari
  shot sebelumnya), dan **Look at** object (**Move along with it** ikut
  bergerak). Celah tanpa shot menampilkan kamera game.
- **Key** object: pindahkan object di Scene view, geser playhead, tekan Key.
- **Animation**, **Sound**, **Subtitle**, **Fade**, dan **Script event**. Suara
  dan animasi bisa di-drag dari Explorer ke timeline.
- Setting: mulai otomatis bersama scene, bisa di-skip (Space, Enter, atau
  tombol di layar), kunci gerak player, bar hitam, sembunyikan UI, dan **Next
  scene** yang dibuka saat selesai.

Preview di window itu tidak mengubah scene. Suara dan script event hanya jalan
di game: tekan **Play in Game**.

| Fungsi | Keterangan |
|---|---|
| `PlayCinematic("intro")` | Putar; menggantikan yang sedang jalan |
| `StopCinematic()` | Berhenti di sini |
| `StopCinematic(true)` | Lompat ke akhir (posisi akhir object, event, next scene) |
| `IsCinematicPlaying()` | Sedang memutar cinematic |

Semua script menerima `OnMessage("CinematicStarted", nama)`,
`OnMessage("CinematicEnded", nama)` (juga saat di-skip), dan event yang dibuat
di timeline.

## Object bertipe

Cara mendapatkannya:

```cpp
auto audio = target.Get().As<AudioGameObject>(); // dari GameObjectRef
auto video = gameObject.Find("Video Screen").As<VideoPlayerGameObject>();
ObjectRef<LightGameObject> lampu;                 // langsung sebagai field
```

`IsValid()` bernilai false kalau object tidak punya komponen tersebut, jadi
selalu cek dulu. Semua setter mengembalikan `bool`: `false` berarti nilainya
ditolak (bukan angka finite, di luar rentang, atau komponennya tidak ada).

### AudioGameObject

Untuk object Audio Source atau object apa pun yang punya komponen Audio Source.

| Fungsi | Keterangan |
|---|---|
| `Play()` | Mulai dari awal. Kalau dipanggil di `Start()`, menggantikan *Play On Start* |
| `Stop()` | Berhenti. Di `Start()`, mencegah *Play On Start* |
| `IsPlaying()` | Sedang terdengar |
| `Get/SetVolume(float)` | ≥ 0, langsung berlaku |
| `Get/SetClip(path)` | Path relatif project, berlaku di `Play()` berikutnya |
| `Get/SetLoop(bool)` | Berlaku di `Play()` berikutnya |
| `Get/SetSpatial(bool)` | 3D (ikut posisi kamera game) atau 2D |
| `Get/SetMinDistance`, `Get/SetMaxDistance` | Jarak redaman 3D |
| `IsEnabled()` / `SetEnabled(bool)` | Komponen nonaktif tidak bisa di-Play |

Ditambah efek dan fade di bawah ini.

### Suara realtime (API 13)

`AudioGameObject` (satu sumber suara) dan bus mixer (`GetAudioBus("Music")`)
punya fungsi yang sama:

```cpp
auto musik = gameObject.Find("Musik").As<AudioGameObject>();
musik.PitchTo(0.5f, 3);       // melambat dalam 3 detik
musik.SetLowPass(450, 3);     // terdengar seperti di bawah air
musik.SetReverb(0.35f, 3);
// ... nanti
musik.ClearEffects(1.5f);     // kembali normal

GetAudioBus("Music").VolumeTo(0, 2);   // semua musik
GetAudioBus("Master").SetLowPass(600, 1); // semua yang terdengar
```

| Fungsi | Keterangan |
|---|---|
| `SetPitch(x)`, `PitchTo(x, detik, easing)`, `GetPitch()` | Kecepatan dan nada sekaligus, 0..4. 1 = normal, 0.5 = setengah kecepatan, 0 = berhenti di tempat |
| `VolumeTo(x, detik, easing)` | 0..2 |
| `SetLowPass(hz, detik)`, `GetLowPass()` | Memotong nada di atas `hz`. 500 = bawah air / balik tembok, 20000 = mati |
| `SetHighPass(hz, detik)`, `GetHighPass()` | Memotong nada di bawah `hz`. 1000 = telepon, 20 = mati |
| `SetReverb(x, detik)`, `GetReverb()` | Gema 0..1 |
| `SetReverbSize(x, detik)` | 0 = kamar kecil, 1 = katedral |
| `ClearEffects(detik)` | Pitch, filter, dan gema kembali netral |
| `SetBus("Voice")` (hanya sumber) | `Music`, `Sfx` (default), `Voice`, `Ambience` |
| `SetVolume(x)`, `GetVolume()` | |

- `detik` boleh dikosongkan (langsung). `easing`: `Easing::Linear`,
  `EaseIn`, `EaseOut`, `EaseInOut` dari `AudioGameObject::Easing`.
- Panggilan baru pada efek yang sama mengambil alih dari nilai saat itu.
- Fade suara memakai waktu nyata: tetap berjalan saat `PauseGame()`.
- Urutannya: efek sumber → bus-nya → Master. Volume dan pitch dikalikan,
  filter yang paling kuat yang berlaku, gema ditambahkan. Suara video dan
  cinematic hanya lewat Master, dan pitch tidak berlaku untuk suara video.
- Perubahan terdengar sekitar 70 ms kemudian.
- Di editor: bagian **Effects** pada komponen Audio Source dan
  **Windows > Audio Mixer** untuk bus; keduanya tersimpan di scene (v1.25).
  Perubahan dari script dikembalikan saat Stop.

### Post-process (API 13)

`GetPostProcess()` mengubah efek layar scene (desaturasi, color grading,
vignette, film grain, aberasi kromatik, dan VHS/CRT) langsung atau lewat fade:

```cpp
auto post = GetPostProcess();
post.SetSaturation(0.25f, 2.0f, PostProcess::Easing::EaseInOut);
post.SetTemperature(-0.4f, 2.0f);
post.SetVignette(0.65f, 2.0f);
post.SetGrain(0.25f, 2.0f);
post.SetChromaticAberration(0.4f, 1.0f);
post.SetVhs(0.8f, 1.5f);
// ... nanti
post.ClearEffects(1.5f); // kembali netral
```

| Fungsi | Keterangan |
|---|---|
| `SetEnabled(bool)`, `IsEnabled()` | Matikan semua efek tanpa menghilangkan nilai slider |
| `SetSaturation(x, detik, easing)`, `SaturationTo(...)`, `GetSaturation()` | 0..2: 0 = hitam-putih, 1 = normal |
| `SetContrast(x, detik, easing)`, `GetContrast()` | 0..2: 1 = normal |
| `SetBrightness(x, detik, easing)`, `GetBrightness()` | -1..1: 0 = normal |
| `SetTemperature(x, detik, easing)`, `GetTemperature()` | -1..1: negatif dingin/biru, positif hangat/oranye |
| `SetTint(Vec3, detik, easing)`, `GetTint()` | Pengali warna RGB 0..2, `{1,1,1}` = normal |
| `SetVignette(x, detik, easing)`, `VignetteTo(...)`, `GetVignette()` | 0..1 bingkai gelap/berwarna di tepi layar |
| `SetVignetteSmoothness(x, detik, easing)`, `GetVignetteSmoothness()` | 0.05..1 kelembutan tepi vignette |
| `SetVignetteColor(Vec3, detik, easing)`, `GetVignetteColor()` | Warna vignette RGB 0..1 (`{0,0,0}` hitam, `{0.4,0,0}` merah luka) |
| `SetGrain(x, detik, easing)`, `GrainTo(...)`, `GetGrain()` | 0..1 film grain beranimasi |
| `SetGrainSize(x, detik, easing)`, `GetGrainSize()` | 0.5..4 ukuran butir grain |
| `SetChromaticAberration(x, detik, easing)`, `ChromaticAberrationTo(...)`, `GetChromaticAberration()` | 0..1 pemisahan RGB radial ke tepi |
| `SetVhs(x, detik, easing)`, `VhsTo(...)`, `GetVhs()` | 0..1 goyangan pita, garis tracking, chroma bleed, dan salju VHS |
| `SetScanlines(x, detik, easing)`, `GetScanlines()` | 0..1 garis horizontal CRT |
| `ClearEffects(detik, easing)` | Mengembalikan semua efek ke netral |

- Semua efek aktif di Game view, tab Game, player desktop, Android, dan VR;
  centang **Scene View** di panel **Lighting > Post Processing** untuk melihatnya
  saat mengedit.
- Saat semua efek netral (default), pass GPU dilewati sepenuhnya (0 biaya).
- Fade mengikuti waktu game (berhenti saat `PauseGame()`). Perubahan dari script
  dikembalikan saat Stop di editor.

### Environment runtime (API 13)

`GetEnvironment()` mengubah langit/background, matahari (`sun`), kabut (`fog`),
`bloom`, dan toon shading (`npr`) langsung atau lewat fade saat game berjalan.
`LightGameObject` juga punya `ColorTo`, `IntensityTo`, `RangeTo`, `SpotAngleTo`,
dan semua `GameObject` punya `TintTo`:

```cpp
auto env = GetEnvironment();
env.SetBackground({0.02f, 0.02f, 0.05f}, 3.0f);
env.SetSunDirection({-0.6f, 0.2f, 0.3f}, 4.0f); // melengkung mulus di bola satuan
env.SetSunColor({0.95f, 0.35f, 0.15f}, 3.0f);
env.SetSunIntensity(0.25f, 3.0f);

env.SetFogEnabled(true);
env.SetFogColor({0.06f, 0.07f, 0.09f}, 2.0f);
env.SetFogDensity(0.16f, 3.0f);

env.SetBloomEnabled(true);
env.SetBloomIntensity(1.6f, 2.0f);
env.SetBloomTint({1.0f, 0.3f, 0.25f}, 2.0f);

env.SetNprEnabled(true);
env.SetNprShadowColor({0.25f, 0.20f, 0.35f}, 2.0f);
env.SetNprRimStrength(1.2f, 2.0f);
env.SetNprOutlineWidth(3.0f, 2.0f);
```

| Bagian | Fungsi |
|---|---|
| Background | `GetBackground()`, `SetBackground(Vec3, detik, easing)`, `BackgroundTo(...)` |
| Sun | `Get/SetSunDirection` (interpolasi busur satuan), `Get/SetSunColor`, `Get/SetSunIntensity` (+ `...To`) |
| Fog | `Is/SetFogEnabled`, `Get/SetFogMode`, `Get/SetFogColor`, `Get/SetFogDensity`, `GetFogStart/End`, `SetFogRange(start, end, detik)`, `Is/SetHeightFogEnabled`, `Get/SetHeightFogDensity`, `Get/SetHeightFogBase`, `Get/SetHeightFogFalloff` |
| Bloom | `Is/SetBloomEnabled`, `Get/SetBloomThreshold`, `Get/SetBloomSoftKnee`, `Get/SetBloomIntensity`, `BloomIntensityTo`, `Get/SetBloomRadius`, `Get/SetBloomTint`, `Get/SetBloomIterations` |
| NPR (Toon) | `Is/SetNprEnabled`, `Get/SetNprBands`, `Get/SetNprSoftness`, `Get/SetNprShadowColor`, `Is/SetNprRimEnabled`, `Get/SetNprRimColor`, `Get/SetNprRimWidth`, `Get/SetNprRimStrength`, `Is/SetNprSpecularEnabled`, `Get/SetNprSpecularSize`, `Get/SetNprSpecularStrength`, `Is/SetNprOutlineEnabled`, `Get/SetNprOutlineColor`, `Get/SetNprOutlineWidth` |
| Light & Object | `LightGameObject::ColorTo`, `IntensityTo`, `RangeTo`, `SpotAngleTo`; `GameObject::TintTo` |

- Nilai boolean dan integer (`enabled`, `mode`, `bands`, `iterations`) langsung
  berpindah; nilai float dan warna di-fade halus mengikuti waktu game.
- Semua perubahan dari script dikembalikan saat Stop di editor.

### ParticleGameObject (API 13)

Object apa pun bisa membawa komponen **Particle Emitter** (debu, asap, kabut
tipis, abu). Di script, ambil dengan `gameObject.As<ParticleGameObject>()` atau
`ObjectRef<ParticleGameObject>`:

```cpp
auto kabut = gameObject.Find("KabutLantai").As<ParticleGameObject>();
kabut.Play();
kabut.RateTo(40.0f, 3.0f);        // kabut menebal dalam 3 detik
kabut.SetTurbulence(0.6f, 2.0f);
kabut.Emit(30);                   // semburan sesaat
// ...
kabut.Stop();                     // berhenti spawn, partikel lama memudar alami
```

| Fungsi | Keterangan |
|---|---|
| `IsEnabled()`, `SetEnabled(bool)` | Aktif/nonaktifkan komponen emitter |
| `Play()`, `Stop()`, `IsPlaying()` | Mulai/hentikan spawn partikel baru (partikel hidup tetap lanjut sampai habis) |
| `Emit(int count)` | Semburkan `count` partikel langsung (dibatasi `maxParticles`) |
| `Clear()` | Hapus semua partikel hidup seketika |
| `Get/SetRate(x, detik, easing)`, `RateTo(...)` | Laju spawn partikel per detik (0..500) |
| `Get/SetLifetime(x, detik, easing)` | Umur partikel dalam detik (0.1..30) |
| `Get/SetBoxSize(Vec3, detik, easing)` | Ukuran volume spawn |
| `Get/SetVelocity(Vec3, detik, easing)` | Arah & kecepatan dasar |
| `Get/SetGravity(x, detik, easing)` | Gravitasi / daya angkat vertikal |
| `Get/SetTurbulence(x, detik, easing)` | Goyang acak halus (debu & asap) |
| `GetSizeStart/End()`, `SetSize(start, end, detik, easing)` | Ukuran billboard awal dan akhir |
| `Get/SetColorStart(Vec3, detik, easing)`, `Get/SetColorEnd(...)` | Warna awal & akhir (alpha ikut terjaga; pakai `particle.colorStart` untuk fade RGBA) |
| `Get/SetSoftness(x, detik, easing)` | 0.05 butir tegas (debu) .. 1.0 kepulan lembut (asap/kabut) |
| `Is/SetAdditive(bool)` | `false` = alpha blend (asap/kabut), `true` = additive glow (debu/bara) |

- Partikel otomatis menyatu dengan scene fog dan depth buffer.
- Preset siap pakai di Inspector & MCP: `dust`, `smoke`, `mist`, `ash`.

### Dialog bercabang (API 13)

Komponen **Dialog** tetap mendukung skrip linear lama (`Nama: teks`,
`: narasi`, `# komentar`), ditambah perintah percabangan:

```text
: Pintu ruang bawah tanah sedikit terbuka.
? Intip ke dalam -> @intip
? [punya_kunci] Kunci pintunya rapat-rapat -> @kunci
? Lari menjauh -> @end

@intip
! horor_kaget
!set lihat_hantu
: Sepasang mata menatap balik dari kegelapan...
-> @end

@kunci
! putar_suara kunci
: Ceklek. Suara langkah itu berhenti tepat di balik pintu.
```

- `@label`: tujuan lompat (`@end` langsung menutup dialog).
- `? Teks -> @label` atau `? [flag] Teks -> @label` / `? [!flag] Teks -> @label`:
  menampilkan hingga 4 tombol pilihan di layar (klik/tap atau tombol angka
  `1`–`4`). Bila tombol pilihan belum di-link di Inspector, engine otomatis
  membuatkannya di atas kotak dialog.
- `-> @label`, `-> @end`, `-> [flag] @label`: lompat langsung / bersyarat.
- `!set flag`, `!clear flag`: mengatur flag selama sesi Play (dipakai bersama
  antar dialog dan bisa diakses script).
- `! nama_event argumen`: mengirim `OnMessage(nama_event, argumen, dialogObj)`
  ke script di scene. Pilihan yang diklik juga mengirim `OnMessage("DialogChoice", targetAtauTeks, dialogObj)` dan akhir dialog mengirim `OnMessage("DialogEnded", "", dialogObj)`.

Fungsi tambahan pada `DialogGameObject`:

| Fungsi | Keterangan |
|---|---|
| `HasChoices()`, `GetChoiceCount()` | Apakah dialog sedang menunggu pilihan & jumlah pilihan aktif (0..4) |
| `GetChoiceText(int index)` | Teks pilihan aktif ke-`index` |
| `Choose(int index)` | Memilih cabang ke-`index` dari script |
| `JumpTo(label)`, `GetCurrentLabel()` | Lompat ke `@label` (atau `"end"`) / membaca label saat ini |
| `SetFlag(flag)`, `ClearFlag(flag)`, `HasFlag(flag)` | Mengatur/membaca flag dialog (juga bisa lewat `SceneSettings().Set/Get("dialog.flag.<nama>")`) |

### Fade berdasarkan nama (API 13)

Semua pengaturan di atas juga punya nama, untuk kasus yang belum punya fungsi
sendiri:

```cpp
SceneSettings().Fade("audio.music.pitch", 0.6f, 2); // tingkat scene
SceneSettings().Fade("post.vignette", 0.7f, 2);     // post-process
SceneSettings().Fade("sun.intensity", 0.2f, 3);     // environment
object.GetSettings().Fade("audio.reverb", 0.5f, 1); // satu object
float d = SceneSettings().Get("audio.master.volume");
```

Nama object: `tint`, `light.color`, `light.intensity`, `light.range`,
`light.spotAngle` (khusus Light), `particle.*` (`enabled`, `playing`,
`prewarm`, `additive`, `rate`, `maxParticles`, `lifetime`, `lifetimeVariance`,
`boxSize`, `velocity`, `velocitySpread`, `gravity`, `turbulence`, `sizeStart`,
`sizeEnd`, `colorStart`, `colorEnd`, `softness`, `spin`), `audio.volume`, `audio.bus`, `audio.pitch`,
`audio.lowPass`, `audio.highPass`, `audio.reverb`, `audio.reverbSize`. Nama
scene: `background`, `sun.*` (`direction`, `color`, `intensity`), `fog.*`
(`enabled`, `mode`, `color`, `density`, `start`, `end`, `heightFog`,
`heightDensity`, `heightBase`, `heightFalloff`), `bloom.*` (`enabled`,
`sceneView`, `threshold`, `softKnee`, `intensity`, `radius`, `tint`,
`iterations`), `npr.*` (`enabled`, `bands`, `softness`, `shadowColor`, `rim`,
`rimColor`, `rimWidth`, `rimStrength`, `specular`, `specularSize`,
`specularStrength`, `outline`, `outlineColor`, `outlineWidth`),
`audio.<master|music|sfx|voice|ambience>.` diikuti `volume` atau nama efek
yang sama, serta `post.*` (`enabled`, `sceneView`, `saturation`, `contrast`,
`brightness`, `temperature`, `tint`, `vignette`, `vignetteSmoothness`,
`vignetteColor`, `grain`, `grainSize`, `chromaticAberration`, `vhs`,
`scanlines`). Nama yang salah mengembalikan `false` dan dicatat sekali di
Console. Tool MCP `list_settings` menampilkan semua nama, nilai, dan
rentangnya.

### VideoPlayerGameObject

| Fungsi | Keterangan |
|---|---|
| `Play()` | Mulai dari awal. Di `Start()`, menggantikan *Play On Start* |
| `Stop()` | Berhenti dan layar kosong |
| `IsPlaying()` | Sedang berjalan (false setelah selesai kalau tidak loop) |
| `Get/SetClip(path)` | Mengganti clip saat berjalan akan memuat ulang video |
| `Get/SetLoop(bool)` | Sama, memuat ulang |
| `Get/SetVolume(float)` | Volume suara video |
| `Get/SetUnlit(bool)` | Terang penuh, atau ikut pencahayaan |
| `IsEnabled()` / `SetEnabled(bool)` | |

Pause/Seek per object belum ada. Pause global ikut tombol Pause editor.

### LightGameObject

| Fungsi | Keterangan |
|---|---|
| `Get/SetColor(Vec3)` | RGB 0..1 |
| `Get/SetIntensity(float)` | ≥ 0 |
| `Get/SetRange(float)` | Point / Spot |
| `Get/SetSpotAngle(float)` | Derajat, 0..179 |
| `GetType()` / `SetType(LightGameObject::Type)` | `Directional`, `Point`, `Spot` |

### CameraGameObject

| Fungsi | Keterangan |
|---|---|
| `IsOrthographic()` / `SetOrthographic(bool)` | Perspective atau Orthographic |
| `Get/SetFov(float)` | Derajat, 1..179 |
| `Get/SetOrthoSize(float)` | Setengah tinggi view orthographic |
| `Get/SetNear`, `Get/SetFar` | Clip plane |

### UiGameObject

Elemen Canvas (Text, Image, Button, Joystick). Dapatkan dengan field
`ObjectRef<UiGameObject>` (dropdown Inspector juga menampilkan elemen UI di
bagian **UI**), atau `gameObject.Find("Text 1").As<UiGameObject>()`.

| Fungsi | Keterangan |
|---|---|
| `Get/SetText(text)` | Teks Text/Button |
| `Get/SetImage(path)` | Gambar elemen Image atau sprite Button, path relatif project |
| `Get/SetAction(action)` | Action Button |
| `IsVisible()` / `SetVisible(bool)`, `Show()`, `Hide()` | Elemen tersembunyi tidak digambar dan tidak bisa diklik |
| `GetPosition()` / `SetPosition(Vec3)` / `SetPosition(x, y)` / `Translate(Vec3)` | `x`, `y` dalam pixel referensi dari anchor (`z` diabaikan) |
| `Get/SetSize(Vec3)` | `x` = lebar, `y` = tinggi |
| `Get/SetFontSize(float)` | 1..512 |
| `Get/SetColor(Vec3)`, `Get/SetAlpha(float)` | Warna teks / tint Image / knob joystick |
| `Get/SetBackground(Vec3)`, `Get/SetBackgroundAlpha(float)` | Warna latar |
| `WasClicked()` | Diklik / di-tap sejak `Update()` sebelumnya. Berlaku untuk semua jenis elemen, bukan hanya Button |

Semua perubahan UI dari script (dan dari Dialog) dikembalikan saat **Stop**.
Centang **Visible** di Inspector elemen UI untuk kondisi awalnya; di editor
elemen tersembunyi tampil samar dan diberi tanda `[hidden]` di Hierarchy.
Teks Text sekarang otomatis turun baris (word wrap) sesuai lebar elemen.

### Custom script pada UI

Pilih elemen Text, Image, atau Button di Canvas, lalu **Inspector > Add
Component** untuk menempelkan script C++ yang sudah dikompilasi. `gameObject`
di script itu menunjuk langsung ke elemen UI-nya; `Awake`, `Start`, `Update`,
dan enable/disable dijalankan seperti script pada objek 3D. Binding dan field
Inspector disimpan di scene serta ikut Build Linux/Android.

`UiTextGameObject`, `UiImageGameObject`, dan `UiButtonGameObject` mewarisi API
`UiGameObject`, tetapi `IsValid()` juga memeriksa jenis elemen yang benar.
Gunakan `ObjectRef<...>` untuk target dan drag elemen Hierarchy atau pilih
dropdown di Inspector. `WasClicked()` diperiksa di `Update()`, bukan `Start()`.

```cpp
// Tempelkan script ini pada Button UI. Pilih label dunia pada field title.
#include <core_engine/core/Component.hpp>
class ChangeTitle : public Component {
public:
    ObjectRef<TextGameObject> title;
    void DescribeProperties(ScriptProperties &p) override {
        p.Field("title", title);
    }
    void Start() override {
        gameObject.As<UiButtonGameObject>().SetText("Bicara");
    }
    void Update(float) override {
        if (gameObject.As<UiButtonGameObject>().WasClicked() && title.IsValid())
            title.Get().SetText("Halo, selamat datang!");
    }
};
```

### TextGameObject — Text di dunia 3D

Hierarchy: klik kanan **Scene > Create > Text (3D)**, atau **Create Child >
Text (3D)** pada objek karakter. Ini bukan Canvas: posisi/rotasi/skala memakai
unit dunia dan parent transform. Glyph berupa bidang XY menghadap lokal +Z,
memakai depth test sehingga tertutup benda di depannya. Atur Content,
Font size, Color, Alignment dan Visible di Inspector. Teks beberapa baris
didukung dengan newline. Undo/Redo, save/reopen, dan ekspor didukung.

Script: `gameObject.As<TextGameObject>()`,
`gameObject.Find("Text (3D)").As<TextGameObject>()`, atau
`ObjectRef<TextGameObject>`. API-nya: `Get/SetText`, `Get/SetFontSize` (tinggi
baris dalam unit dunia, 0.001..100), `Get/SetColor`, `Get/SetAlpha`,
`Get/SetAlignment(TextGameObject::Alignment::Left/Center/Right)`,
`IsVisible`, `SetVisible`, `Show`, `Hide`, dan transform GameObject biasa.
Perubahan Text saat Play dikembalikan saat Stop.

Font bawaan MiSans Latin ikut paket game (fallback embedded bila tidak ada).
Ini text surface tanpa ekstrusi, bukan mesh huruf tebal, rich text, atau
billboard otomatis. Konten render dibatasi 16 KiB per objek.

### DialogGameObject

Object yang punya komponen **Dialog** (lihat di bawah).

| Fungsi | Keterangan |
|---|---|
| `StartDialog()` | Buka dialog dari baris pertama. `false` kalau dialog lain sedang terbuka, tidak ada baris, atau komponen nonaktif |
| `Next()` | Selesaikan baris yang sedang diketik, atau lanjut ke baris berikutnya (menutup di akhir) |
| `StopDialog()` | Tutup dialog object ini |
| `IsTalking()` | Dialog object ini sedang terbuka |
| `GetLineIndex()` | Baris ke berapa (mulai 0), `-1` kalau tertutup |
| `GetSpeaker()`, `GetLine()` | Nama dan teks lengkap baris sekarang |
| `Get/SetScript(text)` | Isi dialog (format sama dengan Inspector), dipakai di `StartDialog()` berikutnya. **Dialog File** di Inspector lebih diutamakan |
| `IsEnabled()` / `SetEnabled(bool)` | |
| `Get/SetRange(float)` | Jarak interaksi |
| `Get/SetSpeed(float)` | Huruf per detik, 0 = langsung tampil |

### PhysicsGameObject

Object yang punya komponen **Physics Body** (atau karakter dengan **Movement Script** untuk mengecek `IsGrounded()`).

| Fungsi | Keterangan |
|---|---|
| `IsEnabled()` / `SetEnabled(bool)` | Aktif/nonaktifkan Physics Body |
| `Get/SetUseGravity(bool)` | Gravitasi aktif atau tidak |
| `IsKinematic()` / `SetKinematic(bool)` | Kinematic (digerakkan script, mendorong objek lain) atau Dynamic |
| `Get/SetMass(float)` | Massa (kg, > 0..100000) |
| `Get/SetDrag(float)` | Redaman kecepatan (0..1000) |
| `Get/SetGravityY(float)` | Percepatan gravitasi sumbu Y (-1000..1000) |
| `Get/SetVelocity(Vec3)` | Kecepatan linear (m/s) |
| `AddImpulse(Vec3)` | Dorongan instan (`impulse / mass`) pada body Dynamic |
| `AddForce(Vec3)` | Gaya kontinu (`force / mass * dt`) untuk step physics berikutnya |
| `IsGrounded()` | `true` bila objek berpijak di atas collider solid |

### ColliderGameObject

Object yang punya komponen **Collider** (Box, Sphere, Capsule, Mesh, atau Trigger).

| Fungsi | Keterangan |
|---|---|
| `IsEnabled()` / `SetEnabled(bool)` | Aktif/nonaktifkan Collider |
| `IsTrigger()` / `SetTrigger(bool)` | Sensor overlap (`true`) atau penghalang solid (`false`) |
| `GetShape()` / `SetShape(ColliderGameObject::Shape)` | `Box`, `Sphere`, `Capsule`, `Mesh` (API 10, polygon model) |
| `Get/SetCenter(Vec3)` | Offset pusat collider di ruang lokal |
| `Get/SetSize(Vec3)` | Ukuran penuh Box |
| `Get/SetRadius(float)` | Jari-jari Sphere / Capsule |
| `Get/SetHeight(float)` | Tinggi total Capsule |
| `Get/SetFriction(float)` | Gesekan (0..1) |
| `Get/SetBounciness(float)` | Pantulan (0..1) |
| `FitToMesh()` | Sesuaikan ukuran collider dengan batas mesh lokal |

### CharacterGameObject (API 12)

Untuk model yang punya tulang dan/atau blend shape: PMX, glTF/GLB, VRM. Wajah
dan tubuh adalah dua layer terpisah, jadi karakter bisa berjalan sambil
ekspresinya berubah.

```cpp
class Ketakutan : public Component {
public:
    ObjectRef<CharacterGameObject> wise;
    void DescribeProperties(ScriptProperties &p) override { p.Field("Wise", wise); }
    void Start() override { StartCoroutine(Adegan()); }
    Coroutine Adegan() {
        if (!wise.IsValid()) co_return;
        auto c = wise.Get();
        c.PlayAnimation("walk");            // assets/animations/walk.*
        co_await WaitForSeconds(2);
        c.SetExpression("takut", 0.4f);     // tubuh tetap berjalan
        co_await WaitForSeconds(1);
        c.CrossFade("fall", 0.3f, false);   // sekali saja, tanpa loop
        co_await WaitWhile([c] { return c.IsPlaying(); });
        c.Stop();                           // kembali ke komponen Animation
    }
};
```

**Wajah: blend shape (morph)**

| Fungsi | Keterangan |
|---|---|
| `ListBlendShapes()` | Semua nama blend shape model (`std::vector<std::string>`) |
| `GetBlendShape(nama)` | Bobot yang tampil sekarang; 0 kalau tidak ada |
| `SetBlendShape(nama, bobot)` | Langsung. Bobot 0..1 |
| `BlendShapeTo(nama, bobot, durasi, easing)` | Halus, mulai dari bobot sekarang. Default `Easing::EaseInOut` |

Nama morph PMX memakai nama aslinya (Jepang), mis. `"びっくり"` (mata
terbelalak) atau `"まばたき"` (kedip). Nama Inggris dari file juga diterima
selama tidak ganda. Panel **Character** menampilkan arti nama MMD yang umum.
Easing: `CharacterGameObject::Easing::Linear`, `EaseIn`, `EaseOut`, `EaseInOut`.

**Wajah: preset ekspresi**

| Fungsi | Keterangan |
|---|---|
| `SetExpression(nama, durasi = 0.25, easing)` | Berpindah ke preset yang menggabungkan beberapa morph. Morph preset sebelumnya yang tidak dipakai preset baru ikut kembali |
| `ClearExpression(durasi = 0.25, easing)` | Semua blend shape kembali ke wajah awal yang tersimpan di scene |
| `GetExpression()` | Preset terakhir, `""` kalau tidak ada |
| `ListExpressions()` | Nama semua preset object ini |

Preset disimpan di file `.ilmeeeexpressions` (JSON, default di
`assets/expressions/`) dan bisa dipakai bersama oleh beberapa object. Morph
yang hanya diatur lewat `SetBlendShape`/`BlendShapeTo` (kedip, gerak bibir)
tidak diubah oleh `SetExpression`.

**Tubuh: klip animasi**

| Fungsi | Keterangan |
|---|---|
| `PlayAnimation(klip, loop = true)` | Langsung mulai |
| `CrossFade(klip, durasi = 0.25, loop = true)` | Berpindah halus dari pose sekarang |
| `Stop(durasi = 0.25)` | Kembali halus ke komponen Animation object itu (klip, controller Idle/Walk/Run, atau pose diam) |
| `IsPlaying()` | `false` setelah klip tanpa loop selesai |
| `GetAnimation()` | Nama klip seperti yang diberikan, atau klip komponen Animation |
| `GetAnimationTime()`, `GetAnimationLength()` | Detik |
| `Get/SetAnimationSpeed(float)` | 1 = normal, 0 = beku, maksimal 10 |

- `klip` = nama di `assets/animations/` (`"walk"`) atau path `.ilmeeeanim` /
  `.vmd` relatif project. Klip harus punya bone dengan nama yang sama.
- Klip tanpa loop menahan frame terakhir, lalu `OnAnimationFinished(klip)`
  dipanggil di script **pada object karakter itu**. Script di object lain
  memakai `co_await WaitWhile(...)` seperti contoh di atas.
- Memanggil `PlayAnimation`/`CrossFade` untuk klip yang sedang berjalan tidak
  mengulangnya dari awal, jadi aman dipanggil di `Update`.
- Cinematic yang menggerakkan karakter yang sama mengambil alih tubuhnya.
- Fungsi yang mengembalikan `false` (nama tidak ada, klip tidak cocok) menulis
  alasannya sekali ke Console. Semua perubahan hilang saat Play di-Stop.
- Morph VMD dan morph material PMX (mis. rona pipi) belum didukung.
- Build game: kalau ada script yang memanggil `PlayAnimation`/`CrossFade`, semua
  klip di `assets/animations/` ikut, ditambah path klip yang tertulis di kode.

**Editor: Windows > Character**, lalu pilih karakter di scene.

- **Expressions**: *Create Presets for This Model* membuat file preset; untuk
  model dengan nama morph MMD standar langsung berisi netral, senang, sedih,
  marah, takut, dan kaget. Klik preset untuk mencoba perpindahannya dengan
  durasi dan easing, *Save Face As* menyimpan wajah yang tampil sebagai preset,
  dan ikon di samping tiap preset untuk menimpa atau menghapusnya.
- **Body Animation**: pilih klip dari `assets/animations/`, lalu coba *Play*,
  *CrossFade*, dan *Stop* langsung di viewport.
- **Blend Shapes**: slider tiap morph (ada filter; klik nama untuk menyalinnya),
  *Reset Face*, dan *Use as Starting Face* untuk menyimpan wajah awal ke scene.

Semuanya hanya preview sampai disimpan; *End Preview*, memilih object lain, atau
Play mengembalikan karakter ke keadaan semula.

Contoh lengkap (karakter berjalan lalu takut): `test/MakeCharacterPreview.cpp`.

## Komponen Dialog (bawaan engine)

Tambahkan lewat **Add Component > Dialog** pada karakter (object apa pun).
Tidak perlu script sama sekali.

| Field | Keterangan |
|---|---|
| Trigger | `Interact` (dekati lalu tekan E / Enter / Button `Interact`), `On Start` (langsung saat Play), `Script Only` (hanya `StartDialog()`) |
| Range | Jarak ke player. Player = object pertama yang punya Movement Script; kalau tidak ada, kamera game |
| Dialog Box | Elemen UI yang muncul selama dialog (panel) |
| Text | Elemen UI yang menerima baris dialog (efek mengetik) |
| Speaker Name | Opsional, menerima nama pembicara; disembunyikan untuk narasi |
| Prompt | Opsional, petunjuk ("[E] Talk") yang muncul saat player dalam jangkauan |
| Lines / Dialog File | Isi dialog langsung di Inspector, atau file teks di project (drag dari Explorer) |
| Typing Speed | Huruf per detik, 0 = langsung |
| Repeatable | Bisa diajak bicara lagi setelah selesai |
| Freeze Player | Movement (WASD/joystick) diabaikan selama dialog; kamera tetap bisa digerakkan |

Tombol **Create Dialog UI** membuat elemen Box / Text / Name yang belum ada
di Canvas, plus **Talk Button** (Button dengan Action `Interact`) sebagai
Prompt, dan langsung menghubungkannya. Banyak karakter boleh
memakai elemen UI yang sama. Saat Play dimulai semua elemen itu
disembunyikan, lalu ditampilkan saat dialog dibuka.

Format dialog, satu baris per kalimat:

```text
# komentar dan baris kosong diabaikan
Sakura: Halo! Kamu murid baru ya?
Iya, salam kenal.
: Angin sore berhembus pelan.
Sakura: Ayo ke kelas.\nNanti telat!
```

- `Nama: teks` → pembicara `Nama` (maks. 40 byte sebelum `: `, jadi
  `Jam 10:30` tetap dianggap teks).
- Tanpa nama → pembicara = nama object pemilik komponen.
- `: teks` → narasi, Speaker Name disembunyikan.
- `\n` → pindah baris di dalam satu kalimat.

### Tombol trigger (Interact)

Ada tiga cara memulai dialog dengan Trigger `Interact`, semuanya hanya saat
player dalam Range:

1. Tombol **E** atau **Enter** di keyboard.
2. Button UI dengan **Action** `Interact` (pilih dari dropdown *Built-in
   actions* di Inspector Button). Ini yang dipakai di HP.
3. Paling rapi: pilih Button `Interact` itu sebagai **Prompt** di komponen
   Dialog. Button-nya otomatis hanya muncul saat player dekat karakter, dan
   bisa diklik / di-tap / diganti tombol E.

Button bisa memakai **sprite** sendiri: drag gambar dari Explorer ke field
**Sprite** di Inspector, ke baris Button di Hierarchy, atau ke Button di
canvas Scene. Sprite menggantikan warna Background, teks tetap digambar di
atasnya (kosongkan Text kalau gambarnya sudah bertulisan), dan sprite jadi
lebih gelap saat ditekan. Script: `UiGameObject::SetImage(path)`.

Saat dialog terbuka: E / Enter, atau klik/tap Dialog Box / Text, akan
menyelesaikan ketikan, lalu lanjut ke baris berikutnya. Hanya satu dialog
yang terbuka dalam satu waktu.

## Contoh

```cpp
// Naikkan volume musik saat Space ditekan, dan lampu berkedip.
void Demo::Update(float dt) {
    waktu += dt;
    auto bgm = musik.Get();
    if (IsKeyDown("Space") && bgm.IsValid())
        bgm.SetVolume(std::min(1.0f, bgm.GetVolume() + dt));

    if (auto l = lampu.Get(); l.IsValid())
        l.SetIntensity(1.0f + 0.5f * std::sin(waktu * 4.0f));
}
```

```cpp
// Putar video sekali, lalu log saat selesai.
void Intro::Start() {
    layar = gameObject.Find("Video Screen").As<VideoPlayerGameObject>();
    if (!layar.IsValid()) { LogError("Video Screen tidak ditemukan"); return; }
    layar.SetLoop(false);
    layar.Play();
}
void Intro::Update(float) {
    if (!selesai && layar.IsValid() && !layar.IsPlaying()) {
        selesai = true;
        Log("Intro selesai");
    }
}
```

`IsPlaying()` sudah true sejak `Play()` dipanggil (atau sejak awal untuk
*Play On Start*), walaupun clip baru dibuka di frame berikutnya. Jadi pola di
atas aman. Kalau clip gagal dibuka, nilainya false dan error-nya muncul di
Console.

```cpp
// Ganti potret karakter sesuai pembicara, dan beri hadiah setelah dialog.
class Potret : public Component {
public:
    ObjectRef<DialogGameObject> npc;
    ObjectRef<UiGameObject> wajah;   // elemen Image
    bool selesai = false;
    void DescribeProperties(ScriptProperties &p) override {
        p.Field("NPC", npc);
        p.Field("Wajah", wajah);
    }
    void Update(float) override {
        auto d = npc.Get();
        auto w = wajah.Get();
        if (!d.IsValid() || !w.IsValid()) return;
        w.SetVisible(d.IsTalking());
        if (d.IsTalking())
            w.SetImage(d.GetSpeaker() == "Sakura" ? "assets/ui/sakura.png"
                                                  : "assets/ui/player.png");
        if (!selesai && wasTalking && !d.IsTalking()) {
            selesai = true; // dialog baru saja ditutup
            Log("Dapat hadiah!");
        }
        wasTalking = d.IsTalking();
    }
private:
    bool wasTalking = false;
};
```

```cpp
// Tombol UI biasa (Text pun bisa) dan tombol keyboard satu kali tekan.
void Menu::Update(float) {
    if (tombolMulai.Get().WasClicked()) tombolMulai.Get().Hide();
    if (IsKeyPressed("Enter")) Log("Enter ditekan sekali");
}
```

## Nama terlarang

Nama class script tidak boleh berupa keyword C++ atau nama SDK:
`Component`, `Vec3`, `Transform`, `GameObject`, `GameObjectRef`,
`ObjectRef`, `AudioGameObject`, `VideoPlayerGameObject`, `LightGameObject`,
`CameraGameObject`, `UiGameObject`, `DialogGameObject`, `PhysicsGameObject`,
`ColliderGameObject`, `CharacterGameObject`, `ScriptProperties`.

Alias pendek (`Vec3`, `AudioGameObject`, ...) hanya ada saat compile script
(`-DILMEEE_SCRIPT_BUILD`). Di kode engine, pakai `ilmeee::script::...`.

## MCP

Server MCP editor punya tool `list_ui_elements`, `set_ui_element`,
`get_dialog`, `set_dialog` (tambah/ubah komponen Dialog, `createUi: true`
untuk membuat UI-nya) dan `start_dialog` (saat Play, untuk testing). Elemen UI
dirujuk dengan namanya, mis. `{"index": 7, "lines": "Sakura: Halo!",
"createUi": true}` lalu `save_scene`.

Spring bone (physics rambut/dada/rok, model PMX): `get_spring_bones` dan
`set_spring_bones`. `{"index": 12, "auto": true}` mendeteksi bone dari nama
dan menambah collider kepala/dada/paha; field lain (`enabled`, `wind`,
`chains`, `colliders`) menimpa. Jalan saat Play, lalu `save_scene`.
`set_animation` memasang clip (`.ilmeeeanim`/`.vmd`) atau controller ke model
PMX, mis. `{"index": 12, "clip": "assets/animations/PhysicsDemo.ilmeeeanim"}`.

Karakter anime 3D: `list_character_catalog` (preset, morph, part, warna) lalu
`generate_character`, mis. `{"name": "Mina", "preset": "heroine_school",
"colors": {"hairRoot": "#3050C0"}, "face": {"eye_size": 0.4}}`. Lihat hasilnya
dengan `spectate_world {"target": index}`, perhalus dengan `edit_character`
(hanya field yang diberikan yang berubah; script, komponen dan animasi tetap),
baca recipe dengan `get_character_recipe`, lalu `save_scene`. Undo tidak
mengembalikan file hasil bake.

Supaya karakter mengikuti referensi: `set_character_reference {"index": i, "model": "ref.vrm"}`
(atau `"images": {"front": "depan.png"}` + `"faceCrop": [x, y, w, h]`), lalu ulangi
`compare_character_reference {"index": i}` dan `edit_character` sampai mirip. Isi gambar:
referensi | karakter | overlay (garis luar referensi berwarna merah di atas karakter; di view wajah
tanpa rambut). Kalau referensinya model 3D, hasilnya juga memuat `faceShape`: lebar wajah
(`halfWidth`, per sisi) dan profil samping (`profile`) dalam mm per ketinggian, dari pelipis sampai
dagu. `change` = yang perlu ditambahkan ke karakter (lebar: + keluar, profil: + maju), dan
`meanDifference` = selisih rata-rata yang harus turun. `hideHair` menyembunyikan rambut,
`overlay: false` mematikan overlay. Referensi yang dipasang sebelum fitur ini ada perlu dipasang ulang. Format model: .vrm, .glb, .gltf, .fbx, .pmx, .obj.

Cara tercepat menyamakan wajah dengan referensi model 3D: `sculpt_character {"index": i,
"matchReference": 1}`. Lebar wajah, profil samping, garis rahang dari samping, kulit bawah dagu (lurus dari
dagu ke leher), letak dan bentuk bukaan mata, serta garis mulut dicocokkan otomatis dari hasil ukur; rambut dan aksesori ikut bergeser. `0.5` = setengah jalan, `0` =
batalkan. Panggil lagi setelah mengubah slider wajah. Ukuran iris, tebal bibir, dan alis tidak diukur: pakai
slider. Slider untuk bentuk yang sama: `temple_width`, `cheekbone_width`, `chin_sharpness`, `chin_forward`,
`mouth_forward`, `jaw_rise`, `eye_width`, `eye_open`, `eye_lid_flat`, `eye_iris`, `mouth_height`, dan `mouth_smile`.

Karakter orisinal tanpa referensi: `get_face_guide` menampilkan contoh wajah anime bawaan (`soft`, `sharp`,
`mature`, `youth`, `hero`, `child`) beserta aturan proporsinya; `{"style": "sharp"}` menampilkan satu wajah dengan
garis panduan dari depan dan samping. Pakai langsung dengan `"faceStyle": "sharp"` di `generate_character` atau
`edit_character` (`""` = wajah polos; slider di `face` tetap berlaku di atasnya), atau jadikan referensi
dengan `set_character_reference {"index": i, "faceStyle": "sharp"}`. Di 3D Character Creator: tab Face > Face
Style. Semua preset sudah memakai salah satunya. Bentuknya ada di
`assets/character_templates/anime_v2/faces/styles.json`; setelah mengubahnya, buat ulang gambar dan `presets.json`
dengan `./build/bin/TestCharacterReference faces assets/character_templates/anime_v2`.

Karakter baru memakai template `anime_v2`: kepalanya lingkaran tengkorak ditambah satu garis rahang. Bentuk kepalanya
dibuat dari kurva (`"head"` di `manifest.json`), jadi gaya wajah, slider, dan pencocokan referensi mengubah kurvanya
dan rahang tetap satu garis bersih. Karakter lama tetap di `anime_v1`, juga saat diedit; `"template": "anime_v1"` di
`generate_character` masih bisa dipakai.

Tato, bekas luka, dan garis lain digambar dengan `paint_character`, mis. `{"index": i, "strokes":
[{"path": [{"anchor": "cheek_l", "offset": [0.03, 0.03, 0]}, "cheek_l"], "color": "#3FD8A8",
"width": 0.004}]}` (`width` dalam meter; satu titik = noktah; `fill`, `curve`, `opacity`, `softness`,
`mirror`; `surface`: `face`, `skin`, `top`, `bottom`, `shoes`, `accessory`). Lengan, kaki, dan sepatu kiri/kanan
memakai tekstur yang sama, jadi gambar di sana muncul di kedua sisi. Detail mata lewat `edit_character`:
`"details": {"pupil": "slit"}` dan warna opsional `eyePrimaryRight`, `eyeSecondaryRight` (mata kanan
karakter), `eyelash`, `eyebrow` (`""` = kembali ke bawaan).

Bentuk yang tidak terjangkau slider diubah dengan `sculpt_character`, mis.
`{"index": i, "strokes": [{"tool": "move", "anchor": "jaw_l", "radius": 0.035,
"delta": [-0.006, 0, 0]}]}`. Tool: `move`, `inflate`, `scale`, `rotate`, `smooth`,
dan untuk bentuk tajam `pinch`, `crease`, `flatten`. Garis rahang, misalnya:
`{"tool": "crease", "path": ["ear_l", "jaw_l", "chin"], "radius": 0.016, "amount": 0.0025,
"subdivide": 1}` (`amount` positif = tepi menonjol, negatif = lipatan). `falloff`:
`smooth`, `linear`, `sharp`, `constant`. `subdivide` 1-2 merapatkan mesh di bawah brush.
Titik ditentukan dengan `anchor` (nama titik), `pick` (`{"view": "face", "x": 0.5,
"y": 0.6}` pada gambar), atau `position`. Tanpa `strokes` tool ini hanya menampilkan
karakter, termasuk `closeup`. Mask: `"protect": [{"anchor": "cheek_l", "radius": 0.03}]` melindungi
area itu dari goresan, `only` membatasi goresan ke area itu. Hasilnya memuat `faceShape` dan
`warnings`, mis. `smooth` yang menghapus `crease` atau slider yang melawan goresan. Urutannya:
`matchReference` atau slider dulu, lalu bentuk besar (`move`, `scale`), terakhir tepi tajam. Goresan tersimpan di recipe; hapus dengan `remove`/`clear`.

Bloom (glow lampu/neon, scene v1.21): `set_scene_environment {"bloomPreset":
"neon_night"}` (`subtle`, `neon_night`, `dreamy`, `off`) atau `{"bloom":
{"enabled": true, "threshold": 0.7, "intensity": 1.5, "radius": 0.9,
"iterations": 7, "tint": [1, 0.9, 0.8], "sceneView": true}}`; nilainya
dibaca lewat `get_scene_environment`. Tampil di tab Game dan game hasil
build; `sceneView` juga menampilkannya di Scene view. Lalu `save_scene`.

Fog (kabut, scene v1.23, default mati): `set_scene_fog {"enabled": true,
"mode": "exponential_squared", "color": [0.62, 0.64, 0.62], "density": 0.05}`.
`mode`: `linear` (memakai `start` dan `end`), `exponential`, atau
`exponential_squared` (memakai `density`). Kabut lantai: `{"heightFog": true,
"heightDensity": 0.3, "heightBase": 0, "heightFalloff": 1}`. Hanya field yang
dikirim yang berubah; baca nilainya dengan `get_scene_fog`. Semua mesh (PMX,
sprite, teks dunia) ikut kena, dan langit memakai warna fog. Di editor:
**Lighting > Lighting Settings > Fog**. Lalu `save_scene`.

Suara (default netral): `get_audio_mixer` dan `set_audio_mixer {"buses":
{"music": {"pitch": 0.6, "lowPass": 500}}, "duration": 3}`; per sumber lewat
`add_component` tipe `audio_source` (`bus`, `pitch`, `lowPass`, `highPass`,
`reverb`, `reverbSize`). `list_settings` (opsional `index`, `prefix`)
menampilkan semua nilai yang bisa di-fade dan `fade_setting {"name":
"audio.music.pitch", "value": 0.5, "duration": 2}` mengubah satu di antaranya.
Saat Play perubahan di-fade dan dikembalikan saat Stop; saat berhenti perubahan
langsung masuk ke scene dan bisa di-Undo.

Scene dan cinematic: `list_scenes`, `create_scene {"name": "level2"}`
(opsional `copyCurrent`, `startScene`), `load_scene {"path": "level2"}`, lalu
`list_cinematics`, `get_cinematic {"name": "intro"}`, dan `save_cinematic`, mis.
`{"name": "intro", "cinematic": {"duration": 6, "playOnStart": true, "shots":
[{"start": 0, "duration": 6, "from": {"position": [0, 1.6, 5], "target": [0, 1, 0]},
"to": {"position": [2, 1.6, 3], "target": [0, 1, 0]}}], "nextScene": "level2"}}`.
Object boleh disebut dengan namanya. `load_scene` menggantikan scene yang
terbuka tanpa bertanya, jadi panggil `save_scene` dulu.

Prefab: `list_prefabs`, `create_prefab {"index": 4}` (opsional `folder`),
`instantiate_prefab {"path": "assets/prefabs/Npc.ilmeeeprefab", "position":
[2, 0, 1], "parent": -1}` lalu `save_scene`.

### Prop dan environment lewat MCP

`list_prop_types` memberi daftar jenis prop (toilet, rak buku, buku, lemari, meja,
loker, ranjang, ...) dan preset; dengan `{"type": "bookshelf"}` juga semua
parameternya: rentang, pilihan, default, apakah ikut berubah oleh seed, dan nama
part-nya.

```json
generate_prop {"preset": "toilet_sekolah_kotor", "seed": 12, "position": [1, 0, 2]}
generate_prop {"type": "bookshelf", "params": {"width": 1.2, "fill": 0.6, "tidiness": 0.2}, "wear": 0.5}
get_prop {"index": 3}
set_prop_params {"index": 3, "params": {"color": "#7A5233"}, "locks": ["color", "width"]}
randomize_prop {"index": 3}
save_prop_preset {"index": 3, "name": "Rak perpustakaan lama"}
apply_prop_preset {"index": 4, "preset": "rak_perpustakaan_lama", "seed": 77}
```

- Parameter yang tidak diisi bervariasi mengikuti `seed`; seed dan parameter yang sama
  selalu menghasilkan prop yang sama. `null` mengembalikan parameter ke otomatis.
- `locks`: parameter yang tidak ikut berubah saat `randomize_prop`. `wear` (0 = baru,
  1 = telantar) tidak pernah diacak.
- `parts` mengganti satu bagian saja, sisanya tetap: `{"seat": {"mesh":
  "assets/models/dudukan.gltf"}}`, `{"cover": {"texture": "assets/sampul.png"}}`,
  `{"lid": {"hidden": true}}`. Nama part ada di `partNames`.
- `decals`: noda, tetesan, karat, retak, stiker, label, teks, atau gambar sendiri, mis.
  `[{"type": "text", "part": "tank", "text": "RUSAK", "u": 0.5, "v": 0.4, "size": 0.2}]`.
- Preset tersimpan di `assets/prop_presets/<id>.ilmeeeprop.json` pada project.

Di editor, parameter yang sama ada di Inspector (bagian **Prop**) saat prop dipilih;
perubahan langsung terlihat, lalu disimpan begitu slider dilepas.

Prop dan environment lama (`.ilmeeeenv.json` tanpa `version`) tetap seperti semula.
`set_prop_params {"index": i, "upgrade": true}` atau `edit_environment {"index": i,
"version": 2}` membangunnya ulang dengan bentuk baru; tampilannya jadi berbeda.

### Tampilan collider di editor

Garis collider di tab **Scene** mati secara default. Tampilkan dengan tombol kotak
putus-putus di sebelah 2D/3D, atau tekan **C** saat kursor di viewport. Panah di
sebelahnya membuka opsi: hanya object terpilih, opacity, dan warna collider biasa /
trigger. Ini hanya tampilan: collision dan trigger tetap bekerja, tab Game tidak pernah
menggambarnya, dan pilihannya disimpan per pengguna (`~/.ilmeeeengine/editor-preferences.json`),
bukan di scene.

```json
get_collider_display {}
set_collider_display {"show": true, "selectedOnly": true, "opacity": 0.4, "triggerColor": "#FF8800"}
```

`spectate_world` dengan `overlays` mengikuti setting ini, kecuali `view: "game"` yang
selalu tanpa collider.

### Komponen lewat MCP

`list_components {"index": 3}` menampilkan komponen yang terpasang (field
script beserta tipe dan nilainya), tipe yang bisa ditambah, nama movement
script, dan script C++ project (`ready` = sudah ter-compile, `diagnostics` =
pesan error compiler bila gagal).
`add_component` memasang komponen, atau mengubahnya kalau sudah ada (hanya
property yang dikirim yang berubah); `remove_component` melepasnya. Tipe:
`movement`, `physics`, `collider`, `audio_source`, `video_player`, `dialog`,
`animation`, `spring_bones`, `script`.

```json
{"index": 3, "type": "movement",
 "properties": {"script": "Camera Relative", "speed": 4,
                "camera": 1, "cameraStyle": "third_person"}}
{"index": 3, "type": "collider",
 "properties": {"shape": "box", "isTrigger": true, "bounciness": 0.5}}
{"index": 7, "type": "collider", "properties": {"shape": "mesh"}}
{"index": 3, "type": "script",
 "properties": {"source": "assets/scripts/Door.cpp",
                "values": {"openAngle": 90, "target": 5}}}
```

Cara cepat: `set_object_properties {"index": 7, "collision": true}` = centang
**Collision** (bentuk otomatis, child ikut).

Field GameObject menerima index scene object, nama elemen UI, atau `null`.
Untuk `remove_component` tipe `script`, kirim `"script": "Door"` (nama class
atau path source). Semua perubahan butuh Play dihentikan, lalu `save_scene`.

### Authoring C++ Script lewat MCP

Agent MCP sekarang bisa membuat, membaca, mengedit, meng-compile, dan langsung
memasang script C++ tanpa perlu membuka IDE eksternal:

| Tool | Parameter utama | Hasil |
| --- | --- | --- |
| `list_scripts` | *(tidak ada)* | Daftar semua script di `assets/scripts/` (`className`, `source`, `header`, `ready`, `diagnostics`, `fields`, `attachedTo`) |
| `get_script` | `name` (`"Door"` atau `"assets/scripts/Door.cpp"`) | Metadata script + isi `headerContent` (`.hpp`) dan `sourceContent` (`.cpp`) |
| `create_script` | `name`; opsional `header`, `source`, `attachTo`, `overwrite` | Membuat `.hpp`/`.cpp` (dari template bawaan atau kode custom), compile sinkron, dan opsional langsung attach ke objek `attachTo` |
| `edit_script` | `name`; minimal salah satu `header` atau `source` | Memperbarui `.hpp`/`.cpp`, compile ulang sinkron, dan mengembalikan `ok`, `ready`, `diagnostics`, serta `fields` terbaru |

Compile bisa makan puluhan detik (cache dingin). Server MCP menunggu sampai
240 detik untuk `create_script`/`edit_script`/`add_component`/`build_game`;
kalau tetap lewat, balasannya **bukan** HTTP 503 lagi melainkan pesan bahwa
tool masih berjalan (tidak dibatalkan). Cek hasilnya dengan
`get_compile_status {"name": "Door"}` (`compiling`, `ready`, `diagnostics`).

Semua nama script divalidasi (`[a-zA-Z][a-zA-Z0-9_]*`, bukan keyword/SDK, maks. 256 KiB per file, menolak symlink). Bila compile gagal, `ok: false` dan `diagnostics` berisi output error compiler sehingga agent MCP bisa langsung memperbaiki kode lewat `edit_script`.

### Testing saat Play lewat MCP

- `get_editor_log {"scriptOnly": true}` — output `Log()` script dan error saat
  Play di editor (`get_game_log` hanya untuk game hasil Build > Run / device).
- `set_transform` saat Play = teleport debug: movement controller dan physics
  melupakan kecepatan/tinggi lantai lama sehingga object tidak "ditarik balik".
  Tidak masuk Undo; posisi kembali saat Stop.
- `set_object_properties {"index": 5, "visible": false}` berlaku untuk semua
  object (dulu hanya `text_3d`); `"tint": [1, 0.3, 0.3]` mewarnai material
  tanpa membuat tekstur palette.
- `create_object {"kind": "model", "path": "...", "normalize": false}` menjaga
  ukuran asli model (default: dinormalisasi ke ~1.5 unit). Path relatif selalu
  relatif ke folder project.

### World Spectator & Vision lewat MCP

AI agent bisa "melihat" kondisi world 3D secara langsung (baik saat mode Stopped maupun Play) melalui `spectate_world` dan menginspeksi gerakan animasi 3D secara visual melalui `preview_animation`:

| Tool | Parameter utama | Hasil |
| --- | --- | --- |
| `spectate_world` | Opsional `view` (`"editor"`, `"game"`, `"target"`, `"overview"`, `"custom"`), `target`, `position`, `lookAt`, `yaw`, `pitch`, `distance`, `fov`, `width`, `height`, `overlays`, `bloom`, `drawBoxes`, `applyToEditorCamera`, `savePath`, `frames` (`1..16`), `duration` (`0.2..6`), `fps` (`4..15`), `gifPath`, `visionFormat` (`"sheet"`, `"gif"`, `"both"`) | Snapshot PNG (`frames=1`) atau contact-sheet PNG + GIF teranimasi (`frames>1`), daftar `visibleObjects` & `offscreenObjects` beserta bounding box layar (`screenRect`, `normalizedRect`, `screenCoverage`), `state` tiap objek (animasi/locomotion, physics, movement, dialog, audio/video, `text_3d`, script), serta `activeDialog` & `visibleUiElements` |
| `preview_animation` | Opsional `index` / `model`, `path` (`.ilmeeeanim`, `.vmd`, `.ilmeeecontroller`), `controllerState` (`"idle"`, `"walk"`, `"run"`), `moveSpeed`, `start`, `duration`, `fps` (`4..30`), `size` (`64..512`), `yaw`, `pitch`, `physics`, `sheetFrames`, `sheetColumns`, `gifPath`, `visionFormat` (`"sheet"`, `"gif"`, `"both"`) | Render offline CPU model PMX + SpringBone 60 Hz menjadi contact-sheet PNG ber-timestamp dan `.gif` animasi (`gifPath`, default di `.ilmeee/previews/`), lengkap dengan `matchedTracks`, `totalTracks`, `unmatchedBones`, dan attachment image MCP |

Secara default `visionFormat` bernilai `"sheet"` agar attachment gambar `image/png` kompatibel di semua client LLM vision, sementara file `.gif` animasinya tetap selalu ditulis ke disk (`gifPath`) atau dapat ikut dikirim lewat `visionFormat: "gif"` / `"both"`.

### Wajah dan tubuh karakter lewat MCP

Layer yang sama dengan `CharacterGameObject` dan panel Character. Saat editor
di-Stop hasilnya preview langsung di viewport (lihat dengan `spectate_world`);
saat Play berlaku sampai Stop.

| Tool | Parameter utama | Hasil |
| --- | --- | --- |
| `get_character_state` | `index`; opsional `nonZeroOnly` | Blend shape (nama, arti, bagian wajah, bobot), preset ekspresi, ekspresi aktif, wajah awal, dan klip yang berjalan |
| `set_blend_shapes` | `index`; opsional `weights`, `duration`, `easing`, `reset`, `save` | Ubah bobot; `save: true` menjadikannya wajah awal (Undo, lalu `save_scene`) |
| `set_expression` | `index`, `name`; opsional `duration`, `easing` | Pindah ke preset; `name: ""` kembali ke wajah awal |
| `edit_expression_presets` | `index`; opsional `path`, `starter`, `presets`, `saveCurrentAs`, `remove` | Buat/ubah/hapus preset di file `.ilmeeeexpressions` (di luar Undo) |
| `play_character_animation` | `index`, `action` (`play`, `crossfade`, `stop`); opsional `clip`, `loop`, `duration`, `speed` | Jalankan klip di atas komponen Animation |

```json
{"index": 5, "presets": [{"name": "takut", "weights": {"困る": 1, "びっくり": 0.9, "お": 0.45}}]}
```

### Animation authoring lewat MCP

Authoring berjalan di editor native. Urutan umum: `list_scene_objects` →
`get_skeleton` → `generate_animation` atau `create_animation` →
`get_animation` / `sample_animation` → `edit_animation` → `set_animation` →
`save_scene`. Pakai index karakter dari hasil `list_scene_objects`; index
bisa berubah setelah struktur scene diedit.

| Tool | Parameter utama | Hasil |
| --- | --- | --- |
| `get_skeleton` | `index`; opsional `group`, `contains`, `offset`, `limit` | Bone, parent, bind position, grup, role humanoid, dan jenis generator |
| `get_animation` | `path`; opsional `index`, `includeKeys`, `bone`, `offset`, `limit` | Metadata, jumlah track/key, kecocokan rig, dan keyframe bila diminta |
| `sample_animation` | `path`, `time`; opsional `index`, `bone`, `loop` | Transform lokal; dengan index juga posisi bone di ruang model |
| `create_animation` | `path`; opsional `index`, `name`, `duration`, `fps`, `ops`, `overwrite` | Clip `.ilmeeeanim` baru, default 3 detik / 30 FPS |
| `generate_animation` | `index`, `path`, `type`; opsional `name`, `duration`, `intensity`, `ops`, `overwrite` | Clip prosedural sesuai role rig |
| `edit_animation` | `path`, `ops`; opsional `index`, `output`, `name`, `overwrite` | Clip hasil edit atau salinan baru |
| `preview_animation` | Opsional `index`/`model`, `path`, `controllerState`, `moveSpeed`, `start`, `duration`, `fps`, `size`, `yaw`, `pitch`, `physics`, `sheetFrames`, `sheetColumns`, `gifPath`, `visionFormat` | Render visual contact-sheet PNG + file GIF animasi karakter PMX |

`path` dan `output` relatif terhadap project aktif. Akses keluar project,
termasuk lewat symlink, ditolak. Output harus `.ilmeeeanim`; untuk mengedit
VMD, isi `output` agar sumber `.vmd` tetap utuh. `create_animation`,
`generate_animation`, dan salinan `output` menolak file yang sudah ada kecuali
`overwrite: true`; `edit_animation` tanpa `output` memperbarui clip asal.
Seluruh batch divalidasi sebelum file disimpan; kegagalan tidak mengubah
clip asal. Edit file langsung tersimpan dan berada di luar Undo/Redo scene.
Tool yang menulis clip dan `set_animation` memerlukan Play dihentikan.

Bone menerima nama asli, nama alternatif, atau `@role`, mis. `@head`,
`@upper_body`, `@arm_l`, `@elbow_r`. Untuk validasi rig dan penggunaan role,
sertakan `index`. Role yang tersedia ditampilkan oleh `get_skeleton`; pemetaan
nama mencakup PMX, Mixamo, VRM, dan Biped, sementara playback mengikuti
skeleton yang didukung importer engine. Sumbu karakter: +Z depan, +X kiri
karakter, +Y atas. Rotasi input/output adalah Euler lokal `[x,y,z]` dalam
derajat; translasi adalah offset lokal dalam satuan model, scale default `[1,1,1]`.
Pada file `.ilmeeeanim`, rotasi tetap disimpan sebagai quaternion XYZW.

`get_skeleton` memfilter halaman bone, sedangkan `roles`/`groups` selalu
merangkum seluruh rig. `contains` mencocokkan substring nama asli/alternatif
secara case-sensitive. `get_animation` selalu menampilkan ringkasan seluruh
track; `bone` memfilter halaman `keys` ketika `includeKeys: true`.
Keduanya memakai `offset` default 0 dan `limit` default 200, maksimal 1000,
dengan `nextOffset: null` pada halaman terakhir. Kecocokan playback dihitung
dengan nama track asli secara persis; nama alternatif dan role diubah menjadi
nama asli ketika membuat key. `sample_animation` memakai interpolasi clip
dan FK tanpa simulasi spring bone/IK; waktu di-clamp ke durasi atau dibungkus
jika `loop: true`. Ini inspeksi numerik pose, bukan render GIF/PNG.

Jenis generator: `idle`, `breathe`, `wave`, `nod`, `shake_head`, `sway`,
`bow`, `talk`, `happy_bounce`, `look_around`. Durasi default menyesuaikan
gerakan; nilai eksplisit 0.2–60 detik, `intensity` 0–3 (default 1).
Pose lengan santai dikoreksi berdasarkan bind position agar T-pose/A-pose
memakai sudut dasar yang sesuai. Generator menambahkan track hanya untuk
role yang ada pada rig.

Contoh argumen `generate_animation` (ganti index sesuai karakter):

```json
{"index":12,"path":"assets/animations/Wave.ilmeeeanim","type":"wave","duration":2.4,"intensity":1}
```

Kemudian `edit_animation` untuk mengatur kepala dan memperlambat gerakan:

```json
{
  "index":12,
  "path":"assets/animations/Wave.ilmeeeanim",
  "ops":[
    {"op":"set_key","bone":"@head","time":0.7,"rotation":[0,-12,5],"ease":"smooth"},
    {"op":"scale_time","factor":1.25}
  ]
}
```

Operasi `ops` (maksimal 2000 per request):

| `op` | Field | Perilaku |
| --- | --- | --- |
| `set_key` | `bone`, `time`; opsional `rotation`, `translation`, `scale`, `ease` | Tambah/ganti key, pertahankan nilai transform yang tidak diberikan dari pose pada waktu itu; durasi bertambah bila perlu |
| `delete_key` | `bone`, `time` | Hapus key di waktu itu; error jika tidak ada |
| `clear_track` | `bone` | Hapus seluruh track bone |
| `add_rotation` | `bone`, `rotation`; opsional `from`, `to` | Tambah rotasi pada key yang sudah ada dalam rentang inklusif, dengan offset quaternion dikalikan dari kiri |
| `mirror` | opsional `from: "left"/"right"`, `bone` | Salin track ke pasangan sisi; default kiri ke kanan; refleksi YZ, target diganti; `bone` memilih satu track |
| `scale_time` | `factor` (0.01–100) | Kalikan seluruh waktu key dan durasi |
| `shift` | `by`; opsional `bone` | Geser waktu key, clamp ke nol, key terakhir menang bila bertumpuk; durasi diperpanjang bila perlu |
| `set_duration` | `duration`; opsional `fps` | Ganti metadata; durasi tidak boleh memotong key yang masih ada |

`set_key.time` 0–600 detik, `set_duration.duration` >0–600 detik, FPS 1–240.
Validasi akhir membatasi clip maksimal 3600 detik / 100000 key / 4096 track.
`ease`: `linear`, `smooth` (default), `ease_in`, `ease_out`. Kurva Bezier
melekat pada key tujuan segmen. `set_key` tanpa `ease` menggunakan `smooth`.

Untuk memasang hasil, panggil `set_animation` dengan
`{"index":12,"clip":"assets/animations/Wave.ilmeeeanim"}`, lalu `save_scene`.
Pemberian clip mengaktifkan animasi dan mengosongkan controller lama kecuali
`enabled`/`controller` juga diberikan secara eksplisit; controller yang diisi
tetap mendapat prioritas. Kecepatan playback `speed` 0–4.

Verifikasi tanpa GPU: build dan jalankan `TestAnimationTooling` serta
`TestMcpServer`; tes tooling mencakup generator, edit atomik, konversi VMD,
pagination, sampling FK, offline animation preview PNG/GIF + SpringBone, overlay
contact-sheet, batas project/symlink, dan round trip HTTP (sync + async + image
attachment MCP).
