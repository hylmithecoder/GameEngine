// Project files for online workspaces: an editor on a fresh device can join a
// workspace without having the project folder.
//
// The publisher uploads its project to the realtime server (content-addressed:
// each file is stored once under its SHA-256, plus one manifest per room). A
// joiner downloads the manifest and only the files it does not have yet into
// a cache folder (WorkspaceCacheDir), then opens the editor there. The live
// scene still comes from the room itself; these are the assets around it.
//
// Server side: server/realtime/src/files.rs. Calls block (network + disk);
// run them on a worker thread and read progress through the callback.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace ilmeee::net {

// ---- SHA-256 -----------------------------------------------------------------
class Sha256 {
public:
  Sha256();
  void Update(const void *data, std::size_t len);
  std::string FinishHex(); // lowercase, 64 chars; the object is spent after

private:
  void Block(const unsigned char *p);
  std::uint32_t h_[8];
  unsigned char buf_[64];
  std::size_t bufLen_ = 0;
  std::uint64_t total_ = 0;
};

std::string Sha256Hex(const void *data, std::size_t len);
// Empty string when the file cannot be read.
std::string Sha256File(const std::filesystem::path &file);

// ---- paths -------------------------------------------------------------------
// UTF-8 <-> filesystem path (Windows paths are UTF-16 underneath).
std::string PathToUtf8(const std::filesystem::path &p);
std::filesystem::path PathFromUtf8(const std::string &s);

// Same rule as the server: relative, '/' separators, cannot leave the folder.
bool ValidSyncPath(const std::string &rel);

// Why `rel` cannot exist on Windows ("" when it can): reserved characters
// (<>"|?*), a reserved device name (CON, NUL, COM1, ...), a name ending in a
// dot or space. Linux / Android accept all of these, so a project made there
// can hold files a Windows peer could never write.
std::string WindowsNameProblem(const std::string &rel);

// Build output, editor caches and per-machine files never leave the device.
// `userRules` are the lines of the project's .ilmeeeignore:
//   "dir/"  a folder (from the project root)   "*.ext"  a file suffix
//   "path"  that file or folder
bool IsSyncIgnored(const std::string &rel, const std::vector<std::string> &userRules = {});
std::vector<std::string> ReadSyncIgnore(const std::filesystem::path &projectDir);

// ---- scanning ----------------------------------------------------------------
struct SyncFile {
  std::string path; // project-relative, '/' separators, UTF-8
  std::string hash; // SHA-256 hex
  std::uint64_t size = 0;
};

struct SyncStatus {
  std::string phase; // "Scanning", "Uploading", "Downloading", ...
  std::string file;  // current file, if any
  std::size_t doneFiles = 0, totalFiles = 0;
  std::uint64_t doneBytes = 0, totalBytes = 0;
};
using SyncProgressFn = std::function<void(const SyncStatus &)>;

// All files of the project that would be published, hashed. Hashes are cached
// in <dir>/.ilmeee/sync-state.json by size + modification time, so a rescan
// only reads files that changed.
std::vector<SyncFile> ScanProject(const std::filesystem::path &dir, std::string &error,
                                  const SyncProgressFn &progress = {},
                                  const std::atomic<bool> *cancel = nullptr);

// ---- transfer ----------------------------------------------------------------
struct SyncResult {
  bool ok = false;
  std::string error;
  std::size_t files = 0;          // files in the project
  std::uint64_t bytes = 0;        // their total size
  std::size_t transferred = 0;    // files actually sent / received
  std::uint64_t transferredBytes = 0;
  std::size_t removed = 0;        // DownloadProject: stale files deleted
  // DownloadProject: "path: reason" of every file that could not be fetched.
  // The others are still downloaded (one bad file no longer stops the rest);
  // ok is false while this is non-empty.
  std::vector<std::string> failed;
  // PublishProject: files that are published but will not work on every
  // device (Windows-illegal names, names differing only in case, very long
  // paths). Publishing still succeeds.
  std::vector<std::string> warnings;
};

// Uploads `dir` as the project of `room` (only files the server lacks).
SyncResult PublishProject(const std::string &wsUrl, const std::string &token,
                          const std::string &room, const std::filesystem::path &dir,
                          const std::string &by, const SyncProgressFn &progress = {},
                          const std::atomic<bool> *cancel = nullptr);

