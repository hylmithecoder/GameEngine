// Realtime collaboration in the editor: Windows > Realtime Collab.
//
// Glue between the scene and ilmeee::net::CollabClient (protocol + conflict
// rules live there, the per-object wire format in CollabCodec.hpp):
//   local  -> room: CollabSync diffs every object against collabBaseline
//                   (what we last sent or applied) and sends only changes.
//                   Transforms are checked every 50 ms (live gizmo drags);
//                   everything else after an edit was recorded, and once a
//                   second as a safety net for edits that record no history.
//   room -> local : CollabApply updates objects in place when their geometry
//                   is unchanged, recreates them otherwise, and rebases the
//                   baseline from the result so nothing echoes back.
// Remote ops that arrive during Play are held and applied after Stop.
//
// Scenes: the room holds all of them, the editor shows one. Keys in this file
// are the scene's own ("o...", "env", "ui"); collabScenePrefix is added on the
// way out and taken off on the way in. Ops of other scenes only land in the
// client's copy of the room (CollabStore), which CollabEnterScene merges from
// when such a scene is opened.
//
// Locks + presence: the selected object is locked for us (server FIFO queue,
// see server/realtime/src/locks.rs). Objects held by someone else are
// read-only here (inspector, gizmo, hierarchy rename/drag, delete). Presence
// carries our scene, selection, editor camera, scene cursor and hovered panel;
// the Scene viewport draws those of everyone in the same scene
// (DrawCollabViewportOverlay).
#include "../../../include/ui/MainWindow.hpp"
#include "../../../include/core_engine/SceneLoader.hpp"
#include "../../../include/core_engine/UserDataDir.hpp"
#include "../../../include/core_engine/ProjectIdentity.hpp"

#include "imgui_internal.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <set>
#include <unordered_set>
#include <cstdlib>
#include <ctime>
#include <fstream>

using namespace ImGui;
using ilmeee::net::CollabOp;
using ilmeee::net::CollabPeer;
using ilmeee::net::CollabState;
namespace collab = ilmeee::collab;
namespace fs = std::filesystem;

namespace {

constexpr float kXformInterval = 0.05f;   // live transform rate (20 Hz)
constexpr float kFullInterval = 1.0f;     // safety full diff
constexpr float kPresenceInterval = 0.1f; // cursor/camera rate (10 Hz, only on change)
constexpr float kLockIdleYield = 30.0f;   // hand a held lock to the queue after this idle
constexpr float kPendingRefreshInterval = 4.0f; // retry / pull manifest while waiting for assets

fs::path CollabSettingsPath() { return ilmeee::UserDataRoot() / "collab.json"; }

uint32_t PackColor(const float c[3]) {
  auto ch = [](float v) { return (uint32_t)std::clamp(v * 255.0f + 0.5f, 0.0f, 255.0f); };
  return ch(c[0]) << 16 | ch(c[1]) << 8 | ch(c[2]);
}

ImVec4 UnpackColor(uint32_t c) {
  return ImVec4((float)(c >> 16 & 255) / 255.0f, (float)(c >> 8 & 255) / 255.0f,
                (float)(c & 255) / 255.0f, 1.0f);
}

// Room names allow [A-Za-z0-9_.-]; derive one from the project folder.
std::string SanitizeRoom(const std::string &in) {
  std::string out;
  for (char c : in)
    if (std::isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.')
      out += c;
    else if (!out.empty() && out.back() != '-')
      out += '-';
  while (!out.empty() && (out.front() == '.' || out.front() == '-'))
    out.erase(out.begin());
  if (out.size() > 64)
    out.resize(64);
  return out;
}

bool SameTextures(const std::vector<ilmeee::SurfaceTexture> &a,
                  const std::vector<ilmeee::SurfaceTexture> &b) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (a[i].surfaceIndex != b[i].surfaceIndex || a[i].texturePath != b[i].texturePath)
      return false;
  return true;
}

std::string LowerExt(const std::string &p) {
  std::string ext = fs::path(p).extension().string();
  for (auto &c : ext)
    c = (char)std::tolower((unsigned char)c);
  return ext;
}

bool IsImagePath(const std::string &p) {
  const std::string ext = LowerExt(p);
  return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".tga" || ext == ".bmp" ||
         ext == ".webp" || ext == ".gif" || ext == ".hdr";
}

bool IsModelCompanionPath(const std::string &p) {
  const std::string ext = LowerExt(p);
  return ext == ".bin" || ext == ".mtl";
}

std::string ParentDirRel(const std::string &p) {
  const size_t slash = p.rfind('/');
  return slash == std::string::npos ? std::string() : p.substr(0, slash);
}

// A scene path another editor told us about: stays inside the project.
bool ValidScenePath(const std::string &p) {
  return ilmeee::net::ValidSyncPath(p) &&
         fs::path(p).extension() == ilmeee::kSceneExtension;
}

ilmeee::net::json ReadJsonFile(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  return in ? ilmeee::net::json::parse(in, nullptr, false) : ilmeee::net::json();
}

void WriteJsonFile(const fs::path &file, const ilmeee::net::json &j) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::path tmp = file;
  tmp += ".tmp";
  bool written = false;
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump();
    out.flush();
    written = static_cast<bool>(out);
  }
  if (written)
    fs::rename(tmp, file, ec);
  else
    fs::remove(tmp, ec);
}

bool IsInsideDir(const std::string &file, const std::string &dir) {
  return !dir.empty() && file.size() > dir.size() &&
         file.compare(0, dir.size(), dir) == 0 && file[dir.size()] == '/';
}

} // namespace

// ---- settings ---------------------------------------------------------------

void MainWindow::LoadCollabSettings() {
  collabSettingsLoaded = true;
  std::snprintf(collabUrl, sizeof collabUrl, "%s", ilmeee::net::kCollabDefaultUrl);
  const char *user = std::getenv("USER");
  std::snprintf(collabName, sizeof collabName, "%s", user && *user ? user : "editor");
  const std::string project = projectHandler.projectPath.empty()
                                  ? std::string("sandbox")
                                  : fs::path(projectHandler.projectPath).filename().string();
  std::snprintf(collabRoom, sizeof collabRoom, "%s", SanitizeRoom(project).c_str());

  std::ifstream f(CollabSettingsPath());
  if (!f)
    return;
  auto j = ilmeee::net::json::parse(f, nullptr, false);
  if (!j.is_object())
    return;
  auto str = [&](const char *k, char *dst, size_t n) {
    if (auto it = j.find(k); it != j.end() && it->is_string() && !it->get<std::string>().empty())
      std::snprintf(dst, n, "%s", it->get<std::string>().c_str());
  };
  str("url", collabUrl, sizeof collabUrl);
  str("token", collabToken, sizeof collabToken);
  str("name", collabName, sizeof collabName);
  // Room is per project: remembered under rooms[<project path>].
  if (auto rooms = j.find("rooms"); rooms != j.end() && rooms->is_object()) {
    auto it = rooms->find(projectHandler.projectPath);
    if (it != rooms->end() && it->is_string())
      std::snprintf(collabRoom, sizeof collabRoom, "%s", it->get<std::string>().c_str());
  }
  if (auto c = j.find("color"); c != j.end() && c->is_number_unsigned()) {
    const ImVec4 v = UnpackColor(c->get<uint32_t>());
    collabColor[0] = v.x;
    collabColor[1] = v.y;
    collabColor[2] = v.z;
  }
  LoadCollabVoiceSettings(j);
}

void MainWindow::SaveCollabSettings() {
  const fs::path path = CollabSettingsPath();
  ilmeee::net::json j = ilmeee::net::json::object();
  if (std::ifstream in(path); in) {
    auto old = ilmeee::net::json::parse(in, nullptr, false);
    if (old.is_object())
      j = old;
  }
  // A LAN server from the Hub is for this session: keep the saved online
  // server, token and room link (the Hub tracks LAN links itself).
  if (!collabSessionServer) {
    j["url"] = collabUrl;
    j["token"] = collabToken;
  }
  j["name"] = collabName;
  j["color"] = PackColor(collabColor);
  if (!j.contains("rooms") || !j["rooms"].is_object())
    j["rooms"] = ilmeee::net::json::object();
  if (!collabSessionServer)
    j["rooms"][projectHandler.projectPath] = collabRoom;
  SaveCollabVoiceSettings(j);
  // Write next to it and rename, so a full disk cannot leave a truncated file.
  const fs::path tmp = path.string() + ".tmp";
  bool written = false;
  {
    std::ofstream out(tmp, std::ios::trunc);
    out << j.dump(2);
    out.flush();
    written = static_cast<bool>(out);
  }
  std::error_code ec; // holds the server token
  fs::permissions(tmp, fs::perms::owner_read | fs::perms::owner_write,
                  fs::perm_options::replace, ec);
  if (written)
    fs::rename(tmp, path, ec);
  else
    fs::remove(tmp, ec);
}

// ---- lifecycle --------------------------------------------------------------

bool MainWindow::CollabJoined() const {
  return collab && collab->State() == CollabState::Joined;
}

void MainWindow::StartCollab() {
  if (!sceneRenderer)
    return;
  SaveCollabSettings();
  StopCollabVoice(); // it talks through the client we are about to replace
  collab = std::make_unique<ilmeee::net::CollabClient>();
  collab->onLog = [this](const std::string &m, bool error) {
    PushMessage(error ? "[WARNING] " + m : m);
  };
  collab->onJoined = [this](const std::vector<CollabOp> &state, bool fresh) {
    // History from before we came is not "new"; a reconnect keeps the mark.
    if (collabChatSeenId == 0 && !collab->Chat().empty())
      collabChatSeenId = collab->Chat().back().id;
    CollabOnJoined(state, fresh);
  };
  collab->onOp = [this](const CollabOp &op) {
    if (collab::KeyPrefix(op.key) != collabScenePrefix)
      return; // another scene: the client's copy of the room has it
    CollabOp local = op;
    local.key = std::string(collab::LocalKey(op.key));
    if (SceneStructureLocked() || collabMergePending)
      collabQueue.push_back(std::move(local));
    else
      CollabApply(local);
  };
  collab->onLockChanged = [this](const std::string &key) {
    if (key != collabWantLock || !collab)
      return;
    const bool mine = collab->LockHolder(key) == collab->Self();
    if (mine && !collabHeldLock) {
      collabLockIdle = 0.0f;
      if (const int i = CollabFindMesh(collab::ParseObjectKey(collab::LocalKey(key)));
          i >= 0)
        PushMessage("[SUCCESS] Realtime collab: your turn, '" +
                    sceneRenderer->GetMesh3DName((size_t)i) + "' is editable now");
    }
    collabHeldLock = mine;
  };
  collab->onFilesChanged = [this](const ilmeee::net::json &p) {
    if (collabFiles)
      collabFiles->NotifyRemote(p);
  };
  collab->onChat = [this](const ilmeee::net::CollabChatMessage &m) { CollabOnChat(m); };
  collab->onVoiceFrame = [this](uint32_t from, uint8_t codec, uint16_t seq,
                                const uint8_t *data, size_t size) {
    if (collabVoice)
      collabVoice->OnFrame(from, codec, seq, data, size);
  };
  collab->onVoiceChanged = [this](uint32_t) {
    if (collabVoice)
      collabVoice->SyncPeers();
  };
  ilmeee::net::CollabOptions o;
  o.url = collabUrl;
  o.token = collabToken;
  o.room = collabRoom;
  o.name = collabName;
  o.color = PackColor(collabColor);
  collabProjectId = projectHandler.projectPath.empty()
                        ? std::string()
                        : ilmeee::EnsureProjectId(projectHandler.projectPath);
  o.projectId = collabProjectId;
  CollabResetScene();
  collabStopPending = collabTakeRoom = false;
  collabHomeScene = collab::kDefaultRoomScene;
  collabScenes.clear();
  collabScenesRevision = ~0ull;
  collabScenesOpened.clear();
  collabDownloadedBatch.clear();
  collabOpsSent = collabOpsApplied = 0;
  collabChatSeenId = 0;
  collabChatError.clear();
  if (!collab->Start(o))
    PushMessage("[ERROR] Realtime collab: " + collab->LastError());
}

