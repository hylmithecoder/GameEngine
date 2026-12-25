//! End-to-end: real server on an ephemeral port, real WebSocket clients
//! speaking the engine envelope.

use futures_util::{SinkExt, StreamExt};
use ilmeee_realtime::{Config, run};
use serde_json::{Value, json};
use std::net::SocketAddr;
use std::path::PathBuf;
use std::time::Duration;
use tokio::net::TcpListener;
use tokio::sync::oneshot;
use tokio_tungstenite::tungstenite::Message;

type Ws =
    tokio_tungstenite::WebSocketStream<tokio_tungstenite::MaybeTlsStream<tokio::net::TcpStream>>;

struct Server {
    addr: SocketAddr,
    stop: Option<oneshot::Sender<()>>,
    task: tokio::task::JoinHandle<()>,
}

impl Server {
    async fn start(cfg: Config) -> Self {
        let listener = TcpListener::bind("127.0.0.1:0").await.unwrap();
        let addr = listener.local_addr().unwrap();
        let (tx, rx) = oneshot::channel::<()>();
        let task = tokio::spawn(async move {
            run(listener, cfg, async {
                let _ = rx.await;
            })
            .await
            .unwrap();
        });
        Self {
            addr,
            stop: Some(tx),
            task,
        }
    }
    async fn stop(mut self) {
        let _ = self.stop.take().unwrap().send(());
        let _ = tokio::time::timeout(Duration::from_secs(5), self.task).await;
    }
}

fn cfg(token: &str) -> Config {
    Config {
        token: token.into(),
        data_dir: None,
        ..Config::default()
    }
}

struct Client {
    ws: Ws,
    next_id: u64,
}

impl Client {
    async fn connect(addr: SocketAddr) -> Self {
        let (ws, _) = tokio_tungstenite::connect_async(format!("ws://{addr}/ws"))
            .await
            .unwrap();
        Self { ws, next_id: 1 }
    }

    async fn send(&mut self, v: Value) {
        self.ws
            .send(Message::Text(v.to_string().into()))
            .await
            .unwrap();
    }

    async fn event(&mut self, ty: &str, payload: Value) {
        self.send(json!({"v":1,"type":ty,"payload":payload})).await;
    }

    async fn request(&mut self, ty: &str, payload: Value) -> Value {
        let id = self.next_id;
        self.next_id += 1;
        self.send(json!({"v":1,"type":ty,"id":id,"payload":payload}))
            .await;
        loop {
            let m = self.recv().await;
            if m.get("re").and_then(Value::as_u64) == Some(id) {
                return m;
            }
        }
    }

    /// Next text message, or panics after 3 s.
    async fn recv(&mut self) -> Value {
        loop {
            let m = tokio::time::timeout(Duration::from_secs(3), self.ws.next())
                .await
                .expect("timed out waiting for a message")
                .expect("stream ended")
                .expect("ws error");
            match m {
                Message::Text(t) => return serde_json::from_str(t.as_str()).unwrap(),
                Message::Close(_) => return json!({"type": "<closed>"}),
                _ => continue,
            }
        }
    }

    /// Next message of the given type (skipping others).
    async fn expect(&mut self, ty: &str) -> Value {
        loop {
            let m = self.recv().await;
            if m["type"] == ty {
                return m;
            }
            assert_ne!(m["type"], "<closed>", "closed while waiting for {ty}");
        }
    }

    async fn hello(&mut self, token: &str) -> Value {
        self.event(
            "hello",
            json!({"protocol":1,"role":"editor","pid":1,"token":token}),
        )
        .await;
        self.recv().await
    }

    async fn join(&mut self, room: &str, name: &str) -> Value {
        let r = self
            .request(
                "room.join",
                json!({"room":room,"name":name,"color":0xff0000}),
            )
            .await;
        assert_eq!(r["ok"], true, "{r}");
        r["payload"].clone()
    }
}

#[tokio::test]
async fn health_endpoint() {
    let s = Server::start(cfg("")).await;
    let body = http_get(s.addr, "/health").await;
    assert!(body.contains("\"status\":\"ok\""), "{body}");
    s.stop().await;
}

async fn http_get(addr: SocketAddr, path: &str) -> String {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut c = tokio::net::TcpStream::connect(addr).await.unwrap();
    c.write_all(format!("GET {path} HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n").as_bytes())
        .await
        .unwrap();
    let mut out = String::new();
    c.read_to_string(&mut out).await.unwrap();
    out
}

#[tokio::test]
async fn handshake_and_token() {
    let s = Server::start(cfg("secret")).await;

    let mut bad = Client::connect(s.addr).await;
    let bye = bad.hello("wrong").await;
    assert_eq!(bye["type"], "bye");
    assert_eq!(bye["payload"]["retry"], false);
    assert_eq!(bad.recv().await["type"], "<closed>");

    let mut early = Client::connect(s.addr).await;
    early
        .send(json!({"v":1,"type":"room.join","id":1,"payload":{"room":"a"}}))
        .await;
    let refused = early.recv().await;
    assert_eq!(refused["type"], "bye");
    assert_eq!(early.recv().await["type"], "<closed>");

    let mut good = Client::connect(s.addr).await;
    let w = good.hello("secret").await;
    assert_eq!(w["type"], "welcome");
    assert_eq!(w["payload"]["protocol"], 1);
    assert_eq!(w["payload"]["role"], "realtime");
    s.stop().await;
}

