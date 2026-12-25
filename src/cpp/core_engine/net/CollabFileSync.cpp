#include "../../../../include/core_engine/net/CollabFileSync.hpp"
#include "../../../../include/core_engine/net/CollabClient.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <ctime>
#include <fstream>
#include <set>

namespace fs = std::filesystem;

namespace ilmeee::net {

namespace {
std::uint64_t NowUnix() {
  return static_cast<std::uint64_t>(std::time(nullptr));
}

std::string SafeKeyPart(const std::string &in) {
  std::string out;
  for (char c : in)
    out += (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.')
               ? c
               : '_';
  return out.empty() ? std::string("_") : out;
}
} // namespace

std::string CollabBaseKey(const std::string &wsUrl, const std::string &room) {
  // Host (and port) of the server: wss://a.b/ws and wss://a.b/ws?x are one server.
  std::string host = CollabHttpBase(wsUrl);
  if (auto p = host.find("://"); p != std::string::npos)
    host = host.substr(p + 3);
  if (auto slash = host.find('/'); slash != std::string::npos)
    host.resize(slash);
  return SafeKeyPart(host) + "__" + SafeKeyPart(room);
}

fs::path CollabBaseFile(const fs::path &projectDir, const std::string &wsUrl,
                        const std::string &room) {
  return projectDir / ".ilmeee" / "collab-base" / (CollabBaseKey(wsUrl, room) + ".files.json");
}

CollabFileSync::~CollabFileSync() { Stop(); }

void CollabFileSync::Start(const CollabFileSyncOptions &options) {
  Stop();
  opt_ = options;
  stop_ = false;
  haveRemote_ = false;
  remote_.clear();
  pendingEcho_.clear();
  {
    std::lock_guard<std::mutex> lock(mutex_);
    remoteEvents_.clear();
    out_.clear();
    shared_.clear();
    status_ = {};
    status_.running = true;
    status_.phase = "Starting";
    kicked_ = true;
    forceRefresh_ = false;
    localWrites_ = 0;
  }
  LoadBase();
  thread_ = std::thread([this] { Run(); });
}

void CollabFileSync::Stop() {
  if (!thread_.joinable())
    return;
  stop_ = true;
  wake_.notify_all();
  thread_.join();
  std::lock_guard<std::mutex> lock(mutex_);
  status_.running = false;
  status_.phase = "Stopped";
}

void CollabFileSync::NotifyRemote(const json &payload) {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    remoteEvents_.push_back(payload);
    kicked_ = true;
  }
  wake_.notify_all();
}

void CollabFileSync::Kick() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    kicked_ = true;
  }
  wake_.notify_all();
}

void CollabFileSync::RequestRefresh() {
  {
    std::lock_guard<std::mutex> lock(mutex_);
    forceRefresh_ = true;
    kicked_ = true;
  }
  wake_.notify_all();
}

void CollabFileSync::BeginLocalWrite() {
  std::lock_guard<std::mutex> lock(mutex_);
  ++localWrites_;
}

void CollabFileSync::EndLocalWrite() {
  bool kick = false;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (localWrites_ > 0)
      --localWrites_;
    if (localWrites_ == 0) {
      kicked_ = true;
      kick = true;
    }
  }
  if (kick)
    wake_.notify_all();
}

std::vector<CollabFileEvent> CollabFileSync::Poll() {
  std::lock_guard<std::mutex> lock(mutex_);
  std::vector<CollabFileEvent> out;
  out.swap(out_);
  return out;
}

CollabFileStatus CollabFileSync::Status() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return status_;
}

void CollabFileSync::Emit(CollabFileEvent e) {
  std::lock_guard<std::mutex> lock(mutex_);
  if (out_.size() < 4096)
    out_.push_back(std::move(e));
}

void CollabFileSync::SetPhase(const std::string &phase) {
  std::lock_guard<std::mutex> lock(mutex_);
  status_.phase = phase;
}

void CollabFileSync::LoadBase() {
  base_.clear();
  std::ifstream in(CollabBaseFile(opt_.projectDir, opt_.url, opt_.room), std::ios::binary);
  if (!in)
    return;
  const json j = json::parse(in, nullptr, false);
  if (!j.is_object() || !j.contains("files") || !j["files"].is_object())
    return;
  for (auto it = j["files"].begin(); it != j["files"].end(); ++it)
    if (it->is_string() && ValidSyncPath(it.key()) && it->get<std::string>().size() == 64)
      base_[it.key()] = it->get<std::string>();
}

void CollabFileSync::SaveBase() {
  const fs::path file = CollabBaseFile(opt_.projectDir, opt_.url, opt_.room);
  json files = json::object();
  for (const auto &[p, h] : base_)
    files[p] = h;
  const json j = {{"v", 1}, {"room", opt_.room}, {"server", CollabHttpBase(opt_.url)},
                  {"updated_unix", NowUnix()}, {"files", files}};
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  fs::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    out << j.dump();
    if (!out) {
      fs::remove(tmp, ec);
      return; // disk full: keep the old base rather than a truncated one
    }
  }
  fs::rename(tmp, file, ec);
}