void MainWindow::StopCollab() {
  StopCollabVoice();
  if (collab)
    collab->Stop();
  if (collabFiles)
    collabFiles->Stop();
  collabDownloadedBatch.clear();
  collabStopPending = false;
  CollabResetScene();
}

void MainWindow::UpdateCollab(float deltaTime) {
  // Opened from the Hub's "Online workspaces": join that room once the
  // project's scene is up (an empty room takes this scene, so wait for it).
  if (!collabAutoJoinDone && sceneRenderer && !SceneStructureLocked()) {
    const char *room = std::getenv("ILMEEE_COLLAB_ROOM");
    if (!room || !*room) {
      collabAutoJoinDone = true;
    } else if ((collabAutoJoinWait += deltaTime) >= 1.5f) {
      collabAutoJoinDone = true;
      if (!collabSettingsLoaded)
        LoadCollabSettings();
      const std::string clean = SanitizeRoom(room);
      std::snprintf(collabRoom, sizeof collabRoom, "%s", clean.c_str());
      // A workspace on a LAN server (Hub "On this network").
      if (const char *url = std::getenv("ILMEEE_COLLAB_URL"); url && *url) {
        const char *tok = std::getenv("ILMEEE_COLLAB_TOKEN");
        std::snprintf(collabUrl, sizeof collabUrl, "%s", url);
        std::snprintf(collabToken, sizeof collabToken, "%s", tok ? tok : "");
        collabSessionServer = true;
      }
      showCollab = true;
      PushMessage("Realtime collab: joining workspace '" + clean + "' (from the Hub)");
      StartCollab();
    }
  }
  if (!collab)
    return;
  collab->Poll();
  if (collabStopPending) {
    collabStopPending = false;
    StopCollab();
  }
  UpdateCollabVoice();
  UpdateCollabFiles();
  if (!CollabJoined() || !sceneRenderer)
    return;
  if (collabMergePending)
    return; // nothing goes out before the merge dialog is answered

  UpdateCollabLock(deltaTime);
  collabPresenceTimer += deltaTime;
  if (collabPresenceTimer >= kPresenceInterval) {
    collabPresenceTimer = 0.0f;
    SendCollabPresence();
  }

  if (SceneStructureLocked())
    return; // Play mode: neither send runtime changes nor apply remote ones

  if (collabResetPending) {
    CollabEnterScene(); // joined while playing
  } else if (!collabQueue.empty()) {
    std::vector<CollabOp> queued;
    queued.swap(collabQueue);
    for (const auto &op : queued)
      CollabApply(op);
  }

  // Fallback while waiting on missing model/texture files: retry locally and
  // pull the server's file manifest periodically in case files.changed arrived
  // before we joined or was missed.
  if (!collabPendingEntities.empty() || !collabPendingTextures.empty()) {
    collabPendingRefreshTimer += deltaTime;
    if (collabPendingRefreshTimer >= kPendingRefreshInterval) {
      collabPendingRefreshTimer = 0.0f;
      CollabRetryPendingAssets();
      if ((!collabPendingEntities.empty() || !collabPendingTextures.empty()) && collabFiles &&
          collabFiles->Running() && collabFiles->Status().pendingDown == 0)
        collabFiles->RequestRefresh();
    }
  } else {
    collabPendingRefreshTimer = 0.0f;
  }

  collabXformTimer += deltaTime;
  collabFullTimer += deltaTime;
  const bool full = collabDirty || collabFullTimer >= kFullInterval;
  if (full || collabXformTimer >= kXformInterval) {
    CollabSync(full);
    collabXformTimer = 0.0f;
    if (full) {
      collabFullTimer = 0.0f;
      collabDirty = false;
    }
  }

}

// ---- local -> room ----------------------------------------------------------

int MainWindow::CollabFindMesh(uint64_t objectId) const {
  if (!sceneRenderer || !objectId)
    return -1;
  for (size_t i = 0; i < sceneRenderer->GetMesh3DCount(); ++i)
    if (sceneRenderer->meshes3d[i].objectId == objectId)
      return (int)i;
  return -1;
}

static ilmeee::net::json EncodeMeshData(const SceneRenderer &r, size_t i,
                                        const std::string &projectRoot) {
  const ilmeee::SceneEntity e = ilmeee::CaptureSceneEntity(r, i, projectRoot);
  const int parent = r.GetMesh3DParent(i);
  const int cam = r.meshes3d[i].movementRig.camera;
  const uint64_t parentId =
      parent >= 0 && (size_t)parent < r.GetMesh3DCount() ? r.meshes3d[(size_t)parent].objectId : 0;
  const uint64_t camId =
      cam >= 0 && (size_t)cam < r.GetMesh3DCount() ? r.meshes3d[(size_t)cam].objectId : 0;
  return collab::EncodeEntityData(e, parentId, camId);
}

static collab::Xform MeshXform(const SceneRenderer &r, size_t i) {
  return {r.GetMesh3DPosition(i), r.GetMesh3DRotation(i), r.GetMesh3DScale(i)};
}

static ilmeee::IlmeeeScene CaptureEnvironment(const SceneRenderer &r) {
  ilmeee::IlmeeeScene env;
  env.backgroundColor = r.GetBackgroundColor();
  env.npr = r.GetNpr();
  env.bloom = r.GetBloom();
  return env;
}

std::string MainWindow::CaptureCollabCanvas() {
  LoadGameUiForProject();
  if (!hasGameUiCanvas)
    return {};
  ilmeee::IlmeeeScene canvas;
  ilmeee::AppendGameUIToScene(canvas, gameUi);
  return collab::EncodeCanvas(canvas).dump();
}

void MainWindow::CollabRebaseline(size_t i) {
  if (!sceneRenderer || i >= sceneRenderer->GetMesh3DCount())
    return;
  auto &b = collabBaseline[sceneRenderer->meshes3d[i].objectId];
  b.data = EncodeMeshData(*sceneRenderer, i, projectHandler.projectPath).dump();
  b.xform = MeshXform(*sceneRenderer, i);
}

void MainWindow::CollabSync(bool full) {
  SceneRenderer &r = *sceneRenderer;
  std::unordered_set<uint64_t> present;
  present.reserve(r.GetMesh3DCount());
  for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
    auto &mesh = r.meshes3d[i];
    if (!mesh.objectId)
      mesh.objectId = ilmeee::NewObjectId();
    present.insert(mesh.objectId);
    const std::string key = collabScenePrefix + collab::ObjectKey(mesh.objectId);
    auto it = collabBaseline.find(mesh.objectId);
    if (it == collabBaseline.end() && !full) {
      collabDirty = true; // a new object: needs the full pass
      continue;
    }
    if (full) {
      ilmeee::net::json data = EncodeMeshData(r, i, projectHandler.projectPath);
      std::string dumped = data.dump();
      if (it == collabBaseline.end() || it->second.data != dumped) {
        if (collab->Put(key, collab::kSlotData, std::move(data))) {
          ++collabOpsSent;
          if (key == collabWantLock)
            collabLockIdle = 0.0f;
          auto &b = collabBaseline[mesh.objectId];
          const bool created = it == collabBaseline.end();
          b.data = std::move(dumped);
          if (created)
            b.xform = collab::Xform{glm::vec3(NAN)}; // force the xform below
          it = collabBaseline.find(mesh.objectId);
        }
      }
    }
    if (it == collabBaseline.end())
      continue;
    const collab::Xform x = MeshXform(r, i);
    if (!(it->second.xform == x) &&
        collab->Put(key, collab::kSlotXform, collab::EncodeXform(x))) {
      ++collabOpsSent;
      if (key == collabWantLock)
        collabLockIdle = 0.0f;
      it->second.xform = x;
    }
  }

  // Objects that are gone locally (never delete objects still waiting on files).
  for (auto it = collabBaseline.begin(); it != collabBaseline.end();) {
    if (present.contains(it->first) || collabPendingEntities.contains(it->first)) {
      ++it;
      continue;
    }
    if (collab->Delete(collabScenePrefix + collab::ObjectKey(it->first)))
      ++collabOpsSent;
    it = collabBaseline.erase(it);
  }

  if (full) {
    ilmeee::net::json env = collab::EncodeEnvironment(CaptureEnvironment(r));
    std::string dumped = env.dump();
    if (dumped != collabEnvBaseline &&
        collab->Put(collabScenePrefix + collab::kEnvironmentKey, collab::kSlotData,
                    std::move(env))) {
      ++collabOpsSent;
      collabEnvBaseline = std::move(dumped);
    }
    if (std::string ui = CaptureCollabCanvas(); ui != collabUiBaseline) {
      const std::string key = collabScenePrefix + collab::kUiKey;
      if (ui.empty() ? collab->Delete(key)
                     : collab->Put(key, collab::kSlotData, ilmeee::net::json::parse(ui))) {
        ++collabOpsSent;
        collabUiBaseline = std::move(ui);
      }
    }
  }
}

// ---- room -> local ----------------------------------------------------------

namespace {
constexpr char kEntrySep = '\x1f';
std::string EntryId(const std::string &key, const std::string &slot) {
  return key + kEntrySep + slot;
}
std::string EntryKey(const std::string &entry) {
  return entry.substr(0, entry.find(kEntrySep));
}
} // namespace

std::map<std::string, std::string> MainWindow::CollabCaptureEntries() {
  std::map<std::string, std::string> out;
  if (!sceneRenderer)
    return out;
  SceneRenderer &r = *sceneRenderer;
  for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
    auto &mesh = r.meshes3d[i];
    if (!mesh.objectId)
      mesh.objectId = ilmeee::NewObjectId();
    const std::string key = collab::ObjectKey(mesh.objectId);
    out[EntryId(key, collab::kSlotData)] =
        EncodeMeshData(r, i, projectHandler.projectPath).dump();
    out[EntryId(key, collab::kSlotXform)] = collab::EncodeXform(MeshXform(r, i)).dump();
  }
  out[EntryId(collab::kEnvironmentKey, collab::kSlotData)] =
      collab::EncodeEnvironment(CaptureEnvironment(r)).dump();
  if (std::string ui = CaptureCollabCanvas(); !ui.empty())
    out[EntryId(collab::kUiKey, collab::kSlotData)] = std::move(ui);
  return out;
}

fs::path MainWindow::CollabSceneBasePath(const std::string &scene) const {
  if (projectHandler.projectPath.empty())
    return {};
  std::string name = ilmeee::net::CollabBaseKey(collabUrl, collabRoom);
  if (const std::string prefix = CollabKeyPrefix(scene); !prefix.empty())
    name += "." + prefix.substr(0, prefix.size() - 1);
  return fs::path(projectHandler.projectPath) / ".ilmeee" / "collab-base" /
         (name + ".scene.json");
}

void MainWindow::CollabSaveSceneBase() {
  const std::string scene = CurrentSceneRel();
  const fs::path file = CollabSceneBasePath(scene);
  if (file.empty() || !CollabJoined() || collabMergePending || collabResetPending)
    return;
  ilmeee::net::json entries = ilmeee::net::json::object();
  for (auto &[k, v] : CollabCaptureEntries())
    entries[k] = std::move(v);
  WriteJsonFile(file, {{"v", 1},
                       {"room", collabRoom},
                       {"server", collabUrl},
                       {"scene", scene},
                       {"entries", std::move(entries)}});
}

