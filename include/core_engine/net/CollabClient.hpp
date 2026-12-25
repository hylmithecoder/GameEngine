#pragma once
// Realtime collaboration client: several editors in one "room" editing the
// same project. Server: server/realtime (Rust), deployed behind the tunnel at
// wss://realtimeprotokol.ilmeee.com/ws. It speaks the same envelope as the
// engine IPC bus, so this is just MessageBus + WsClientTransport with the
// collab messages on top.
//
// Model (see server/realtime/src/room.rs): the room is a last-writer-wins
// store of (key, slot) -> JSON. The server stamps every write with a sequence
// number and echoes it to everyone, the sender included. Everyone applies
// writes in sequence order, so all peers converge.
//
// The only subtle part is our own writes. We apply them locally right away
// (no lag while dragging), so a remote write to the same (key, slot) that the
// server ordered *before* ours must not overwrite our newer local value.
// CollabLww tracks writes still waiting for their echo and drops exactly
// those remote writes. Once our echo arrives, later remote writes apply.
//
// The client also keeps its own copy of the room (CollabStore), our writes in
// flight included. A room holds all scenes of a project while the editor shows
// one; the copy is what a scene is entered from (see CollabCodec.hpp).
//
// Threading: like MessageBus — call everything, Poll() included, from one
// thread (the editor main loop). Callbacks fire inside Poll().
//
// Wire messages (protocol 1):
//   request room.join {room, name, color, project_id?}
//                     -> {self, room, seq, fresh, project_id, updated_unix, peers[], state[]}
//   request room.leave {}
//   event   op {key, slot, data} | {key, del:true}  (server echoes with seq, from)
//   event   presence {...}                          (server relays as {from, data})
//   event   lock.acquire {key} | lock.release {key}
//   server events: peer.joined {id,name,color,presence}, peer.left {id,reason},
//                  notice {level, message},
//                  lock {key, holder, queue[]} (holder 0 = free; also in the
//                  join reply as locks[]),
//                  files.changed {set[{path,hash,size}], del[path], by, updated_unix}
//                  (someone saved / imported project files, see CollabFileSync)
//
// Chat (server: chat.rs) — kept by the server per room, also on restarts:
//   request chat.send {text} -> {id, unix}; everyone (sender included) gets
//   event chat {id, from, name, color, text, unix}
//   request chat.history {before, limit} -> {messages[], more}
//   event chat.typing {} -> others get chat.typing {from}
//   join reply: chat[] (newest 50) + chat_more
//
// Voice (server: voice.rs) — signalling here, audio in VoiceChat.hpp:
//   event voice.join {muted, deafened, codecs[]} | voice.state {muted, deafened}
//         | voice.leave {}
//   server event voice {from, in, muted, deafened, codecs[]}; peers[] carry it
//   as "voice" (null = not in voice); audio = binary frames, VoicePacket.hpp
//
// Locks: an edit lock per key with a FIFO queue. Asking for a held key puts
// you at the back of its queue; when the holder releases (or leaves) the next
// one gets it. The server does not reject ops on locked keys — the editor
// enforces locks in its UI.

#include "Message.hpp"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace ilmeee::net {

class MessageBus;
class WsClientTransport;

inline constexpr const char *kCollabDefaultUrl =
    "wss://realtimeprotokol.ilmeee.com/ws";

struct CollabOptions {
  std::string url = kCollabDefaultUrl;
  std::string token; // server-wide ILMEEE_RT_TOKEN
  std::string room;
  std::string name;
  std::uint32_t color = 0x4FC3F7; // 0xRRGGBB, shown next to the name
  // The project's id (ProjectIdentity.hpp). A room takes the id of the first
  // editor that brings one; RoomProjectId() tells which project a room is.
  std::string projectId;
};

struct CollabVoice {
  bool inVoice = false; // joined the room's voice chat
  bool muted = false;
  bool deafened = false;
  std::vector<std::string> codecs; // what it can decode, best first

