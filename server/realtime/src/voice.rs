//! Room voice chat: the server relays encoded audio frames, it never decodes
//! or mixes them (the codec is the clients' business, see the engine's
//! include/core_engine/net/VoicePacket.hpp).
//!
//! Signalling is JSON on the room connection:
//! ```text
//! client: event voice.join  {muted, deafened, codecs[]}
//! client: event voice.state {muted, deafened}
//! client: event voice.leave {}
//! server: event voice {from, in, muted, deafened, codecs[]}   (whole room)
//!         peers[] in the join reply / peer.joined carry the same as "voice"
//!         (null = not in voice)
//! ```
//!
//! Audio is binary WebSocket frames:
//! ```text
//! up   (client -> server): [0x01][codec u8][seq u16 LE][payload]
//! down (server -> client): [0x81][codec u8][seq u16 LE][from u32 LE][payload]
//! ```
//! A frame is forwarded to every other voice member that is not deafened,
//! only while the sender is in voice and not muted. Voice has its own small
//! outbox per connection: when a listener cannot keep up its *audio* is
//! dropped (the client conceals the gap), the room's edits are never delayed
//! and nobody is kicked for it.

use axum::body::Bytes;
use serde_json::{Value, json};
use std::time::Instant;

pub const KIND_UP: u8 = 0x01;
pub const KIND_DOWN: u8 = 0x81;
pub const UP_HEADER: usize = 4;
pub const DOWN_HEADER: usize = 8;
/// One 20-60 ms Opus/ADPCM frame is far below this.
pub const MAX_PAYLOAD: usize = 1200;
pub const MAX_CODECS: usize = 8;

/// Voice state of a room member that joined voice.
#[derive(Debug, Clone, Default, PartialEq)]
pub struct VoiceInfo {
    pub muted: bool,
    pub deafened: bool,
    /// Codecs this client can decode ("opus", "adpcm"), best first. Senders
    /// pick one every member understands.
    pub codecs: Vec<String>,
}

impl VoiceInfo {
    pub fn from_join(p: &Value) -> Self {
        let mut v = Self {
            codecs: parse_codecs(p.get("codecs")),
            ..Default::default()
        };
        v.update(p);
        v
    }

    /// Applies `muted` / `deafened` when present.
    pub fn update(&mut self, p: &Value) {
        if let Some(m) = p.get("muted").and_then(Value::as_bool) {
            self.muted = m;
        }
        if let Some(d) = p.get("deafened").and_then(Value::as_bool) {
            self.deafened = d;
        }
    }

    pub fn to_json(&self) -> Value {
        json!({"muted": self.muted, "deafened": self.deafened, "codecs": self.codecs})
    }

    /// May this member's audio be forwarded?
    pub fn speaking_allowed(&self) -> bool {
        !self.muted && !self.deafened
    }
}

/// The `voice` event for `from` (`info` None = left voice).
pub fn event_payload(from: u32, info: Option<&VoiceInfo>) -> Value {
    match info {
        Some(v) => json!({
            "from": from, "in": true,
            "muted": v.muted, "deafened": v.deafened, "codecs": v.codecs,
        }),
        None => json!({"from": from, "in": false}),
    }
}

fn parse_codecs(v: Option<&Value>) -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for c in v.and_then(Value::as_array).into_iter().flatten() {
        let Some(s) = c.as_str() else { continue };
        let ok = !s.is_empty()
            && s.len() <= 16
            && s.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'-');
        if ok && !out.iter().any(|x| x == s) {
            out.push(s.to_string());
        }
        if out.len() >= MAX_CODECS {
            break;
        }
    }
    out
}

/// Checks an uploaded frame and builds the one listeners get.
pub fn relay_frame(frame: &[u8], from: u32) -> Result<Bytes, &'static str> {
    if frame.len() < UP_HEADER || frame[0] != KIND_UP {
        return Err("not a voice frame");
    }
    if frame[1] == 0 {
        return Err("codec 0 is invalid");
    }
    let payload = &frame[UP_HEADER..];
    if payload.is_empty() || payload.len() > MAX_PAYLOAD {
        return Err("voice payload size out of range");
    }
    let mut out = Vec::with_capacity(DOWN_HEADER + payload.len());
    out.push(KIND_DOWN);
    out.extend_from_slice(&frame[1..UP_HEADER]); // codec + seq
    out.extend_from_slice(&from.to_le_bytes());
    out.extend_from_slice(payload);
    Ok(Bytes::from(out))
}

/// Token bucket: `rate` tokens per second, at most `burst` saved up.
#[derive(Debug, Clone)]
pub struct RateLimit {
    tokens: f64,
    rate: f64,
    burst: f64,
    last: Instant,
}

impl RateLimit {
    pub fn new(rate: f64, burst: f64) -> Self {
        Self {
            tokens: burst,
            rate,
            burst,
            last: Instant::now(),
        }
    }

    pub fn take(&mut self) -> bool {
        self.take_at(Instant::now())
    }

    pub fn take_at(&mut self, now: Instant) -> bool {
        let dt = now.saturating_duration_since(self.last).as_secs_f64();
        self.last = now;
        self.tokens = (self.tokens + dt * self.rate).min(self.burst);
        if self.tokens >= 1.0 {
            self.tokens -= 1.0;
            true
        } else {
            false
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Duration;

    #[test]
    fn relays_with_sender_id() {
        let up = [KIND_UP, 2, 0x34, 0x12, 9, 8, 7];
        let down = relay_frame(&up, 0xAABBCCDD).unwrap();
        assert_eq!(
            &down[..],
            &[KIND_DOWN, 2, 0x34, 0x12, 0xDD, 0xCC, 0xBB, 0xAA, 9, 8, 7]
        );
    }

    #[test]
    fn rejects_bad_frames() {
        assert!(relay_frame(&[], 1).is_err());
        assert!(relay_frame(&[KIND_UP, 1, 0, 0], 1).is_err()); // empty payload
        assert!(relay_frame(&[KIND_DOWN, 1, 0, 0, 1], 1).is_err());
        assert!(relay_frame(&[KIND_UP, 0, 0, 0, 1], 1).is_err());
        let mut big = vec![KIND_UP, 1, 0, 0];
        big.resize(UP_HEADER + MAX_PAYLOAD + 1, 0);
        assert!(relay_frame(&big, 1).is_err());
    }

    #[test]
    fn join_parses_and_filters_codecs() {
        let v = VoiceInfo::from_join(&json!({
            "muted": true,
            "codecs": ["opus", "opus", "adpcm", "bad codec", 5, "x".repeat(17)]
        }));
        assert!(v.muted);
        assert!(!v.deafened);
        assert_eq!(v.codecs, ["opus", "adpcm"]);
        assert!(!v.speaking_allowed());
        let mut w = v.clone();
        w.update(&json!({"muted": false}));
        assert!(w.speaking_allowed());
        assert_eq!(w.codecs, v.codecs);
    }

    #[test]
    fn rate_limit_refills() {
        let t0 = Instant::now();
        let mut r = RateLimit::new(10.0, 2.0);
        r.last = t0;
        assert!(r.take_at(t0));
        assert!(r.take_at(t0));
        assert!(!r.take_at(t0));
        assert!(r.take_at(t0 + Duration::from_millis(100)));
        assert!(!r.take_at(t0 + Duration::from_millis(100)));
        // never more than the burst saved up
        assert!(r.take_at(t0 + Duration::from_secs(60)));
        assert!(r.take_at(t0 + Duration::from_secs(60)));
        assert!(!r.take_at(t0 + Duration::from_secs(60)));
    }
}