// The scene file on disk was just replaced by the workspace's version, so as
// long as it stays that file nothing in it is a change of ours. Remembered by
// hash next to the entries of our last save, which stay valid otherwise.
void MainWindow::CollabNoteSceneFile(const std::string &scene) {
  const fs::path file = CollabSceneBasePath(scene);
  if (file.empty())
    return;
  ilmeee::net::json j = ReadJsonFile(file);
  if (!j.is_object() || j.value("scene", std::string()) != scene)
    j = {{"v", 1}, {"room", collabRoom}, {"server", collabUrl}, {"scene", scene}};
  j["fileHash"] = ilmeee::net::Sha256File(ilmeee::net::PathFromUtf8(SceneFilePath(scene)));
  WriteJsonFile(file, j);
}

// ---- scenes of the room -------------------------------------------------------

std::string MainWindow::CollabKeyPrefix(const std::string &scene) const {
  return collab::ScenePrefix(scene, collabHomeScene);
}

const std::vector<MainWindow::CollabSceneInfo> &MainWindow::CollabScenes() {
  if (!CollabJoined()) {
    collabScenes.clear();
    collabScenesRevision = ~0ull;
    return collabScenes;
  }
  const auto &store = collab->Store();
  if (collabScenesRevision == store.KeysRevision())
    return collabScenes;
  collabScenesRevision = store.KeysRevision();
  std::map<std::string, CollabSceneInfo> found; // by prefix
  for (const auto &key : store.Keys([](const std::string &) { return true; })) {
    const std::string prefix(collab::KeyPrefix(key));
    const std::string local(collab::LocalKey(key));
    if (prefix.empty() && local == collab::kSceneKey)
      continue; // says which scene is home, not that it has anything
    CollabSceneInfo &info = found[prefix];
    info.prefix = prefix;
    if (prefix.empty())
      info.path = collabHomeScene;
    else if (local == collab::kSceneKey)
      if (const auto *data = store.Find(key, collab::kSlotData); data && data->is_object())
        if (const auto it = data->find("path"); it != data->end() && it->is_string())
          info.path = it->get<std::string>();
    if (collab::ParseObjectKey(local))
      ++info.objects;
  }
  collabScenes.clear();
  for (auto &[prefix, info] : found)
    if (ValidScenePath(info.path) && CollabKeyPrefix(info.path) == prefix)
      collabScenes.push_back(std::move(info));
  std::sort(collabScenes.begin(), collabScenes.end(), [](const auto &a, const auto &b) {
    return a.prefix.empty() != b.prefix.empty() ? a.prefix.empty() : a.path < b.path;
  });
  return collabScenes;
}

bool MainWindow::CollabHasScene(const std::string &scene) {
  const auto &scenes = CollabScenes();
  return std::any_of(scenes.begin(), scenes.end(),
                     [&](const auto &s) { return s.path == scene; });
}

std::string MainWindow::CollabPeerScene(const CollabPeer &peer) const {
  if (!peer.presence.is_object())
    return {};
  const auto it = peer.presence.find("scene");
  if (it == peer.presence.end())
    return collabHomeScene; // an older editor: it only knows that one
  const std::string scene = it->is_string() ? it->get<std::string>() : std::string();
  return ValidScenePath(scene) ? scene : std::string();
}

std::string MainWindow::CollabWhoIsIn(const std::string &scene) const {
  std::string out;
  if (CollabJoined())
    for (const auto &peer : collab->Peers())
      if (CollabPeerScene(peer) == scene)
        out += (out.empty() ? "" : ", ") + peer.name;
  return out;
}

// Forgets everything that is about the open scene; the room is not touched.
void MainWindow::CollabResetScene() {
  collabBaseline.clear();
  collabEnvBaseline.clear();
  collabUiBaseline.clear();
  collabPendingXform.clear();
  collabPendingEntities.clear();
  collabPendingTextures.clear();
  collabPendingRefreshTimer = 0.0f;
  collabOrphans.clear();
  collabQueue.clear();
  collabResetPending = false;
  collabMergePending = false;
  collabMergeState.clear();
  collabMergeRoomWins.clear();
  collabConflicts.clear();
  if (CollabJoined() && !collabWantLock.empty())
    collab->ReleaseLock(collabWantLock);
  collabWantLock.clear();
  collabHeldLock = false;
  collabPeerViews.clear();
  collabLastPresence.clear();
}

// Before another scene replaces the open one (still joined): our last edits
// go to the room and into the scene's file, which is then what we compare
// with when we come back. False: stay in this scene.
bool MainWindow::CollabLeaveScene(std::string &error) {
  if (collabResetPending)
    CollabEnterScene(); // Play stopped this very frame
  if (collabMergePending) {
    error = "First choose what to keep of " + ilmeee::SceneName(CurrentSceneRel());
    return false;
  }
  std::vector<CollabOp> queued;
  queued.swap(collabQueue);
  for (const auto &op : queued)
    CollabApply(op);
  CollabSync(true);
  if (!collabPendingEntities.empty()) {
    // A save now would drop the objects whose models are still downloading.
    PushMessage("[WARNING] Realtime collab: " + CurrentSceneRel() + " was not saved, " +
                std::to_string(collabPendingEntities.size()) +
                " object(s) still wait for their files; the room keeps everything");
  } else if (SceneDirty()) {
    if (!Save3DScene()) { // also saves the base
      error = "Could not save " + CurrentSceneRel();
      return false;
    }
  } else {
    CollabSaveSceneBase();
  }
  return true;
}

// The file of `scene` was deleted here: take it out of the room as well, or a
// new scene of that name would find the old objects.
void MainWindow::CollabForgetScene(const std::string &scene) {
  if (!CollabJoined() || scene == CurrentSceneRel() || !CollabHasScene(scene))
    return;
  if (const std::string who = CollabWhoIsIn(scene); !who.empty()) {
    PushMessage("[WARNING] Realtime collab: " + scene + " was deleted here but " + who +
                " has it open; it stays in the room");
    return;
  }
  const std::string prefix = CollabKeyPrefix(scene);
  for (const auto &key : collab->Store().Keys([&](const std::string &k) {
         return collab::KeyPrefix(k) == prefix && k != collab::kSceneKey;
       }))
    collab->Delete(key);
  std::error_code ec;
  fs::remove(CollabSceneBasePath(scene), ec);
  collabScenesOpened.erase(scene);
  PushMessage("Realtime collab: removed " + scene + " from the room");
}

// The open scene was written while its content is what the room holds: file
// sync need not protect it from someone else's save of the same scene.
void MainWindow::CollabNoteSharedSave(const std::string &path) {
  if (!collabFiles || !CollabJoined() || collabMergePending || collabResetPending ||
      !collabPendingEntities.empty() || SceneRelPath(path) != CurrentSceneRel())
    return;
  collabFiles->NoteShared(CurrentSceneRel(),
                          ilmeee::net::Sha256File(ilmeee::net::PathFromUtf8(path)));
}

void MainWindow::CollabOnSceneSaved(const std::string &path) {
  if (!CollabJoined())
    return;
  std::error_code ec;
  if (!projectHandler.currentScenePath.empty() &&
      fs::equivalent(path, projectHandler.currentScenePath, ec))
    CollabSaveSceneBase(); // the file now holds what the room holds
  if (collabFiles)
    collabFiles->Kick(); // and it goes to the server right away
}

void MainWindow::CollabOnJoined(const std::vector<CollabOp> &, bool fresh) {
  collabDownloadedBatch.clear();
  CollabResetScene();
  if (!sceneRenderer)
    return;
  collabHomeScene = collab::kDefaultRoomScene;
  if (const auto *home = collab->Store().Find(collab::kSceneKey, collab::kSlotData);
      home && home->is_object())
    if (const auto it = home->find("path"); it != home->end() && it->is_string())
      if (const std::string path = it->get<std::string>(); ValidScenePath(path))
        collabHomeScene = path;
  collabScenesRevision = ~0ull;
  StartCollabFiles(); // (re)joined: files catch up too

  if (!collabProjectId.empty() && !collab->RoomProjectId().empty() &&
      collab->RoomProjectId() != collabProjectId)
    PushMessage("[WARNING] Realtime collab: room '" + std::string(collabRoom) +
                "' belongs to another project (" + collab->RoomProjectId() +
                "); joining it anyway");
  if (fresh)
    PushMessage("Realtime collab: room '" + std::string(collabRoom) + "' was empty");
  collabTakeRoom = false;
  CollabEnterScene();
}

// Brings the open scene and the room's version of it together: after joining
// and after opening another scene in the room. Everything of the scene that
// was open before must be gone (CollabLeaveScene).
void MainWindow::CollabEnterScene() {
  const bool takeRoom = collabTakeRoom;
  collabTakeRoom = false;
  CollabResetScene();
  if (!sceneRenderer || !collab)
    return;
  const std::string scene = CurrentSceneRel();
  collabScenePrefix = CollabKeyPrefix(scene);
  if (!projectHandler.projectPath.empty() && !ValidScenePath(scene)) {
    PushMessage("[WARNING] Realtime collab: left room '" + std::string(collabRoom) + "', " +
                scene + " is not a scene inside the project");
    collabScenePrefix = "-"; // matches no key until we are out
    collabStopPending = true; // we may be inside the client's callback
    return;
  }
  if (SceneStructureLocked()) {
    collabResetPending = true;
    PushMessage("[WARNING] Realtime collab: stop Play to load the room's scene");
    return;
  }
  collabScenesOpened.insert(scene);

  std::vector<CollabOp> state = collab->Store().Ops([&](const std::string &key) {
    return collab::KeyPrefix(key) == collabScenePrefix &&
           collab::LocalKey(key) != collab::kSceneKey;
  });
  for (auto &op : state)
    op.key = std::string(collab::LocalKey(op.key));
  if (!collabScenePrefix.empty() &&
      !collab->Store().Has(collabScenePrefix + collab::kSceneKey))
    collab->Put(collabScenePrefix + collab::kSceneKey, collab::kSlotData, {{"path", scene}});
  if (state.empty()) {
    // The room does not have this scene yet: ours becomes the room's.
    collabDirty = true;
    PushMessage("Realtime collab: sharing " + (scene.empty() ? "this scene" : scene) +
                " in room '" + std::string(collabRoom) + "'");
    return;
  }

  // ---- three-way: ours (L) / room (R) / base (B) ----
  std::map<std::string, std::string> R;
  for (const auto &op : state)
    R[EntryId(op.key, op.slot)] = op.data.dump();
  if (takeRoom) { // this computer has no such scene file yet
    std::vector<std::string> all;
    for (const auto &[id, data] : R)
      all.push_back(id);
    collabMergeState = std::move(state);
    CollabFinishJoin(all);
    return;
  }
  const std::map<std::string, std::string> L = CollabCaptureEntries();
  collabMergeState = std::move(state);
  if (L == R) {
    CollabFinishJoin({});
    return;
  }
  std::map<std::string, std::string> B;
  bool haveBase = false;
  if (const auto j = ReadJsonFile(CollabSceneBasePath(scene));
      j.is_object() && j.value("scene", std::string()) == scene) {
    const std::string hash = j.value("fileHash", std::string());
    if (!hash.empty() && !SceneDirty() &&
        hash == ilmeee::net::Sha256File(ilmeee::net::PathFromUtf8(SceneFilePath(scene)))) {
      haveBase = true; // the workspace's own file, untouched here
      B = L;
    } else if (const auto e = j.find("entries"); e != j.end() && e->is_object()) {
      haveBase = true;
      for (auto it = e->begin(); it != e->end(); ++it)
        if (it->is_string())
          B[it.key()] = it->get<std::string>();
    }
  }
  if (!haveBase) {
    // Never synced this scene with this server: we cannot tell which side
    // is newer, so ask instead of silently overwriting one of them.
    collabMergeNoBase = true;
    collabMergePending = true;
    PushMessage("[WARNING] Realtime collab: the workspace's " + scene +
                " differs from yours; choose which one to keep");
    return;
  }
  std::set<std::string> ids;
  for (const auto &[k, v] : L)
    ids.insert(k);
  for (const auto &[k, v] : R)
    ids.insert(k);
  for (const auto &[k, v] : B)
    ids.insert(k);
  std::vector<std::string> roomWins;
  std::set<std::string> conflictKeys;
  size_t oursWin = 0;
  auto get = [](const std::map<std::string, std::string> &m, const std::string &k) {
    auto it = m.find(k);
    return it == m.end() ? std::string() : it->second;
  };
  for (const auto &id : ids) {
    const std::string l = get(L, id), r = get(R, id), b = get(B, id);
    if (l == r)
      continue;
    if (r == b)
      ++oursWin; // only we changed it: CollabSync sends it
    else if (l == b)
      roomWins.push_back(id); // only the room changed it
    else
      conflictKeys.insert(EntryKey(id));
  }
  // A conflicting object is decided as a whole.
  std::erase_if(roomWins, [&](const std::string &id) { return conflictKeys.count(EntryKey(id)); });
  if (conflictKeys.empty()) {
    PushMessage("Realtime collab: merged with room '" + std::string(collabRoom) + "' (" +
                std::to_string(roomWins.size()) + " change(s) from the room, " +
                std::to_string(oursWin) + " of yours sent)");
    CollabFinishJoin(roomWins);
    return;
  }
  collabMergeRoomWins = std::move(roomWins);
  for (const auto &key : conflictKeys) {
    CollabConflict c;
    c.key = key;
    c.name = key == collab::kEnvironmentKey ? std::string("Scene settings")
             : key == collab::kUiKey        ? std::string("Canvas (UI)")
                                            : key;
    if (const int i = CollabFindMesh(collab::ParseObjectKey(key)); i >= 0)
      c.name = sceneRenderer->GetMesh3DName((size_t)i);
    else
      for (const auto &op : collabMergeState)
        if (op.key == key && op.slot == collab::kSlotData)
          c.name = op.data.value("name", key);
    collabConflicts.push_back(std::move(c));
  }
  collabMergeNoBase = false;
  collabMergePending = true;
  PushMessage("[WARNING] Realtime collab: " + std::to_string(collabConflicts.size()) +
              " object(s) were changed both here and in the workspace; choose which to keep");
}