  static CollabVoice FromJson(const json &j); // null / missing = not in voice
};

struct CollabPeer {
  std::uint32_t id = 0;
  std::string name;
  std::uint32_t color = 0;
  json presence; // whatever that peer last sent with SetPresence (or null)
  CollabVoice voice;
};

struct CollabChatMessage {
  std::uint64_t id = 0;
  std::uint32_t from = 0; // connection id at the time (may have left since)
  std::string name;
  std::uint32_t color = 0;
  std::string text;
  std::uint64_t unixTime = 0; // server time (not "unix": a GNU macro)

  static CollabChatMessage FromJson(const json &j);
};

struct CollabOp {
  std::uint64_t seq = 0;
  std::uint32_t from = 0;
  std::string key;
  std::string slot; // empty for deletes
  json data;
  bool del = false;

  static CollabOp FromJson(const json &j);
};

struct CollabLock {
  std::uint32_t holder = 0; // 0 = free
  std::vector<std::uint32_t> queue;
};

enum class CollabState {
  Offline,    // not started / stopped
  Connecting, // dialing (or redialing after a drop)
  Joining,    // connected, room.join sent
  Joined,     // in the room; ops flow
  Failed,     // refused (bad token, bad room, ...); see LastError()
};

const char *ToString(CollabState state);

// Decides which remote writes to apply. Pure logic, unit-tested.
class CollabLww {
public:
  enum class Verdict {
    Apply,      // remote write: apply it
    Skip,       // superseded by one of our writes still in flight
    SkipResend, // a remote delete lost against our in-flight write: the key is
                // gone on the server except for what we are still sending, so
                // all its slots are sent again to recreate it everywhere
    OwnEcho,    // our own write coming back: already applied locally
  };

  void Reset() { pending_.clear(); perKey_.clear(); }
  // Call after sending a put (slot non-empty) or a delete (slot empty).
  void NoteSent(const std::string &key, const std::string &slot);
  Verdict Judge(const CollabOp &op, std::uint32_t self);
  bool HasPending(const std::string &key) const;

private:
  static std::string Id(const std::string &key, const std::string &slot) {
    return key + '\x1f' + slot;
  }
  void Release(const std::string &key, const std::string &slot);

  std::unordered_map<std::string, int> pending_; // key\x1fslot ("" = delete)
  std::unordered_map<std::string, int> perKey_;  // total in flight per key
};

// The room's values as this client sees them. Pure data, unit-tested.
class CollabStore {
public:
  void Reset(const std::vector<CollabOp> &state);
  void Clear();
  void Put(const std::string &key, const std::string &slot, json data);
  void Erase(const std::string &key);
  bool Has(const std::string &key) const { return keys_.contains(key); }
  // nullptr when there is no such value.
  const json *Find(const std::string &key, const std::string &slot) const;
  // The values of every key `want` accepts, as writes in replay order (keys as
  // they were created, "data" before "xform").
  std::vector<CollabOp> Ops(const std::function<bool(const std::string &key)> &want) const;
  std::vector<std::string> Keys(const std::function<bool(const std::string &key)> &want) const;
  // Changes when a key appears or goes away (not on every write).
  std::uint64_t KeysRevision() const { return revision_; }

private:
  struct Entry {
    std::uint64_t order = 0;
    std::map<std::string, json> slots;
  };
  std::unordered_map<std::string, Entry> keys_;
  std::uint64_t nextOrder_ = 0, revision_ = 0;
};

class CollabClient {
public:
  CollabClient();
  ~CollabClient();
  CollabClient(const CollabClient &) = delete;
  CollabClient &operator=(const CollabClient &) = delete;

  // Connects in the background, joins the room once welcomed, and rejoins
  // after every reconnect (onJoined fires again with the server's state).
  bool Start(const CollabOptions &options);
  void Stop();
  void Poll();