void CollabFileSync::NoteShared(const std::string &path, const std::string &hash) {
  std::lock_guard<std::mutex> lock(mutex_);
  shared_[path] = hash;
}

bool CollabFileSync::ApplyRemoteEvents() {
  std::vector<json> events;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    events.swap(remoteEvents_);
  }
  bool needRefresh = false;
  for (const json &e : events) {
    if (!e.is_object())
      continue;
    if (e.value("refresh", false))
      needRefresh = true;
    if (auto s = e.find("set"); s != e.end() && s->is_array())
      for (const auto &f : *s) {
        if (!f.is_object())
          continue;
        SyncFile sf{f.value("path", std::string()), f.value("hash", std::string()),
                    f.value("size", std::uint64_t{0})};
        if (!ValidSyncPath(sf.path) || sf.hash.size() != 64)
          continue;
        if (auto p = pendingEcho_.find(sf.path); p != pendingEcho_.end()) {
          if (p->second != sf.hash)
            continue; // ordered before our own change: superseded
          pendingEcho_.erase(p);
        }
        remote_[sf.path] = sf;
      }
    if (auto d = e.find("del"); d != e.end() && d->is_array())
      for (const auto &v : *d) {
        if (!v.is_string())
          continue;
        const std::string path = v.get<std::string>();
        if (auto p = pendingEcho_.find(path); p != pendingEcho_.end()) {
          if (!p->second.empty())
            continue;
          pendingEcho_.erase(p);
        }
        remote_.erase(path);
      }
  }
  return needRefresh;
}

void CollabFileSync::Run() {
  using clock = std::chrono::steady_clock;
  auto lastFull = clock::now() - std::chrono::hours(1);
  int failures = 0;
  while (!stop_) {
    bool forceRefresh = false;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_.wait(lock, [this] { return stop_.load() || localWrites_ == 0; });
      if (stop_)
        break;
      forceRefresh = forceRefresh_;
      forceRefresh_ = false;
    }
    const bool full = !haveRemote_ || forceRefresh ||
                      clock::now() - lastFull >= std::chrono::duration<double>(opt_.fullRefreshSecs);
    if (full)
      lastFull = clock::now();
    try {
      Round(full);
    } catch (const std::exception &e) {
      Emit({CollabFileEvent::Kind::Log, {}, {}, std::string("file sync: ") + e.what(), true});
    }
    {
      std::lock_guard<std::mutex> lock(mutex_);
      failures = status_.lastError.empty() ? 0 : failures + 1;
    }
    // Back off while the server is unreachable (2 s, 4 s, ... 30 s).
    const double wait =
        failures ? std::min(30.0, opt_.intervalSecs * (1 << std::min(failures, 4)))
                 : opt_.intervalSecs;
    std::unique_lock<std::mutex> lock(mutex_);
    wake_.wait_for(lock, std::chrono::duration<double>(wait),
                   [this] { return stop_.load() || (kicked_ && localWrites_ == 0); });
    if (localWrites_ == 0)
      kicked_ = false;
  }
}

