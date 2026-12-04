//! Development server: the realtime server plus an in-memory stand-in for R2,
//! so the editor's direct (presigned) uploads can be tried without a bucket.
//!
//!   ILMEEE_RT_TOKEN=dev RT_PORT=7777 cargo run --example fake_object_store
//!
//! The "presigned" URLs point at FAKE_STORE_PORT (default 7778) and need the
//! `x-fake-sig` header they were issued with. `FAKE_STORE_FAIL=1` makes every
//! direct upload fail (the editor must fall back to PUT /files/blob).

use axum::body::{Body, Bytes};
use axum::extract::{Path as UrlPath, State};
use axum::http::{HeaderMap, StatusCode};
use futures_util::future::BoxFuture;
use ilmeee_realtime::{Config, DirectUpload, Extras, RemoteBlobs, run_with};
use std::collections::{HashMap, HashSet};
use std::path::Path;
use std::sync::atomic::{AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::net::TcpListener;

struct FakeStore {
    port: u16,
    fail: bool,
    objects: Mutex<HashMap<String, Vec<u8>>>,
    index: Mutex<HashMap<String, u64>>,
    direct_puts: AtomicU64,
}

fn sha256_hex(data: &[u8]) -> String {
    let mut h = ilmeee_realtime::files::Hasher::default();
    h.update(data);
    h.finish()
}

impl RemoteBlobs for FakeStore {
    fn contains(&self, hash: &str) -> bool {
        self.index.lock().unwrap().contains_key(hash)
    }
    fn used_bytes(&self) -> u64 {
        self.index.lock().unwrap().values().sum()
    }
    fn put<'a>(
        &'a self,
        hash: &'a str,
        file: &'a Path,
        len: u64,
    ) -> BoxFuture<'a, Result<(), String>> {
        Box::pin(async move {
            let bytes = std::fs::read(file).map_err(|e| e.to_string())?;
            self.objects.lock().unwrap().insert(hash.into(), bytes);
            self.index.lock().unwrap().insert(hash.into(), len);
            tracing::info!(%hash, "stored through the server");
            Ok(())
        })
    }
    fn get<'a>(&'a self, hash: &'a str) -> BoxFuture<'a, Option<(u64, Body)>> {
        Box::pin(async move {
            let b = self.objects.lock().unwrap().get(hash).cloned()?;
            Some((b.len() as u64, Body::from(b)))
        })
    }
    fn gc(&self, _keep: &HashSet<String>, _grace: Duration) -> usize {
        0
    }
    fn presign_put<'a>(
        &'a self,
        hash: &'a str,
        _len: u64,
    ) -> BoxFuture<'a, Result<Option<DirectUpload>, String>> {
        Box::pin(async move {
            Ok(Some(DirectUpload {
                url: format!(
                    "http://127.0.0.1:{}/bucket/blobs/{}/{hash}?X-Amz-Signature=fake%2Fsig",
                    self.port,
                    &hash[..2]
                ),
                headers: vec![
                    ("x-fake-sig".into(), hash[..8].into()),
                    ("content-type".into(), "application/octet-stream".into()),
                ],
            }))
        })
    }
    fn confirm_put<'a>(&'a self, hash: &'a str, len: u64) -> BoxFuture<'a, Result<bool, String>> {
        Box::pin(async move {
            let mut objects = self.objects.lock().unwrap();
            let Some(b) = objects.get(hash) else {
                return Ok(false);
            };
            if b.len() as u64 != len || sha256_hex(b) != hash {
                objects.remove(hash);
                return Ok(false);
            }
            self.index.lock().unwrap().insert(hash.into(), len);
            Ok(true)
        })
    }
}

async fn bucket_put(
    State(s): State<Arc<FakeStore>>,
    UrlPath((_aa, hash)): UrlPath<(String, String)>,
    headers: HeaderMap,
    body: Bytes,
) -> StatusCode {
    if s.fail {
        return StatusCode::FORBIDDEN;
    }
    let sig_ok = headers.get("x-fake-sig").and_then(|v| v.to_str().ok()) == hash.get(..8);
    let types: Vec<_> = headers.get_all("content-type").iter().collect();
    if !sig_ok || types.len() != 1 || types[0] != "application/octet-stream" {
        tracing::warn!(%hash, ?types, "direct upload with wrong signed headers");
        return StatusCode::FORBIDDEN;
    }
    let n = s.direct_puts.fetch_add(1, Ordering::Relaxed) + 1;
    if n % 500 == 0 {
        tracing::info!(direct_puts = n, "direct uploads so far");
    }
    s.objects.lock().unwrap().insert(hash, body.to_vec());
    StatusCode::OK
}

#[tokio::main]
async fn main() -> std::io::Result<()> {
    tracing_subscriber::fmt().with_ansi(false).init();
    let port: u16 = std::env::var("FAKE_STORE_PORT")
        .ok()
        .and_then(|p| p.parse().ok())
        .unwrap_or(7778);
    let store = Arc::new(FakeStore {
        port,
        fail: std::env::var("FAKE_STORE_FAIL").is_ok_and(|v| v == "1"),
        objects: Mutex::new(HashMap::new()),
        index: Mutex::new(HashMap::new()),
        direct_puts: AtomicU64::new(0),
    });
    let bucket = TcpListener::bind(("127.0.0.1", port)).await?;
    let app = axum::Router::new()
        .route("/bucket/blobs/{aa}/{hash}", axum::routing::put(bucket_put))
        .layer(axum::extract::DefaultBodyLimit::disable())
        .with_state(store.clone());
    tokio::spawn(async move { axum::serve(bucket, app).await });

    let mut cfg = Config::from_env();
    cfg.store_blobs = true;
    let listener = TcpListener::bind((cfg.host.as_str(), cfg.port)).await?;
    tracing::info!(
        port = cfg.port,
        store_port = port,
        "fake object store server"
    );
    let extras = Extras {
        remote_blobs: Some(store as Arc<dyn RemoteBlobs>),
        ..Extras::default()
    };
    run_with(listener, cfg, extras, async {
        let _ = tokio::signal::ctrl_c().await;
    })
    .await
}
