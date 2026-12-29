# Realtime Collab — edit scene rame-rame

Beberapa editor Ilmeee masuk ke **room** yang sama dan mengedit project yang
sama (semua scene-nya) secara realtime (transform terlihat saat di-drag, objek baru/hapus,
komponen, lighting/bloom).

```
 Editor A ─┐                                    ┌─ Editor B
 (C++,     │  wss://realtimeprotokol.ilmeee.com │  (C++,
 Collab-   ├──────────►  servertunnel edge  ◄───┤  CollabClient)
 Client)   │            (TLS, WebSocket splice)  │
           └────────► ilmeee-realtime (Rust) ◄──┘
                      127.0.0.1:$PORT, /ws, /health
```

> **Workspace online → [ilmeee-cloud](https://github.com/hylmithecoder/ilmeee-cloud).**
> Server online berikutnya adalah repo terpisah yang memakai crate `server/realtime`
> ini (protokol sama, editor/Hub tidak berubah) ditambah file project di Cloudflare R2,
> dashboard `/admin`, dan backup ke R2 + Google Drive. Hook-nya: `ilmeee_realtime::run_with`
> + `Extras { remote_blobs, routes, on_start }` dan trait `files::RemoteBlobs`.
> `server/realtime` tetap dipakai untuk workspace lokal/LAN (Hub). Deploy di bawah ini
> adalah server online lama, dan akan pensiun setelah ilmeee-cloud jalan.
>
> **Sejak roadmap 22 (2026-12-04):** server online (ilmeee-cloud) **menyimpan file project
> di Cloudflare R2** (bukan disk VPS), workspace online dan LAN dari project yang sama
> dikenali lewat `projectId`, join membandingkan versi (tidak lagi selalu menimpa scene
> lokal), dan save/import di editor langsung ter-sync ke semua peer. Lihat
> [Workspace yang sama online + LAN](#workspace-yang-sama-online--lan-roadmap-22).

## 1. Deploy server (sekali)

Server ada di `server/realtime` (Rust, axum). CI: `.github/workflows/deploy.yaml`
— clippy + test → build binary **static musl** → smoke test `/health` →
upload ke servertunnel (sama seperti projectmanager-autolift).

**Dashboard tunnel** (Aplikasi → *Realtime Protokol*):

| Field        | Isi                                                     |
|--------------|---------------------------------------------------------|
| Health check | `/health`                                               |
| Domain       | `realtimeprotokol.ilmeee.com`                           |
| Environment  | `ILMEEE_RT_TOKEN=<token acak>` (wajib untuk internet)   |

Token buat dengan `openssl rand -hex 24`. Opsional: `RT_MAX_ROOMS` (256),
`RT_MAX_PEERS` (32/room), `RT_MAX_KEYS` (50000/room), `RT_MAX_MESSAGE_BYTES`
(1 MiB), `RT_ROOM_TTL_SECS` (`0` = tidak pernah dihapus otomatis; isi detik > 0 untuk menghapus room kosong yang lebih lama dari batas ini),
`RT_DATA_DIR` (default `$HOME/rooms`; kosong = tanpa simpan ke disk),
`RT_MAX_VOICE` (16 orang voice/room), `RT_CHAT_HISTORY` (500 pesan/room),
`RT_MAX_CHAT_CHARS` (2000), `RUST_LOG` (default `info`). `HOST`/`PORT` diisi
deployer.

**GitHub** → Settings → Environments → `production`:

- secret `DEPLOY_TOKEN` — deploy token app dari dashboard
- variable `DEPLOY_URL` — `https://<host dashboard>/deploy/v1/apps/<slug>/releases`

Deploy jalan otomatis saat push ke `main` yang mengubah `server/realtime/**`
atau workflow-nya, atau manual lewat *Run workflow*. Pull request hanya test.

Cek: `curl https://realtimeprotokol.ilmeee.com/health` →
`{"status":"ok","rooms":…,"peers":…}`.

## 2. Pakai di editor

**Windows → Realtime Collab**

- **Server**: `wss://realtimeprotokol.ilmeee.com/ws` (default)
- **Token**: nilai `ILMEEE_RT_TOKEN` server
- **Room**: default = nama folder project. Semua orang yang mau kerja bareng
  pakai room yang sama.
- **Name / Color**: tampil di daftar People milik orang lain.

Klik **Join room**:

- Scene yang sedang dibuka **belum ada di room** → di-upload ke room.
- Scene itu **sudah ada di room** → digabung dengan versi room (lihat *Join sadar
  versi*).

Setting disimpan di `~/.ilmeeeengine/collab.json` (chmod 600, berisi token;
room diingat per project).

### Syarat

- Semua orang membuka **project yang sama**. Scene dikirim live; asset (model,
  tekstur, audio, script) dirujuk dengan path relatif project dan harus ada di
  tiap mesin — paling gampang lewat **file project di server** (lihat
  "Device baru tanpa folder project" di bawah), atau git/salinan manual. Kalau
  asset tidak ada, Console menampilkan
  `could not load '<obj>' (<path> missing in this project?)`.
- Selama **Play**, tidak ada yang dikirim/diterapkan; perubahan dari orang lain
  ditahan dan diterapkan setelah **Stop**.

### Yang di-sync

| Ikut                                                         | Belum               |
|--------------------------------------------------------------|---------------------|
| Tambah / hapus / rename / reparent objek                     |                     |
| Transform (live saat drag gizmo, 20 Hz)                      | Undo per-user       |
| Semua komponen yang ada di format `.ilmeeescene` (light, camera, physics, collider, audio, video, dialog, animation, spring bone, world text, script + field) | Ngetik barengan di file script (sync per save) |
| Tekstur per surface, background, NPR, bloom                  |                     |
| Canvas / UI (satu nilai per scene: yang terakhir mengubah menang untuk seluruh Canvas) | Lock untuk elemen Canvas |
| Presence: siapa sedang memilih objek apa                     |                     |
| File project: save script/scene, import asset, hapus (per save, seluruh file) |   |

### Satu room = semua scene project

Room memegang semua scene yang pernah dibuka di dalamnya. Tiap orang membuka
satu scene, dan boleh berbeda-beda:

- **Pindah scene tidak keluar dari room.** Scene yang ditinggalkan otomatis
  disimpan (tanpa dialog), editan terakhirnya dikirim ke room, lalu scene
  tujuan digabung dengan versi room. Chat, voice, dan sync file jalan terus.
- Scene yang belum ada di room diisi dari scene-mu. Scene yang ada di room tapi
  file-nya belum ada di komputermu tetap bisa dibuka dari picker
  (*only in the room*).
- Picker scene dan jendela Realtime Collab menampilkan siapa sedang di scene
  mana. Tombol **Go to scene** di daftar People membuka scene orang itu.
- Kamera, kursor, dan seleksi hanya terlihat oleh orang di scene yang sama.
  Lock objek berlaku per scene.
- **Menghapus file scene** juga mengeluarkannya dari room, kecuali masih ada
  yang membukanya.
- **Save As** ke nama baru: scene lama tetap di room, scene baru ditambahkan.
- Kalau scene diubah di komputermu di luar room (offline) dan belum dibuka lagi
  sejak join, Console mengingatkan untuk membukanya supaya ikut digabung.
- Membuka project lain di editor yang sama akan keluar dari room.

Room lama langsung jalan tanpa konversi. Editor versi lama hanya melihat scene
utama room (`main`, atau scene yang dulu dipakai room itu) dan mengabaikan scene
lain, jadi semua anggota sebaiknya memakai editor versi ini.

### Konflik

Last-writer-wins per objek per *slot* (`data` = semua kecuali transform,
`xform` = transform), urutan ditentukan server. Dua orang drag objek yang sama
→ hasil akhir sama di semua editor (yang terakhir sampai di server menang).
Dua orang mengubah komponen berbeda di objek yang sama → slot `data` yang sama,
jadi yang terakhir menang untuk seluruh komponen objek itu.

### Lock & antrian edit

- **Memilih objek = mengunci objek itu untukmu.** Orang lain yang memilih
  objek yang sama masuk **antrian** (FIFO): inspector-nya read-only dengan
  banner *"Locked: X is editing this — You are #1 in the queue"*, gizmo tidak
  muncul, rename/drag/delete di Hierarchy dimatikan, dan di Hierarchy ada tag
  nama + warna pemegang lock.
- Lock pindah ke antrian berikutnya saat pemegang **memilih objek lain /
  deselect / keluar room / putus koneksi**. Yang mendapat giliran dapat pesan
  *"your turn"* di Console.
- Pemegang yang diam **30 detik** padahal ada yang antri otomatis menyerahkan
  lock (dan ikut antri lagi di belakang). Tombol **Hand over** di inspector
  menyerahkan langsung.
- Hapus objek ditolak bila objek itu atau salah satu anaknya sedang dipegang
  orang lain.
- Lock bersifat *advisory* di server (op tetap diterima); yang menegakkan
  adalah UI editor. Perubahan tidak lewat seleksi (mis. reparent anak ke objek
  yang dikunci, tool MCP) tetap last-writer-wins.

### Kehadiran di Scene view

Tiap peer terlihat dengan warnanya sendiri:
- **Kamera editor** mereka sebagai frustum kecil + nama (tombol **Go to view**
  di jendela Collab memindahkan kameramu ke posisi mereka).
- **Kursor** mereka di dunia 3D (titik kena objek/lantai) + nama.
- **Seleksi** mereka sebagai kotak bounding + "(editing)" / "(waiting)".
- Di jendela Collab: objek yang sedang mereka edit dan panel yang sedang mereka
  sentuh (*in Inspector*, *in Hierarchy*, ...). Masing-masing bisa
  dimatikan lewat checkbox *Cameras / Cursors / Selections*.

Presence dikirim maks. 10x/detik dan hanya saat berubah.

**Undo (Ctrl+Z) bersifat lokal**: snapshot undo berisi seluruh scene, jadi
undo bisa ikut membatalkan perubahan orang lain yang datang setelahnya.

### Dari Ilmeee Hub: Online Workspaces

Halaman **Online Workspaces** di Hub (berbagi pengaturan dengan editor lewat
`~/.ilmeeeengine/collab.json`):
- Isi **Server**, **Token**, **Your name** sekali; daftar workspace di server
  muncul dan diperbarui tiap 5 detik (siapa yang online + warnanya, jumlah
  objek, kapan terakhir aktif).
- **Put a project online**: pilih project + nama workspace → **Go online**
  membuka editor dan langsung join (workspace kosong mengambil scene project
  itu).
- **Join** di kartu workspace: membuka salinan lokal yang sudah ditautkan;
  belum ada → pilih folder project-mu (salinan project yang sama) sekali,
  tautan disimpan.
- Editor dibuka dengan `--collab-room <nama>` dan join otomatis ±1,5 s setelah
  scene termuat.

### Workspace yang sama online + LAN (roadmap 22)

**Identitas project.** Setiap project punya `projectId` (UUID) di
`.ilmeee/project.json`, dibuat sekali oleh Hub/editor dan ikut ter-sync. Editor
mengirimnya saat `room.join`; room menyimpan id editor pertama yang membawanya
(`project_id` di reply join dan di `GET /rooms`). Hub mencocokkan kartu workspace
ke folder lokal lewat id ini, jadi workspace online dan workspace LAN dari project
yang sama membuka **folder yang sama**.

**Join sadar versi.** Untuk tiap objek per slot editor membandingkan tiga versi:
punyamu (L), room (R), dan *base* (B) = isi scene saat kamu terakhir **Save**
sambil berada di room itu di server itu
(`.ilmeee/collab-base/<server>__<room>[.<scene>].scene.json`, satu per scene,
tidak ikut di-sync). File scene yang baru di-download dari workspace dan belum
kamu ubah dihitung sama dengan base, jadi versi room yang dipakai tanpa bertanya.

| Kondisi | Hasil |
|---|---|
| room kosong | scene-mu dikirim ke room |
| L = R | tidak ada apa-apa |
| hanya kamu yang berubah sejak B | punyamu menang, dikirim ke room |
| hanya room yang berubah sejak B | room menang |
| dua-duanya berubah | dialog **Merge workspace scene**: pilih *Workspace* / *Mine* per objek |
| belum pernah save di room ini + scene beda | dialog: *Use the workspace's scene* / *Keep mine* |

Contoh kasus yang dulu salah: edit di workspace online → Save → buka workspace
LAN. Room LAN masih versi lama (= base LAN), scene lokal sudah baru → versi
lokal yang menang dan dikirim ke LAN. Begitu juga sebaliknya. Perubahan yang
**tidak di-save** hanya hidup di room tempat ia dibuat.

**File live (editor).** Selama di room, editor menjalankan `CollabFileSync`
(Realtime Collab → *Project files*, centang *Sync saves and imports*, default
nyala): tiap ~2 detik (dan langsung setelah Save) folder project di-scan (hash
di-cache), dibandingkan dengan manifest server dan base file per server
(`.ilmeee/collab-base/<server>__<room>.files.json`):
- file disimpan / di-import di sini → di-upload, server mengabari semua peer
  (`files.changed`), peer langsung men-download (tekstur yang dipakai scene
  di-reload; model/script: pesan di console);
- file dihapus di satu sisi → dihapus di sisi lain, salinannya dipindah ke
  `.ilmeee/collab-trash/` (tidak hilang);
- file diubah di **dua** sisi → dua-duanya disimpan: versi server memakai path
  aslinya, versimu jadi `<nama>.conflict-<nama-kamu>-<waktu>.<ext>` (ikut ter-sync).
  Pengecualian: scene yang disimpan dua orang saat sama-sama di room tidak membuat
  salinan, karena isinya sudah ada di room; simpanan yang terakhir di-upload yang dipakai.

**Cara file di-upload.** Hub (*Go online* / *Share files*) dan file live editor
memakai jalur yang sama: 6 file sekaligus (satu koneksi per thread). Di server
online (ilmeee-cloud + R2) server hanya membagikan **presigned URL**
(`POST /files/upload-urls`, per 200 file) dan byte-nya langsung masuk ke R2,
tidak lewat VPS; URL ditandatangani untuk ukuran + SHA-256 yang tepat, lalu
`POST /files/confirm` membuat server mengecek isinya sebelum blob dianggap ada.
Kalau R2 menolak upload langsung (salah setting bucket) atau konfirmasi gagal,
file itu dikirim ulang lewat `PUT /files/blob`. Server LAN / lama tidak punya
object store → langsung `PUT /files/blob`, tetap paralel.
- Source code disinkron **per save** (seluruh file), bukan per ketikan.

Base file per server membuat offline → online (atau LAN → online) aman: yang
berubah selama offline di-upload saat join berikutnya, yang berubah di server
di-download.

### Device baru tanpa folder project

**Server online lama (`server/realtime` yang di-deploy lewat `deploy.yaml`)
tidak menyimpan file project; ilmeee-cloud menyimpannya di Cloudflare R2.**
Hub membaca `file_uploads` dari `GET /rooms`: kalau `true`, **Go online** juga
meng-upload project (hanya file yang belum ada) dan kartu workspace online punya
tombol **Share files**, sama seperti LAN. Keterangan server lama: Yang dibagi lewat server online hanya scene (live);
setiap orang join dengan salinan project-nya sendiri (**Use my own copy** /
pilih folder saat Join). Server menolak upload (`PUT /files/blob`,
`POST /files/missing`, `PUT /rooms/<room>/files` → **403**) kecuali dijalankan
dengan `RT_STORE_BLOBS=1`, dan saat start ia **menghapus** blob + manifest
upload yang masih tersisa dari versi lama. `GET /health` melaporkan
`file_uploads: false`. (Rencana berikutnya: file di-relay antar peer yang
online, lihat roadmap 17.)

File project bisa dibagi di **LAN** (server LAN yang dijalankan Hub memakai
`RT_STORE_BLOBS=1`):
- **Share on LAN** (centang *Share the project files…*, default nyala) mengirim
  project dulu, baru membuka editor. Hanya file yang belum ada di server yang
  dikirim (disimpan per SHA-256).
- Di device lain, kartu workspace menampilkan `Project files: N (ukuran)`.
  **Join** → Hub menanyakan **folder tujuan** dan men-download langsung ke situ
  (tidak lewat cache tersembunyi lagi): folder kosong dipakai apa adanya, folder
  berisi → dibuat subfolder `<workspace>` (atau `<workspace>-2`, …) supaya tidak
  menimpa apa pun. Folder awal picker = folder induk download terakhir
  (`downloadParent` di `collab.json`). Folder itu dicatat di `collab.json`
  (`downloaded`) sebagai salinan hasil download, jadi Join berikutnya hanya
  mengambil file yang berubah dan menghapus file yang sudah dibuang dari
  project. Salinan lama di `~/.ilmeeeengine/workspaces/…` tetap dikenali.
- **Share files** (kartu workspace LAN, untuk pemilik salinan asli) mengirim
  ulang perubahan asset — mis. setelah import tekstur/model baru.
- **Use my own copy** menautkan folder yang sudah kamu punya (git dsb.)
  sebagai ganti download.
- Tidak ikut di-upload: `build/`, `.git/`, `.cache/`, `.vscode/`, `.idea/`,
  `.ilmeee/native-scripts/` (script hasil compile), `compile_commands.json`,
  `TempScene_*.json`, `*.blend1`, file sampah OS, plus semua yang ditulis di
  `.ilmeeeignore` di root project (satu per baris: `folder/`, `*.ext`, atau
  path; `#` komentar). Cache hash lokal: `.ilmeee/sync-state.json`.
- Batas server (env): `RT_MAX_FILE_BYTES` (512 MiB per file),
  `RT_MAX_PROJECT_BYTES` (4 GiB per project), `RT_MAX_PROJECT_FILES` (100 000),
  `RT_MAX_STORAGE_BYTES` (16 GiB total), lokasi `RT_FILES_DIR`
  (default `<data dir>/files`). File yang tidak dirujuk manifest mana pun
  dihapus otomatis setelah 1 jam; manifest ikut terhapus saat room kedaluwarsa.
- **Kalau ada file yang gagal** (nama tidak valid di Windows, file hilang di
  server, koneksi putus sesaat), file lain tetap di-download: tiap file dicoba
  sampai 3x, lalu yang gagal ditulis di **Logs** Hub (`not downloaded: <path>:
  <alasan>`) dan editor tetap dibuka dengan file yang sudah ada. Download baru
  berhenti total kalau server tidak bisa dihubungi 3 file berturut-turut.
- Isi file dicek dengan **SHA-256**, bukan ukuran. Kalau `size` di manifest salah
  (editor lama mem-publish file yang masih disalin), file tetap diterima dan editor
  berikutnya yang join dengan sync live memperbaiki entry-nya. Nama file Jepang /
  China / Korea aman dipakai (UTF-8).
- **Nama file yang tidak bisa dipakai di Windows** — karakter `< > " | ? *`,
  nama device (`CON`, `PRN`, `AUX`, `NUL`, `COM1`–`9`, `LPT1`–`9`, juga
  dengan ekstensi seperti `aux.png`), nama yang berakhiran titik/spasi, dua file
  yang hanya beda huruf besar/kecil, dan path > 150 karakter — dilaporkan
  sebagai *warning* saat **Share on LAN / Share files**. Ganti namanya di project
  asli supaya peer Windows bisa mengambilnya.
- Path asset di scene selalu disimpan relatif ke project dengan `/`
  (`Assets/model.pmx`). Asset **di luar** folder project tetap tersimpan
  absolut — file itu tidak ikut di-upload dan tidak akan ada di device lain;
  pindahkan ke dalam project dulu.
- Salinan hasil download adalah milik server: perubahan file lokal di folder
  itu akan ditimpa versi server saat Join berikutnya (scene tetap aman, karena
  scene datang dari room). Share hanya dari salinan asli.

### Di jaringan lokal (LAN) tanpa internet

Hub → **Online Workspaces** punya dua tab: **Online server** dan **On this
network (LAN)**. Kartu workspace diberi label `ONLINE` (biru) atau `LAN`
(hijau). Salinan hasil download ditautkan ke id server LAN (`lanRooms` di
`collab.json`), jadi tetap ketemu walau IP host berganti.

- **Host on LAN** menjalankan `ilmeee-realtime` (ikut di paket Linux/Windows)
  di komputer ini: TCP **9230** (WebSocket + HTTP) dan UDP **9231** (discovery).
  *LAN password* opsional (kosong = semua orang di jaringan ini boleh join).
  Project yang di-share **tidak disalin**: Hub hanya mengirim daftar file
  (*linked manifest*, `RT_ALLOW_LINKED=1`, hanya dari loopback) dan server
  membaca file langsung dari folder project. Setelah file diubah, tekan
  **Share files** / **Share on LAN** lagi (cepat, hash di-cache). Blob salinan
  lama di `~/.ilmeeeengine/lan-server/files/` dihapus GC (> 1 jam, tiap ~5 menit).
- **Share a project on this computer's LAN server** = "Go online", tapi ke
  server LAN sendiri.
- **Workspaces on this network** mencari otomatis tiap 10 detik:
  1. *Broadcast UDP* ke alamat broadcast tiap interface, dihitung dari netmask
     asli (WiFi `/16` → `172.18.255.255`, bukan tebakan `x.x.x.255`), plus
     `255.255.255.255`. Menjangkau satu subnet, tanpa internet.
  2. *Rendezvous* lewat server online (kalau token online diisi): host LAN
     mengumumkan IP LAN-nya tiap menit ke `POST /lan/announce`; server
     mengelompokkannya per IP publik. Device lain di WiFi yang sama (IP publik
     sama) mendapat daftarnya dari `GET /lan/nearby` lalu konek **langsung** ke
     IP LAN itu. Ini yang menemukan host di subnet lain, mis. `172.18.9.42` ↔
     `172.18.10.4` yang masing-masing `/24`. Server online hanya menyimpan
     alamat, bukan data/asset.
  3. Tiap alamat dicek `GET /health` dulu; yang tidak bisa dijangkau (AP
     *client isolation*) tidak ditampilkan → pakai server online.
- Editor yang dibuka dari kartu LAN mendapat URL/token server LAN lewat
  environment (`ILMEEE_COLLAB_URL`, `ILMEEE_COLLAB_TOKEN`) hanya untuk sesi itu;
  setting server online di `collab.json` tidak berubah.
- Firewall: buka TCP 9230 + UDP 9231 di komputer host (Windows menanyakannya
  saat pertama kali Host on LAN; NixOS: `networking.firewall.allowedTCPPorts`
  / `allowedUDPPorts`).

Server: `RT_DISCOVERY_PORT` (0 = mati, default; Hub memakai 9231),
`RT_SERVER_ID`, `RT_SERVER_NAME`. Kode: `server/realtime/src/lan.rs`,
`include/core_engine/net/LanDiscovery.hpp`.

### Chat & voice chat (roadmap 24)

**Windows → Collab Chat & Voice** (atau tombol *Chat & voice* di jendela
Realtime Collab). Jalan sama persis di server **online** (ilmeee-cloud) dan
**LAN** (Host on LAN), karena keduanya `server/realtime`. Join room dulu.

**Chat**
- Pesan disimpan server per room (`RT_CHAT_HISTORY`, default 500 terakhir) di
  state room → ikut tersimpan di disk, tetap ada setelah server restart /
  redeploy, ikut backup ilmeee-cloud. Join membawa 50 terbaru; tombol *Load
  older messages* mengambil sisanya per 50.
- Server memberi id + nama/warna pengirim + waktu, lalu mengirim ke semua
  (termasuk pengirim) dalam urutan yang sama.
- *Enter* kirim, *Ctrl+Enter* baris baru. Maks `RT_MAX_CHAT_CHARS` (2000)
  karakter; kirim maks ±1 pesan/detik (burst 8) per koneksi — lebih dari itu
  ditolak dengan pesan.
- Indikator "… typing…", badge jumlah pesan baru di judul jendela, dan pesan
  masuk ke Console bila jendela chat tertutup.

**Voice**
- *Join voice* → mikrofon + speaker default (bisa dipilih di *Voice settings*).
  Mode: **Voice activity** (ambang dB, ada garis kuning di meter level),
  **Push to talk** (tombol: `` ` ``, Caps Lock, V, Right Ctrl, Mouse 4/5 — tidak
  aktif saat mengetik di kolom teks), **Always on**.
- *Mute* (tidak mengirim), *Deafen* (tidak mendengar & tidak mengirim), volume
  per orang (lokal), *Hear myself* untuk tes mic. Tanpa echo cancellation:
  pakai headphone atau push-to-talk.
- Codec: **Opus** 24 kbit/s + FEC bila semua pendengar mendukung, kalau tidak
  **IMA ADPCM** 16 kHz (64 kbit/s) yang ada di semua build — jadi build tanpa
  libopus (mis. macOS CI saat ini) tetap bisa ngobrol dengan yang lain.
- Audio = frame biner 20 ms di koneksi WebSocket yang sama; server hanya
  me-relay (tidak decode/mix). Tiap pendengar punya antrean audio sendiri
  (64 frame): kalau koneksinya lambat, **frame audionya** yang dibuang, edit
  scene & chat tidak pernah tertahan dan tidak ada yang di-kick gara-gara voice.
- Penerima: jitter buffer per pembicara (prefill 60 ms, maks ±240 ms delay,
  urut ulang + concealment / FEC), diputar oleh thread audio SDL sehingga frame
  editor yang lambat tidak membuat suara patah.
- Batas: `RT_MAX_VOICE` orang per room (default 16). Bandwidth upload server ≈
  pembicara × pendengar × 24–64 kbit/s.
- Setting tersimpan di `collab.json` → `"voice"` (mode, ambang, gain, volume,
  device, tombol PTT, mute).
- macOS: app meminta izin mikrofon (`NSMicrophoneUsageDescription`).

Kode: server `server/realtime/src/{chat,voice}.rs`; client
`net/CollabClient.hpp` (sinyal + chat), `net/VoicePacket.hpp`,
`VoiceCodec.hpp` (codec, jitter buffer, gate), `VoiceChat.hpp` (SDL3),
`src/cpp/ui/CollabChatPanel.cpp`.

## 3. Jalankan lokal (dev)

```bash
cd server/realtime && make run          # ws://127.0.0.1:9230/ws, token "dev", data di ./data
# editor: Server = ws://127.0.0.1:9230/ws, Token = dev
```

Test:

```bash
cd server/realtime && make lint test     # test Rust (unit + end-to-end, termasuk chat/voice)
nix-shell --run "cmake --build build --target TestCollabClient TestVoiceChat"
./build/bin/TestCollabClient             # offline: codec + aturan konflik
./build/bin/TestVoiceChat                # codec voice, jitter buffer, gate (tanpa device)
ILMEEE_RT_URL=ws://127.0.0.1:9230/ws ILMEEE_RT_TOKEN=dev ./build/bin/TestCollabClient
# file project: SHA-256, aturan ignore, lalu publish -> download fresh -> update
ILMEEE_RT_URL=ws://127.0.0.1:9230/ws ILMEEE_RT_TOKEN=dev ./build/bin/TestProjectSync
# + cek "1 file gagal tidak menghentikan yang lain" (menghapus blob di server):
ILMEEE_RT_URL=... ILMEEE_RT_TOKEN=dev ILMEEE_RT_FILES_DIR=server/realtime/data/files ./build/bin/TestProjectSync
# LAN: server dengan RT_DISCOVERY_PORT=9231 RT_SERVER_ID=lan-test, lalu
ILMEEE_RT_URL=ws://127.0.0.1:9230/ws ILMEEE_RT_TOKEN=dev ILMEEE_LAN_UDP=9231 ./build/bin/TestLanDiscovery
```

## 4. Protokol (untuk tool lain)

Envelope sama dengan IPC engine (`include/core_engine/net/Message.hpp`):
`{"v":1,"type":…,"payload":{…}}`, request pakai `id`, balasan pakai `re`.

| Arah | Pesan | Payload |
|------|-------|---------|
| C→S | `hello` (event, pertama) | `{protocol:1, role, pid, token}` |
| S→C | `welcome` / `bye` | `{protocol, role:"realtime", connection, server}` / `{reason, retry:false}` |
| C→S | `room.join` (request) | `{room, name, color, project_id?}` → `{self, room, seq, fresh, project_id, updated_unix, peers[], state[], locks[]}` |
| C→S | `room.leave` (request) | `{}` |
| C→S | `op` | `{key, slot, data}` atau `{key, del:true}` |
| S→C | `op` (ke semua, termasuk pengirim) | `{seq, from, key, slot, data, del}` |
| C→S | `presence` | objek bebas ≤ 4 KB; editor: `{scene, selection, selectionName, cam:[x,y,z,yaw,pitch,fov], cursor:[x,y,z]\|null, panel}` |
| S→C | `presence` | `{from, data}` |
| S→C | `peer.joined` / `peer.left` | `{id, name, color, presence}` / `{id, reason}` |
| S→C | `notice` | `{level, message}` |
| HTTP | `GET /rooms` + `Authorization: Bearer <token>` | `{rooms:[{name, peers:[{name,color,voice,scene}], objects, scenes:[{path,objects}], seq, updated_unix, project_id, voice, chat_messages, chat_last_unix, files:{count,bytes,updated_unix}\|null}], file_uploads, file_store}` (terbaru dulu; 401 bila token salah) |
| HTTP | `POST /files/missing` | `{hashes:[sha256…]}` → `{missing:[…]}` |
| HTTP | `POST /files/upload-urls` | `{files:[{hash,size}]}` (maks. 1000) → `{direct:true, uploads:[{hash,url,headers}]}` = presigned PUT langsung ke object store (R2), blob yang sudah ada tidak dicantumkan; `{direct:false}` bila server tanpa object store (LAN/disk) → pakai `PUT /files/blob`. 413/507 dicek sebelum menandatangani |
| HTTP | `POST /files/confirm` | `{files:[{hash,size}]}` setelah upload langsung → `{confirmed[], failed[]}`; server cek ukuran + SHA-256 di object store, yang salah dihapus. Editor meng-upload ulang yang `failed` lewat `PUT /files/blob` |
| HTTP | `PUT /files/blob/<sha256>` | isi file mentah; 201 disimpan, 200 sudah ada, 400 isi ≠ hash, 413 terlalu besar, 507 penyimpanan penuh |
| HTTP | `GET /files/blob/<sha256>` | isi file (404 bila tidak ada) |
| HTTP | `PUT /rooms/<room>/files` | `{by, files:[{path,hash,size}]}` → `{ok,count,bytes,updated_unix}`; 409 `{missing}` bila blob belum di-upload; 400 path tidak aman (`..`, absolut, `\`, `:`) |
| HTTP | `GET /rooms/<room>/files` | manifest `{by, files[], total, updated_unix}`; 404 bila belum ada |
| HTTP | `PATCH /rooms/<room>/files` | `{by, set:[{path,hash,size}], del:[path]}` → `{ok,count,bytes,updated_unix}`; 409 `{missing}`; manifest dibuat bila belum ada; tetap *linked* bila manifest-nya linked |
| S→C | `files.changed` (ke semua di room) | `{set[], del[], by, updated_unix}` — dikirim setiap `PATCH` berhasil |
| C→S | `ping` (request) | `{}` → `{unix}` |
| C→S | `lock.acquire` / `lock.release` | `{key}` (maks. 16 lock/antrian per peer) |
| S→C | `lock` (ke semua) | `{key, holder, queue[]}` — holder 0 = bebas; tabel lock juga ada di reply `room.join` sebagai `locks[]` |
| C→S | `chat.send` (request) | `{text}` → `{id, unix}`; gagal bila kosong/terlalu panjang/terlalu cepat |
| S→C | `chat` (ke semua, termasuk pengirim) | `{id, from, name, color, text, unix}` — reply `room.join` juga membawa `chat[]` (50 terbaru, lama → baru) + `chat_more` |
| C→S | `chat.history` (request) | `{before?: id, limit?: ≤100}` → `{messages[], more}` |
| C→S / S→C | `chat.typing` | `{}` / `{from}` (ke yang lain) |
| C→S | `voice.join` / `voice.state` / `voice.leave` | `{muted, deafened, codecs:["opus","adpcm"]}` / `{muted?, deafened?}` / `{}` |
| S→C | `voice` (ke semua) | `{from, in, muted, deafened, codecs[]}`; `peers[]` di join / `peer.joined` membawa `voice` (null = tidak di voice); reply `room.join` membawa `voice_max`. Voice penuh → `notice` + `voice {from:self, in:false}` |
| C→S biner | audio | `[0x01][codec][seq u16 LE][payload ≤1200]` — codec 1 = Opus 48 kHz mono 20 ms, 2 = IMA ADPCM 16 kHz (header 4 byte + 160 byte) |
| S→C biner | audio | `[0x81][codec][seq u16 LE][from u32 LE][payload]` ke anggota voice lain yang tidak deafen; diabaikan bila pengirim muted / bukan anggota voice / > ±55 frame/s |

Key editor: objek = `o<objectId 16 hex>` dengan slot `data`
(`{blob, parent, rigCamera, name}`, blob = base64 `.ilmeeescene` 1 entity) dan
`xform` (`{p, r, s}`); setting scene = key `env`, Canvas = key `ui`, keduanya
slot `data`. Key tanpa awalan milik *home scene* room (`scenes/main.ilmeeescene`,
atau `{path}` di key `scene` pada room lama). Scene lain memakai key yang sama
dengan awalan `s<FNV-1a 64 dari path, 16 hex>/`, dan `<awalan>scene` slot `data`
= `{path}`. Lock memakai key yang sama. Detail:
`include/core_engine/CollabCodec.hpp`.