// Applies the room's side of `roomWins` ("key\x1fslot" entries), then sets
// the baselines to the room's state: whatever of ours differs from it is
// sent by the next CollabSync (our side of the merge).
void MainWindow::CollabFinishJoin(const std::vector<std::string> &roomWins) {
  collabMergePending = false;
  const std::vector<CollabOp> state = std::move(collabMergeState);
  collabMergeState.clear();
  collabConflicts.clear();
  collabMergeRoomWins.clear();
  if (!sceneRenderer)
    return;
  const std::set<std::string> wins(roomWins.begin(), roomWins.end());
  std::set<std::string> inRoom;
  for (const auto &op : state)
    if (!op.del && !op.slot.empty())
      inRoom.insert(EntryId(op.key, op.slot));
  // Data before xform per object, parents before children: replay order.
  for (const auto &op : state)
    if (!op.del && wins.count(EntryId(op.key, op.slot)))
      CollabApply(op);
  std::set<std::string> deleted;
  for (const auto &id : wins) {
    const std::string key = EntryKey(id);
    if (inRoom.count(id) || deleted.count(key) ||
        inRoom.count(EntryId(key, collab::kSlotData)))
      continue;
    CollabOp del;
    del.key = key;
    del.del = true;
    CollabApply(del); // the room deleted it
    deleted.insert(key);
  }
  // Keep orphans whose parent is still waiting for its model files to sync.
  std::erase_if(collabOrphans, [&](const auto &kv) {
    return !collabPendingEntities.contains(kv.second);
  });

  collabBaseline.clear();
  collabEnvBaseline.clear();
  collabUiBaseline.clear();
  for (const auto &op : state) {
    if (op.del || op.slot.empty())
      continue;
    if (op.key == collab::kUiKey) {
      collabUiBaseline = op.data.dump();
      continue;
    }
    if (op.key == collab::kEnvironmentKey) {
      collabEnvBaseline = op.data.dump();
      continue;
    }
    const uint64_t id = collab::ParseObjectKey(op.key);
    if (!id || collabPendingEntities.contains(id))
      continue; // pending download: do not let CollabSync delete it from the room
    auto [it, created] = collabBaseline.try_emplace(id);
    if (created)
      it->second.xform = collab::Xform{glm::vec3(NAN)};
    if (op.slot == collab::kSlotData)
      it->second.data = op.data.dump();
    else if (op.slot == collab::kSlotXform)
      collab::DecodeXform(op.data, it->second.xform);
  }
  collabDirty = true;
  RecordEditorHistory();
}

void MainWindow::RenderCollabMergeDialog() {
  if (!collabMergePending)
    return;
  if (!IsPopupOpen("Merge workspace scene###CollabMerge"))
    OpenPopup("Merge workspace scene###CollabMerge");
  SetNextWindowSize(ImVec2(520, 0), ImGuiCond_Appearing);
  if (!BeginPopupModal("Merge workspace scene###CollabMerge", nullptr,
                       ImGuiWindowFlags_NoSavedSettings))
    return;
  if (collabMergeNoBase) {
    TextWrapped("'%s' in workspace '%s' is different from the one open here, and this "
                "computer has not saved this scene while in this workspace before, so it "
                "cannot tell which one is newer.",
                ilmeee::SceneName(CurrentSceneRel()).c_str(), collabRoom);
    Spacing();
    if (Button(LC_USERS " Use the workspace's scene")) {
      // Same as before: the room replaces ours.
      const std::vector<CollabOp> state = std::move(collabMergeState);
      collabMergePending = false;
      while (sceneRenderer && sceneRenderer->GetMesh3DCount() > 0)
        sceneRenderer->RemoveMesh3D(sceneRenderer->GetMesh3DCount() - 1);
      objectName[0] = '\0';
      selectedSurface = -1;
      std::vector<std::string> all;
      for (const auto &op : state)
        if (!op.del && !op.slot.empty())
          all.push_back(EntryId(op.key, op.slot));
      collabMergeState = state;
      CollabFinishJoin(all);
      PushMessage("Realtime collab: loaded the workspace's scene");
      CloseCurrentPopup();
    }
    SetItemTooltip("Your unsaved changes here are dropped; the file on disk stays until you save.");
    SameLine();
    if (Button(LC_SEND " Keep mine (send it to the workspace)")) {
      CollabFinishJoin({});
      PushMessage("Realtime collab: sent your scene to the workspace");
      CloseCurrentPopup();
    }
  } else {
    TextWrapped("These objects of '%s' were changed both here and in workspace '%s' since "
                "you last saved while in it. Everything else was merged.",
                ilmeee::SceneName(CurrentSceneRel()).c_str(), collabRoom);
    Spacing();
    if (BeginTable("##conflicts", 3,
                   ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH |
                       ImGuiTableFlags_ScrollY,
                   ImVec2(0, std::min(300.0f, 28.0f * (float)(collabConflicts.size() + 1))))) {
      TableSetupColumn("Object");
      TableSetupColumn("Workspace", ImGuiTableColumnFlags_WidthFixed, 90);
      TableSetupColumn("Mine", ImGuiTableColumnFlags_WidthFixed, 60);
      TableHeadersRow();
      for (size_t i = 0; i < collabConflicts.size(); ++i) {
        auto &c = collabConflicts[i];
        PushID((int)i);
        TableNextRow();
        TableNextColumn();
        TextUnformatted(c.name.c_str());
        TableNextColumn();
        if (RadioButton("##room", c.useRoom))
          c.useRoom = true;
        TableNextColumn();
        if (RadioButton("##mine", !c.useRoom))
          c.useRoom = false;
        PopID();
      }
      EndTable();
    }
    if (SmallButton("All: workspace"))
      for (auto &c : collabConflicts)
        c.useRoom = true;
    SameLine();
    if (SmallButton("All: mine"))
      for (auto &c : collabConflicts)
        c.useRoom = false;
    Spacing();
    if (Button(LC_CHECK " Apply")) {
      std::vector<std::string> wins = collabMergeRoomWins;
      std::set<std::string> roomKeys;
      for (const auto &c : collabConflicts)
        if (c.useRoom)
          roomKeys.insert(c.key);
      // Room side of a conflicting object = all its slots, or its deletion.
      for (const auto &key : roomKeys) {
        wins.push_back(EntryId(key, collab::kSlotData));
        if (key != collab::kEnvironmentKey && key != collab::kUiKey)
          wins.push_back(EntryId(key, collab::kSlotXform));
      }
      const size_t n = collabConflicts.size();
      CollabFinishJoin(wins);
      PushMessage("Realtime collab: merged (" + std::to_string(n) + " conflict(s) resolved)");
      CloseCurrentPopup();
    }
  }
  SameLine();
  if (Button(LC_LOG_OUT " Leave workspace")) {
    StopCollab();
    CloseCurrentPopup();
  }
  EndPopup();
}

// ---- project files ------------------------------------------------------------

void MainWindow::CollabBeginFileWrite() {
  if (collabFiles)
    collabFiles->BeginLocalWrite();
}

void MainWindow::CollabEndFileWrite() {
  if (collabFiles)
    collabFiles->EndLocalWrite();
}

void MainWindow::CollabKickFiles() {
  if (collabFiles)
    collabFiles->Kick();
}

void MainWindow::StartCollabFiles() {
  if (collabFiles)
    collabFiles->Stop();
  if (!collabFilesEnabled || projectHandler.projectPath.empty())
    return;
  if (!collabFiles)
    collabFiles = std::make_unique<ilmeee::net::CollabFileSync>();
  ilmeee::net::CollabFileSyncOptions o;
  o.url = collabUrl;
  o.token = collabToken;
  o.room = collabRoom;
  o.projectDir = projectHandler.projectPath;
  o.by = collabName;
  collabFiles->Start(o);
}

void MainWindow::CollabRetryPendingAssets(std::unordered_set<uint64_t> *loadedIds) {
  if (!sceneRenderer || SceneStructureLocked())
    return;
  SceneRenderer &r = *sceneRenderer;
  const std::string &root = projectHandler.projectPath;

  if (!collabPendingEntities.empty()) {
    std::vector<std::pair<uint64_t, CollabPendingEntity>> pending;
    pending.reserve(collabPendingEntities.size());
    for (const auto &kv : collabPendingEntities)
      pending.push_back(kv);
    for (const auto &[id, entry] : pending) {
      if (!collabPendingEntities.contains(id))
        continue;
      const std::string full = ilmeee::ResolveAssetPath(entry.externalPath, root);
      std::error_code ec;
      if (!fs::exists(ilmeee::net::PathFromUtf8(full), ec) || ec)
        continue;
      CollabApply(entry.op);
      if (const int idx = CollabFindMesh(id); idx >= 0) {
        if (loadedIds)
          loadedIds->insert(id);
        PushMessage("[SUCCESS] Realtime collab: loaded '" + r.GetMesh3DName((size_t)idx) +
                    "' after syncing project files");
      }
    }
  }

  for (auto it = collabPendingTextures.begin(); it != collabPendingTextures.end();) {
    const int idx = CollabFindMesh(it->first);
    if (idx < 0) {
      it = collabPendingTextures.erase(it);
      continue;
    }
    bool anyBound = false;
    auto &missing = it->second;
    for (auto stIt = missing.begin(); stIt != missing.end();) {
      const std::string full = ilmeee::ResolveAssetPath(stIt->texturePath, root);
      std::error_code ec;
      if (fs::exists(ilmeee::net::PathFromUtf8(full), ec) && !ec &&
          r.BindMesh3DSubmeshTexture((size_t)idx, stIt->surfaceIndex, full)) {
        anyBound = true;
        stIt = missing.erase(stIt);
      } else {
        ++stIt;
      }
    }
    if (anyBound)
      CollabRebaseline((size_t)idx);
    it = missing.empty() ? collabPendingTextures.erase(it) : std::next(it);
  }
}

