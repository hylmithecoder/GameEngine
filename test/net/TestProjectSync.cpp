// ProjectSync: hashing, path rules, ignore rules, and (when ILMEEE_RT_URL
// points at a realtime server) a full publish -> fresh download round trip.
#include "../../include/core_engine/net/ProjectSync.hpp"
#include "../../include/core_engine/net/CollabFileSync.hpp"
#include "../../include/core_engine/ProjectIdentity.hpp"

#include <thread>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <type_traits>

namespace fs = std::filesystem;
using namespace ilmeee::net;

static int g_checks = 0, g_failed = 0;
#define CHECK(cond)                                                            \
  do {                                                                         \
    ++g_checks;                                                                \
    if (!(cond)) {                                                             \
      ++g_failed;                                                              \
      std::cerr << "  FAIL " << __FILE__ << ":" << __LINE__ << "  " #cond "\n"; \
    }                                                                          \
  } while (0)

static void WriteFile(const fs::path &p, const std::string &data) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary | std::ios::trunc) << data;
}

static std::string ReadFile(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

int main() {
  // ---- SHA-256 test vectors ----
  CHECK(Sha256Hex("", 0) ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(Sha256Hex("abc", 3) ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
  CHECK(Sha256Hex(two.data(), two.size()) ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  {
    const std::string million(1000000, 'a');
    Sha256 h; // fed in odd-sized pieces to exercise the buffering
    for (std::size_t i = 0; i < million.size(); i += 777)
      h.Update(million.data() + i, std::min<std::size_t>(777, million.size() - i));
    CHECK(h.FinishHex() == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
  }

  // ---- paths ----
  CHECK(ValidSyncPath("assets/textures/a.png"));
  CHECK(ValidSyncPath(".ilmeee/project.json"));
  CHECK(!ValidSyncPath("../x"));
  CHECK(!ValidSyncPath("a/../../x"));
  CHECK(!ValidSyncPath("/etc/passwd"));
  CHECK(!ValidSyncPath("C:/Windows"));
  CHECK(!ValidSyncPath("a\\b"));
  CHECK(!ValidSyncPath("a//b"));
  CHECK(!ValidSyncPath(""));
  const std::string utf8 = "assets/\xE6\xAD\xA6\xE5\x99\xA8.pmx"; // 武器.pmx
  CHECK(ValidSyncPath(utf8));

  // Names a Linux project can hold but Windows cannot write.
  CHECK(WindowsNameProblem("assets/textures/a.png").empty());
  CHECK(WindowsNameProblem("assets/console.png").empty());
  CHECK(WindowsNameProblem(utf8).empty());
  CHECK(!WindowsNameProblem("assets/what?.png").empty());
  CHECK(!WindowsNameProblem("a\"b.txt").empty());
  CHECK(!WindowsNameProblem("assets/aux.png").empty());
  CHECK(!WindowsNameProblem("NUL").empty());
  CHECK(!WindowsNameProblem("x/com1.txt").empty());
  CHECK(WindowsNameProblem("x/com0.txt").empty());
  CHECK(!WindowsNameProblem("folder./a.png").empty());
  CHECK(!WindowsNameProblem("a.png ").empty());
  CHECK(PathToUtf8(PathFromUtf8(utf8)) == utf8);

  // ---- ignore rules ----
  CHECK(IsSyncIgnored("build"));
  CHECK(IsSyncIgnored("build/linux/game"));
  CHECK(!IsSyncIgnored("assets/build")); // only the root build/ is output
  CHECK(IsSyncIgnored(".ilmeee/native-scripts/x/lib.so"));
  CHECK(!IsSyncIgnored(".ilmeee/project.json"));
  CHECK(IsSyncIgnored(".ilmeee/sync-state.json"));
  CHECK(IsSyncIgnored("TempScene_Game1.json"));
  CHECK(!IsSyncIgnored("scenes/TempScene_Game1.json"));
  CHECK(IsSyncIgnored("assets/models/a.blend1"));
  CHECK(!IsSyncIgnored("assets/models/a.blend"));
  CHECK(IsSyncIgnored("assets/.DS_Store"));
  CHECK(IsSyncIgnored("compile_commands.json"));
  CHECK(IsSyncIgnored("assets/videos/raw.mov", {"*.mov"}));
  CHECK(IsSyncIgnored("assets/videos/raw.mov", {"assets/videos/"}));
  CHECK(!IsSyncIgnored("assets/videos2/raw.mov", {"assets/videos/"}));

  // ---- scanning ----
  const fs::path root = fs::temp_directory_path() /
                        ("ilmeee-sync-test-" + std::to_string(std::chrono::steady_clock::now()
                                                                  .time_since_epoch()
                                                                  .count()));
  const fs::path src = root / "src";
  WriteFile(src / ".ilmeee/project.json", "{\"name\":\"Demo\"}");
  WriteFile(src / "scenes/main.ilmeeescene", std::string("ILMS\0\1binary", 12));
  WriteFile(src / "assets/textures/a.png", "png bytes");
  WriteFile(src / "assets/textures/copy.png", "png bytes"); // same content
  WriteFile(src / PathFromUtf8(utf8), "pmx");
  WriteFile(src / "build/linux/game", "output");
  WriteFile(src / "assets/raw/huge.wav", "skip me");
  WriteFile(src / ".ilmeeeignore", "# comment\nassets/raw/\n");
  std::string err;
  auto files = ScanProject(src, err);
  CHECK(err.empty());
  CHECK(files.size() == 6); // project.json, scene, 2 png, pmx, .ilmeeeignore
  bool sawUtf8 = false, sawBuild = false, sawRaw = false;
  for (const auto &f : files) {
    sawUtf8 |= f.path == utf8;
    sawBuild |= f.path.rfind("build/", 0) == 0;
    sawRaw |= f.path.rfind("assets/raw/", 0) == 0;
  }
  CHECK(sawUtf8);
  CHECK(!sawBuild);
  CHECK(!sawRaw);
  CHECK(fs::exists(src / ".ilmeee/sync-state.json"));
  auto again = ScanProject(src, err); // from the hash cache
  CHECK(again.size() == files.size());
  for (std::size_t i = 0; i < files.size() && i < again.size(); ++i)
    CHECK(files[i].hash == again[i].hash);

  // A file that grows between listing and hashing (still being copied into the
  // project): size and hash must describe the same content.
  {
    const std::string big = "assets/characters/tex/\xE4\xBD\x93" "2.png"; // 体2.png
    const fs::path grow = root / "grow";
    WriteFile(grow / PathFromUtf8(big), std::string(196608, 'a'));
    const std::string whole = std::string(196608, 'a') + std::string(5000, 'b');
    auto scan = ScanProject(grow, err, [&](const SyncStatus &s) {
      if (s.file == big)
        WriteFile(grow / PathFromUtf8(big), whole);
    });
    CHECK(err.empty() && scan.size() == 1);
    CHECK(!scan.empty() && scan[0].path == big);
    CHECK(!scan.empty() && scan[0].size == whole.size());
    CHECK(!scan.empty() && scan[0].hash == Sha256Hex(whole.data(), whole.size()));
  }

  // ---- WorkspaceCacheDir ----
  const auto cache = WorkspaceCacheDir("wss://realtime.example.com:443/ws", "my-room");
  CHECK(PathToUtf8(cache).find("workspaces/realtime.example.com_443/my-room") != std::string::npos);

  // ---- PlanFileSync (three-way) ----
  {
    auto F = [](const std::string &p, const std::string &h) { return SyncFile{p, h, 1}; };
    const std::string h1(64, '1'), h2(64, '2'), h3(64, '3');
    std::vector<SyncFile> L = {F("same", h1), F("mine", h2), F("theirs", h1), F("both", h2),
                               F("newhere", h1), F("deltheirs", h1), F("editdel", h2)};
    std::vector<SyncFile> R = {F("same", h1), F("mine", h1), F("theirs", h2), F("both", h3),
                               F("newthere", h1), F("dellocal", h1), F("deledit", h2)};
    std::map<std::string, std::string> B = {
        {"same", h1},      {"mine", h1},      {"theirs", h1},    {"both", h1},
        {"deltheirs", h1}, {"dellocal", h1},  {"editdel", h1},   {"deledit", h1}};
    const FileSyncPlan plan = PlanFileSync(L, R, B);
    auto has = [](const auto &v, const std::string &p) {
      for (const auto &x : v)
        if constexpr (std::is_same_v<std::decay_t<decltype(x)>, std::string>) {
          if (x == p)
            return true;
        } else if (x.path == p) {
          return true;
        }
      return false;
    };
    CHECK(has(plan.upload, "mine"));
    CHECK(has(plan.upload, "newhere"));
    CHECK(has(plan.upload, "editdel"));     // we edited, they deleted: edit wins
    CHECK(has(plan.download, "theirs"));
    CHECK(has(plan.download, "newthere"));
    CHECK(has(plan.download, "deledit"));   // we deleted, they edited: edit wins
    CHECK(has(plan.conflicts, "both"));
    CHECK(has(plan.removeRemote, "dellocal"));  // gone here, unchanged there: we deleted it
    CHECK(has(plan.removeLocal, "deltheirs")); // gone there, unchanged here: they deleted it
    CHECK(!has(plan.upload, "same") && !has(plan.download, "same"));
    std::vector<SyncFile> L2 = {}, R2 = {F("x", h1)};
    CHECK(PlanFileSync(L2, R2, {{"x", h1}}).removeRemote.size() == 1);
    CHECK(PlanFileSync(R2, L2, {{"x", h1}}).removeLocal.size() == 1);
    CHECK(PlanFileSync(R2, R2, {}).Empty());
    CHECK(PlanFileSync(R2, R2, {}).agreed.size() == 1);
    // Same content, wrong size on the server: only the list entry is resent.
    std::vector<SyncFile> R3 = {SyncFile{"x", h1, 999}};
    const FileSyncPlan heal = PlanFileSync(R2, R3, {{"x", h1}});
    CHECK(heal.upload.size() == 1 && heal.upload[0].size == 1);
    CHECK(heal.download.empty() && heal.conflicts.empty());
    CHECK(PlanFileSync(L2, L2, {{"x", h1}}).agreed.size() == 1); // gone on both sides
  }
  CHECK(ConflictCopyPath("Assets/a.png", "ana b!", 0) ==
        "Assets/a.conflict-anab-19700101-000000.png");
  CHECK(ConflictCopyPath("Makefile", "", 0) == "Makefile.conflict-peer-19700101-000000");
  CHECK(ConflictCopyPath("dir.v2/README", "x", 0) == "dir.v2/README.conflict-x-19700101-000000");
  CHECK(IsSyncIgnored(".ilmeee/collab-base/a__b.files.json"));
  CHECK(IsSyncIgnored(".ilmeee/collab-trash/x"));
  CHECK(!IsSyncIgnored(".ilmeee/project.json"));
  CHECK(CollabBaseKey("wss://realtimeprotokol.ilmeee.com/ws", "my-game") ==
        "realtimeprotokol.ilmeee.com__my-game");
  CHECK(CollabBaseKey("ws://192.168.1.5:9230/ws", "r") == "192.168.1.5_9230__r");

  // ---- project identity ----
  {
    const fs::path pj = root / "identity";
    WriteFile(pj / ".ilmeee/project.json", R"({"name":"Keep me"})");
    CHECK(ilmeee::ReadProjectId(pj).empty());
    const std::string id = ilmeee::EnsureProjectId(pj);
    CHECK(id.size() == 36 && ilmeee::ValidProjectId(id));
    CHECK(ilmeee::EnsureProjectId(pj) == id); // stable
    CHECK(ReadFile(pj / ".ilmeee/project.json").find("Keep me") != std::string::npos);
    CHECK(ilmeee::NewProjectId() != id);
    CHECK(!ilmeee::ReadProjectIs2D(pj)); // older projects are 3D
    CHECK(ilmeee::WriteProjectIs2D(pj, true) && ilmeee::ReadProjectIs2D(pj));
    CHECK(ilmeee::ReadProjectId(pj) == id);
    CHECK(ilmeee::WriteProjectIs2D(pj, false) && !ilmeee::ReadProjectIs2D(pj));
    CHECK(!ilmeee::ValidProjectId("a/b"));
  }

  // ---- online round trip ----
  const char *url = std::getenv("ILMEEE_RT_URL");
  if (url && *url) {
    const char *tok = std::getenv("ILMEEE_RT_TOKEN");
    const std::string token = tok ? tok : "";
    const std::string room =
        "sync-test-" + std::to_string(std::chrono::system_clock::now().time_since_epoch().count() %
                                      100000000);
    SyncStatus last;
    int calls = 0;
    auto pub = PublishProject(url, token, room, src, "tester", [&](const SyncStatus &s) {
      last = s;
      ++calls;
    });
    if (!pub.ok)
      std::cerr << "  publish: " << pub.error << "\n";
    CHECK(pub.ok);
    CHECK(pub.files == 6);
    CHECK(calls > 0);
    // Second publish: nothing new to send.
    auto pub2 = PublishProject(url, token, room, src, "tester");
    CHECK(pub2.ok);
    CHECK(pub2.transferred == 0);

    const fs::path dst = root / "fresh";
    auto dl = DownloadProject(url, token, room, dst);
    if (!dl.ok)
      std::cerr << "  download: " << dl.error << "\n";
    CHECK(dl.ok);
    CHECK(dl.transferred == 6);
    CHECK(ReadFile(dst / "scenes/main.ilmeeescene") == std::string("ILMS\0\1binary", 12));
    CHECK(ReadFile(dst / PathFromUtf8(utf8)) == "pmx");
    CHECK(!fs::exists(dst / "build"));

    // Up to date: nothing transferred. Then the project changes.
    auto dl2 = DownloadProject(url, token, room, dst);
    CHECK(dl2.ok && dl2.transferred == 0);
    WriteFile(dst / "my-notes.txt", "local only"); // not ours: must survive
    WriteFile(src / "assets/textures/a.png", "png v2");
    fs::remove(src / "assets/textures/copy.png");
    CHECK(PublishProject(url, token, room, src, "tester").ok);
    auto dl3 = DownloadProject(url, token, room, dst);
    CHECK(dl3.ok);
    CHECK(dl3.transferred == 1);
    CHECK(dl3.removed == 1);
    CHECK(ReadFile(dst / "assets/textures/a.png") == "png v2");
    CHECK(!fs::exists(dst / "assets/textures/copy.png"));
    CHECK(fs::exists(dst / "my-notes.txt"));

    // Live sync between two folders of the same workspace (CollabFileSync):
    // an edit / import / delete on one side reaches the other, and an edit on
    // both sides keeps both versions.
    {
      const std::string room4 = room + "-live";
      const fs::path a = root / "live-a", b = root / "live-b";
      WriteFile(a / "assets/hero.png", "hero v1");
      WriteFile(a / "scripts/Player.cpp", "int v = 1;");
      CHECK(PublishProject(url, token, room4, a, "ana").ok);
      CHECK(DownloadProject(url, token, room4, b).ok);
      CollabFileSyncOptions oa{url, token, room4, a, "ana", 0.2, 0.5};
      CollabFileSyncOptions ob{url, token, room4, b, "budi", 0.2, 0.5};
      CollabFileSync sa, sb;
      sa.Start(oa);
      sb.Start(ob);
      auto waitFor = [](auto cond) {
        for (int i = 0; i < 100 && !cond(); ++i)
          std::this_thread::sleep_for(std::chrono::milliseconds(100));
        return cond();
      };
      std::this_thread::sleep_for(std::chrono::milliseconds(800)); // first round: agree
      WriteFile(a / "scripts/Player.cpp", "int v = 2; // saved by ana");
      WriteFile(a / "assets/new.png", "imported");
      CHECK(waitFor([&] { return ReadFile(b / "scripts/Player.cpp") == "int v = 2; // saved by ana"; }));
      CHECK(waitFor([&] { return ReadFile(b / "assets/new.png") == "imported"; }));
      // Drain prior events on peer B before testing atomic multi-file bake + BatchDone.
      (void)sb.Poll();
      sa.BeginLocalWrite();
      WriteFile(a / "assets/characters/hero/hero.bin", "bin bytes");
      WriteFile(a / "assets/characters/hero/hero.gltf", "{\"asset\":{\"version\":\"2.0\"}}");
      // While local write is active, peer A must NOT upload half the bundle.
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      CHECK(!fs::exists(b / "assets/characters/hero/hero.gltf"));
      WriteFile(a / "assets/characters/hero/hero_skin.png", "skin png");
      WriteFile(a / "assets/characters/hero/hero_idle.ilmeeeanim", "idle clip");
      sa.EndLocalWrite();
      std::set<std::string> gotBundle;
      bool sawBatchDone = false;
      CHECK(waitFor([&] {
        for (const auto &e : sb.Poll()) {
          if (e.kind == CollabFileEvent::Kind::Downloaded)
            gotBundle.insert(e.path);
          else if (e.kind == CollabFileEvent::Kind::BatchDone && gotBundle.size() >= 4)
            sawBatchDone = true;
        }
        return sawBatchDone;
      }));
      CHECK(gotBundle.count("assets/characters/hero/hero.gltf") == 1);
      CHECK(gotBundle.count("assets/characters/hero/hero.bin") == 1);
      CHECK(gotBundle.count("assets/characters/hero/hero_skin.png") == 1);
      CHECK(gotBundle.count("assets/characters/hero/hero_idle.ilmeeeanim") == 1);
      CHECK(ReadFile(b / "assets/characters/hero/hero_skin.png") == "skin png");
      // RequestRefresh pulls remote changes immediately without waiting for pollInterval.
      sb.Stop();
      CollabFileSyncOptions obSlow{url, token, room4, b, "budi", 30.0, 60.0};
      sb.Start(obSlow);
      CHECK(waitFor([&] { return sb.Status().phase == "Up to date"; }));
      (void)sa.Poll();
      WriteFile(a / "assets/characters/hero/hero_skin.png", "skin png v2");
      sa.Kick();
      bool uploadedV2 = false;
      CHECK(waitFor([&] {
        for (const auto &e : sa.Poll())
          if (e.kind == CollabFileEvent::Kind::Uploaded &&
              e.path == "assets/characters/hero/hero_skin.png")
            uploadedV2 = true;
        return uploadedV2;
      }));
      sb.RequestRefresh();
      CHECK(waitFor([&] { return ReadFile(b / "assets/characters/hero/hero_skin.png") == "skin png v2"; }));
      sb.Stop();
      sb.Start(ob);
      std::this_thread::sleep_for(std::chrono::milliseconds(500));
      fs::remove(b / "assets/hero.png");
      CHECK(waitFor([&] { return !fs::exists(a / "assets/hero.png"); }));
      CHECK(fs::exists(a / ".ilmeee/collab-trash")); // kept, not lost
      // Both edit the same file before either syncs.
      sa.Stop();
      sb.Stop();
      WriteFile(a / "scripts/Player.cpp", "ana's version");
      WriteFile(b / "scripts/Player.cpp", "budi's version");
      sa.Start(oa);
      CHECK(waitFor([&] { return sa.Status().phase == "Up to date"; }));
      sb.Start(ob);
      bool sawConflict = false;
      CHECK(waitFor([&] {
        for (const auto &e : sb.Poll())
          sawConflict |= e.kind == CollabFileEvent::Kind::Conflict;
        return sawConflict;
      }));
      CHECK(ReadFile(b / "scripts/Player.cpp") == "ana's version");
      bool budiKept = false;
      for (const auto &e : fs::directory_iterator(b / "scripts"))
        budiKept |= e.path().filename().string().find("conflict-budi") != std::string::npos &&
                    ReadFile(e.path()) == "budi's version";
      CHECK(budiKept);
      // ... and the conflict copy reaches ana too.
      CHECK(waitFor([&] {
        for (const auto &e : fs::directory_iterator(a / "scripts"))
          if (e.path().filename().string().find("conflict-budi") != std::string::npos)
            return true;
        return false;
      }));
      sa.Stop();
      sb.Stop();
      // A scene of the room saved by both at once: no copy, the later upload wins.
      const std::string scene = "scenes/shared.ilmeeescene";
      WriteFile(a / scene, "saved by ana");
      WriteFile(b / scene, "saved by budi");
      sa.Start(oa);
      CHECK(waitFor([&] { return sa.Status().phase == "Up to date"; }));
      sb.Start(ob);
      sb.NoteShared(scene, Sha256File(b / scene));
      CHECK(waitFor([&] { return ReadFile(a / scene) == "saved by budi"; }));
      CHECK(ReadFile(b / scene) == "saved by budi");
      sa.Stop();
      sb.Stop();
      // The same scene edited outside the room afterwards: both are kept.
      WriteFile(a / scene, "ana offline");
      WriteFile(b / scene, "budi offline");
      sa.Start(oa);
      CHECK(waitFor([&] { return sa.Status().phase == "Up to date"; }));
      sb.Start(ob);
      sb.NoteShared(scene, "hash of an older save");
      CHECK(waitFor([&] { return ReadFile(b / scene) == "ana offline"; }));
      int sceneCopies = 0;
      for (const auto &e : fs::directory_iterator(b / "scenes"))
        if (e.path().filename().string().find("shared.conflict-budi") == 0) {
          ++sceneCopies;
          CHECK(ReadFile(e.path()) == "budi offline");
        }
      CHECK(sceneCopies == 1);
      sa.Stop();
      sb.Stop();
    }

    // A manifest with the right hash but a wrong size (older editors published
    // a file while it was still being copied): Join must work, and the next
    // editor that has the file corrects the list.
    {
      const std::string room5 = room + "-size";
      const std::string rel = "tex/\xE4\xBD\x93" "2.png";
      const std::string data(300000, 'x');
      const fs::path a = root / "size-a", b = root / "size-b";
      WriteFile(a / PathFromUtf8(rel), data);
      CHECK(PublishProject(url, token, room5, a, "ana").ok);
      const SyncFile wrong{rel, Sha256Hex(data.data(), data.size()), 196608};
      CHECK(PushProjectChanges(url, token, room5, a, {wrong}, {}, "old editor").empty());
      auto sizeOnServer = [&]() -> std::uint64_t {
        for (const auto &f : FetchProjectManifest(url, token, room5).files)
          if (f.path == rel)
            return f.size;
        return 0;
      };
      CHECK(sizeOnServer() == 196608);
      auto dl5 = DownloadProject(url, token, room5, b);
      if (!dl5.ok)
        std::cerr << "  wrong size: " << dl5.error << "\n";
      CHECK(dl5.ok);
      CHECK(ReadFile(b / PathFromUtf8(rel)) == data);
      auto dl6 = DownloadProject(url, token, room5, b);
      CHECK(dl6.ok && dl6.transferred == 0); // not fetched again
      CHECK(FetchProjectFile(url, token, root / "size-c", wrong).empty());
      CollabFileSync heal;
      heal.Start({url, token, room5, b, "budi", 0.2, 0.5});
      for (int i = 0; i < 50 && sizeOnServer() != data.size(); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
      CHECK(sizeOnServer() == data.size());
      heal.Stop();
    }

    // Wrong token / unknown room.
    if (!token.empty())
      CHECK(!DownloadProject(url, "wrong", room, root / "x").ok);
    auto none = DownloadProject(url, token, room + "-nope", root / "y");
    CHECK(!none.ok);
    CHECK(none.error.find("no project files") != std::string::npos);

    // Linked publish (server on this computer with RT_ALLOW_LINKED=1): no
    // blob is uploaded, a fresh download still gets every file.
    if (const char *lk = std::getenv("ILMEEE_RT_LINKED"); lk && *lk) {
      const std::string room3 = room + "-linked";
      auto pl = PublishProjectLinked(url, token, room3, src, "tester");
      if (!pl.ok)
        std::cerr << "  linked publish: " << pl.error << "\n";
      CHECK(pl.ok);
      CHECK(pl.files >= 5 && pl.transferred == 0);
      const fs::path got = root / "linked-copy";
      auto dl4 = DownloadProject(url, token, room3, got);
      CHECK(dl4.ok && dl4.transferred == pl.files);
      CHECK(ReadFile(got / "assets/textures/a.png") == ReadFile(src / "assets/textures/a.png"));
    }

    // One file that cannot be fetched must not stop the others (it used to
    // abort the whole download). Needs the server's blob folder to break it.
    if (const char *fd = std::getenv("ILMEEE_RT_FILES_DIR"); fd && *fd) {
      const fs::path broken = root / "broken";
      WriteFile(broken / "a.txt", "file a");
      WriteFile(broken / "b.txt", "file b, lost on the server");
      WriteFile(broken / "c.txt", "file c");
      const std::string room2 = room + "-broken";
      CHECK(PublishProject(url, token, room2, broken, "tester").ok);
      const std::string hb = Sha256Hex("file b, lost on the server", 26);
      std::error_code rec;
      CHECK(fs::remove(fs::path(fd) / "blobs" / hb.substr(0, 2) / hb, rec));
      const fs::path got = root / "broken-copy";
      auto part = DownloadProject(url, token, room2, got);
      CHECK(!part.ok);
      CHECK(part.failed.size() == 1);
      CHECK(!part.failed.empty() && part.failed[0].rfind("b.txt: ", 0) == 0);
      CHECK(part.transferred == 3 || part.transferred == 2); // .ilmeee state may be listed
      CHECK(ReadFile(got / "a.txt") == "file a");
      CHECK(ReadFile(got / "c.txt") == "file c");
      CHECK(!fs::exists(got / "b.txt"));
      CHECK(part.error.find("could not be downloaded") != std::string::npos);
    }
  } else {
    std::cout << "(ILMEEE_RT_URL not set: online round trip skipped)\n";
  }

  std::error_code ec;
  fs::remove_all(root, ec);
  std::cout << (g_checks - g_failed) << "/" << g_checks << " checks passed\n";
  return g_failed ? 1 : 0;
}