  CollabState State() const { return state_; }
  const std::string &LastError() const { return lastError_; }
  const CollabOptions &Options() const { return options_; }
  std::uint32_t Self() const { return self_; }
  std::uint64_t Seq() const { return seq_; }
  // From the last join reply: the room's project id ("" = none / old server).
  const std::string &RoomProjectId() const { return roomProjectId_; }
  const std::vector<CollabPeer> &Peers() const { return peers_; }
  const CollabPeer *FindPeer(std::uint32_t id) const;

  // Only while Joined; false otherwise (nothing is queued).
  bool Put(const std::string &key, const std::string &slot, json data);
  bool Delete(const std::string &key);
  bool SetPresence(json data);
  bool HasPending(const std::string &key) const { return lww_.HasPending(key); }
  // The room right now, writes of ours still in flight included.
  const CollabStore &Store() const { return store_; }

  // ---- chat ----------------------------------------------------------------
  // False when not joined or the server has no chat (too old). `done` fires
  // with the server's verdict (rate limit, too long, ...).
  bool SendChat(const std::string &text,
                std::function<void(bool ok, const std::string &error)> done = {});
  // Asks for older messages than the oldest in Chat(); onChatChanged fires.
  bool LoadOlderChat();
  // Tell the others we are typing; throttled here (call it on every keystroke).
  void NotifyTyping();
  // Oldest first. Replaced by the server's copy on every (re)join.
  const std::vector<CollabChatMessage> &Chat() const { return chat_; }
  bool ChatSupported() const { return chatSupported_; }
  bool ChatHasMore() const { return chatMore_; }
  bool ChatLoadingOlder() const { return chatLoadingOlder_; }
  // Peers that typed during the last few seconds.
  std::vector<std::uint32_t> TypingPeers() const;
  // A new message arrived live (ours included); not for history loads.
  std::function<void(const CollabChatMessage &msg)> onChat;
  // Chat() changed (new message, rejoin, older page).
  std::function<void()> onChatChanged;

  // ---- voice signalling (the audio itself: VoiceChat.hpp) -----------------
  // Joining is remembered and repeated after every reconnect until LeaveVoice.
  bool JoinVoice(bool muted, bool deafened, std::vector<std::string> codecs);
  bool SetVoiceState(bool muted, bool deafened);
  bool LeaveVoice();
  // What the server last said about us (in = false when it refused, e.g. full).
  const CollabVoice &SelfVoice() const { return selfVoice_; }
  bool VoiceWanted() const { return voiceWanted_; }
  bool VoiceSupported() const { return voiceMax_ > 0; }
  std::size_t VoiceMax() const { return voiceMax_; }
  // One encoded frame to the room's other voice members. Only while joined
  // and in voice; the server drops it when we are muted.
  bool SendVoice(std::uint8_t codec, std::uint16_t seq,
                 const std::uint8_t *payload, std::size_t size);
  // Called inside Poll() for every relayed frame (payload valid only during
  // the call).
  std::function<void(std::uint32_t from, std::uint8_t codec, std::uint16_t seq,
                     const std::uint8_t *payload, std::size_t size)>
      onVoiceFrame;
  // Someone joined/left voice or changed mute/deafen (ourselves included).
  std::function<void(std::uint32_t peer)> onVoiceChanged;

  // Edit locks. Requests are fire-and-forget; the result arrives as a `lock`
  // event that updates Locks() and fires onLocksChanged. Locks die with the
  // connection, so after a reconnect ask again.
  bool AcquireLock(const std::string &key);
  bool ReleaseLock(const std::string &key);
  const std::unordered_map<std::string, CollabLock> &Locks() const { return locks_; }
  // Holder of `key`, 0 when free.
  std::uint32_t LockHolder(const std::string &key) const;
  // 1-based place in the queue of `key`, 0 when not waiting.
  std::size_t QueuePosition(const std::string &key) const;