void MainWindow::CollabProcessDownloadedFiles(const std::set<std::string> &downloaded) {
  if (!sceneRenderer || downloaded.empty() || SceneStructureLocked())
    return;
  SceneRenderer &r = *sceneRenderer;
  const std::string &root = projectHandler.projectPath;

  // 1. Load any remote entities / surface textures that were waiting on files.
  std::unordered_set<uint64_t> newlyLoaded;
  CollabRetryPendingAssets(&newlyLoaded);

  std::set<std::string> downloadedImages, downloadedCompanions;
  bool anyAnimDownloaded = false;
  for (const auto &p : downloaded) {
    if (IsImagePath(p))
      downloadedImages.insert(p);
    else if (IsModelCompanionPath(p))
      downloadedCompanions.insert(p);
    if (LowerExt(p) == ".ilmeeeanim")
      anyAnimDownloaded = true;
  }

  // 2. Hot-reload models, textures and animations already in the open scene.
  std::unordered_set<std::string> reloadedTexPaths;
  for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
    if (newlyLoaded.contains(r.meshes3d[i].objectId))
      continue;
    const ilmeee::SceneEntity e = ilmeee::CaptureSceneEntity(r, i, root);
    const std::string modelPath = ilmeee::NormalizeAssetPath(e.externalPath);
    const std::string modelDir = ParentDirRel(modelPath);

    bool needsModelReload = false;
    if (!modelPath.empty()) {
      if (downloaded.count(modelPath)) {
        needsModelReload = true;
      } else if (!modelDir.empty()) {
        for (const auto &c : downloadedCompanions) {
          if (ParentDirRel(c) == modelDir) {
            needsModelReload = true;
            break;
          }
        }
        // If a texture inside this model's folder arrived and is not already
        // bound on any submesh (e.g. model loaded untextured before textures
        // finished syncing), reload the model so the loader binds it.
        if (!needsModelReload && !downloadedImages.empty()) {
          std::unordered_set<std::string> boundRel;
          for (const auto &st : e.surfaceTextures)
            boundRel.insert(ilmeee::NormalizeAssetPath(st.texturePath));
          for (const auto &img : downloadedImages) {
            if (IsInsideDir(img, modelDir) && !boundRel.count(img)) {
              needsModelReload = true;
              break;
            }
          }
        }
      }
    }

    if (needsModelReload) {
      if (r.ReloadMeshFileInPlace(i)) {
        PushMessage("Realtime collab: reloaded '" + e.name + "' (" + modelPath + ")");
        CollabRebaseline(i);
      } else {
        PushMessage("[WARNING] Realtime collab: could not reload '" + e.name + "' (" + modelPath +
                    ")");
      }
    } else if (!downloadedImages.empty()) {
      for (const auto &st : e.surfaceTextures) {
        if (!downloadedImages.count(ilmeee::NormalizeAssetPath(st.texturePath)))
          continue;
        if (st.surfaceIndex >= r.meshes3d[i].submeshes.size())
          continue;
        const std::string texKey = r.meshes3d[i].submeshes[st.surfaceIndex].texturePath;
        if (!texKey.empty() && reloadedTexPaths.insert(texKey).second) {
          if (r.ReloadTexture(texKey) && r.meshes3d[i].isSprite)
            r.BindMesh3DSubmeshTexture(i, st.surfaceIndex, texKey);
        }
      }
    }

    // Animation clip / controller downloaded or updated: force reload next tick.
    const std::string clipRel = ilmeee::NormalizeAssetPath(e.animation.clip);
    const std::string ctrlRel = ilmeee::NormalizeAssetPath(e.animation.controller);
    const bool clipChanged = !clipRel.empty() && downloaded.count(clipRel) > 0;
    const bool ctrlChanged =
        !ctrlRel.empty() && (downloaded.count(ctrlRel) > 0 || anyAnimDownloaded);
    if (clipChanged || ctrlChanged) {
      auto &mesh = r.meshes3d[i];
      mesh.loadedAnimationPath.clear();
      mesh.animationError.clear();
      mesh.locomotion = {};
    }
  }
}

void MainWindow::UpdateCollabFiles() {
  if (!collabFiles)
    return;
  // An import (file copy, glTF, Asset Library, drag & drop) or a new script
  // rebuilds the asset tree: upload it now instead of at the next 2 s scan.
  if (projectHandler.assetTreeVersion != collabSeenTreeVersion) {
    collabSeenTreeVersion = projectHandler.assetTreeVersion;
    collabFiles->Kick();
  }
  bool treeChanged = false;
  bool batchReady = false;
  auto remember = [this](std::string line) {
    collabRecentFiles.push_back(std::move(line));
    if (collabRecentFiles.size() > 12)
      collabRecentFiles.erase(collabRecentFiles.begin());
  };
  using Kind = ilmeee::net::CollabFileEvent::Kind;
  for (auto &e : collabFiles->Poll()) {
    switch (e.kind) {
    case Kind::Log:
      PushMessage((e.error ? "[WARNING] Realtime collab: " : "Realtime collab: ") + e.message);
      break;
    case Kind::Downloaded:
      remember("in   " + e.path);
      collabDownloadedBatch.insert(ilmeee::NormalizeAssetPath(e.path));
      if (CollabJoined() && ValidScenePath(e.path))
        CollabNoteSceneFile(e.path);
      break;
    case Kind::BatchDone:
      treeChanged = true;
      batchReady = true;
      break;
    case Kind::Removed:
      treeChanged = true;
      remember("del  " + e.path);
      PushMessage("Realtime collab: " + e.path +
                  " was deleted by someone else (a copy is in .ilmeee/collab-trash)");
      break;
    case Kind::Conflict:
      treeChanged = true;
      remember("both " + e.path);
      PushMessage("[WARNING] Realtime collab: " + e.message);
      break;
    case Kind::Uploaded:
      remember("out  " + e.path);
      if (!ValidScenePath(e.path))
        break;
      if (e.message == "deleted")
        CollabForgetScene(e.path);
      else if (!collabScenesOpened.contains(e.path) && CollabHasScene(e.path)) {
        // Someone in that scene may save over it before it is opened here.
        const std::string copy =
            ".ilmeee/collab-trash/" +
            ilmeee::net::ConflictCopyPath(e.path, "offline", (std::int64_t)std::time(nullptr));
        const fs::path from = ilmeee::net::PathFromUtf8(SceneFilePath(e.path));
        const fs::path to = ilmeee::net::PathFromUtf8(SceneFilePath(copy));
        std::error_code ec;
        fs::create_directories(to.parent_path(), ec);
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        PushMessage("[WARNING] Realtime collab: " + e.path + " was changed on this computer "
                    "outside the room; open it to merge those changes into the room" +
                    (ec ? std::string() : " (a copy is in " + copy + ")"));
      }
      break;
    }
  }
  if (!batchReady && !collabDownloadedBatch.empty() && collabFiles->Status().pendingDown == 0) {
    treeChanged = true;
    batchReady = true;
  }
  if (treeChanged && !projectHandler.projectPath.empty()) {
    projectHandler.rootAsset = projectHandler.BuildAssetTree(projectHandler.projectPath);
    collabSeenTreeVersion = projectHandler.assetTreeVersion; // our own rebuild: no kick
  }
  if (!batchReady || collabDownloadedBatch.empty() || !sceneRenderer || SceneStructureLocked())
    return;
  std::set<std::string> batch;
  batch.swap(collabDownloadedBatch);
  CollabProcessDownloadedFiles(batch);
}

