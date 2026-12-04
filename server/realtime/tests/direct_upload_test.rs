//! Direct uploads into an object store: /files/upload-urls + /files/confirm,
//! against an in-memory stand-in for R2 that serves its own "presigned" URLs.

use axum::body::{Body, Bytes};
use axum::extract::{Path as UrlPath, State};
use axum::http::{HeaderMap, StatusCode};
use futures_util::future::BoxFuture;
use ilmeee_realtime::{Config, DirectUpload, Extras, RemoteBlobs, run_with};
use serde_json::{Value, json};
use std::collections::{HashMap, HashSet};
use std::net::SocketAddr;
use std::path::Path;
use std::sync::{Arc, Mutex};
use std::time::Duration;
use tokio::net::TcpListener;

#[derive(Default)]
struct FakeBucket {
    /// What was PUT to the "presigned" URLs.
    objects: Mutex<HashMap<String, Vec<u8>>>,
    /// Confirmed / stored blobs (the server's index).
    index: Mutex<HashMap<String, u64>>,
    addr: Mutex<Option<SocketAddr>>,
}

fn sha256_hex(data: &[u8]) -> String {
    let mut h = ilmeee_realtime::files::Hasher::default();
    h.update(data);
    h.finish()
}

impl RemoteBlobs for FakeBucket {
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
            let addr = self.addr.lock().unwrap().unwrap();
            Ok(Some(DirectUpload {
                url: format!("http://{addr}/bucket/{hash}?X-Sig=abc"),
                headers: vec![("x-test-sig".into(), hash.into())],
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

/// The bucket's HTTP side: PUT /bucket/<hash> with the signed header.
async fn bucket_put(
    State(b): State<Arc<FakeBucket>>,
    UrlPath(hash): UrlPath<String>,
    headers: HeaderMap,
    body: Bytes,
) -> StatusCode {
    if headers.get("x-test-sig").and_then(|v| v.to_str().ok()) != Some(hash.as_str()) {
        return StatusCode::FORBIDDEN;
    }
    b.objects.lock().unwrap().insert(hash, body.to_vec());
    StatusCode::OK
}

async fn start_bucket() -> Arc<FakeBucket> {
    let b = Arc::new(FakeBucket::default());
    let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
    *b.addr.lock().unwrap() = Some(listener.local_addr().unwrap());
    let app = axum::Router::new()
        .route("/bucket/{hash}", axum::routing::put(bucket_put))
        .with_state(b.clone());
    tokio::spawn(async move { axum::serve(listener, app).await.unwrap() });
    b
}

async fn start_server(cfg: Config, remote: Option<Arc<FakeBucket>>) -> SocketAddr {
    let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
    let addr = listener.local_addr().unwrap();
    let extras = Extras {
        remote_blobs: remote.map(|r| r as Arc<dyn RemoteBlobs>),
        ..Extras::default()
    };
    tokio::spawn(async move {
        run_with(listener, cfg, extras, std::future::pending())
            .await
            .unwrap()
    });
    addr
}

/// One HTTP/1.1 request; returns (status, body).
async fn http(
    addr: SocketAddr,
    method: &str,
    path: &str,
    extra: &[(&str, &str)],
    body: &[u8],
) -> (u16, Vec<u8>) {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut c = tokio::net::TcpStream::connect(addr).await.unwrap();
    let mut head = format!(
        "{method} {path} HTTP/1.1\r\nHost: x\r\nContent-Type: application/json\r\n\
         Content-Length: {}\r\nConnection: close\r\n",
        body.len()
    );
    for (k, v) in extra {
        head += &format!("{k}: {v}\r\n");
    }
    head += "\r\n";
    c.write_all(head.as_bytes()).await.unwrap();
    c.write_all(body).await.unwrap();
    let mut out = Vec::new();
    c.read_to_end(&mut out).await.unwrap();
    let split = out.windows(4).position(|w| w == b"\r\n\r\n").unwrap();
    let status: u16 = std::str::from_utf8(&out[9..12]).unwrap().parse().unwrap();
    (status, out[split + 4..].to_vec())
}

async fn post(addr: SocketAddr, path: &str, body: Value) -> (u16, Value) {
    let (st, b) = http(
        addr,
        "POST",
        path,
        &[("Authorization", "Bearer sekret")],
        body.to_string().as_bytes(),
    )
    .await;
    (st, serde_json::from_slice(&b).unwrap_or(Value::Null))
}

fn cfg() -> Config {
    Config {
        token: "sekret".into(),
        data_dir: None,
        store_blobs: true,
        max_blob_bytes: 64,
        ..Config::default()
    }
}

#[tokio::test]
async fn direct_uploads_are_presigned_and_verified() {
    let bucket = start_bucket().await;
    let addr = start_server(cfg(), Some(bucket.clone())).await;
    let good = b"a texture".to_vec();
    let bad = b"a model".to_vec();
    let (hg, hb) = (sha256_hex(&good), sha256_hex(&bad));
    let files = json!({"files": [
        {"hash": hg, "size": good.len()},
        {"hash": hb, "size": bad.len()},
        {"hash": hg, "size": good.len()},
    ]});

    // Token required.
    let (st, _) = http(addr, "POST", "/files/upload-urls", &[], b"{}").await;
    assert_eq!(st, 401);

    let (st, j) = post(addr, "/files/upload-urls", files.clone()).await;
    assert_eq!(st, 200, "{j}");
    assert_eq!(j["direct"], true);
    let ups = j["uploads"].as_array().unwrap();
    assert_eq!(ups.len(), 2, "duplicates are listed once: {j}");

    // Upload like the editor does: straight to the bucket, signed headers on.
    let bucket_addr = bucket.addr.lock().unwrap().unwrap();
    for u in ups {
        let hash = u["hash"].as_str().unwrap();
        let url = u["url"].as_str().unwrap();
        let path = &url[url.find("/bucket/").unwrap()..];
        let sig = u["headers"]["x-test-sig"].as_str().unwrap();
        // The model arrives corrupted.
        let bytes = if hash == hg {
            good.clone()
        } else {
            b"a modeX".to_vec()
        };
        let (st, _) = http(bucket_addr, "PUT", path, &[("x-test-sig", sig)], &bytes).await;
        assert_eq!(st, 200);
    }

    let (st, j) = post(addr, "/files/confirm", files.clone()).await;
    assert_eq!(st, 200, "{j}");
    assert_eq!(j["confirmed"].as_array().unwrap().len(), 2, "{j}"); // hg twice
    assert_eq!(j["failed"], json!([hb]));

    // Only the corrupted one is still missing, and only it gets a URL again.
    let (_, j) = post(addr, "/files/missing", json!({"hashes": [hg, hb]})).await;
    assert_eq!(j["missing"], json!([hb]));
    let (_, j) = post(addr, "/files/upload-urls", files.clone()).await;
    let ups = j["uploads"].as_array().unwrap();
    assert_eq!(ups.len(), 1);
    assert_eq!(ups[0]["hash"], hb);

    // Limits are checked before signing.
    let big = json!({"files": [{"hash": "ab".repeat(32), "size": 65}]});
    assert_eq!(post(addr, "/files/upload-urls", big).await.0, 413);
    let (st, _) = post(
        addr,
        "/files/upload-urls",
        json!({"files": [{"hash": "nope", "size": 1}]}),
    )
    .await;
    assert_eq!(st, 400);

    // The confirmed blob is served and usable in a manifest.
    let manifest = json!({"by": "t", "files": [{"path": "a.png", "hash": hg, "size": good.len()}]});
    let (st, _) = http(
        addr,
        "PUT",
        "/rooms/alpha/files",
        &[("Authorization", "Bearer sekret")],
        manifest.to_string().as_bytes(),
    )
    .await;
    assert_eq!(st, 200);
    let (st, body) = http(
        addr,
        "GET",
        &format!("/files/blob/{hg}"),
        &[("Authorization", "Bearer sekret")],
        b"",
    )
    .await;
    assert_eq!(st, 200);
    assert_eq!(body, good);
}

#[tokio::test]
async fn servers_without_an_object_store_say_so() {
    let dir = std::env::temp_dir().join(format!("ilmeee-direct-{}", std::process::id()));
    let addr = start_server(
        Config {
            data_dir: Some(dir.clone()),
            ..cfg()
        },
        None,
    )
    .await;
    let h = sha256_hex(b"x");
    let (st, j) = post(
        addr,
        "/files/upload-urls",
        json!({"files": [{"hash": h, "size": 1}]}),
    )
    .await;
    assert_eq!(st, 200, "{j}");
    assert_eq!(j["direct"], false);
    assert_eq!(
        post(addr, "/files/confirm", json!({"files": []})).await.0,
        400
    );
    let _ = std::fs::remove_dir_all(dir);
}
