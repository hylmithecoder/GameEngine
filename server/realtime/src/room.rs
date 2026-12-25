//! Room state: an ordered last-writer-wins key/value store.
//!
//! The server never looks inside the data (but for `scenes`, which counts what
//! a room holds for the room list). A client writes `(key, slot, data)`
//! (the editor uses key = object id, slot = "data" / "xform"); the server
//! stamps it with the next sequence number, keeps only the newest value per
//! slot, and broadcasts it to the whole room *including the sender*. Since
//! everyone applies ops in sequence order, every peer converges to the same
//! state. A late joiner gets the stored values as a replay list instead of the
//! whole history.

use crate::chat::ChatLog;
use indexmap::IndexMap;
use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::time::{SystemTime, UNIX_EPOCH};

pub const MAX_KEY_LEN: usize = 128;
pub const MAX_SLOT_LEN: usize = 32;

/// Scene keys of the editor (include/core_engine/CollabCodec.hpp): the room's
/// home scene uses plain keys (`o<id>`, `env`, `ui`), every other scene the same
/// keys behind `s<16 hex>/`. `<prefix>scene` = `{path}` names the scene.
const SCENE_KEY: &str = "scene";
const DEFAULT_SCENE: &str = "scenes/main.ilmeeescene";
const SCENE_PREFIX_LEN: usize = 18;

/// `"s<16 hex>/o12"` -> `("s<16 hex>/", "o12")`; a home scene key has no prefix.
fn split_scene_key(key: &str) -> (&str, &str) {
    let b = key.as_bytes();
    let prefixed = b.len() > SCENE_PREFIX_LEN
        && b[0] == b's'
        && b[SCENE_PREFIX_LEN - 1] == b'/'
        && b[1..SCENE_PREFIX_LEN - 1]
            .iter()
            .all(|c| matches!(c, b'0'..=b'9' | b'a'..=b'f'));
    key.split_at(if prefixed { SCENE_PREFIX_LEN } else { 0 })
}

/// One scene of a room, for the room list.
#[derive(Debug, Clone, PartialEq, Serialize)]
pub struct SceneSummary {
    pub path: String,
    pub objects: usize,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct Stored {
    pub seq: u64,
    pub from: u32,
    pub data: Value,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct RoomState {
    pub seq: u64,
    /// Keys in creation order (a key deleted and written again moves to the
    /// end), each with its slots.
    pub keys: IndexMap<String, IndexMap<String, Stored>>,
    /// Unix seconds of the last change or join; drives the idle TTL.
    #[serde(default)]
    pub updated_unix: u64,
    /// The project this workspace belongs to (`projectId` from the project's
    /// `.ilmeee/project.json`), set by the first editor that joins with one.
    /// The same project can be a workspace on several servers (online + LAN);
    /// the Hub matches them to the local folder by this id, not by name.
    #[serde(default, skip_serializing_if = "String::is_empty")]
    pub project_id: String,
    /// Recent text chat of the room (chat.rs), saved with it.
    #[serde(default, skip_serializing_if = "ChatLog::is_empty")]
    pub chat: ChatLog,
}

pub fn now_unix() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_secs())
        .unwrap_or(0)
}

/// One client write, already parsed from an `op` event.
#[derive(Debug, Clone)]
pub struct OpIn {
    pub key: String,
    pub slot: String,
    pub data: Value,
    pub del: bool,
}

impl OpIn {
    pub fn parse(p: &Value) -> Result<Self, String> {
        let key = p.get("key").and_then(Value::as_str).unwrap_or("");
        if key.is_empty() || key.len() > MAX_KEY_LEN {
            return Err(format!("op key must be 1..={MAX_KEY_LEN} bytes"));
        }
        let del = p.get("del").and_then(Value::as_bool).unwrap_or(false);
        let slot = p.get("slot").and_then(Value::as_str).unwrap_or("");
        if !del && (slot.is_empty() || slot.len() > MAX_SLOT_LEN) {
            return Err(format!("op slot must be 1..={MAX_SLOT_LEN} bytes"));
        }
        Ok(Self {
            key: key.to_string(),
            slot: if del { String::new() } else { slot.to_string() },
            data: p.get("data").cloned().unwrap_or(Value::Null),
            del,
        })
    }
}

fn op_json(seq: u64, from: u32, key: &str, slot: &str, data: &Value, del: bool) -> Value {
    json!({"seq": seq, "from": from, "key": key, "slot": slot, "data": data, "del": del})
}

impl RoomState {
    /// Applies a write and returns the `op` payload to broadcast.
    pub fn apply(&mut self, from: u32, op: OpIn, max_keys: usize) -> Result<Value, String> {
        if op.del {
            // Deleting an unknown key still gets a sequence number: the sender
            // relies on seeing its own echo, and it is harmless for others.
            self.keys.shift_remove(&op.key);
        } else {
            if !self.keys.contains_key(&op.key) && self.keys.len() >= max_keys {
                return Err(format!("room is full ({max_keys} keys)"));
            }
            self.seq += 1;
            let seq = self.seq;
            self.keys.entry(op.key.clone()).or_default().insert(
                op.slot.clone(),
                Stored {
                    seq,
                    from,
                    data: op.data.clone(),
                },
            );
            self.updated_unix = now_unix();
            return Ok(op_json(seq, from, &op.key, &op.slot, &op.data, false));
        }
        self.seq += 1;
        self.updated_unix = now_unix();
        Ok(op_json(self.seq, from, &op.key, "", &Value::Null, true))
    }