void MainWindow::CollabApply(const CollabOp &op) {
  if (!sceneRenderer)
    return;
  SceneRenderer &r = *sceneRenderer;
  const std::string &root = projectHandler.projectPath;
  ++collabOpsApplied;

  if (op.key == collab::kEnvironmentKey) {
    ilmeee::IlmeeeScene env;
    if (op.del || !collab::DecodeEnvironment(op.data, env))
      return;
    r.SetBackgroundColor(env.backgroundColor.r, env.backgroundColor.g,
                         env.backgroundColor.b, env.backgroundColor.a);
    r.SetNpr(env.npr);
    r.SetBloom(env.bloom);
    collabEnvBaseline = collab::EncodeEnvironment(CaptureEnvironment(r)).dump();
    return;
  }

  if (op.key == collab::kUiKey) {
    // An edit of ours that is not sent yet goes out after this one and wins.
    if (!collabUiBaseline.empty() && CaptureCollabCanvas() != collabUiBaseline) {
      collabDirty = true;
      return;
    }
    LoadGameUiForProject(); // or it would load the file's Canvas over this one
    const uint64_t selected =
        selectedUiElement >= 0 && (size_t)selectedUiElement < gameUi.elements.size()
            ? gameUi.elements[(size_t)selectedUiElement].objectId
            : 0;
    if (op.del) {
      gameUi = ilmeee::DefaultGameUI();
      hasGameUiCanvas = false;
      selectedUiElement = -1;
    } else {
      ilmeee::IlmeeeScene canvas;
      ilmeee::GameUI ui;
      if (!collab::DecodeCanvas(op.data, canvas) || !ilmeee::GameUIFromScene(canvas, ui)) {
        PushMessage("[WARNING] Realtime collab: could not decode the Canvas");
        return;
      }
      gameUi = std::move(ui);
      hasGameUiCanvas = true;
      if (selectedUiElement >= 0) {
        selectedUiElement = -1;
        for (size_t i = 0; i < gameUi.elements.size(); ++i)
          if (selected && gameUi.elements[i].objectId == selected)
            selectedUiElement = (int)i;
      }
    }
    renamingUi = -1;
    collabUiBaseline = CaptureCollabCanvas();
    return;
  }

  const uint64_t id = collab::ParseObjectKey(op.key);
  if (!id)
    return;

  if (op.del) {
    collabPendingXform.erase(id);
    collabPendingEntities.erase(id);
    collabPendingTextures.erase(id);
    collabOrphans.erase(id);
    const int idx = CollabFindMesh(id);
    if (idx < 0)
      return;
    r.RemoveMesh3D((size_t)idx); // with its children, as the sender did
    std::unordered_set<uint64_t> present;
    for (const auto &m : r.meshes3d)
      present.insert(m.objectId);
    std::erase_if(collabBaseline, [&](const auto &kv) { return !present.contains(kv.first); });
    bool selectionAlive = false;
    for (size_t i = 0; i < r.GetMesh3DCount() && !selectionAlive; ++i)
      selectionAlive = r.GetMesh3DName(i) == objectName;
    if (!selectionAlive) {
      objectName[0] = '\0';
      selectedSurface = -1;
    }
    return;
  }

  if (op.slot == collab::kSlotXform) {
    collab::Xform x;
    if (!collab::DecodeXform(op.data, x))
      return;
    const int idx = CollabFindMesh(id);
    if (idx < 0) {
      collabPendingXform[id] = x; // its data comes later
      return;
    }
    r.SetMesh3DTransform((size_t)idx, x.p, x.r, x.s);
    collabBaseline[id].xform = MeshXform(r, (size_t)idx);
    return;
  }

  if (op.slot != collab::kSlotData)
    return;
  collab::EntityData ed;
  if (!collab::DecodeEntityData(op.data, ed)) {
    PushMessage("[WARNING] Realtime collab: could not decode object " + op.key);
    return;
  }
  ed.entity.objectId = id;
  // Editors before the path fix sent Windows separators; compare and load
  // with '/' so "Assets\x.pmx" and "Assets/x.pmx" are the same object.
  ed.entity.externalPath = ilmeee::NormalizeAssetPath(ed.entity.externalPath);
  for (auto &st : ed.entity.surfaceTextures)
    st.texturePath = ilmeee::NormalizeAssetPath(st.texturePath);

  int idx = CollabFindMesh(id);
  // Keep the transform we have; the xform slot owns it.
  collab::Xform x;
  if (idx >= 0)
    x = MeshXform(r, (size_t)idx);
  else if (auto p = collabPendingXform.find(id); p != collabPendingXform.end())
    x = p->second;
  ed.entity.position = x.p;
  ed.entity.rotationEuler = x.r;
  ed.entity.scale = x.s;

  bool sameGeometry = false;
  if (idx >= 0) {
    const ilmeee::SceneEntity cur = ilmeee::CaptureSceneEntity(r, (size_t)idx, root);
    sameGeometry = cur.kind == ed.entity.kind &&
                   cur.externalPath == ed.entity.externalPath &&
                   ed.entity.kind != ilmeee::PrimitiveKind::WorldText;
    if (sameGeometry) {
      const bool texturesChanged =
          !SameTextures(cur.surfaceTextures, ed.entity.surfaceTextures);
      if (texturesChanged)
        for (uint32_t s = 0; s < r.meshes3d[(size_t)idx].submeshes.size(); ++s)
          r.ClearMesh3DSubmeshTexture((size_t)idx, s);
      ilmeee::ApplySceneEntityState(r, (size_t)idx, ed.entity, root, texturesChanged);
    }
  }

  if (!sameGeometry) {
    const int old = idx;
    if (old >= 0)
      r.meshes3d[(size_t)old].objectId = 0; // the replacement takes the id
    const int created = ilmeee::LoadSceneEntity(r, ed.entity, root);
    if (created < 0) {
      if (old >= 0)
        r.meshes3d[(size_t)old].objectId = id;
      // Keep collabPendingXform[id] intact and retry once the project-relative
      // model file finishes downloading via CollabFileSync.
      if (!ed.entity.externalPath.empty() && ilmeee::net::ValidSyncPath(ed.entity.externalPath)) {
        auto &pe = collabPendingEntities[id];
        const bool alreadyLogged = pe.logged && pe.externalPath == ed.entity.externalPath;
        pe.op = op;
        pe.externalPath = ed.entity.externalPath;
        pe.logged = true;
        if (!alreadyLogged) {
          if (collabFiles && collabFiles->Running())
            PushMessage("Realtime collab: waiting for '" + ed.entity.externalPath +
                        "' to sync before loading '" + ed.entity.name + "'...");
          else
            PushMessage("[WARNING] Realtime collab: could not load '" + ed.entity.name + "' (" +
                        ed.entity.externalPath + " missing; enable project file sync)");
        }
      } else {
        PushMessage("[WARNING] Realtime collab: could not load '" + ed.entity.name +
                    "'" + (ed.entity.externalPath.empty() ? std::string()
                                                          : " (" + ed.entity.externalPath +
                                                                " missing in this project?)"));
      }
      return;
    }
    idx = created;
    if (old >= 0) {
      // Hand the old object's children and place over, then drop it.
      for (size_t j = 0; j < r.GetMesh3DCount(); ++j)
        if (r.GetMesh3DParent(j) == old)
          r.SetMesh3DParent(j, idx, false);
      r.SetMesh3DParent((size_t)idx, r.GetMesh3DParent((size_t)old), false);
      r.RemoveMesh3D((size_t)old);
      idx = CollabFindMesh(id);
      if (idx < 0)
        return;
    }
  }

  collabPendingEntities.erase(id);
  collabPendingXform.erase(id);

  // Track any surface textures that could not be bound yet (still syncing).
  std::vector<ilmeee::SurfaceTexture> missingTex;
  for (const auto &st : ed.entity.surfaceTextures) {
    if (st.texturePath.empty() || !ilmeee::net::ValidSyncPath(st.texturePath))
      continue;
    if (r.GetMesh3DSubmeshTexture((size_t)idx, st.surfaceIndex).empty())
      missingTex.push_back(st);
  }
  if (missingTex.empty())
    collabPendingTextures.erase(id);
  else
    collabPendingTextures[id] = std::move(missingTex);

  // Parent link (by object id; the parent may not have arrived yet).
  const int curParent = r.GetMesh3DParent((size_t)idx);
  const uint64_t curParentId = curParent >= 0 ? r.meshes3d[(size_t)curParent].objectId : 0;
  if (curParentId != ed.parentId) {
    if (!ed.parentId) {
      r.SetMesh3DParent((size_t)idx, -1, false);
    } else if (const int p = CollabFindMesh(ed.parentId); p >= 0) {
      r.SetMesh3DParent((size_t)idx, p, false);
      collabOrphans.erase(id);
    } else {
      collabOrphans[id] = ed.parentId;
    }
  }
  r.meshes3d[(size_t)idx].movementRig.camera = CollabFindMesh(ed.rigCameraId);

  // Children that were waiting for this object.
  for (auto it = collabOrphans.begin(); it != collabOrphans.end();) {
    if (it->second != id) {
      ++it;
      continue;
    }
    if (const int child = CollabFindMesh(it->first); child >= 0) {
      r.SetMesh3DParent((size_t)child, CollabFindMesh(id), false);
      CollabRebaseline((size_t)child);
    }
    it = collabOrphans.erase(it);
  }
  if (const int now = CollabFindMesh(id); now >= 0)
    CollabRebaseline((size_t)now);
}

// ---- window -----------------------------------------------------------------

void MainWindow::RenderCollabWindow() {
  if (!collabSettingsLoaded)
    LoadCollabSettings();
  if (!Begin(LC_USERS " Realtime Collab###RealtimeCollab", &showCollab)) {
    End();
    return;
  }
  const CollabState state = collab ? collab->State() : CollabState::Offline;
  const bool active = state == CollabState::Connecting || state == CollabState::Joining ||
                      state == CollabState::Joined;

  BeginDisabled(active);
  InputText("Server", collabUrl, sizeof collabUrl);
  InputText("Token", collabToken, sizeof collabToken, ImGuiInputTextFlags_Password);
  SetItemTooltip("ILMEEE_RT_TOKEN of the server (ask whoever runs it)");
  InputText("Room", collabRoom, sizeof collabRoom, ImGuiInputTextFlags_CharsNoBlank);
  SetItemTooltip("Everyone in the same room works on the same project; each can have\n"
                 "another scene open. A-Z a-z 0-9 _ - .");
  InputText("Name", collabName, sizeof collabName);
  ColorEdit3("Color", collabColor, ImGuiColorEditFlags_NoInputs);
  EndDisabled();

  const bool locked = SceneStructureLocked();
  if (!active) {
    BeginDisabled(locked || !sceneRenderer || collabRoom[0] == '\0');
    if (Button(LC_LOG_IN " Join room")) {
      const std::string room = SanitizeRoom(collabRoom);
      std::snprintf(collabRoom, sizeof collabRoom, "%s", room.c_str());
      StartCollab();
    }
    EndDisabled();
    if (locked)
      TextDisabled("Stop the game first.");
    TextWrapped("The room holds every scene you open in it. A scene it does not have yet is "
                "taken from you; otherwise only what changed since you last saved in this "
                "room is taken from it, and if both sides changed the same object you "
                "choose which to keep.");
  } else if (Button(LC_LOG_OUT " Leave room")) {
    StopCollab();
  }

  Separator();
  ImVec4 color(0.6f, 0.6f, 0.6f, 1.0f);
  if (state == CollabState::Joined)
    color = ImVec4(0.3f, 0.9f, 0.4f, 1.0f);
  else if (state == CollabState::Failed)
    color = ImVec4(1.0f, 0.4f, 0.3f, 1.0f);
  else if (active)
    color = ImVec4(1.0f, 0.8f, 0.3f, 1.0f);
  TextColored(color, "%s", ilmeee::net::ToString(state));
  if (collab && !collab->LastError().empty()) {
    SameLine();
    TextWrapped("%s", collab->LastError().c_str());
  }
  if (state == CollabState::Joined) {
    Text("Room seq %llu   sent %zu   applied %zu", (unsigned long long)collab->Seq(),
         collabOpsSent, collabOpsApplied);
    {
      const size_t unread = CollabUnreadChat();
      const std::string label = unread ? LC_MESSAGES_SQUARE " Chat & voice (" + std::to_string(unread) + " new)###chatbtn"
                                       : std::string(LC_MESSAGES_SQUARE " Chat & voice###chatbtn");
      if (Button(label.c_str()))
        showCollabChat = true;
      if (collabVoice && collabVoice->Active()) {
        SameLine();
        TextColored(ImVec4(0.3f, 0.9f, 0.4f, 1.0f), "in voice%s",
                    collabVoice->Muted() ? " (muted)" : "");
      }
    }
    if (locked && !collabQueue.empty())
      TextDisabled("%zu remote change(s) wait for Stop", collabQueue.size());

    SeparatorText(LC_LAYERS " Scenes in this room");
    const std::string openScene = CurrentSceneRel();
    std::string goTo;
    for (const auto &shared : CollabScenes()) {
      PushID(shared.path.c_str());
      std::string label = ilmeee::SceneName(shared.path) + "   " +
                          std::to_string(shared.objects) + " object(s)";
      if (const std::string who = CollabWhoIsIn(shared.path); !who.empty())
        label += "   " + who;
      BeginDisabled(locked);
      if (Selectable(label.c_str(), shared.path == openScene))
        goTo = shared.path;
      EndDisabled();
      SetItemTooltip("Open this scene. You stay in the room; the scene you leave is saved.");
      PopID();
    }

    SeparatorText(LC_USERS " People");
    ColorButton("##me", ImVec4(collabColor[0], collabColor[1], collabColor[2], 1.0f),
                ImGuiColorEditFlags_NoTooltip, ImVec2(12, 12));
    SameLine();
    Text("%s (you)", collabName);
    for (const auto &peer : collab->Peers()) {
      PushID((int)peer.id);
      ColorButton("##c", UnpackColor(peer.color), ImGuiColorEditFlags_NoTooltip,
                  ImVec2(12, 12));
      SameLine();
      if (peer.voice.inVoice) {
        const bool talking = collabVoice && collabVoice->PeerSpeaking(peer.id);
        TextColored(talking ? ImVec4(0.3f, 0.95f, 0.4f, 1.0f) : ImVec4(0.6f, 0.6f, 0.6f, 1.0f),
                    "%s", peer.voice.muted ? LC_MIC_OFF : talking ? LC_AUDIO_LINES : LC_MIC);
        SameLine();
      }
      std::string selected, panel;
      bool held = false;
      float cam[6] = {};
      bool hasCam = false;
      const std::string peerScene = CollabPeerScene(peer);
      const bool elsewhere = !peerScene.empty() && peerScene != openScene;
      if (peer.presence.is_object() && !elsewhere) {
        const std::string key = peer.presence.value("selection", std::string());
        if (const int i = CollabFindMesh(collab::ParseObjectKey(collab::LocalKey(key)));
            i >= 0) {
          selected = sceneRenderer->GetMesh3DName((size_t)i);
          held = collab->LockHolder(key) == peer.id;
        }
        panel = peer.presence.value("panel", std::string());
        if (auto c = peer.presence.find("cam"); c != peer.presence.end() && c->is_array() &&
                                                 c->size() >= 5) {
          hasCam = true;
          for (size_t n = 0; n < 5; ++n)
            cam[n] = (*c)[n].is_number() ? (*c)[n].get<float>() : 0.0f;
        }
      }
      if (selected.empty())
        Text("%s", peer.name.c_str());
      else
        Text("%s  -  %s %s", peer.name.c_str(), held ? "editing" : "waiting for",
             selected.c_str());
      if (hasCam) {
        SameLine();
        if (SmallButton(LC_LOCATE " Go to view")) {
          sceneRenderer->camera3d.Set3DPose(glm::vec3(cam[0], cam[1], cam[2]),
                                            cam[3], cam[4]);
        }
        SetItemTooltip("Move your editor camera to where %s is looking from", peer.name.c_str());
      }
      if (elsewhere) {
        SameLine();
        TextDisabled("in %s", ilmeee::SceneName(peerScene).c_str());
        SameLine();
        BeginDisabled(locked);
        if (SmallButton(LC_LAYERS " Go to scene"))
          goTo = peerScene;
        EndDisabled();
      }
      if (!panel.empty())
        TextDisabled("    in %s", panel.c_str());
      PopID();
    }

    if (!goTo.empty())
      RequestOpenScene(goTo);

    SeparatorText(LC_EYE " Show in Scene view");
    Checkbox("Cameras", &collabShowCameras);
    SameLine();
    Checkbox("Cursors", &collabShowCursors);
    SameLine();
    Checkbox("Selections", &collabShowSelections);
    TextDisabled("Selecting an object locks it for you; others queue and see it\n"
                 "read-only until you select something else (or after %d s idle\n"
                 "while someone waits).", (int)kLockIdleYield);

    SeparatorText(LC_FOLDER_SYNC " Project files");
    if (Checkbox("Sync saves and imports", &collabFilesEnabled)) {
      if (collabFilesEnabled)
        StartCollabFiles();
      else if (collabFiles)
        collabFiles->Stop();
    }
    SetItemTooltip("Saved scripts, imported assets and saved scenes go to the workspace "
                   "and arrive in everyone's project folder (whole file per save).");
    if (collabFiles && collabFilesEnabled) {
      const auto st = collabFiles->Status();
      if (!st.lastError.empty())
        TextColored(ImVec4(1.0f, 0.6f, 0.3f, 1.0f), "%s: %s", st.phase.c_str(),
                    st.lastError.c_str());
      else
        Text("%s   %zu files", st.phase.c_str(), st.files);
      if (st.pendingUp || st.pendingDown)
        TextDisabled("%zu to send, %zu to receive", st.pendingUp, st.pendingDown);
      if (!collabPendingEntities.empty() || !collabPendingTextures.empty())
        TextDisabled("Waiting for %zu object(s) / %zu texture(s) to sync...",
                     collabPendingEntities.size(), collabPendingTextures.size());
      if (!st.uploadsAllowed)
        TextDisabled("This server does not store project files: receive only.");
      for (auto it = collabRecentFiles.rbegin(); it != collabRecentFiles.rend(); ++it)
        TextDisabled("%s", it->c_str());
    }
  }
  End();
}

