//! The cloud server keeps uploaded blobs in an object store (`RemoteBlobs`).
//! Same HTTP API as the disk store; here with an in-memory fake, plus the
//! extra routes and start hook an embedding server can add.

use axum::body::Body;
use futures_util::future::BoxFuture;
use ilmeee_realtime::{Config, Extras, RemoteBlobs, run_with};
use serde_json::{Value, json};
use std::collections::{HashMap, HashSet};
use std::net::SocketAddr;
use std::path::Path;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::net::TcpListener;
use tokio::sync::oneshot;

#[derive(Default)]
struct MemBlobs {
    map: Mutex<HashMap<String, Vec<u8>>>,
}

impl RemoteBlobs for MemBlobs {
    fn contains(&self, hash: &str) -> bool {
        self.map.lock().unwrap().contains_key(hash)
    }
    fn used_bytes(&self) -> u64 {
        self.map
            .lock()
            .unwrap()
            .values()
            .map(|v| v.len() as u64)
            .sum()
    }
    fn put<'a>(
        &'a self,
        hash: &'a str,
        file: &'a Path,
        len: u64,
    ) -> BoxFuture<'a, Result<(), String>> {
        Box::pin(async move {
            let bytes = tokio::fs::read(file).await.map_err(|e| e.to_string())?;
            assert_eq!(bytes.len() as u64, len);
            self.map.lock().unwrap().insert(hash.to_string(), bytes);
            Ok(())
        })
    }
    fn get<'a>(&'a self, hash: &'a str) -> BoxFuture<'a, Option<(u64, Body)>> {
        Box::pin(async move {
            let bytes = self.map.lock().unwrap().get(hash).cloned()?;
            Some((bytes.len() as u64, Body::from(bytes)))
        })
    }
    fn gc(&self, keep: &HashSet<String>, _grace: Duration) -> usize {
        let mut m = self.map.lock().unwrap();
        let before = m.len();
        m.retain(|k, _| keep.contains(k));
        before - m.len()
    }
}

async fn http_req(
    addr: SocketAddr,
    method: &str,
    path: &str,
    token: &str,
    body: &[u8],
) -> (u16, Vec<u8>) {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut c = tokio::net::TcpStream::connect(addr).await.unwrap();
    let head = format!(
        "{method} {path} HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer {token}\r\n\
         Content-Type: application/json\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
        body.len()
    );
    c.write_all(head.as_bytes()).await.unwrap();
    c.write_all(body).await.unwrap();
    let mut out = Vec::new();
    c.read_to_end(&mut out).await.unwrap();
    let split = out.windows(4).position(|w| w == b"\r\n\r\n").unwrap();
    let status: u16 = std::str::from_utf8(&out[9..12]).unwrap().parse().unwrap();
    (status, out[split + 4..].to_vec())
}

fn sha(data: &[u8]) -> String {
    let mut h = ilmeee_realtime::files::Hasher::default();
    h.update(data);
    h.finish()
}

#[tokio::test]
async fn blobs_go_to_the_remote_store() {
    let mem = Arc::new(MemBlobs::default());
    let started = Arc::new(AtomicBool::new(false));
    let files_dir = std::env::temp_dir().join(format!("ilmeee-rt-remote-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&files_dir);

    let cfg = Config {
        token: "sekret".into(),
        store_blobs: true,
        files_dir: Some(files_dir.clone()),
        ..Config::default()
    };
    let extras = Extras {
        remote_blobs: Some(mem.clone()),
        routes: Some(Box::new(|app| {
            axum::Router::new().route(
                "/admin/ping",
                axum::routing::get(move || {
                    let rooms = app.room_count();
                    async move { axum::Json(json!({"rooms": rooms})) }
                }),
            )
        })),
        on_start: Some(Box::new({
            let started = started.clone();
            move |_| started.store(true, Ordering::SeqCst)
        })),
    };
    let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = listener.local_addr().unwrap();
    let (tx, rx) = oneshot::channel::<()>();
    let task = tokio::spawn(async move {
        run_with(listener, cfg, extras, async {
            let _ = rx.await;
        })
        .await
        .unwrap();
    });
    tokio::time::sleep(Duration::from_millis(50)).await;
    assert!(started.load(Ordering::SeqCst));

    let tex = b"pretend this is a png";
    let h = sha(tex);

    // Missing, then uploaded: lands in the remote store, not on disk.
    let q = json!({"hashes": [h]}).to_string();
    let (st, body) = http_req(addr, "POST", "/files/missing", "sekret", q.as_bytes()).await;
    assert_eq!(st, 200);
    assert_eq!(
        serde_json::from_slice::<Value>(&body).unwrap()["missing"],
        json!([h])
    );

    // Wrong content for the hash is refused and nothing is stored.
    let (st, _) = http_req(addr, "PUT", &format!("/files/blob/{h}"), "sekret", b"other").await;
    assert_eq!(st, 400);
    assert!(!mem.contains(&h));

    let (st, _) = http_req(addr, "PUT", &format!("/files/blob/{h}"), "sekret", tex).await;
    assert_eq!(st, 201);
    assert!(mem.contains(&h));
    let on_disk = files_dir.join("blobs").join(&h[..2]).join(&h);
    assert!(!on_disk.exists());
    // No temp files left behind.
    let leftovers = std::fs::read_dir(files_dir.join("blobs"))
        .unwrap()
        .flatten()
        .count();
    assert_eq!(leftovers, 0);

    let (st, body) = http_req(addr, "POST", "/files/missing", "sekret", q.as_bytes()).await;
    assert_eq!(st, 200);
    assert_eq!(
        serde_json::from_slice::<Value>(&body).unwrap()["missing"],
        json!([])
    );

    // Manifest accepted (blob known remotely), blob served from the remote.
    let manifest =
        json!({"files": [{"path": "Assets/a.png", "hash": h, "size": tex.len()}], "by": "t"});
    let (st, _) = http_req(
        addr,
        "PUT",
        "/rooms/alpha/files",
        "sekret",
        manifest.to_string().as_bytes(),
    )
    .await;
    assert_eq!(st, 200);
    let (st, body) = http_req(addr, "GET", &format!("/files/blob/{h}"), "sekret", b"").await;
    assert_eq!(st, 200);
    assert_eq!(body, tex);

    // Extra routes are mounted next to the realtime ones.
    let (st, body) = http_req(addr, "GET", "/admin/ping", "", b"").await;
    assert_eq!(st, 200);
    assert_eq!(
        serde_json::from_slice::<Value>(&body).unwrap()["rooms"],
        json!(1)
    );

    let _ = tx.send(());
    let _ = tokio::time::timeout(Duration::from_secs(5), task).await;
    let _ = std::fs::remove_dir_all(&files_dir);
}