    /// The scenes this room holds: the home scene first, then by path.
    pub fn scenes(&self) -> Vec<SceneSummary> {
        let path_of = |prefix: &str| {
            self.keys
                .get(&format!("{prefix}{SCENE_KEY}"))
                .and_then(|slots| slots.get("data"))
                .and_then(|v| v.data.get("path"))
                .and_then(Value::as_str)
                .map(str::to_string)
        };
        let mut counts: IndexMap<&str, usize> = IndexMap::new();
        for key in self.keys.keys() {
            let (prefix, local) = split_scene_key(key);
            if prefix.is_empty() && local == SCENE_KEY {
                continue; // only says which scene is home
            }
            *counts.entry(prefix).or_default() += usize::from(local.starts_with('o'));
        }
        let mut out: Vec<(bool, SceneSummary)> = counts
            .into_iter()
            .filter_map(|(prefix, objects)| {
                let path = match path_of(prefix) {
                    Some(p) => p,
                    None if prefix.is_empty() => DEFAULT_SCENE.to_string(),
                    None => return None, // its name has not arrived yet
                };
                Some((!prefix.is_empty(), SceneSummary { path, objects }))
            })
            .collect();
        out.sort_by(|a, b| (a.0, &a.1.path).cmp(&(b.0, &b.1.path)));
        out.into_iter().map(|(_, s)| s).collect()
    }

    /// Current values as ops, keys in creation order, slots in write order.
    pub fn replay(&self) -> Vec<Value> {
        let mut out = Vec::new();
        for (key, slots) in &self.keys {
            let mut s: Vec<(&String, &Stored)> = slots.iter().collect();
            s.sort_by_key(|(_, v)| v.seq);
            for (slot, v) in s {
                out.push(op_json(v.seq, v.from, key, slot, &v.data, false));
            }
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn put(key: &str, slot: &str, data: Value) -> OpIn {
        OpIn {
            key: key.into(),
            slot: slot.into(),
            data,
            del: false,
        }
    }

    #[test]
    fn last_writer_wins_per_slot() {
        let mut r = RoomState::default();
        r.apply(1, put("a", "data", json!(1)), 10).unwrap();
        r.apply(2, put("a", "xform", json!("x")), 10).unwrap();
        let last = r.apply(2, put("a", "data", json!(2)), 10).unwrap();
        assert_eq!(last["seq"], 3);
        let replay = r.replay();
        assert_eq!(replay.len(), 2);
        // xform (seq 2) before data (seq 3)
        assert_eq!(replay[0]["slot"], "xform");
        assert_eq!(replay[1]["data"], 2);
        assert_eq!(replay[1]["from"], 2);
    }

    #[test]
    fn delete_drops_every_slot_and_recreate_moves_to_end() {
        let mut r = RoomState::default();
        r.apply(1, put("a", "data", json!(1)), 10).unwrap();
        r.apply(1, put("b", "data", json!(1)), 10).unwrap();
        let d = r
            .apply(1, OpIn::parse(&json!({"key":"a","del":true})).unwrap(), 10)
            .unwrap();
        assert_eq!(d["del"], true);
        assert_eq!(r.keys.len(), 1);
        r.apply(1, put("a", "data", json!(9)), 10).unwrap();
        let keys: Vec<_> = r.keys.keys().cloned().collect();
        assert_eq!(keys, ["b", "a"]);
    }

    #[test]
    fn scenes_are_counted_by_prefix() {
        let mut r = RoomState::default();
        assert!(r.scenes().is_empty());
        let p = "s0123456789abcdef/";
        for (key, data) in [
            ("o1".to_string(), json!({})),
            ("env".into(), json!({})),
            (format!("{p}scene"), json!({"path": "scenes/b.ilmeeescene"})),
            (format!("{p}o1"), json!({})),
            (format!("{p}o2"), json!({})),
            (format!("{p}ui"), json!({})),
            // not a scene prefix: a key of the home scene
            ("s0123456789ABCDEF/o3".into(), json!({})),
            // no name yet: left out
            ("sffffffffffffffff/o1".into(), json!({})),
        ] {
            r.apply(1, put(&key, "data", data), 100).unwrap();
        }
        let list = |r: &RoomState| -> Vec<(String, usize)> {
            r.scenes()
                .into_iter()
                .map(|s| (s.path, s.objects))
                .collect()
        };
        assert_eq!(
            list(&r),
            [
                ("scenes/main.ilmeeescene".to_string(), 1),
                ("scenes/b.ilmeeescene".to_string(), 2)
            ]
        );
        // A room from when it held one scene names its home scene.
        r.apply(
            1,
            put("scene", "data", json!({"path": "scenes/z.ilmeeescene"})),
            100,
        )
        .unwrap();
        assert_eq!(list(&r)[0], ("scenes/z.ilmeeescene".to_string(), 1));
    }

    #[test]
    fn key_limit() {
        let mut r = RoomState::default();
        r.apply(1, put("a", "data", json!(1)), 1).unwrap();
        assert!(r.apply(1, put("b", "data", json!(1)), 1).is_err());
        // updating an existing key is still allowed at the limit
        r.apply(1, put("a", "xform", json!(1)), 1).unwrap();
    }

    #[test]
    fn parse_validates() {
        assert!(OpIn::parse(&json!({"slot":"data"})).is_err());
        assert!(OpIn::parse(&json!({"key":"a"})).is_err());
        assert!(OpIn::parse(&json!({"key":"a","del":true})).is_ok());
        assert!(OpIn::parse(&json!({"key":"k".repeat(129),"slot":"d"})).is_err());
    }
}