// ---- locks ------------------------------------------------------------------

std::string MainWindow::CollabKeyOf(size_t i) const {
  if (!sceneRenderer || i >= sceneRenderer->GetMesh3DCount() ||
      !sceneRenderer->meshes3d[i].objectId)
    return {};
  return collabScenePrefix + collab::ObjectKey(sceneRenderer->meshes3d[i].objectId);
}

std::string MainWindow::CollabPeerName(uint32_t id) const {
  if (collab)
    if (const auto *p = collab->FindPeer(id))
      return p->name;
  return "someone";
}

bool MainWindow::CollabLockedByOther(size_t i) const {
  if (!CollabJoined())
    return false;
  const std::string key = CollabKeyOf(i);
  if (key.empty())
    return false;
  const uint32_t holder = collab->LockHolder(key);
  return holder != 0 && holder != collab->Self();
}

// Name of whoever holds `i` or one of its descendants ("" = nobody else).
std::string MainWindow::CollabSubtreeHeldBy(size_t i) const {
  if (!CollabJoined() || !sceneRenderer)
    return {};
  const SceneRenderer &r = *sceneRenderer;
  for (size_t j = 0; j < r.GetMesh3DCount(); ++j) {
    bool inside = false;
    for (int k = (int)j, guard = 0; k >= 0 && guard < 4096; k = r.GetMesh3DParent((size_t)k), ++guard)
      if ((size_t)k == i) {
        inside = true;
        break;
      }
    if (inside && CollabLockedByOther(j))
      return CollabPeerName(collab->LockHolder(CollabKeyOf(j)));
  }
  return {};
}

// Selection == the lock we want. Level-triggered: whenever we are neither the
// holder nor in the queue (first select, lock event lost, reconnect) ask again.
void MainWindow::UpdateCollabLock(float dt) {
  const int sel = SelectedMeshIndex();
  const std::string want = sel >= 0 ? CollabKeyOf((size_t)sel) : std::string();
  if (want != collabWantLock) {
    if (!collabWantLock.empty())
      collab->ReleaseLock(collabWantLock);
    collabWantLock = want;
    collabHeldLock = false;
    collabLockIdle = 0.0f;
    collabLockAsk = 1e9f; // ask right away
  }
  if (want.empty())
    return;
  const bool mine = collab->LockHolder(want) == collab->Self();
  collabLockAsk += dt;
  if (!mine && collab->QueuePosition(want) == 0 && collabLockAsk >= 1.0f) {
    collab->AcquireLock(want);
    collabLockAsk = 0.0f;
  }
  if (!mine) {
    collabHeldLock = false;
    return;
  }
  collabHeldLock = true;
  // Holding an object nobody waits for costs nothing; holding one others
  // queue for without touching it blocks them, so give it up after a while.
  const auto &locks = collab->Locks();
  const auto it = locks.find(want);
  if (it == locks.end() || it->second.queue.empty()) {
    collabLockIdle = 0.0f;
    return;
  }
  collabLockIdle += dt;
  if (collabLockIdle >= kLockIdleYield) {
    PushMessage("[WARNING] Realtime collab: handed '" + std::string(objectName) + "' to " +
                CollabPeerName(it->second.queue.front()) + " (idle " +
                std::to_string((int)kLockIdleYield) + " s); you are back in the queue");
    CollabYieldLock();
  }
}

// Give the lock to the next in line and queue up behind them.
void MainWindow::CollabYieldLock() {
  if (!CollabJoined() || collabWantLock.empty())
    return;
  collab->ReleaseLock(collabWantLock);
  collab->AcquireLock(collabWantLock); // processed in order: lands at the back
  collabHeldLock = false;
  collabLockIdle = 0.0f;
  collabLockAsk = 0.0f;
}

// ---- presence ---------------------------------------------------------------

namespace {
float Round2(float v) { return std::round(v * 100.0f) / 100.0f; }

// "<icon> Inspector###Inspector" -> "Inspector"
std::string PanelName(const ImGuiWindow *w) {
  if (!w)
    return {};
  while (w->ParentWindow && (w->Flags & ImGuiWindowFlags_ChildWindow))
    w = w->ParentWindow;
  std::string name = w->Name;
  if (const auto hash = name.find("###"); hash != std::string::npos)
    name = name.substr(hash + 3);
  else if (const auto hash2 = name.find("##"); hash2 != std::string::npos)
    name = name.substr(0, hash2);
  std::string out;
  for (unsigned char c : name) // drop icon-font glyphs
    if (c < 0x80)
      out += (char)c;
  while (!out.empty() && out.front() == ' ')
    out.erase(out.begin());
  if (out.size() > 40)
    out.resize(40);
  return out;
}
} // namespace

void MainWindow::SendCollabPresence() {
  const int sel = SelectedMeshIndex();
  const auto &cam = sceneRenderer->camera3d;
  const glm::vec3 eye = cam.Eye(); // 2D view: an equivalent 3D camera
  ilmeee::net::json presence = {
      {"scene", CurrentSceneRel()},
      {"selection", sel >= 0 ? CollabKeyOf((size_t)sel) : std::string()},
      {"selectionName", sel >= 0 ? std::string(objectName) : std::string()},
      {"cam",
       {Round2(eye.x), Round2(eye.y), Round2(eye.z),
        Round2(cam.yaw), Round2(cam.pitch), Round2(cam.fovDeg)}},
      {"panel", PanelName(GImGui ? GImGui->HoveredWindow : nullptr)},
  };
  if (collabCursorValid)
    presence["cursor"] = {Round2(collabCursor.x), Round2(collabCursor.y),
                          Round2(collabCursor.z)};
  else
    presence["cursor"] = nullptr;
  std::string dumped = presence.dump();
  if (dumped != collabLastPresence && collab->SetPresence(presence))
    collabLastPresence = std::move(dumped);
}

// ---- inspector / hierarchy --------------------------------------------------

bool MainWindow::RenderCollabInspectorBanner(int meshIndex) {
  if (meshIndex < 0 || !CollabJoined())
    return false;
  const std::string key = CollabKeyOf((size_t)meshIndex);
  const auto &locks = collab->Locks();
  const auto it = locks.find(key);
  if (it == locks.end())
    return false;
  const auto &lock = it->second;
  const uint32_t self = collab->Self();

  if (lock.holder == self) {
    if (lock.queue.empty())
      return false;
    std::string waiting;
    for (uint32_t id : lock.queue)
      waiting += (waiting.empty() ? "" : ", ") + CollabPeerName(id);
    TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "%zu waiting: %s", lock.queue.size(),
                waiting.c_str());
    SameLine();
    if (SmallButton(LC_HAND " Hand over"))
      CollabYieldLock();
    SetItemTooltip("Let the next person edit this object; you queue behind them.\n"
                   "Happens on its own after %d s without changes.",
                   (int)kLockIdleYield);
    Separator();
    return false;
  }

  const CollabPeer *holder = collab->FindPeer(lock.holder);
  const ImVec4 color = holder ? UnpackColor(holder->color) : ImVec4(1, 0.5f, 0.3f, 1);
  ColorButton("##holder", color, ImGuiColorEditFlags_NoTooltip, ImVec2(12, 12));
  SameLine();
  TextColored(color, "Locked: %s is editing this", CollabPeerName(lock.holder).c_str());
  if (const size_t pos = collab->QueuePosition(key))
    TextDisabled("You are #%zu in the queue - it unlocks when it's your turn.", pos);
  else
    TextDisabled("Joining the queue...");
  Separator();
  return true;
}

void MainWindow::DrawCollabHierarchyTag(size_t i) {
  if (!CollabJoined())
    return;
  const std::string key = CollabKeyOf(i);
  const uint32_t holder = collab->LockHolder(key);
  if (holder == 0 || holder == collab->Self())
    return;
  const CollabPeer *p = collab->FindPeer(holder);
  const std::string tag = (p ? p->name : std::string("someone"));
  const ImU32 col = ColorConvertFloat4ToU32(p ? UnpackColor(p->color) : ImVec4(1, 0.5f, 0.3f, 1));
  const ImVec2 mn = GetItemRectMin(), mx = GetItemRectMax();
  const ImVec2 ts = CalcTextSize(tag.c_str());
  const float right = GetWindowPos().x + GetWindowContentRegionMax().x;
  const ImVec2 at(std::max(mn.x, right - ts.x - 6.0f), mn.y + (mx.y - mn.y - ts.y) * 0.5f);
  ImDrawList *dl = GetWindowDrawList();
  dl->AddRectFilled(ImVec2(at.x - 12, at.y - 1), ImVec2(at.x + ts.x + 4, at.y + ts.y + 1),
                    IM_COL32(20, 20, 24, 220), 4.0f);
  dl->AddCircleFilled(ImVec2(at.x - 6, at.y + ts.y * 0.5f), 3.5f, col);
  dl->AddText(at, col, tag.c_str());
}