  // Joined (again): the room's current values in replay order. `fresh` = the
  // room was empty, so this client should seed it with its own scene.
  std::function<void(const std::vector<CollabOp> &state, bool fresh)> onJoined;
  // A remote write that should be applied (already filtered by CollabLww).
  std::function<void(const CollabOp &op)> onOp;
  // A remote delete lost against our write in flight; the client sent the
  // whole key again (see CollabLww::Verdict::SkipResend).
  std::function<void(const std::string &key)> onResend;
  // Peer list or a peer's presence changed.
  std::function<void()> onPeersChanged;
  // A lock changed holder or queue.
  std::function<void(const std::string &key)> onLockChanged;
  // Project files changed on the server (payload of files.changed).
  std::function<void(const json &payload)> onFilesChanged;
  // Connection-level messages for the editor console.
  std::function<void(const std::string &message, bool error)> onLog;

private:
  void SendJoin();
  void HandleOp(const json &payload);
  void HandleLock(const json &payload, bool notify);
  void HandleChat(const json &payload);
  void HandleVoice(const json &payload);
  void Log(const std::string &message, bool error);
  void SetState(CollabState s);

  CollabOptions options_;
  std::unique_ptr<WsClientTransport> transport_;
  std::unique_ptr<MessageBus> bus_;
  CollabState state_ = CollabState::Offline;
  std::string lastError_;
  std::uint32_t self_ = 0;
  std::uint64_t seq_ = 0;
  std::uint64_t joinGeneration_ = 0;
  std::string roomProjectId_;
  std::vector<CollabPeer> peers_;
  std::unordered_map<std::string, CollabLock> locks_;
  CollabLww lww_;
  CollabStore store_;
  // chat
  std::vector<CollabChatMessage> chat_;
  bool chatSupported_ = false, chatMore_ = false, chatLoadingOlder_ = false;
  std::unordered_map<std::uint32_t, std::chrono::steady_clock::time_point> typing_;
  std::chrono::steady_clock::time_point lastTypingSent_{};
  // voice
  bool voiceWanted_ = false;
  CollabVoice wantVoice_; // what JoinVoice/SetVoiceState asked for
  CollabVoice selfVoice_;
  std::size_t voiceMax_ = 0;
  // Set from the bus log sink (may run on the IO thread), read in Poll().
  struct Shared;
  std::shared_ptr<Shared> shared_;
};

// ---- room directory (HTTP GET /rooms, used by the Hub) ----------------------

struct CollabRoomInfo {
  std::string name;
  std::vector<std::pair<std::string, std::uint32_t>> peers; // name, color
  std::size_t objects = 0; // over all scenes
  std::vector<std::string> scenes; // project-relative paths; empty = older server
  std::uint64_t seq = 0;
  std::uint64_t updatedUnix = 0;
  // Project files published for this workspace (see ProjectSync.hpp);
  // hasFiles = false when nobody uploaded them (or the server is too old).
  bool hasFiles = false;
  std::size_t fileCount = 0;
  std::uint64_t fileBytes = 0;
  std::uint64_t filesUpdatedUnix = 0;
  std::string projectId; // ProjectIdentity.hpp; "" = unknown
};

struct CollabRoomList {
  bool ok = false;
  int status = 0;    // HTTP status (0 = no answer)
  std::string error; // why !ok
  std::vector<CollabRoomInfo> rooms; // most recently active first
  // The server keeps uploaded project files ("remote" = object store such as
  // Cloudflare R2, "disk"); false = it refuses uploads (older online server).
  bool fileUploads = false;
  std::string fileStore;
};

// "wss://host/ws" -> "https://host", "ws://h:9230/ws" -> "http://h:9230".
// Empty when the URL is not ws:// or wss://.
std::string CollabHttpBase(const std::string &wsUrl);

// Blocking (up to timeoutSecs); call it off the UI thread.
CollabRoomList FetchCollabRooms(const std::string &wsUrl, const std::string &token,
                                int timeoutSecs = 8);

} // namespace ilmeee::net