#[tokio::test]
async fn ops_are_sequenced_echoed_and_replayed() {
    let s = Server::start(cfg("")).await;
    let mut a = Client::connect(s.addr).await;
    a.hello("").await;
    let ja = a.join("scene-1", "Alice").await;
    assert_eq!(ja["fresh"], true);
    assert_eq!(ja["peers"].as_array().unwrap().len(), 0);
    let alice = ja["self"].as_u64().unwrap();

    let mut b = Client::connect(s.addr).await;
    b.hello("").await;
    let jb = b.join("scene-1", "Bob").await;
    assert_eq!(jb["peers"][0]["name"], "Alice");
    let joined = a.expect("peer.joined").await;
    assert_eq!(joined["payload"]["name"], "Bob");

    a.event(
        "op",
        json!({"key":"obj1","slot":"data","data":{"name":"Cube"}}),
    )
    .await;
    let echo = a.expect("op").await;
    let seen = b.expect("op").await;
    assert_eq!(echo["payload"], seen["payload"]);
    assert_eq!(echo["payload"]["seq"], 1);
    assert_eq!(echo["payload"]["from"], alice);

    b.event(
        "op",
        json!({"key":"obj1","slot":"xform","data":{"p":[1,2,3]}}),
    )
    .await;
    assert_eq!(a.expect("op").await["payload"]["seq"], 2);
    b.expect("op").await;

    // presence goes to the others only, and is part of the peer list
    b.event("presence", json!({"selection":"obj1"})).await;
    let pr = a.expect("presence").await;
    assert_eq!(pr["payload"]["data"]["selection"], "obj1");

    let mut c = Client::connect(s.addr).await;
    c.hello("").await;
    let jc = c.join("scene-1", "Carol").await;
    assert_eq!(jc["fresh"], false);
    assert_eq!(jc["seq"], 2);
    let state = jc["state"].as_array().unwrap();
    assert_eq!(state.len(), 2);
    assert_eq!(state[0]["slot"], "data");
    assert_eq!(state[1]["data"]["p"][2], 3);
    let bob = jc["peers"]
        .as_array()
        .unwrap()
        .iter()
        .find(|p| p["name"] == "Bob")
        .unwrap()
        .clone();
    assert_eq!(bob["presence"]["selection"], "obj1");

    // delete removes every slot
    a.event("op", json!({"key":"obj1","del":true})).await;
    let d = c.expect("op").await;
    assert_eq!(d["payload"]["del"], true);
    let mut late = Client::connect(s.addr).await;
    late.hello("").await;
    let jl = late.join("scene-1", "Late").await;
    assert_eq!(jl["state"].as_array().unwrap().len(), 0);
    assert_eq!(jl["fresh"], true);

    // leaving is announced
    b.request("room.leave", json!({})).await;
    let left = a.expect("peer.left").await;
    assert_eq!(left["payload"]["reason"], "left");
    drop(c);
    let gone = a.expect("peer.left").await;
    assert_eq!(gone["payload"]["reason"], "disconnected");
    s.stop().await;
}

#[tokio::test]
async fn rooms_are_isolated_and_names_validated() {
    let s = Server::start(cfg("")).await;
    let mut a = Client::connect(s.addr).await;
    a.hello("").await;
    let bad = a.request("room.join", json!({"room":"../x"})).await;
    assert_eq!(bad["ok"], false);
    a.join("one", "A").await;

    let mut b = Client::connect(s.addr).await;
    b.hello("").await;
    b.join("two", "B").await;
    b.event("op", json!({"key":"k","slot":"data","data":1}))
        .await;
    b.expect("op").await;
    // A must not see B's op: a ping round-trip proves nothing else is queued
    let pong = a.request("ping", json!({})).await;
    assert_eq!(pong["ok"], true);

    // op before join is refused with a notice
    let mut c = Client::connect(s.addr).await;
    c.hello("").await;
    c.event("op", json!({"key":"k","slot":"data"})).await;
    assert_eq!(c.expect("notice").await["payload"]["level"], "warn");
    s.stop().await;
}