// ---- scene viewport overlay -------------------------------------------------

namespace {
struct OverlayView {
  glm::mat4 viewProj;
  ImVec2 min, size;
  bool Project(const glm::vec3 &p, ImVec2 &out) const {
    const glm::vec4 c = viewProj * glm::vec4(p, 1.0f);
    if (c.w <= 1e-4f)
      return false;
    out.x = min.x + (c.x / c.w * 0.5f + 0.5f) * size.x;
    out.y = min.y + (0.5f - c.y / c.w * 0.5f) * size.y; // image is V-flipped
    return true;
  }
  void Line(ImDrawList *dl, const glm::vec3 &a, const glm::vec3 &b, ImU32 col, float t) const {
    ImVec2 pa, pb;
    if (Project(a, pa) && Project(b, pb))
      dl->AddLine(pa, pb, col, t);
  }
};

glm::vec3 YawPitchForward(float yawDeg, float pitchDeg) {
  const float y = glm::radians(yawDeg), p = glm::radians(pitchDeg);
  return glm::normalize(glm::vec3(std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)));
}

void NameTag(ImDrawList *dl, ImVec2 at, ImU32 col, const std::string &text) {
  const ImVec2 ts = CalcTextSize(text.c_str());
  dl->AddRectFilled(at, ImVec2(at.x + ts.x + 8, at.y + ts.y + 4), col, 4.0f);
  dl->AddText(ImVec2(at.x + 4, at.y + 2), IM_COL32(15, 15, 18, 255), text.c_str());
}

bool ReadVec(const ilmeee::net::json &j, size_t n, float *out) {
  if (!j.is_array() || j.size() < n)
    return false;
  for (size_t k = 0; k < n; ++k) {
    if (!j[k].is_number())
      return false;
    out[k] = j[k].get<float>();
  }
  return true;
}

// Nearest hit of the ray with any mesh's oriented bounding box.
bool RayHitBoxes(const SceneRenderer &r, const glm::vec3 &ro, const glm::vec3 &rd, float &bestT) {
  bool hit = false;
  for (size_t i = 0; i < r.GetMesh3DCount(); ++i) {
    if (r.IsMesh3DLight(i) || r.IsMesh3DCamera(i))
      continue;
    glm::vec3 bmin, bmax;
    if (!r.GetMesh3DLocalBounds(i, bmin, bmax))
      continue;
    const glm::mat4 inv = glm::inverse(r.GetMesh3DWorldModel(i));
    const glm::vec3 o = glm::vec3(inv * glm::vec4(ro, 1.0f));
    const glm::vec3 d = glm::vec3(inv * glm::vec4(rd, 0.0f));
    float t0 = 0.0f, t1 = 1e30f;
    bool ok = true;
    for (int a = 0; a < 3 && ok; ++a) {
      if (std::fabs(d[a]) < 1e-8f) {
        ok = o[a] >= bmin[a] && o[a] <= bmax[a];
        continue;
      }
      float ta = (bmin[a] - o[a]) / d[a], tb = (bmax[a] - o[a]) / d[a];
      if (ta > tb)
        std::swap(ta, tb);
      t0 = std::max(t0, ta);
      t1 = std::min(t1, tb);
      ok = t0 <= t1;
    }
    // t0 is measured in the box's (scaled) space: map the hit back to world.
    if (ok && t0 > 0.0f) {
      const glm::vec3 local = o + d * t0;
      const glm::vec3 world = glm::vec3(r.GetMesh3DWorldModel(i) * glm::vec4(local, 1.0f));
      const float t = glm::dot(world - ro, rd);
      if (t > 0.0f && t < bestT) {
        bestT = t;
        hit = true;
      }
    }
  }
  return hit;
}
} // namespace

void MainWindow::DrawCollabViewportOverlay(ImVec2 vpMin, ImVec2 vpSize, bool hovered) {
  if (!sceneRenderer || !CollabJoined()) {
    collabCursorValid = false;
    return;
  }
  SceneRenderer &r = *sceneRenderer;

  // Our own cursor, as a world point other editors can draw.
  collabCursorValid = false;
  if (hovered) {
    const ImVec2 m = GetIO().MousePos;
    glm::vec3 ro, rd;
    if (r.ScreenToRay(m.x - vpMin.x, m.y - vpMin.y, ro, rd)) {
      float t = 1e30f;
      RayHitBoxes(r, ro, rd, t);
      if (glm::vec3 g; r.ScreenToGround(m.x - vpMin.x, m.y - vpMin.y, g))
        t = std::min(t, glm::dot(g - ro, rd));
      if (t > 1e29f)
        t = 5.0f; // looking at the sky: a point ahead of the camera
      // A 2D view's rays start far behind the scene.
      collabCursor = ro + rd * (r.camera3d.ortho ? t : std::min(t, 500.0f));
      collabCursorValid = true;
    }
  }

  const OverlayView v{r.GetCamera3DProj() * r.GetCamera3DView(), vpMin, vpSize};
  ImDrawList *dl = GetWindowDrawList();
  dl->PushClipRect(vpMin, ImVec2(vpMin.x + vpSize.x, vpMin.y + vpSize.y), true);
  const float k = 1.0f - std::exp(-GetIO().DeltaTime * 14.0f); // smoothing

  for (auto it = collabPeerViews.begin(); it != collabPeerViews.end();)
    it = collab->FindPeer(it->first) ? std::next(it) : collabPeerViews.erase(it);

  const std::string openScene = CurrentSceneRel();
  for (const auto &peer : collab->Peers()) {
    if (!peer.presence.is_object() || CollabPeerScene(peer) != openScene) {
      collabPeerViews.erase(peer.id); // in another scene
      continue;
    }
    const ImVec4 c4 = UnpackColor(peer.color);
    const ImU32 col = ColorConvertFloat4ToU32(c4);
    const ImU32 colSoft = ColorConvertFloat4ToU32(ImVec4(c4.x, c4.y, c4.z, 0.35f));
    auto &view = collabPeerViews[peer.id];

    // targets from presence, smoothed so 10 Hz updates move fluidly
    float cam[6], cur[3];
    const bool hasCam = ReadVec(peer.presence.value("cam", ilmeee::net::json()), 6, cam);
    const bool hasCur = ReadVec(peer.presence.value("cursor", ilmeee::net::json()), 3, cur);
    if (hasCam) {
      const glm::vec3 p(cam[0], cam[1], cam[2]);
      if (!view.primed || !view.hasCam) {
        view.camPos = p;
        view.yaw = cam[3];
        view.pitch = cam[4];
      }
      view.camPos += (p - view.camPos) * k;
      float dy = std::fmod(cam[3] - view.yaw + 540.0f, 360.0f) - 180.0f;
      view.yaw += dy * k;
      view.pitch += (cam[4] - view.pitch) * k;
    }
    if (hasCur) {
      const glm::vec3 p(cur[0], cur[1], cur[2]);
      if (!view.hasCursor)
        view.cursor = p;
      view.cursor += (p - view.cursor) * k;
    }
    view.hasCam = hasCam;
    view.hasCursor = hasCur;
    view.primed = true;

    // their selection: box around the object
    if (collabShowSelections) {
      const uint64_t selId =
          collab::ParseObjectKey(
              collab::LocalKey(peer.presence.value("selection", std::string())));
      if (const int si = CollabFindMesh(selId); si >= 0) {
        glm::vec3 bmin, bmax;
        const glm::mat4 model = r.GetMesh3DWorldModel((size_t)si);
        if (r.GetMesh3DLocalBounds((size_t)si, bmin, bmax)) {
          glm::vec3 c[8];
          for (int n = 0; n < 8; ++n)
            c[n] = glm::vec3(model * glm::vec4(n & 1 ? bmax.x : bmin.x, n & 2 ? bmax.y : bmin.y,
                                               n & 4 ? bmax.z : bmin.z, 1.0f));
          static const int edges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                           {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
          for (const auto &e : edges)
            v.Line(dl, c[e[0]], c[e[1]], col, 2.0f);
          ImVec2 top(1e9f, 1e9f);
          for (const auto &p : c)
            if (ImVec2 s; v.Project(p, s) && s.y < top.y)
              top = s;
          if (top.y < 1e8f) {
            const bool held =
                collab->LockHolder(collabScenePrefix + collab::ObjectKey(selId)) == peer.id;
            NameTag(dl, ImVec2(top.x - 4, top.y - 22), col,
                    peer.name + (held ? " (editing)" : " (waiting)"));
          }
        } else if (ImVec2 s; v.Project(r.GetMesh3DWorldPosition((size_t)si), s)) {
          dl->AddCircle(s, 14.0f, col, 0, 2.0f);
          NameTag(dl, ImVec2(s.x + 16, s.y - 10), col, peer.name);
        }
      }
    }

    // their editor camera: a small frustum where they are looking from
    if (collabShowCameras && view.hasCam &&
        glm::length(view.camPos - r.camera3d.Eye()) > 0.3f) {
      const glm::vec3 f = YawPitchForward(view.yaw, view.pitch);
      glm::vec3 right = glm::cross(f, glm::vec3(0, 1, 0));
      right = glm::length(right) < 1e-4f ? glm::vec3(1, 0, 0) : glm::normalize(right);
      const glm::vec3 up = glm::cross(right, f);
      const float depth = 0.6f;
      const float hh = std::tan(glm::radians(std::clamp(cam[5], 10.0f, 120.0f)) * 0.5f) * depth;
      const float hw = hh * 16.0f / 9.0f;
      const glm::vec3 o = view.camPos, m = o + f * depth;
      const glm::vec3 q[4] = {m + right * hw + up * hh, m - right * hw + up * hh,
                              m - right * hw - up * hh, m + right * hw - up * hh};
      for (int n = 0; n < 4; ++n) {
        v.Line(dl, o, q[n], col, 1.5f);
        v.Line(dl, q[n], q[(n + 1) % 4], col, 1.5f);
      }
      v.Line(dl, m + up * hh, m + up * hh * 1.5f, col, 2.0f); // "up" tick
      if (ImVec2 s; v.Project(o, s)) {
        dl->AddCircleFilled(s, 4.0f, col);
        NameTag(dl, ImVec2(s.x + 6, s.y + 4), col, peer.name + " (camera)");
      }
    }

    // their cursor in the scene
    if (collabShowCursors && view.hasCursor) {
      if (ImVec2 s; v.Project(view.cursor, s)) {
        dl->AddCircleFilled(s, 10.0f, colSoft);
        const ImVec2 tip = s;
        dl->AddTriangleFilled(tip, ImVec2(tip.x + 4, tip.y + 15), ImVec2(tip.x + 11, tip.y + 10), col);
        dl->AddTriangle(tip, ImVec2(tip.x + 4, tip.y + 15), ImVec2(tip.x + 11, tip.y + 10),
                        IM_COL32(15, 15, 18, 255), 1.0f);
        NameTag(dl, ImVec2(tip.x + 12, tip.y + 12), col, peer.name);
      }
    }
  }
  dl->PopClipRect();
}