// Like PublishProject, for a server running on THIS computer (the Hub's
// "Host on LAN"): only the manifest is sent, with `dir` as the folder the
// server reads the files from. Nothing is copied, so the project does not
// take its size twice on the same disk. Call it again after files change.
SyncResult PublishProjectLinked(const std::string &wsUrl, const std::string &token,
                                const std::string &room, const std::filesystem::path &dir,
                                const std::string &by, const SyncProgressFn &progress = {},
                                const std::atomic<bool> *cancel = nullptr);

// Brings `dir` up to date with the room's published project. Files the
// previous download created but the project no longer has are removed;
// anything else already in `dir` is left alone unless the project has a file
// with the same path (that one is replaced by the published version).
SyncResult DownloadProject(const std::string &wsUrl, const std::string &token,
                           const std::string &room, const std::filesystem::path &dir,
                           const SyncProgressFn &progress = {},
                           const std::atomic<bool> *cancel = nullptr);

// ---- incremental sync (CollabFileSync) ----------------------------------------
// The live counterpart of Publish/Download: one save or import at a time.

struct RemoteManifest {
  bool ok = false;
  bool none = false; // ok, but the workspace has no project files yet
  std::string error;
  std::vector<SyncFile> files;
};
RemoteManifest FetchProjectManifest(const std::string &wsUrl, const std::string &token,
                                    const std::string &room);

// Uploads the blobs of `set` the server lacks (read from `dir`, re-hashed so a
// file edited meanwhile is never sent under a stale hash) and applies
// PATCH /rooms/<room>/files {set, del, by}. The server then tells the room
// (files.changed). "" on success, else why; `forbidden` = the server does not
// take project files at all (no point retrying).
std::string PushProjectChanges(const std::string &wsUrl, const std::string &token,
                               const std::string &room, const std::filesystem::path &dir,
                               const std::vector<SyncFile> &set,
                               const std::vector<std::string> &del, const std::string &by,
                               bool *forbidden = nullptr,
                               const std::atomic<bool> *cancel = nullptr);

// Downloads blob `f.hash` into dir/f.path: written next to it first, checked
// against the hash, then renamed over the old file. "" on success.
std::string FetchProjectFile(const std::string &wsUrl, const std::string &token,
                             const std::filesystem::path &dir, const SyncFile &f,
                             const std::atomic<bool> *cancel = nullptr);

// Three-way decision for one round of live file sync. local = files on disk
// now, remote = the server's manifest, base = path -> hash both sides last
// agreed on (per server + room, kept by CollabFileSync).
//   same on both sides            -> agreed (base follows); if only the size
//                                    in the manifest is wrong: upload (fixes it)
//   only local changed            -> upload / removeRemote
//   only remote changed           -> download / removeLocal
//   both changed (different)      -> conflict: the local file is kept as a
//                                    conflict copy, the remote one takes the path
//   one side deleted, other edited-> the edit wins (nothing is lost)
struct FileSyncPlan {
  std::vector<SyncFile> upload;
  std::vector<std::string> removeRemote;
  std::vector<SyncFile> download;
  std::vector<std::string> removeLocal;
  std::vector<SyncFile> conflicts; // remote version; local copy kept aside
  std::vector<std::pair<std::string, std::string>> agreed; // path, hash
  bool Empty() const {
    return upload.empty() && removeRemote.empty() && download.empty() &&
           removeLocal.empty() && conflicts.empty();
  }
};
FileSyncPlan PlanFileSync(const std::vector<SyncFile> &local,
                          const std::vector<SyncFile> &remote,
                          const std::map<std::string, std::string> &base);

// "Assets/a.png" -> "Assets/a.conflict-ana-20261204-153000.png".
std::string ConflictCopyPath(const std::string &rel, const std::string &who,
                             std::int64_t unixTime);

// Where a downloaded workspace lives on this device:
// <UserDataRoot>/workspaces/<server host>/<room>.
std::filesystem::path WorkspaceCacheDir(const std::string &wsUrl, const std::string &room);
// Same, under an explicit server key instead of the URL's host: LAN servers
// use "lan-<server id>", so a copy survives the host getting a new DHCP address.
std::filesystem::path WorkspaceCacheDirForKey(const std::string &serverKey,
                                              const std::string &room);

} // namespace ilmeee::net
