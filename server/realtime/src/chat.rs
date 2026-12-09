//! Room text chat.
//!
//! Every room keeps the last `Config::chat_history` messages in its
//! `RoomState` (so they are saved with the room and survive a restart, on the
//! LAN server and on ilmeee-cloud alike). The server stamps each message with
//! an id (per room, increasing), the sender's current name/color and the time,
//! then sends it to the whole room *including the sender*, under the same lock
//! as every other room mutation, so everyone sees one order.
//!
//! ```text
//! client: request chat.send {text}            -> reply {id, unix}
//! server: event   chat {id, from, name, color, text, unix}   (whole room)
//! client: request chat.history {before?, limit?} -> {messages[], more}
//! client: event   chat.typing {}  -> others get chat.typing {from}
//! join reply: chat[] (newest JOIN_HISTORY, oldest first) + chat_more
//! ```

use serde::{Deserialize, Serialize};
use serde_json::{Value, json};
use std::collections::VecDeque;

/// Messages sent with the join reply; older ones come from `chat.history`.
pub const JOIN_HISTORY: usize = 50;
/// Largest page `chat.history` returns.
pub const MAX_PAGE: usize = 100;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq)]
pub struct ChatMessage {
    pub id: u64,
    pub from: u32,
    pub name: String,
    pub color: u32,
    pub text: String,
    pub unix: u64,
}

impl ChatMessage {
    pub fn to_json(&self) -> Value {
        json!({
            "id": self.id,
            "from": self.from,
            "name": self.name,
            "color": self.color,
            "text": self.text,
            "unix": self.unix,
        })
    }
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
pub struct ChatLog {
    /// Id of the last message (0 = none yet); never reused, even after trimming.
    #[serde(default)]
    pub last_id: u64,
    #[serde(default)]
    pub messages: VecDeque<ChatMessage>,
}

impl ChatLog {
    pub fn is_empty(&self) -> bool {
        self.messages.is_empty() && self.last_id == 0
    }

    pub fn len(&self) -> usize {
        self.messages.len()
    }

    /// Appends a message, drops the oldest beyond `cap`, returns the stored one.
    pub fn push(
        &mut self,
        from: u32,
        name: &str,
        color: u32,
        text: String,
        unix: u64,
        cap: usize,
    ) -> &ChatMessage {
        self.last_id += 1;
        self.messages.push_back(ChatMessage {
            id: self.last_id,
            from,
            name: name.to_string(),
            color,
            text,
            unix,
        });
        while self.messages.len() > cap.max(1) {
            self.messages.pop_front();
        }
        self.messages.back().expect("just pushed")
    }

    /// Up to `limit` messages older than `before` (0 = from the newest),
    /// oldest first, and whether even older ones exist.
    pub fn page(&self, before: u64, limit: usize) -> (Vec<Value>, bool) {
        let limit = limit.clamp(1, MAX_PAGE);
        // Messages are sorted by id, so the cut is a binary search.
        let end = if before == 0 {
            self.messages.len()
        } else {
            self.messages.partition_point(|m| m.id < before)
        };
        let start = end.saturating_sub(limit);
        let page = self
            .messages
            .range(start..end)
            .map(ChatMessage::to_json)
            .collect();
        (page, start > 0)
    }
}

/// Trims the text, drops control characters (newline and tab stay), collapses
/// more than two blank lines, and enforces 1..=`max_chars` characters.
pub fn clean_text(raw: &str, max_chars: usize) -> Result<String, String> {
    let mut out = String::with_capacity(raw.len().min(max_chars * 4));
    let mut newlines = 0;
    for c in raw.trim().chars() {
        if c == '\r' {
            continue;
        }
        if c == '\n' {
            newlines += 1;
            if newlines > 2 {
                continue;
            }
        } else {
            newlines = 0;
        }
        if c.is_control() && c != '\n' && c != '\t' {
            continue;
        }
        out.push(c);
    }
    let n = out.chars().count();
    if n == 0 {
        return Err("message is empty".into());
    }
    if n > max_chars {
        return Err(format!("message is too long ({n} > {max_chars} characters)"));
    }
    Ok(out)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn log_with(n: u64, cap: usize) -> ChatLog {
        let mut log = ChatLog::default();
        for i in 1..=n {
            log.push(1, "a", 0, format!("m{i}"), i, cap);
        }
        log
    }

    #[test]
    fn ids_grow_and_history_is_capped() {
        let log = log_with(10, 4);
        assert_eq!(log.len(), 4);
        assert_eq!(log.last_id, 10);
        let ids: Vec<u64> = log.messages.iter().map(|m| m.id).collect();
        assert_eq!(ids, [7, 8, 9, 10]);
    }

    #[test]
    fn pages_walk_backwards() {
        let log = log_with(10, 100);
        let (p, more) = log.page(0, 3);
        assert_eq!(p.len(), 3);
        assert_eq!(p[0]["id"], 8);
        assert_eq!(p[2]["id"], 10);
        assert!(more);
        let (p, more) = log.page(8, 5);
        assert_eq!(p[0]["id"], 3);
        assert_eq!(p[4]["id"], 7);
        assert!(more);
        let (p, more) = log.page(3, 5);
        assert_eq!(p.len(), 2);
        assert!(!more);
        let (p, more) = log.page(1, 5);
        assert!(p.is_empty());
        assert!(!more);
    }

    #[test]
    fn text_is_cleaned() {
        assert_eq!(clean_text("  hi  ", 10).unwrap(), "hi");
        assert_eq!(clean_text("a\u{7}b\r\nc", 10).unwrap(), "ab\nc");
        assert_eq!(clean_text("a\n\n\n\n\nb", 10).unwrap(), "a\n\nb");
        assert!(clean_text("   ", 10).is_err());
        assert!(clean_text("\u{1}", 10).is_err());
        assert!(clean_text("abcdef", 5).is_err());
        // characters, not bytes
        assert_eq!(clean_text("ééééé", 5).unwrap(), "ééééé");
    }

    #[test]
    fn serde_roundtrip_keeps_ids() {
        let log = log_with(3, 10);
        let s = serde_json::to_string(&log).unwrap();
        let back: ChatLog = serde_json::from_str(&s).unwrap();
        assert_eq!(back.last_id, 3);
        assert_eq!(back.messages, log.messages);
        let old: ChatLog = serde_json::from_str("{}").unwrap();
        assert!(old.is_empty());
    }
}
