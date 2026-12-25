#include "../../../../include/core_engine/net/CollabClient.hpp"
#include "../../../../include/core_engine/net/MessageBus.hpp"
#include "../../../../include/core_engine/net/VoicePacket.hpp"
#include "../../../../include/core_engine/net/WsTransport.hpp"

#include <ixwebsocket/IXHttpClient.h>
#include <ixwebsocket/IXNetSystem.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <mutex>

namespace ilmeee::net {

const char *ToString(CollabState state) {
  switch (state) {
  case CollabState::Offline: return "Offline";
  case CollabState::Connecting: return "Connecting";
  case CollabState::Joining: return "Joining";
  case CollabState::Joined: return "Joined";
  case CollabState::Failed: return "Failed";
  }
  return "?";
}

CollabOp CollabOp::FromJson(const json &j) {
  CollabOp op;
  if (!j.is_object())
    return op;
  op.seq = j.value("seq", std::uint64_t{0});
  op.from = j.value("from", std::uint32_t{0});
  op.key = j.value("key", std::string());
  op.slot = j.value("slot", std::string());
  op.del = j.value("del", false);
  if (auto it = j.find("data"); it != j.end())
    op.data = *it;
  return op;
}

CollabVoice CollabVoice::FromJson(const json &j) {
  CollabVoice v;
  if (!j.is_object())
    return v;
  v.inVoice = j.value("in", true); // peers[].voice has no "in": present = in voice
  v.muted = j.value("muted", false);
  v.deafened = j.value("deafened", false);
  if (auto it = j.find("codecs"); it != j.end() && it->is_array())
    for (const auto &c : *it)
      if (c.is_string())
        v.codecs.push_back(c.get<std::string>());
  return v;
}

CollabChatMessage CollabChatMessage::FromJson(const json &j) {
  CollabChatMessage m;
  if (!j.is_object())
    return m;
  m.id = j.value("id", std::uint64_t{0});
  m.from = j.value("from", std::uint32_t{0});
  m.name = j.value("name", std::string());
  m.color = j.value("color", std::uint32_t{0});
  m.text = j.value("text", std::string());
  m.unixTime = j.value("unix", std::uint64_t{0});
  return m;
}

namespace {
constexpr auto kTypingSendEvery = std::chrono::seconds(3);
constexpr auto kTypingShownFor = std::chrono::seconds(5);
} // namespace

// ---- CollabLww ------------------------------------------------------------

void CollabLww::NoteSent(const std::string &key, const std::string &slot) {
  ++pending_[Id(key, slot)];
  ++perKey_[key];
}

void CollabLww::Release(const std::string &key, const std::string &slot) {
  if (auto it = pending_.find(Id(key, slot)); it != pending_.end()) {
    if (--it->second <= 0)
      pending_.erase(it);
    if (auto k = perKey_.find(key); k != perKey_.end() && --k->second <= 0)
      perKey_.erase(k);
  }
}

bool CollabLww::HasPending(const std::string &key) const {
  return perKey_.contains(key);
}

CollabLww::Verdict CollabLww::Judge(const CollabOp &op, std::uint32_t self) {
  const std::string slot = op.del ? std::string() : op.slot;
  if (op.from == self && self != 0) {
    Release(op.key, slot);
    return Verdict::OwnEcho;
  }
  if (op.del) {
    if (!HasPending(op.key))
      return Verdict::Apply;
    // Our writes reach the server after this delete. If we only have a
    // delete in flight the outcome is the same; otherwise our put recreates
    // just its slot, so resend the whole object.
    const bool onlyDeletes =
        pending_.contains(Id(op.key, "")) &&
        perKey_.at(op.key) == pending_.at(Id(op.key, ""));
    return onlyDeletes ? Verdict::Skip : Verdict::SkipResend;
  }
  if (pending_.contains(Id(op.key, slot)) || pending_.contains(Id(op.key, "")))
    return Verdict::Skip;
  return Verdict::Apply;
}

// ---- CollabStore ----------------------------------------------------------

void CollabStore::Clear() {
  keys_.clear();
  ++revision_;
}

void CollabStore::Reset(const std::vector<CollabOp> &state) {
  Clear();
  for (const auto &op : state)
    if (!op.del && !op.key.empty() && !op.slot.empty())
      Put(op.key, op.slot, op.data);
}

void CollabStore::Put(const std::string &key, const std::string &slot, json data) {
  auto [it, created] = keys_.try_emplace(key);
  if (created) {
    it->second.order = ++nextOrder_;
    ++revision_;
  }
  it->second.slots[slot] = std::move(data);
}

void CollabStore::Erase(const std::string &key) {
  if (keys_.erase(key))
    ++revision_;
}

const json *CollabStore::Find(const std::string &key, const std::string &slot) const {
  const auto k = keys_.find(key);
  if (k == keys_.end())
    return nullptr;
  const auto s = k->second.slots.find(slot);
  return s == k->second.slots.end() ? nullptr : &s->second;
}

std::vector<std::string>
CollabStore::Keys(const std::function<bool(const std::string &)> &want) const {
  std::vector<std::pair<std::uint64_t, std::string>> found;
  for (const auto &[key, entry] : keys_)
    if (want(key))
      found.emplace_back(entry.order, key);
  std::sort(found.begin(), found.end());
  std::vector<std::string> out;
  out.reserve(found.size());
  for (auto &[order, key] : found)
    out.push_back(std::move(key));
  return out;
}

std::vector<CollabOp>
CollabStore::Ops(const std::function<bool(const std::string &)> &want) const {
  std::vector<CollabOp> out;
  for (const auto &key : Keys(want))
    for (const auto &[slot, data] : keys_.at(key).slots) {
      CollabOp op;
      op.key = key;
      op.slot = slot;
      op.data = data;
      out.push_back(std::move(op));
    }
  return out;
}

// ---- CollabClient ---------------------------------------------------------

struct CollabClient::Shared {
  std::mutex mutex;
  std::deque<std::pair<std::string, bool>> logs;
  std::string refused;
};

CollabClient::CollabClient() : shared_(std::make_shared<Shared>()) {}

CollabClient::~CollabClient() { Stop(); }

void CollabClient::Log(const std::string &message, bool error) {
  if (onLog)
    onLog(message, error);
}

void CollabClient::SetState(CollabState s) { state_ = s; }

const CollabPeer *CollabClient::FindPeer(std::uint32_t id) const {
  for (const auto &p : peers_)
    if (p.id == id)
      return &p;
  return nullptr;
}

bool CollabClient::Start(const CollabOptions &options) {
  Stop();
  options_ = options;
  lastError_.clear();
  if (options_.room.empty()) {
    lastError_ = "room name is empty";
    SetState(CollabState::Failed);
    return false;
  }
  {
    std::lock_guard lock(shared_->mutex);
    shared_->logs.clear();
    shared_->refused.clear();
  }

  WsClientOptions wo;
  wo.url = options_.url;
  wo.minRetryMs = 500;
  wo.maxRetryMs = 10000;
  wo.handshakeTimeoutSecs = 10;
  wo.pingIntervalSecs = 20; // the tunnel drops idle connections
  transport_ = std::make_unique<WsClientTransport>(wo);

  BusConfig bc;
  bc.role = BusRole::Client;
  bc.token = options_.token;
  bc.clientRole = "collab-editor";
  bc.defaultTimeout = std::chrono::milliseconds(10000);
  bus_ = std::make_unique<MessageBus>(*transport_, bc);

  std::weak_ptr<Shared> weak = shared_;
  bus_->SetLogSink([weak](BusLogLevel level, const std::string &text) {
    auto s = weak.lock();
    if (!s)
      return;
    std::lock_guard lock(s->mutex);
    constexpr const char *kRefused = "refused by core: ";
    if (text.rfind(kRefused, 0) == 0)
      s->refused = text.substr(std::char_traits<char>::length(kRefused));
    if (s->logs.size() < 64)
      s->logs.emplace_back(text, level == BusLogLevel::Error);
  });

  bus_->OnPeerJoined([this](const PeerInfo &) {
    // Welcomed by the server (first connect or after a reconnect).
    SendJoin();
  });
  bus_->OnPeerLeft([this](const PeerInfo &, const std::string &reason) {
    if (state_ == CollabState::Offline || state_ == CollabState::Failed)
      return;
    Log("collab: connection lost (" + reason + "), reconnecting", true);
    peers_.clear();
    locks_.clear();
    typing_.clear();
    self_ = 0;
    selfVoice_ = {};
    lww_.Reset();
    SetState(CollabState::Connecting);
    if (onPeersChanged)
      onPeersChanged();
  });

  bus_->On("op", [this](ConnectionId, const json &p) { HandleOp(p); });
  bus_->On("presence", [this](ConnectionId, const json &p) {
    const auto from = p.value("from", std::uint32_t{0});
    for (auto &peer : peers_)
      if (peer.id == from) {
        peer.presence = p.contains("data") ? p["data"] : json();
        if (onPeersChanged)
          onPeersChanged();
        return;
      }
  });
  bus_->On("peer.joined", [this](ConnectionId, const json &p) {
    CollabPeer peer;
    peer.id = p.value("id", std::uint32_t{0});
    peer.name = p.value("name", std::string());
    peer.color = p.value("color", std::uint32_t{0});
    peer.presence = p.contains("presence") ? p["presence"] : json();
    peer.voice = CollabVoice::FromJson(p.value("voice", json()));
    std::erase_if(peers_, [&](const CollabPeer &x) { return x.id == peer.id; });
    Log("collab: " + peer.name + " joined", false);
    peers_.push_back(std::move(peer));
    if (onPeersChanged)
      onPeersChanged();
  });
  bus_->On("peer.left", [this](ConnectionId, const json &p) {
    const auto id = p.value("id", std::uint32_t{0});
    if (const CollabPeer *peer = FindPeer(id))
      Log("collab: " + peer->name + " left", false);
    const bool wasInVoice = FindPeer(id) && FindPeer(id)->voice.inVoice;
    std::erase_if(peers_, [&](const CollabPeer &x) { return x.id == id; });
    typing_.erase(id);
    if (onPeersChanged)
      onPeersChanged();
    if (wasInVoice && onVoiceChanged)
      onVoiceChanged(id);
  });
  bus_->On("chat", [this](ConnectionId, const json &p) { HandleChat(p); });
  bus_->On("chat.typing", [this](ConnectionId, const json &p) {
    const auto from = p.value("from", std::uint32_t{0});
    if (from != 0 && from != self_)
      typing_[from] = std::chrono::steady_clock::now();
  });
  bus_->On("voice", [this](ConnectionId, const json &p) { HandleVoice(p); });
  bus_->OnBinary([this](ConnectionId, std::vector<std::uint8_t> data) {
    VoiceDownFrame f;
    if (state_ != CollabState::Joined || !onVoiceFrame || !ParseVoiceDown(data, f))
      return;
    onVoiceFrame(f.from, f.codec, f.seq, f.payload.data(), f.payload.size());
  });
  bus_->On("lock", [this](ConnectionId, const json &p) { HandleLock(p, true); });
  bus_->On("files.changed", [this](ConnectionId, const json &p) {
    if (state_ == CollabState::Joined && onFilesChanged)
      onFilesChanged(p);
  });
  bus_->On("notice", [this](ConnectionId, const json &p) {
    Log("collab server: " + p.value("message", std::string()),
        p.value("level", std::string()) == "error");
  });

  SetState(CollabState::Connecting);
  if (!bus_->Start()) {
    lastError_ = "could not start connection to " + options_.url;
    {
      std::lock_guard lock(shared_->mutex);
      for (auto &[text, error] : shared_->logs)
        if (error)
          lastError_ = text;
    }
    bus_.reset();
    transport_.reset();
    SetState(CollabState::Failed);
    return false;
  }
  return true;
}

void CollabClient::Stop() {
  if (bus_) {
    if (state_ == CollabState::Joined)
      bus_->Request("room.leave", json::object(), [](const Response &) {});
    bus_->Stop();
  }
  bus_.reset();
  transport_.reset();
  peers_.clear();
  locks_.clear();
  self_ = 0;
  seq_ = 0;
  lww_.Reset();
  store_.Clear();
  chat_.clear();
  chatSupported_ = chatMore_ = chatLoadingOlder_ = false;
  typing_.clear();
  voiceWanted_ = false;
  selfVoice_ = {};
  voiceMax_ = 0;
  ++joinGeneration_;
  if (state_ != CollabState::Failed)
    SetState(CollabState::Offline);
}

void CollabClient::SendJoin() {
  if (!bus_)
    return;
  SetState(CollabState::Joining);
  const std::uint64_t generation = ++joinGeneration_;
  bus_->Request(
      "room.join",
      [&] {
        json j = {{"room", options_.room}, {"name", options_.name}, {"color", options_.color}};
        if (!options_.projectId.empty())
          j["project_id"] = options_.projectId;
        return j;
      }(),
      [this, generation](const Response &r) {
        if (generation != joinGeneration_ || !bus_)
          return; // reconnected or stopped meanwhile
        if (!r.ok) {
          if (!bus_->IsReady())
            return; // the connection dropped; OnPeerLeft handles it
          lastError_ = "join failed: " + r.error;
          Log("collab: " + lastError_, true);
          bus_->Stop();
          SetState(CollabState::Failed);
          return;
        }
        const json &p = r.payload;
        self_ = p.value("self", std::uint32_t{0});
        seq_ = p.value("seq", std::uint64_t{0});
        roomProjectId_ = p.value("project_id", std::string());
        peers_.clear();
        if (auto it = p.find("peers"); it != p.end() && it->is_array())
          for (const auto &j : *it) {
            CollabPeer peer;
            peer.id = j.value("id", std::uint32_t{0});
            peer.name = j.value("name", std::string());
            peer.color = j.value("color", std::uint32_t{0});
            peer.presence = j.contains("presence") ? j["presence"] : json();
            peer.voice = CollabVoice::FromJson(j.value("voice", json()));
            if (peer.id != self_)
              peers_.push_back(std::move(peer));
          }
        locks_.clear();
        if (auto it = p.find("locks"); it != p.end() && it->is_array())
          for (const auto &j : *it)
            HandleLock(j, false);
        std::vector<CollabOp> state;
        if (auto it = p.find("state"); it != p.end() && it->is_array())
          for (const auto &j : *it)
            state.push_back(CollabOp::FromJson(j));
        lww_.Reset();
        store_.Reset(state);
        // Chat: the server's copy is the truth (it survives our reconnects).
        chat_.clear();
        chatSupported_ = p.contains("chat");
        chatMore_ = p.value("chat_more", false);
        chatLoadingOlder_ = false;
        if (auto it = p.find("chat"); it != p.end() && it->is_array())
          for (const auto &j : *it)
            chat_.push_back(CollabChatMessage::FromJson(j));
        voiceMax_ = p.value("voice_max", std::size_t{0});
        selfVoice_ = {};
        lastError_.clear();
        SetState(CollabState::Joined);
        Log("collab: joined room '" + options_.room + "' (" +
                std::to_string(peers_.size()) + " other peer(s), " +
                std::to_string(state.size()) + " stored value(s))",
            false);
        if (onJoined)
          onJoined(state, p.value("fresh", state.empty()));
        if (onPeersChanged)
          onPeersChanged();
        if (onChatChanged)
          onChatChanged();
        // Back in voice after a reconnect.
        if (voiceWanted_ && VoiceSupported())
          bus_->Emit("voice.join", {{"muted", wantVoice_.muted},
                                    {"deafened", wantVoice_.deafened},
                                    {"codecs", wantVoice_.codecs}});
      },
      std::chrono::milliseconds(15000));
}

void CollabClient::HandleOp(const json &payload) {
  if (state_ != CollabState::Joined)
    return;
  CollabOp op = CollabOp::FromJson(payload);
  if (op.key.empty())
    return;
  seq_ = std::max(seq_, op.seq);
  switch (lww_.Judge(op, self_)) {
  case CollabLww::Verdict::Apply:
    if (op.del)
      store_.Erase(op.key);
    else if (!op.slot.empty())
      store_.Put(op.key, op.slot, op.data);
    if (onOp)
      onOp(op);
    break;
  case CollabLww::Verdict::SkipResend:
    // From our copy, so it also works for a scene that is not open any more.
    // Nothing to send when our last write to the key was a delete.
    for (const auto &own : store_.Ops([&](const std::string &k) { return k == op.key; }))
      Put(own.key, own.slot, own.data);
    if (onResend)
      onResend(op.key);
    break;
  case CollabLww::Verdict::Skip:
  case CollabLww::Verdict::OwnEcho:
    break;
  }
}

void CollabClient::Poll() {
  if (!bus_)
    return;
  bus_->Poll();
  std::deque<std::pair<std::string, bool>> logs;
  std::string refused;
  {
    std::lock_guard lock(shared_->mutex);
    logs.swap(shared_->logs);
    refused.swap(shared_->refused);
  }
  for (auto &[text, error] : logs)
    Log("collab: " + text, error);
  if (!refused.empty()) {
    lastError_ = refused;
    if (bus_)
      bus_->Stop();
    peers_.clear();
    locks_.clear();
    SetState(CollabState::Failed);
  }
}

bool CollabClient::Put(const std::string &key, const std::string &slot,
                       json data) {
  if (state_ != CollabState::Joined || !bus_ || key.empty() || slot.empty())
    return false;
  if (!bus_->Emit("op", {{"key", key}, {"slot", slot}, {"data", data}}))
    return false;
  lww_.NoteSent(key, slot);
  store_.Put(key, slot, std::move(data));
  return true;
}

bool CollabClient::Delete(const std::string &key) {
  if (state_ != CollabState::Joined || !bus_ || key.empty())
    return false;
  if (!bus_->Emit("op", {{"key", key}, {"del", true}}))
    return false;
  lww_.NoteSent(key, "");
  store_.Erase(key);
  return true;
}

void CollabClient::HandleLock(const json &p, bool notify) {
  if (!p.is_object())
    return;
  const std::string key = p.value("key", std::string());
  if (key.empty())
    return;
  CollabLock lock;
  lock.holder = p.value("holder", std::uint32_t{0});
  if (auto it = p.find("queue"); it != p.end() && it->is_array())
    for (const auto &q : *it)
      if (q.is_number_unsigned())
        lock.queue.push_back(q.get<std::uint32_t>());
  if (lock.holder == 0 && lock.queue.empty())
    locks_.erase(key);
  else
    locks_[key] = std::move(lock);
  if (notify && onLockChanged)
    onLockChanged(key);
}

bool CollabClient::AcquireLock(const std::string &key) {
  if (state_ != CollabState::Joined || !bus_ || key.empty())
    return false;
  return bus_->Emit("lock.acquire", {{"key", key}});
}

bool CollabClient::ReleaseLock(const std::string &key) {
  if (state_ != CollabState::Joined || !bus_ || key.empty())
    return false;
  return bus_->Emit("lock.release", {{"key", key}});
}

std::uint32_t CollabClient::LockHolder(const std::string &key) const {
  auto it = locks_.find(key);
  return it == locks_.end() ? 0 : it->second.holder;
}

std::size_t CollabClient::QueuePosition(const std::string &key) const {
  auto it = locks_.find(key);
  if (it == locks_.end())
    return 0;
  for (std::size_t i = 0; i < it->second.queue.size(); ++i)
    if (it->second.queue[i] == self_)
      return i + 1;
  return 0;
}

// ---- chat --------------------------------------------------------------------

void CollabClient::HandleChat(const json &payload) {
  if (state_ != CollabState::Joined)
    return;
  CollabChatMessage m = CollabChatMessage::FromJson(payload);
  if (m.id == 0 || (!chat_.empty() && m.id <= chat_.back().id))
    return; // duplicate
  typing_.erase(m.from);
  chat_.push_back(m);
  // Keep memory bounded in very long sessions; older pages can be reloaded.
  constexpr std::size_t kKeep = 2000;
  if (chat_.size() > kKeep) {
    chat_.erase(chat_.begin(), chat_.begin() + (chat_.size() - kKeep));
    chatMore_ = true;
  }
  if (onChat)
    onChat(m);
  if (onChatChanged)
    onChatChanged();
}

bool CollabClient::SendChat(const std::string &text,
                            std::function<void(bool, const std::string &)> done) {
  if (state_ != CollabState::Joined || !bus_ || !chatSupported_ || text.empty())
    return false;
  lastTypingSent_ = {}; // the next keystroke may say "typing" again
  bus_->Request("chat.send", {{"text", text}},
                [this, done = std::move(done), generation = joinGeneration_](const Response &r) {
                  if (generation != joinGeneration_)
                    return;
                  if (!r.ok)
                    Log("collab chat: " + r.error, true);
                  if (done)
                    done(r.ok, r.error);
                });
  return true;
}

bool CollabClient::LoadOlderChat() {
  if (state_ != CollabState::Joined || !bus_ || !chatSupported_ || !chatMore_ ||
      chatLoadingOlder_)
    return false;
  chatLoadingOlder_ = true;
  const std::uint64_t before = chat_.empty() ? 0 : chat_.front().id;
  bus_->Request("chat.history", {{"before", before}, {"limit", 50}},
                [this, generation = joinGeneration_](const Response &r) {
                  if (generation != joinGeneration_)
                    return;
                  chatLoadingOlder_ = false;
                  if (!r.ok) {
                    Log("collab chat: " + r.error, true);
                    return;
                  }
                  std::vector<CollabChatMessage> older;
                  if (auto it = r.payload.find("messages"); it != r.payload.end() &&
                                                           it->is_array())
                    for (const auto &j : *it)
                      older.push_back(CollabChatMessage::FromJson(j));
                  // Only what is really older than what we have (a reconnect
                  // may have replaced the list meanwhile).
                  const std::uint64_t first = chat_.empty() ? UINT64_MAX : chat_.front().id;
                  std::erase_if(older, [&](const CollabChatMessage &m) {
                    return m.id == 0 || m.id >= first;
                  });
                  chat_.insert(chat_.begin(), older.begin(), older.end());
                  chatMore_ = r.payload.value("more", false);
                  if (onChatChanged)
                    onChatChanged();
                });
  return true;
}

void CollabClient::NotifyTyping() {
  if (state_ != CollabState::Joined || !bus_ || !chatSupported_)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (now - lastTypingSent_ < kTypingSendEvery)
    return;
  lastTypingSent_ = now;
  bus_->Emit("chat.typing", json::object());
}

std::vector<std::uint32_t> CollabClient::TypingPeers() const {
  std::vector<std::uint32_t> out;
  const auto now = std::chrono::steady_clock::now();
  for (const auto &[id, at] : typing_)
    if (now - at < kTypingShownFor && FindPeer(id))
      out.push_back(id);
  std::sort(out.begin(), out.end());
  return out;
}

// ---- voice -------------------------------------------------------------------

void CollabClient::HandleVoice(const json &p) {
  const auto from = p.value("from", std::uint32_t{0});
  if (from == 0)
    return;
  CollabVoice v = CollabVoice::FromJson(p);
  if (from == self_) {
    selfVoice_ = v;
    if (!v.inVoice && voiceWanted_) {
      // Refused (voice full) or the server dropped us from voice.
      voiceWanted_ = false;
    }
  } else {
    bool found = false;
    for (auto &peer : peers_)
      if (peer.id == from) {
        peer.voice = v;
        found = true;
      }
    if (!found)
      return;
    if (onPeersChanged)
      onPeersChanged();
  }
  if (onVoiceChanged)
    onVoiceChanged(from);
}

bool CollabClient::JoinVoice(bool muted, bool deafened, std::vector<std::string> codecs) {
  if (state_ != CollabState::Joined || !bus_ || !VoiceSupported())
    return false;
  voiceWanted_ = true;
  wantVoice_.inVoice = true;
  wantVoice_.muted = muted;
  wantVoice_.deafened = deafened;
  wantVoice_.codecs = std::move(codecs);
  return bus_->Emit("voice.join", {{"muted", muted},
                                   {"deafened", deafened},
                                   {"codecs", wantVoice_.codecs}});
}

bool CollabClient::SetVoiceState(bool muted, bool deafened) {
  if (!voiceWanted_)
    return false;
  wantVoice_.muted = muted;
  wantVoice_.deafened = deafened;
  if (state_ != CollabState::Joined || !bus_)
    return false; // sent with the voice.join after the reconnect
  return bus_->Emit("voice.state", {{"muted", muted}, {"deafened", deafened}});
}

bool CollabClient::LeaveVoice() {
  if (!voiceWanted_)
    return false;
  voiceWanted_ = false;
  if (state_ != CollabState::Joined || !bus_)
    return false;
  return bus_->Emit("voice.leave", json::object());
}

bool CollabClient::SendVoice(std::uint8_t codec, std::uint16_t seq,
                             const std::uint8_t *payload, std::size_t size) {
  if (state_ != CollabState::Joined || !bus_ || !voiceWanted_ || !selfVoice_.inVoice ||
      codec == 0 || size == 0 || size > kVoiceMaxPayload || !bus_->IsReady())
    return false;
  const auto frame = PackVoiceUp(codec, seq, {payload, size});
  return bus_->SendBinary(bus_->Server(), frame);
}

bool CollabClient::SetPresence(json data) {
  if (state_ != CollabState::Joined || !bus_)
    return false;
  return bus_->Emit("presence", std::move(data));
}

// ---- room directory ----------------------------------------------------------

std::string CollabHttpBase(const std::string &wsUrl) {
  std::string scheme, rest;
  if (wsUrl.rfind("wss://", 0) == 0) {
    scheme = "https://";
    rest = wsUrl.substr(6);
  } else if (wsUrl.rfind("ws://", 0) == 0) {
    scheme = "http://";
    rest = wsUrl.substr(5);
  } else {
    return {};
  }
  rest = rest.substr(0, rest.find_first_of("/?#")); // host[:port]
  return rest.empty() ? std::string() : scheme + rest;
}

CollabRoomList FetchCollabRooms(const std::string &wsUrl, const std::string &token,
                                int timeoutSecs) {
  CollabRoomList out;
  const std::string base = CollabHttpBase(wsUrl);
  if (base.empty()) {
    out.error = "server URL must start with ws:// or wss://";
    return out;
  }
  const bool secure = base.rfind("https://", 0) == 0;
  if (secure && !WsTlsAvailable()) {
    out.error = "https needs TLS, but this build has no OpenSSL";
    return out;
  }
  ix::initNetSystem();
  ix::HttpClient client;
  if (secure) {
    ix::SocketTLSOptions tls;
    tls.caFile = ResolveCaFile("");
    client.setTLSOptions(tls);
  }
  const std::string url = base + "/rooms";
  auto args = client.createRequest(url);
  args->connectTimeout = timeoutSecs;
  args->transferTimeout = timeoutSecs;
  if (!token.empty())
    args->extraHeaders["Authorization"] = "Bearer " + token;
  args->extraHeaders["Accept"] = "application/json";
  const auto resp = client.get(url, args);
  if (!resp) {
    out.error = "no response";
    return out;
  }
  out.status = resp->statusCode;
  if (resp->statusCode == 401) {
    out.error = "invalid token";
    return out;
  }
  if (resp->statusCode != 200) {
    out.error = resp->errorMsg.empty() ? "HTTP " + std::to_string(resp->statusCode)
                                       : resp->errorMsg;
    if (resp->statusCode == 404)
      out.error += " (server too old for the room list?)";
    return out;
  }
  const json j = json::parse(resp->body, nullptr, false);
  if (!j.is_object() || !j.contains("rooms") || !j["rooms"].is_array()) {
    out.error = "unexpected answer from " + url;
    return out;
  }
  out.fileUploads = j.value("file_uploads", false);
  out.fileStore = j.value("file_store", std::string());
  for (const auto &r : j["rooms"]) {
    if (!r.is_object())
      continue;
    CollabRoomInfo info;
    info.name = r.value("name", std::string());
    info.objects = r.value("objects", std::size_t{0});
    if (auto sc = r.find("scenes"); sc != r.end() && sc->is_array())
      for (const auto &scene : *sc)
        if (scene.is_object())
          info.scenes.push_back(scene.value("path", std::string()));
    info.seq = r.value("seq", std::uint64_t{0});
    info.updatedUnix = r.value("updated_unix", std::uint64_t{0});
    if (auto id = r.find("project_id"); id != r.end() && id->is_string())
      info.projectId = id->get<std::string>();
    if (auto f = r.find("files"); f != r.end() && f->is_object()) {
      info.hasFiles = true;
      info.fileCount = f->value("count", std::size_t{0});
      info.fileBytes = f->value("bytes", std::uint64_t{0});
      info.filesUpdatedUnix = f->value("updated_unix", std::uint64_t{0});
    }
    if (auto p = r.find("peers"); p != r.end() && p->is_array())
      for (const auto &peer : *p)
        if (peer.is_object())
          info.peers.emplace_back(peer.value("name", std::string()),
                                  peer.value("color", std::uint32_t{0}));
    if (!info.name.empty())
      out.rooms.push_back(std::move(info));
  }
  out.ok = true;
  return out;
}

} // namespace ilmeee::net