void CollabFileSync::Round(bool fullRefresh) {
  auto fail = [&](const std::string &why) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (status_.lastError != why)
      out_.push_back({CollabFileEvent::Kind::Log, {}, {}, "file sync: " + why, true});
    status_.lastError = why;
    status_.phase = "Waiting";
  };

  if (!fullRefresh && ApplyRemoteEvents())
    fullRefresh = true;

  if (fullRefresh) {
    SetPhase("Reading file list");
    {
      // The manifest supersedes everything queued so far.
      std::lock_guard<std::mutex> lock(mutex_);
      remoteEvents_.clear();
    }
    RemoteManifest m = FetchProjectManifest(opt_.url, opt_.token, opt_.room);
    if (stop_)
      return;
    if (!m.ok) {
      fail(m.error);
      return;
    }
    remote_.clear();
    for (auto &f : m.files)
      remote_[f.path] = std::move(f);
    pendingEcho_.clear();
    haveRemote_ = true;
  }

  {
    std::lock_guard<std::mutex> lock(mutex_);
    if (localWrites_ > 0)
      return; // wait until the multi-file local write finishes
  }

  SetPhase("Scanning");
  std::string err;
  std::vector<SyncFile> local = ScanProject(opt_.projectDir, err, {}, &stop_);
  if (stop_)
    return;
  if (!err.empty()) {
    fail(err);
    return;
  }
  std::vector<SyncFile> remote;
  remote.reserve(remote_.size());
  for (const auto &[p, f] : remote_)
    remote.push_back(f);
  FileSyncPlan plan = PlanFileSync(local, remote, base_);
  if (!plan.conflicts.empty()) {
    std::lock_guard<std::mutex> lock(mutex_);
    std::erase_if(plan.conflicts, [&](const SyncFile &rf) {
      const auto s = shared_.find(rf.path);
      const auto lf = std::find_if(local.begin(), local.end(),
                                   [&](const SyncFile &f) { return f.path == rf.path; });
      if (s == shared_.end() || lf == local.end() || lf->hash != s->second)
        return false; // changed some other way: keep both
      plan.upload.push_back(*lf);
      return true;
    });
  }

  bool uploadsAllowed;
  {
    std::lock_guard<std::mutex> lock(mutex_);
    status_.files = local.size();
    status_.pendingUp = plan.upload.size() + plan.removeRemote.size();
    status_.pendingDown = plan.download.size() + plan.removeLocal.size() + plan.conflicts.size();
    uploadsAllowed = status_.uploadsAllowed;
  }
  bool changedBase = false;
  for (const auto &[p, h] : plan.agreed) {
    if (h.empty())
      base_.erase(p);
    else
      base_[p] = h;
    changedBase = true;
  }

  const std::int64_t now = static_cast<std::int64_t>(NowUnix());
  std::string firstError;

  // 1. Conflicts: our version moves aside (and is uploaded next round as a
  //    new file), the server's version takes the path.
  for (const SyncFile &rf : plan.conflicts) {
    if (stop_)
      return;
    const std::string copy = ConflictCopyPath(rf.path, opt_.by, now);
    std::error_code ec;
    fs::rename(opt_.projectDir / PathFromUtf8(rf.path), opt_.projectDir / PathFromUtf8(copy), ec);
    if (ec) {
      if (firstError.empty())
        firstError = rf.path + ": cannot keep our copy (" + ec.message() + ")";
      continue;
    }
    plan.download.push_back(rf);
    Emit({CollabFileEvent::Kind::Conflict, rf.path, copy,
          rf.path + " was changed here and by someone else; yours is kept as " + copy, false});
  }

  // 2. Downloads.
  if (!plan.download.empty())
    SetPhase("Downloading");
  bool anyDownloaded = false;
  for (const SyncFile &rf : plan.download) {
    if (stop_)
      return;
    const std::string why = FetchProjectFile(opt_.url, opt_.token, opt_.projectDir, rf, &stop_);
    if (!why.empty()) {
      if (firstError.empty())
        firstError = rf.path + ": " + why;
      continue;
    }
    base_[rf.path] = rf.hash;
    changedBase = true;
    anyDownloaded = true;
    Emit({CollabFileEvent::Kind::Downloaded, rf.path, {}, {}, false});
  }
  if (anyDownloaded)
    Emit({CollabFileEvent::Kind::BatchDone, {}, {}, {}, false});

  // 3. Deleted by a peer: into the trash folder, not gone.
  for (const std::string &p : plan.removeLocal) {
    if (stop_)
      return;
    const fs::path src = opt_.projectDir / PathFromUtf8(p);
    const fs::path dst = opt_.projectDir / ".ilmeee" / "collab-trash" /
                         PathFromUtf8(ConflictCopyPath(p, "deleted", now));
    std::error_code ec;
    fs::create_directories(dst.parent_path(), ec);
    fs::rename(src, dst, ec);
    if (ec && fs::exists(src)) {
      if (firstError.empty())
        firstError = p + ": cannot remove (" + ec.message() + ")";
      continue;
    }
    base_.erase(p);
    changedBase = true;
    Emit({CollabFileEvent::Kind::Removed, p, {}, {}, false});
  }

  // 4. Our changes.
  if (uploadsAllowed && (!plan.upload.empty() || !plan.removeRemote.empty())) {
    bool writing = false;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      writing = localWrites_ > 0;
    }
    if (!writing) {
      SetPhase("Uploading");
      bool forbidden = false;
      const std::string why = PushProjectChanges(opt_.url, opt_.token, opt_.room, opt_.projectDir,
                                                 plan.upload, plan.removeRemote, opt_.by,
                                                 &forbidden, &stop_);
      if (why.empty()) {
        for (const SyncFile &f : plan.upload) {
          remote_[f.path] = f;
          base_[f.path] = f.hash;
          pendingEcho_[f.path] = f.hash;
          Emit({CollabFileEvent::Kind::Uploaded, f.path, {}, {}, false});
        }
        for (const std::string &p : plan.removeRemote) {
          remote_.erase(p);
          base_.erase(p);
          pendingEcho_[p] = std::string();
          Emit({CollabFileEvent::Kind::Uploaded, p, {}, "deleted", false});
        }
        changedBase = true;
      } else if (forbidden) {
        std::lock_guard<std::mutex> lock(mutex_);
        status_.uploadsAllowed = false;
        out_.push_back({CollabFileEvent::Kind::Log, {}, {},
                        "file sync: this server does not store project files; your saves "
                        "and imports stay on this computer (" + why + ")",
                        true});
      } else if (firstError.empty()) {
        firstError = why;
      }
    }
  }

  if (changedBase)
    SaveBase();
  if (!firstError.empty()) {
    fail(firstError);
    return;
  }
  std::lock_guard<std::mutex> lock(mutex_);
  status_.lastError.clear();
  status_.phase = "Up to date";
  status_.lastSyncUnix = NowUnix();
  status_.pendingUp = status_.pendingDown = 0;
}

} // namespace ilmeee::net
