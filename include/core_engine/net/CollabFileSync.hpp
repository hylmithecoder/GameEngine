#pragma once
// Live project-file sync for a joined workspace (editor side of roadmap 22).
//
// While the editor is in a room, a worker thread keeps the project folder and
// the server's copy of the project (online: Cloudflare R2 behind ilmeee-cloud;
// LAN: the Hub's server) in step:
//
//   every ~2 s (or at once on files.changed): scan the folder (hashes cached by
//   size + mtime, so only touched files are read), then PlanFileSync against
//   the server manifest and the base = what this device and THIS server last
//   agreed on (<project>/.ilmeee/collab-base/<server>__<room>.json):
//     saved / imported here          -> upload + PATCH (peers get files.changed)
//     changed on the server          -> download, replace atomically
//     deleted on one side            -> deleted on the other (local copies go
//                                       to .ilmeee/collab-trash/, never lost)
//     changed on both sides          -> keep both: ours becomes a
//                                       "<name>.conflict-<who>-<time>.<ext>"
//                                       (not a scene saved in the room, whose
//                                       content everyone has: see NoteShared)
//
// Because the base is per server, a project edited online and then opened on
// LAN (or offline, then online) reconciles both ways on the next join: the
// side that did not change since the last agreement follows the other one.
// Source files sync per save (whole file), never per keystroke.
//
// Threading: Start/Stop/NotifyRemote/Poll from the editor thread; Poll hands
// back what happened since the last call.
#include "Message.hpp"
#include "ProjectSync.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ilmeee::net {

struct CollabFileSyncOptions {
  std::string url; // ws:// or wss:// of the collab server
  std::string token;
  std::string room;
  std::filesystem::path projectDir;
  std::string by;       // our display name (shown to peers, used in conflict copies)
  double intervalSecs = 2.0;
  double fullRefreshSecs = 60.0; // re-read the whole manifest (missed events)
};

struct CollabFileEvent {
  enum class Kind {
    Log,        // message only
    Downloaded, // path now holds the server's version (reload it)
    BatchDone,  // all downloads of this sync round are now on disk
    Removed,    // path was deleted by a peer (moved to collab-trash)
    Uploaded,   // our change went out
    Conflict,   // path changed on both sides; ours is at `other`
  };
  Kind kind = Kind::Log;
  std::string path;
  std::string other;
  std::string message;
  bool error = false;
};

struct CollabFileStatus {
  bool running = false;
  bool uploadsAllowed = true; // false once the server refused (403)
  std::string phase;          // "Scanning", "Uploading", "Idle", ...
  std::size_t files = 0;      // files in the project (last scan)
  std::size_t pendingUp = 0, pendingDown = 0;
  std::uint64_t lastSyncUnix = 0;
  std::string lastError;
};

// Base key for a server + room ("realtimeprotokol.ilmeee.com__mygame").
std::string CollabBaseKey(const std::string &wsUrl, const std::string &room);
std::filesystem::path CollabBaseFile(const std::filesystem::path &projectDir,
                                     const std::string &wsUrl, const std::string &room);

class CollabFileSync {
public:
  CollabFileSync() = default;
  ~CollabFileSync();
  CollabFileSync(const CollabFileSync &) = delete;
  CollabFileSync &operator=(const CollabFileSync &) = delete;

  void Start(const CollabFileSyncOptions &options);
  void Stop();
  bool Running() const { return thread_.joinable(); }

  // files.changed from the room (CollabClient::onFilesChanged).
  void NotifyRemote(const json &payload);
  // Scan now instead of at the next tick (after the editor saved something).
  void Kick();
  // Re-read the full server manifest now (e.g. while waiting for a missing asset).
  void RequestRefresh();
  // Hold scanning while a multi-file local write (e.g. character bake) is in
  // progress so peers receive all files together in one PATCH, then kick when done.
  void BeginLocalWrite();
  void EndLocalWrite();

  // `path` was just saved with content `hash` that every peer already has live
  // (a scene of the room). Two people saving it at once is no conflict: ours
  // replaces the server's version instead of being kept aside.
  void NoteShared(const std::string &path, const std::string &hash);

  std::vector<CollabFileEvent> Poll();
  CollabFileStatus Status() const;

private:
  void Run();
  void Round(bool fullRefresh);
  bool ApplyRemoteEvents();
  void LoadBase();
  void SaveBase();
  void Emit(CollabFileEvent e);
  void SetPhase(const std::string &phase);

  CollabFileSyncOptions opt_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  mutable std::mutex mutex_;
  std::condition_variable wake_;
  bool kicked_ = false;
  bool forceRefresh_ = false;
  int localWrites_ = 0;
  std::vector<json> remoteEvents_;     // guarded by mutex_
  std::vector<CollabFileEvent> out_;   // guarded by mutex_
  std::map<std::string, std::string> shared_; // NoteShared, guarded by mutex_
  CollabFileStatus status_;            // guarded by mutex_

  // Worker-thread only.
  bool haveRemote_ = false;
  std::map<std::string, SyncFile> remote_;
  std::map<std::string, std::string> base_;
  // Our PATCHes not yet echoed back: path -> hash ("" = delete). Remote events
  // for such a path that carry something else are older than ours (the server
  // orders them) and are skipped, like CollabLww does for scene ops.
  std::map<std::string, std::string> pendingEcho_;
};

} // namespace ilmeee::net