#[tokio::test]
async fn rooms_survive_a_restart() {
    let dir: PathBuf =
        std::env::temp_dir().join(format!("ilmeee-rt-restart-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let with_dir = || Config {
        data_dir: Some(dir.clone()),
        ..Config::default()
    };

    let s = Server::start(with_dir()).await;
    let mut a = Client::connect(s.addr).await;
    a.hello("").await;
    a.join("keep", "A").await;
    a.event("op", json!({"key":"k","slot":"data","data":{"v":7}}))
        .await;
    a.expect("op").await;
    drop(a);
    s.stop().await; // shutdown flushes dirty rooms

    let s2 = Server::start(with_dir()).await;
    let mut b = Client::connect(s2.addr).await;
    b.hello("").await;
    let j = b.join("keep", "B").await;
    assert_eq!(j["fresh"], false);
    assert_eq!(j["state"][0]["data"]["v"], 7);
    s2.stop().await;
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn locks_queue_and_hand_off() {
    let s = Server::start(cfg("")).await;
    let mut a = Client::connect(s.addr).await;
    a.hello("").await;
    let alice = a.join("locks", "Alice").await["self"].as_u64().unwrap();
    let mut b = Client::connect(s.addr).await;
    b.hello("").await;
    let bob = b.join("locks", "Bob").await["self"].as_u64().unwrap();
    a.expect("peer.joined").await;

    // Alice takes the object, everyone (Alice included) hears about it
    a.event("lock.acquire", json!({"key":"o1"})).await;
    let l = a.expect("lock").await["payload"].clone();
    assert_eq!(l["holder"], alice);
    assert_eq!(b.expect("lock").await["payload"], l);

    // Bob queues behind her
    b.event("lock.acquire", json!({"key":"o1"})).await;
    let l = b.expect("lock").await["payload"].clone();
    assert_eq!(l["holder"], alice);
    assert_eq!(l["queue"], json!([bob]));
    a.expect("lock").await;

    // a late joiner sees the lock table in the join reply
    let mut c = Client::connect(s.addr).await;
    c.hello("").await;
    let jc = c.join("locks", "Carol").await;
    assert_eq!(jc["locks"][0]["key"], "o1");
    assert_eq!(jc["locks"][0]["holder"], alice);

    // Alice releases → Bob holds it
    a.event("lock.release", json!({"key":"o1"})).await;
    assert_eq!(b.expect("lock").await["payload"]["holder"], bob);
    assert_eq!(c.expect("lock").await["payload"]["holder"], bob);

    // asking again for a key you hold only answers you
    b.event("lock.acquire", json!({"key":"o1"})).await;
    assert_eq!(b.expect("lock").await["payload"]["holder"], bob);

    // Bob disconnects → the lock is freed for everyone
    drop(b);
    let l = c.expect("lock").await["payload"].clone();
    assert_eq!(l["holder"], 0);
    assert_eq!(l["key"], "o1");

    // bad keys are refused with a notice
    a.event("lock.acquire", json!({"key":""})).await;
    assert_eq!(a.expect("notice").await["payload"]["level"], "warn");
    s.stop().await;
}

async fn http_get_auth(addr: SocketAddr, path: &str, token: &str) -> String {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut c = tokio::net::TcpStream::connect(addr).await.unwrap();
    c.write_all(
        format!("GET {path} HTTP/1.1\r\nHost: x\r\nAuthorization: Bearer {token}\r\nConnection: close\r\n\r\n")
            .as_bytes(),
    )
    .await
    .unwrap();
    let mut out = String::new();
    c.read_to_string(&mut out).await.unwrap();
    out
}

#[tokio::test]
async fn room_list_needs_token_and_reports_rooms() {
    let s = Server::start(cfg("sekret")).await;
    assert!(http_get(s.addr, "/rooms").await.starts_with("HTTP/1.1 401"));
    assert!(
        http_get_auth(s.addr, "/rooms", "nope")
            .await
            .starts_with("HTTP/1.1 401")
    );

    let mut a = Client::connect(s.addr).await;
    a.hello("sekret").await;
    a.join("alpha", "Alice").await;
    a.event("op", json!({"key":"o1","slot":"data","data":{}}))
        .await;
    a.event("op", json!({"key":"env","slot":"data","data":{}}))
        .await;
    a.expect("op").await;
    a.expect("op").await;
    // a second scene in the same room, open in Alice's editor
    let p = "s0123456789abcdef/";
    let path = "scenes/character.ilmeeescene";
    a.event(
        "op",
        json!({"key":format!("{p}scene"),"slot":"data","data":{"path":path}}),
    )
    .await;
    a.event(
        "op",
        json!({"key":format!("{p}o1"),"slot":"data","data":{}}),
    )
    .await;
    a.expect("op").await;
    a.expect("op").await;
    a.event("presence", json!({"scene": path})).await;
    let mut b = Client::connect(s.addr).await;
    b.hello("sekret").await;
    b.join("beta", "Bob").await;

    let resp = http_get_auth(s.addr, "/rooms", "sekret").await;
    assert!(resp.starts_with("HTTP/1.1 200"), "{resp}");
    let body: Value = serde_json::from_str(resp.split("\r\n\r\n").nth(1).unwrap()).unwrap();
    let rooms = body["rooms"].as_array().unwrap();
    assert_eq!(rooms.len(), 2);
    let alpha = rooms.iter().find(|r| r["name"] == "alpha").unwrap();
    assert_eq!(alpha["objects"], 2); // "env" is not an object
    assert_eq!(
        alpha["scenes"],
        json!([
            {"path": "scenes/main.ilmeeescene", "objects": 1},
            {"path": path, "objects": 1},
        ])
    );
    assert_eq!(alpha["peers"][0]["scene"], path);
    assert_eq!(alpha["peers"][0]["name"], "Alice");
    let beta = rooms.iter().find(|r| r["name"] == "beta").unwrap();
    assert_eq!(beta["objects"], 0);
    assert_eq!(beta["scenes"], json!([]));
    assert_eq!(beta["peers"][0]["scene"], Value::Null);
    s.stop().await;
}

/// One HTTP/1.1 request with a body; returns (status, body).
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

fn sha256_hex(data: &[u8]) -> String {
    let mut h = ilmeee_realtime::files::Hasher::default();
    h.update(data);
    h.finish()
}

#[tokio::test]
async fn project_files_publish_and_fetch() {
    let s = Server::start(Config {
        max_blob_bytes: 64,
        store_blobs: true,
        ..cfg("sekret")
    })
    .await;
    let tex = b"pretend this is a png";
    let scene = b"ILMS scene bytes";
    let (ht, hs) = (sha256_hex(tex), sha256_hex(scene));

    // Token required everywhere.
    assert_eq!(
        http_req(s.addr, "GET", "/rooms/alpha/files", "nope", b"")
            .await
            .0,
        401
    );
    assert_eq!(
        http_req(s.addr, "PUT", &format!("/files/blob/{ht}"), "nope", tex)
            .await
            .0,
        401
    );
    // Nothing published yet.
    assert_eq!(
        http_req(s.addr, "GET", "/rooms/alpha/files", "sekret", b"")
            .await
            .0,
        404
    );

    let q = json!({"hashes": [ht, hs, ht]}).to_string();
    let (st, body) = http_req(s.addr, "POST", "/files/missing", "sekret", q.as_bytes()).await;
    assert_eq!(st, 200);
    let missing: Value = serde_json::from_slice(&body).unwrap();
    assert_eq!(missing["missing"].as_array().unwrap().len(), 2);

    // A manifest that points at blobs not uploaded yet is refused with the list.
    let manifest = json!({"by": "Alice", "files": [
        {"path": "Assets/a.png", "hash": ht, "size": tex.len()},
        {"path": "Scenes/main.ilmeeescene", "hash": hs, "size": scene.len()},
    ]})
    .to_string();
    let (st, body) = http_req(
        s.addr,
        "PUT",
        "/rooms/alpha/files",
        "sekret",
        manifest.as_bytes(),
    )
    .await;
    assert_eq!(st, 409, "{}", String::from_utf8_lossy(&body));

    // Wrong content for a hash, and too large: refused.
    assert_eq!(
        http_req(s.addr, "PUT", &format!("/files/blob/{ht}"), "sekret", scene)
            .await
            .0,
        400
    );
    assert_eq!(
        http_req(
            s.addr,
            "PUT",
            &format!("/files/blob/{ht}"),
            "sekret",
            &[0u8; 65]
        )
        .await
        .0,
        413
    );

    assert_eq!(
        http_req(s.addr, "PUT", &format!("/files/blob/{ht}"), "sekret", tex)
            .await
            .0,
        201
    );
    assert_eq!(
        http_req(s.addr, "PUT", &format!("/files/blob/{hs}"), "sekret", scene)
            .await
            .0,
        201
    );
    assert_eq!(
        http_req(s.addr, "PUT", &format!("/files/blob/{hs}"), "sekret", scene)
            .await
            .0,
        200
    );

    // Path escaping the project folder: refused.
    let evil = json!({"files": [{"path": "../x", "hash": ht, "size": 1}]}).to_string();
    assert_eq!(
        http_req(
            s.addr,
            "PUT",
            "/rooms/alpha/files",
            "sekret",
            evil.as_bytes()
        )
        .await
        .0,
        400
    );

    let (st, _) = http_req(
        s.addr,
        "PUT",
        "/rooms/alpha/files",
        "sekret",
        manifest.as_bytes(),
    )
    .await;
    assert_eq!(st, 200);

    // The joiner side.
    let (st, body) = http_req(s.addr, "GET", "/rooms/alpha/files", "sekret", b"").await;
    assert_eq!(st, 200);
    let m: Value = serde_json::from_slice(&body).unwrap();
    assert_eq!(m["files"].as_array().unwrap().len(), 2);
    assert_eq!(m["by"], "Alice");
    assert_eq!(m["total"], (tex.len() + scene.len()) as u64);
    let (st, got) = http_req(s.addr, "GET", &format!("/files/blob/{ht}"), "sekret", b"").await;
    assert_eq!(st, 200);
    assert_eq!(got, tex);
    assert_eq!(
        http_req(
            s.addr,
            "GET",
            &format!("/files/blob/{}", "0".repeat(64)),
            "sekret",
            b""
        )
        .await
        .0,
        404
    );

    // The room shows up in the list with its files, even with nobody in it.
    let resp = http_get_auth(s.addr, "/rooms", "sekret").await;
    let body: Value = serde_json::from_str(resp.split("\r\n\r\n").nth(1).unwrap()).unwrap();
    let alpha = body["rooms"]
        .as_array()
        .unwrap()
        .iter()
        .find(|r| r["name"] == "alpha")
        .unwrap()
        .clone();
    assert_eq!(alpha["files"]["count"], 2);
    assert_eq!(alpha["peers"].as_array().unwrap().len(), 0);
    s.stop().await;
}

#[tokio::test]
async fn lan_rendezvous_announce_and_nearby() {
    let s = Server::start(cfg("tok")).await;
    let body = json!({"id":"host-a","name":"Laptop A","port":9230,
                      "addrs":["172.18.9.42","10.0.0.5"],"auth":false});
    let (st, _) = http_req(
        s.addr,
        "POST",
        "/lan/announce",
        "wrong",
        body.to_string().as_bytes(),
    )
    .await;
    assert_eq!(st, 401);
    let (st, out) = http_req(
        s.addr,
        "POST",
        "/lan/announce",
        "tok",
        body.to_string().as_bytes(),
    )
    .await;
    assert_eq!(st, 200, "{}", String::from_utf8_lossy(&out));
    // A public address is refused (the directory only points into LANs).
    let bad = json!({"id":"x","port":9230,"addrs":["8.8.8.8"]});
    let (st, _) = http_req(
        s.addr,
        "POST",
        "/lan/announce",
        "tok",
        bad.to_string().as_bytes(),
    )
    .await;
    assert_eq!(st, 400);
    // Same public IP (here: loopback) sees it.
    let (st, out) = http_req(s.addr, "GET", "/lan/nearby", "tok", b"").await;
    assert_eq!(st, 200);
    let v: Value = serde_json::from_slice(&out).unwrap();
    let hosts = v["hosts"].as_array().unwrap();
    assert_eq!(hosts.len(), 1);
    assert_eq!(hosts[0]["id"], "host-a");
    assert_eq!(hosts[0]["addrs"], json!(["172.18.9.42", "10.0.0.5"]));
    let gone = json!({"id":"host-a","port":9230,"gone":true});
    http_req(
        s.addr,
        "POST",
        "/lan/announce",
        "tok",
        gone.to_string().as_bytes(),
    )
    .await;
    let (_, out) = http_req(s.addr, "GET", "/lan/nearby", "tok", b"").await;
    let v: Value = serde_json::from_slice(&out).unwrap();
    assert!(v["hosts"].as_array().unwrap().is_empty());
    s.stop().await;
}

#[tokio::test]
async fn lan_udp_discovery_answers_probe() {
    const UDP: u16 = 39231;
    let s = Server::start(Config {
        discovery_port: UDP,
        server_id: "lan-test".into(),
        server_name: "Test host".into(),
        ..cfg("")
    })
    .await;
    let sock = tokio::net::UdpSocket::bind("127.0.0.1:0").await.unwrap();
    let mut buf = [0u8; 512];
    let mut reply = None;
    for _ in 0..20 {
        // The responder starts with the server; retry until it is bound.
        sock.send_to(ilmeee_realtime::lan::PROBE, ("127.0.0.1", UDP))
            .await
            .unwrap();
        if let Ok(Ok((n, _))) =
            tokio::time::timeout(Duration::from_millis(100), sock.recv_from(&mut buf)).await
        {
            reply = Some(serde_json::from_slice::<Value>(&buf[..n]).unwrap());
            break;
        }
    }
    let r = reply.expect("no discovery answer");
    assert_eq!(r["ilmeee"], "realtime");
    assert_eq!(r["id"], "lan-test");
    assert_eq!(r["name"], "Test host");
    assert_eq!(r["port"], s.addr.port());
    assert_eq!(r["auth"], false);
    // Anything else is ignored.
    sock.send_to(b"hello", ("127.0.0.1", UDP)).await.unwrap();
    assert!(
        tokio::time::timeout(Duration::from_millis(200), sock.recv_from(&mut buf))
            .await
            .is_err()
    );
    s.stop().await;
}

#[tokio::test]
async fn linked_manifest_serves_from_the_project_folder() {
    let proj = std::env::temp_dir().join(format!("ilmeee-linked-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&proj);
    std::fs::create_dir_all(proj.join("Assets")).unwrap();
    std::fs::write(proj.join("Assets").join("tex.png"), b"png bytes").unwrap();
    let hash = sha256_hex(b"png bytes");
    let body = json!({
        "by": "host",
        "linked_dir": proj.to_string_lossy(),
        "files": [{"path": "Assets/tex.png", "hash": hash, "size": 9}],
    })
    .to_string();

    // A server not started for it refuses (no copy of anyone's folder paths).
    let plain = Server::start(cfg("tok")).await;
    let (st, _) = http_req(plain.addr, "PUT", "/rooms/r/files", "tok", body.as_bytes()).await;
    assert_eq!(st, 403);
    plain.stop().await;

    let s = Server::start(Config {
        allow_linked: true,
        ..cfg("tok")
    })
    .await;
    let (st, out) = http_req(s.addr, "PUT", "/rooms/r/files", "tok", body.as_bytes()).await;
    assert_eq!(st, 200, "{}", String::from_utf8_lossy(&out));
    // Downloaded straight from the folder; the manifest hides the folder.
    let (st, out) = http_req(s.addr, "GET", &format!("/files/blob/{hash}"), "tok", b"").await;
    assert_eq!(st, 200);
    assert_eq!(out, b"png bytes");
    let (_, out) = http_req(s.addr, "GET", "/rooms/r/files", "tok", b"").await;
    let m: Value = serde_json::from_slice(&out).unwrap();
    assert!(m.get("linked_dir").is_none());
    assert_eq!(m["files"][0]["path"], "Assets/tex.png");
    // Edited after sharing: not served (the host shares again).
    std::fs::write(proj.join("Assets").join("tex.png"), b"changed!!!").unwrap();
    let (st, _) = http_req(s.addr, "GET", &format!("/files/blob/{hash}"), "tok", b"").await;
    assert_eq!(st, 404);
    s.stop().await;
    let _ = std::fs::remove_dir_all(&proj);
}

#[tokio::test]
async fn uploads_refused_and_purged_unless_enabled() {
    let dir: PathBuf =
        std::env::temp_dir().join(format!("ilmeee-rt-noupload-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let data = b"texture";
    let hash = sha256_hex(data);
    let manifest =
        json!({"by": "a", "files": [{"path": "t.png", "hash": hash, "size": 7}]}).to_string();

    // A LAN-style server that stores uploads.
    let lan = Server::start(Config {
        files_dir: Some(dir.clone()),
        store_blobs: true,
        ..cfg("tok")
    })
    .await;
    let (st, _) = http_req(lan.addr, "PUT", &format!("/files/blob/{hash}"), "tok", data).await;
    assert_eq!(st, 201);
    let (st, _) = http_req(
        lan.addr,
        "PUT",
        "/rooms/r/files",
        "tok",
        manifest.as_bytes(),
    )
    .await;
    assert_eq!(st, 200);
    lan.stop().await;

    // The same folder under the public configuration: everything uploaded is
    // gone at start, and nothing new is accepted.
    let s = Server::start(Config {
        files_dir: Some(dir.clone()),
        ..cfg("tok")
    })
    .await;
    let (_, out) = http_req(s.addr, "GET", "/health", "", b"").await;
    let h: Value = serde_json::from_slice(&out).unwrap();
    assert_eq!(h["file_uploads"], false);
    assert_eq!(
        http_req(s.addr, "GET", &format!("/files/blob/{hash}"), "tok", b"")
            .await
            .0,
        404
    );
    assert_eq!(
        http_req(s.addr, "GET", "/rooms/r/files", "tok", b"")
            .await
            .0,
        404
    );
    let (st, _) = http_req(s.addr, "PUT", &format!("/files/blob/{hash}"), "tok", data).await;
    assert_eq!(st, 403);
    let q = json!({"hashes": [hash]}).to_string();
    assert_eq!(
        http_req(s.addr, "POST", "/files/missing", "tok", q.as_bytes())
            .await
            .0,
        403
    );
    assert_eq!(
        http_req(s.addr, "PUT", "/rooms/r/files", "tok", manifest.as_bytes())
            .await
            .0,
        403
    );
    s.stop().await;
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn project_id_and_live_file_patches() {
    let s = Server::start(Config {
        store_blobs: true,
        ..cfg("")
    })
    .await;
    // The first editor with a project id claims the workspace; later joins
    // (with another or no id) see it, and so does the room list.
    let mut a = Client::connect(s.addr).await;
    a.hello("").await;
    let r = a
        .request(
            "room.join",
            json!({"room":"game","name":"Ana","project_id":"0b0e-11"}),
        )
        .await;
    assert_eq!(r["payload"]["project_id"], "0b0e-11");
    let mut b = Client::connect(s.addr).await;
    b.hello("").await;
    let r = b
        .request(
            "room.join",
            json!({"room":"game","name":"Budi","project_id":"other"}),
        )
        .await;
    assert_eq!(r["payload"]["project_id"], "0b0e-11");
    let list: Value =
        serde_json::from_slice(&http_req(s.addr, "GET", "/rooms", "", b"").await.1).unwrap();
    assert_eq!(list["rooms"][0]["project_id"], "0b0e-11");
    assert_eq!(list["file_uploads"], true);
    assert_eq!(list["file_store"], "disk");
    let health: Value =
        serde_json::from_slice(&http_req(s.addr, "GET", "/health", "", b"").await.1).unwrap();
    assert_eq!(health["file_store"], "disk");

    // A patch needs its blobs first, then reaches everyone in the room.
    let src = b"int v = 2;";
    let h = sha256_hex(src);
    let patch = json!({"by":"Ana","set":[{"path":"scripts/Player.cpp","hash":h,"size":src.len()}]})
        .to_string();
    let (st, _) = http_req(s.addr, "PATCH", "/rooms/game/files", "", patch.as_bytes()).await;
    assert_eq!(st, 409);
    let (st, _) = http_req(s.addr, "PUT", &format!("/files/blob/{h}"), "", src).await;
    assert!(st == 200 || st == 201);
    let (st, body) = http_req(s.addr, "PATCH", "/rooms/game/files", "", patch.as_bytes()).await;
    assert_eq!(st, 200, "{}", String::from_utf8_lossy(&body));
    for c in [&mut a, &mut b] {
        let ev = c.expect("files.changed").await;
        assert_eq!(ev["payload"]["set"][0]["path"], "scripts/Player.cpp");
        assert_eq!(ev["payload"]["by"], "Ana");
    }
    let (st, body) = http_req(s.addr, "GET", "/rooms/game/files", "", b"").await;
    assert_eq!(st, 200);
    let m: Value = serde_json::from_slice(&body).unwrap();
    assert_eq!(m["files"].as_array().unwrap().len(), 1);

    let del = json!({"by":"Budi","del":["scripts/Player.cpp"]}).to_string();
    let (st, _) = http_req(s.addr, "PATCH", "/rooms/game/files", "", del.as_bytes()).await;
    assert_eq!(st, 200);
    assert_eq!(
        a.expect("files.changed").await["payload"]["del"][0],
        "scripts/Player.cpp"
    );
    let bad = json!({"del":["../x"]}).to_string();
    assert_eq!(
        http_req(s.addr, "PATCH", "/rooms/game/files", "", bad.as_bytes())
            .await
            .0,
        400
    );
}

// ---- chat + voice -----------------------------------------------------------

impl Client {
    async fn ready(addr: SocketAddr, token: &str, room: &str, name: &str) -> (Self, Value) {
        let mut c = Client::connect(addr).await;
        assert_eq!(c.hello(token).await["type"], "welcome");
        let j = c.join(room, name).await;
        (c, j)
    }

    async fn send_binary(&mut self, data: Vec<u8>) {
        self.ws.send(Message::Binary(data.into())).await.unwrap();
    }

    /// Next binary frame (skipping text), or None after `ms`.
    async fn binary(&mut self, ms: u64) -> Option<Vec<u8>> {
        let deadline = tokio::time::Instant::now() + Duration::from_millis(ms);
        loop {
            let m = tokio::time::timeout_at(deadline, self.ws.next()).await.ok()??;
            if let Ok(Message::Binary(b)) = m {
                return Some(b.to_vec());
            }
        }
    }
}

#[tokio::test]
async fn chat_is_ordered_stored_and_paged() {
    let s = Server::start(Config {
        chat_history: 70,
        max_chat_chars: 20,
        ..cfg("")
    })
    .await;
    let (mut a, j) = Client::ready(s.addr, "", "chatroom", "Ana").await;
    assert_eq!(j["chat"], json!([]));
    assert_eq!(j["chat_more"], false);
    let (mut b, _) = Client::ready(s.addr, "", "chatroom", "Budi").await;

    let r = a.request("chat.send", json!({"text": "  halo\u{7} semua "})).await;
    assert_eq!(r["ok"], true, "{r}");
    assert_eq!(r["payload"]["id"], 1);
    // sender gets its own message too, with the stamped fields
    let mine = a.expect("chat").await;
    assert_eq!(mine["payload"]["text"], "halo semua");
    let got = b.expect("chat").await["payload"].clone();
    assert_eq!(got["from"], mine["payload"]["from"]);
    assert_eq!(got["name"], "Ana");
    assert_eq!(got["color"], 0xff0000);

    let long = b.request("chat.send", json!({"text": "x".repeat(21)})).await;
    assert_eq!(long["ok"], false);
    let empty = b.request("chat.send", json!({"text": "  "})).await;
    assert_eq!(empty["ok"], false);

    // typing reaches others only
    b.event("chat.typing", json!({})).await;
    let t = a.expect("chat.typing").await;
    assert_eq!(t["payload"]["from"], got["from"].as_u64().unwrap() + 1);

    // burst limit: 8 saved up, the 9th in the same instant is refused
    let mut refused = 0;
    for i in 0..12 {
        let r = b.request("chat.send", json!({"text": format!("m{i}")})).await;
        if r["ok"] == false {
            assert!(r["error"].as_str().unwrap().contains("too many"));
            refused += 1;
        }
    }
    assert!(refused >= 3, "refused {refused}");

    // a late joiner gets the newest 50 + paging for older
    for _ in 0..80 {
        // fill past the join page using a fresh connection each time (rate limit
        // is per connection)
        let (mut c, _) = Client::ready(s.addr, "", "chatroom", "Cici").await;
        let r = c.request("chat.send", json!({"text": "isi"})).await;
        assert_eq!(r["ok"], true);
    }
    let (mut late, j) = Client::ready(s.addr, "", "chatroom", "Dodi").await;
    let chat = j["chat"].as_array().unwrap();
    assert_eq!(chat.len(), 50);
    assert_eq!(j["chat_more"], true);
    let oldest = chat[0]["id"].as_u64().unwrap();
    let newest = chat[49]["id"].as_u64().unwrap();
    assert_eq!(newest - oldest, 49);
    let page = late
        .request("chat.history", json!({"before": oldest, "limit": 100}))
        .await;
    let older = page["payload"]["messages"].as_array().unwrap();
    // 70 kept in total, 50 already shown
    assert_eq!(older.len(), 20);
    assert_eq!(page["payload"]["more"], false);
    assert_eq!(older.last().unwrap()["id"].as_u64().unwrap(), oldest - 1);

    // the room list shows the chat count
    let rooms = reqwest_rooms(s.addr).await;
    assert_eq!(rooms[0]["chat_messages"], 70);
    s.stop().await;
}

/// GET /rooms without a token (open server).
async fn reqwest_rooms(addr: SocketAddr) -> Vec<Value> {
    use tokio::io::{AsyncReadExt, AsyncWriteExt};
    let mut s = tokio::net::TcpStream::connect(addr).await.unwrap();
    s.write_all(b"GET /rooms HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n")
        .await
        .unwrap();
    let mut buf = Vec::new();
    s.read_to_end(&mut buf).await.unwrap();
    let text = String::from_utf8_lossy(&buf);
    let body = &text[text.find("\r\n\r\n").unwrap() + 4..];
    let v: Value = serde_json::from_str(body).unwrap();
    v["rooms"].as_array().unwrap().clone()
}

#[tokio::test]
async fn chat_survives_a_restart() {
    let dir = std::env::temp_dir().join(format!("ilmeee-rt-chat-{}", std::process::id()));
    let _ = std::fs::remove_dir_all(&dir);
    let with_dir = || Config {
        data_dir: Some(dir.clone()),
        ..cfg("")
    };
    let s = Server::start(with_dir()).await;
    let (mut a, _) = Client::ready(s.addr, "", "persist", "Ana").await;
    let r = a.request("chat.send", json!({"text": "simpan aku"})).await;
    assert_eq!(r["ok"], true);
    drop(a);
    s.stop().await;

    let s = Server::start(with_dir()).await;
    let (_b, j) = Client::ready(s.addr, "", "persist", "Budi").await;
    assert_eq!(j["chat"][0]["text"], "simpan aku");
    assert_eq!(j["chat"][0]["name"], "Ana");
    s.stop().await;
    let _ = std::fs::remove_dir_all(&dir);
}

#[tokio::test]
async fn voice_frames_reach_voice_members_only() {
    let s = Server::start(Config {
        max_voice_per_room: 3,
        ..cfg("")
    })
    .await;
    let (mut a, _) = Client::ready(s.addr, "", "vc", "Ana").await;
    let (mut b, _) = Client::ready(s.addr, "", "vc", "Budi").await;
    let (mut c, _) = Client::ready(s.addr, "", "vc", "Cici").await;
    let a_id = {
        a.event("voice.join", json!({"codecs": ["opus", "adpcm"]})).await;
        let v = a.expect("voice").await["payload"].clone();
        assert_eq!(v["in"], true);
        assert_eq!(v["codecs"], json!(["opus", "adpcm"]));
        // others see it too
        assert_eq!(c.expect("voice").await["payload"]["from"], v["from"]);
        v["from"].as_u64().unwrap() as u32
    };
    b.event("voice.join", json!({"codecs": ["adpcm"]})).await;
    a.expect("voice").await;
    b.expect("voice").await;

    // A speaks: B (in voice) hears it, C (not in voice) does not, A gets no echo
    a.send_binary(vec![0x01, 2, 7, 0, 0xAA, 0xBB]).await;
    let got = b.binary(2000).await.expect("B should hear A");
    let mut want = vec![0x81, 2, 7, 0];
    want.extend_from_slice(&a_id.to_le_bytes());
    want.extend_from_slice(&[0xAA, 0xBB]);
    assert_eq!(got, want);
    assert!(c.binary(200).await.is_none());
    assert!(a.binary(200).await.is_none());

    // muted: nothing forwarded
    a.event("voice.state", json!({"muted": true})).await;
    assert_eq!(b.expect("voice").await["payload"]["muted"], true);
    a.send_binary(vec![0x01, 2, 8, 0, 1]).await;
    assert!(b.binary(200).await.is_none());
    a.event("voice.state", json!({"muted": false})).await;
    b.expect("voice").await;

    // deafened listener gets nothing either
    b.event("voice.state", json!({"deafened": true})).await;
    b.expect("voice").await;
    a.send_binary(vec![0x01, 2, 9, 0, 1]).await;
    assert!(b.binary(200).await.is_none());
    b.event("voice.state", json!({"deafened": false})).await;
    b.expect("voice").await;

    // garbage frames are ignored, the connection stays
    a.send_binary(vec![0x55, 1, 2]).await;
    a.send_binary(vec![0x01, 2, 10, 0, 3]).await;
    assert_eq!(b.binary(2000).await.unwrap()[2], 10);

    // a late joiner sees who is in voice
    let (mut d, j) = Client::ready(s.addr, "", "vc", "Dodi").await;
    let in_voice: Vec<&Value> = j["peers"]
        .as_array()
        .unwrap()
        .iter()
        .filter(|p| !p["voice"].is_null())
        .collect();
    assert_eq!(in_voice.len(), 2);
    assert_eq!(j["voice_max"], 3);

    // limit: C makes 3, D is refused
    c.event("voice.join", json!({})).await;
    c.expect("voice").await;
    d.event("voice.join", json!({})).await;
    let n = d.expect("notice").await;
    assert!(n["payload"]["message"].as_str().unwrap().contains("full"));
    assert_eq!(d.expect("voice").await["payload"]["in"], false);

    // leaving voice is announced; leaving the room frees the slot
    // (earlier voice events, e.g. C joining, are still queued: skip them)
    b.event("voice.leave", json!({})).await;
    loop {
        let v = a.expect("voice").await["payload"].clone();
        if v["in"] == false {
            break;
        }
    }
    d.event("voice.join", json!({})).await;
    let d_id = j["self"].clone();
    loop {
        let v = d.expect("voice").await["payload"].clone();
        if v["from"] == d_id {
            assert_eq!(v["in"], true);
            break;
        }
    }
    s.stop().await;
}
