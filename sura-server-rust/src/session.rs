use crate::worker::{self, Job, Lease, Running};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    mpsc::SyncSender,
    Arc,
};
use std::thread;
use std::time::Instant;
extern "C" {
    fn sura_install_signals();
    fn sura_request_stop();
    fn sura_stopping() -> bool;
}
#[cfg(not(test))]
fn stopping() -> bool {
    unsafe { sura_stopping() }
}
use serde_json::{json, Value};
use std::collections::HashSet;
use std::io;
use std::net::{SocketAddr, TcpListener, TcpStream};
use std::time::Duration;
use tungstenite::handshake::server::{ErrorResponse, Request, Response};
use tungstenite::protocol::WebSocketConfig;
use tungstenite::{accept_hdr_with_config, Message, WebSocket};

#[cfg(test)]
fn stopping() -> bool {
    false
}

const MAX_TEXT: usize = 49152;
const MAX_IDS: usize = 1024;

fn reject() -> ErrorResponse {
    tungstenite::http::Response::builder()
        .status(400)
        .body(Some("expected /v1/tts and sura.tts.v1".into()))
        .unwrap()
}
fn handshake(request: &Request, mut response: Response) -> Result<Response, ErrorResponse> {
    let offered = request
        .headers()
        .get("Sec-WebSocket-Protocol")
        .and_then(|v| v.to_str().ok())
        .unwrap_or("");
    if request.uri().path() != "/v1/tts" || !offered.split(',').any(|p| p.trim() == "sura.tts.v1") {
        return Err(reject());
    }
    response
        .headers_mut()
        .insert("Sec-WebSocket-Protocol", "sura.tts.v1".parse().unwrap());
    Ok(response)
}
fn send(ws: &mut WebSocket<TcpStream>, value: Value) -> Result<(), tungstenite::Error> {
    queued(ws.send(Message::Text(value.to_string())))
}
fn fail(
    ws: &mut WebSocket<TcpStream>,
    code: &str,
    message: &str,
    id: &str,
) -> Result<(), tungstenite::Error> {
    send(
        ws,
        json!({"type":"error","code":code,"message":message,"turn_id":id}),
    )
}
struct Turn {
    id: String,
    seed: i64,
    text: String,
}

fn start(v: &Value, default_seed: i64) -> Result<Turn, &'static str> {
    let id = v
        .get("turn_id")
        .and_then(Value::as_str)
        .ok_or("turn_id is required")?;
    if id.is_empty() || id.len() > 128 {
        return Err("turn_id must contain 1..128 UTF-8 bytes");
    }
    if v.get("delivery_mode").and_then(Value::as_str) != Some("realtime") {
        return Err("the experiment requires delivery_mode realtime");
    }
    for (field, supported) in [("persona_id", "default"), ("emotion_id", "neutral")] {
        if let Some(value) = v.get(field) {
            if value.as_str() != Some(supported) {
                return Err("only default persona and neutral profile are supported");
            }
        }
    }
    let seed = match v.get("seed") {
        Some(value) => value.as_i64().filter(|s| *s >= -1).ok_or("invalid seed")?,
        None => default_seed,
    };
    Ok(Turn {
        id: id.into(),
        seed,
        text: String::new(),
    })
}
fn queued(result: Result<(), tungstenite::Error>) -> Result<(), tungstenite::Error> {
    match result {
        Err(tungstenite::Error::Io(e)) if e.kind() == io::ErrorKind::WouldBlock => Ok(()),
        result => result,
    }
}
fn frame(id: &str, sequence: u32, pcm: &[u8]) -> Vec<u8> {
    let mut frame = Vec::with_capacity(11 + id.len() + pcm.len());
    frame.extend(b"SURA");
    frame.push(1);
    frame.extend((id.len() as u16).to_be_bytes());
    frame.extend(sequence.to_be_bytes());
    frame.extend(id.as_bytes());
    frame.extend(pcm);
    frame
}
fn session(
    stream: TcpStream,
    ready: bool,
    worker: SyncSender<Job>,
    busy: Arc<AtomicBool>,
    seed: i64,
    audio_slots: usize,
) -> Result<(), Box<dyn std::error::Error>> {
    stream.set_read_timeout(Some(Duration::from_secs(5)))?;
    stream.set_write_timeout(Some(Duration::from_secs(5)))?;
    stream.set_nodelay(true)?;
    let config = WebSocketConfig {
        max_message_size: Some(65536),
        max_frame_size: Some(65536),
        max_write_buffer_size: 65536,
        write_buffer_size: 0,
        ..Default::default()
    };
    let mut ws = accept_hdr_with_config(stream, handshake, Some(config))?;
    if ready {
        send(
            &mut ws,
            json!({"type":"ready","protocol_version":1,"sample_rate":24000,"channels":1,"encoding":"s16le"}),
        )?;
    } else {
        send(
            &mut ws,
            json!({"type":"not_ready","code":"model_unavailable","message":"configured model or reference audio is unavailable or invalid","protocol_version":1}),
        )?;
    }
    ws.get_mut().set_nonblocking(true)?;
    let mut turn: Option<Turn> = None;
    let mut running: Option<Running> = None;
    let mut lease: Option<Arc<Lease>> = None;
    let mut sequence = 0u32;
    let mut last_input = Instant::now();
    let mut blocked_since: Option<Instant> = None;
    let mut ids = HashSet::new();
    loop {
        if stopping() || last_input.elapsed() > Duration::from_secs(300) {
            return Ok(());
        }
        let writable = match ws.flush() {
            Ok(()) => {
                blocked_since = None;
                true
            }
            Err(tungstenite::Error::Io(e)) if e.kind() == io::ErrorKind::WouldBlock => {
                let since = blocked_since.get_or_insert_with(Instant::now);
                if since.elapsed() > Duration::from_secs(5) {
                    return Ok(());
                }
                false
            }
            Err(e) => return Err(e.into()),
        };
        if let Some(task) = running.as_mut() {
            if task.result.is_none() {
                match task.done.try_recv() {
                    Ok(result) => task.result = Some(result),
                    Err(std::sync::mpsc::TryRecvError::Disconnected) => {
                        return Err("worker disconnected".into())
                    }
                    Err(_) => {}
                }
            }
            if task.cancelling {
                while task.audio.try_recv().is_ok() {}
            }
            if writable {
                let next = if task.cancelling {
                    None
                } else {
                    task.audio.try_recv().ok()
                };
                if let Some(pcm) = next {
                    queued(ws.send(Message::Binary(frame(
                        &turn.as_ref().unwrap().id,
                        sequence,
                        &pcm,
                    ))))?;
                    sequence = sequence.checked_add(1).ok_or("audio sequence overflow")?;
                } else if let Some(result) = task.result.take() {
                    let id = turn.as_ref().unwrap().id.clone();
                    if task.cancelling {
                        send(&mut ws, json!({"type":"cancelled","turn_id":id}))?;
                    } else if task.pressure.load(Ordering::Acquire) {
                        fail(
                            &mut ws,
                            "output_backpressure",
                            "bounded audio queue overflow",
                            &id,
                        )?;
                    } else {
                        match result {
                            Ok(_) => send(&mut ws, json!({"type":"turn_complete","turn_id":id}))?,
                            Err(e) => fail(&mut ws, "inference_failed", &e, &id)?,
                        }
                    }
                    running = None;
                    turn = None;
                    lease = None;
                }
            }
        }
        let message = match ws.read() {
            Ok(message) => {
                last_input = Instant::now();
                message
            }
            Err(tungstenite::Error::Io(e)) if e.kind() == io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(1));
                continue;
            }
            Err(e) => return Err(e.into()),
        };
        let body = match message {
            Message::Text(s) => s,
            Message::Close(_) => {
                let _ = ws.flush();
                return Ok(());
            }
            Message::Ping(_) | Message::Pong(_) => {
                queued(ws.flush())?;
                continue;
            }
            _ => {
                fail(&mut ws, "invalid_message", "expected JSON text", "")?;
                continue;
            }
        };
        let v: Value = match serde_json::from_str(&body) {
            Ok(Value::Object(o)) => Value::Object(o),
            _ => {
                fail(&mut ws, "invalid_message", "expected JSON object", "")?;
                continue;
            }
        };
        let id = v.get("turn_id").and_then(Value::as_str).unwrap_or("");
        match v.get("type").and_then(Value::as_str) {
            Some("start") => {
                if !ready {
                    fail(&mut ws, "not_ready", "model unavailable", id)?;
                    continue;
                }
                if turn.is_some() {
                    fail(&mut ws, "busy", "one active turn per connection", id)?;
                    continue;
                }
                match start(&v, seed) {
                    Err(e) => fail(&mut ws, "invalid_message", e, id)?,
                    Ok(t) => {
                        if ids.contains(&t.id) {
                            fail(&mut ws, "duplicate_turn", "turn ID already used", id)?;
                            continue;
                        }
                        if ids.len() >= MAX_IDS {
                            fail(
                                &mut ws,
                                "limit_exceeded",
                                "open a new connection after 1024 turns",
                                id,
                            )?;
                            ws.close(None)?;
                            return Ok(());
                        }
                        if busy
                            .compare_exchange(false, true, Ordering::AcqRel, Ordering::Acquire)
                            .is_err()
                        {
                            fail(
                                &mut ws,
                                "busy",
                                "one active inference turn across clients",
                                id,
                            )?;
                            continue;
                        }
                        lease = Some(Arc::new(Lease(busy.clone())));
                        sequence = 0;
                        ids.insert(t.id.clone());
                        send(
                            &mut ws,
                            json!({"type":"turn_accepted","turn_id":t.id,"delivery_mode":"realtime","seed":t.seed}),
                        )?;
                        turn = Some(t);
                    }
                }
            }
            Some("cancel") => {
                if turn.as_ref().map(|t| t.id.as_str()) != Some(id) {
                    fail(&mut ws, "unknown_turn", "no matching active turn", id)?;
                } else if let Some(task) = running.as_mut() {
                    task.cancelling = true;
                    task.cancel.store(true, Ordering::Release);
                } else {
                    send(&mut ws, json!({"type":"cancelled","turn_id":id}))?;
                    turn = None;
                    lease = None;
                }
            }
            Some("text") | Some("end") => {
                if running.is_some() {
                    fail(&mut ws, "turn_closed", "end already received", id)?;
                    continue;
                }
                let t = match turn.as_mut().filter(|t| t.id == id) {
                    Some(t) => t,
                    None => {
                        fail(&mut ws, "unknown_turn", "no matching active turn", id)?;
                        continue;
                    }
                };
                if v["type"] == "text" {
                    let text = match v.get("text").and_then(Value::as_str) {
                        Some(s) if !s.contains('\0') && s.len() <= 16384 => s,
                        _ => {
                            fail(
                                &mut ws,
                                "invalid_message",
                                "text must be a NUL-free string up to 16 KiB",
                                id,
                            )?;
                            continue;
                        }
                    };
                    if t.text.len() + text.len() > MAX_TEXT {
                        fail(
                            &mut ws,
                            "input_backpressure",
                            "turn text exceeds 48 KiB",
                            id,
                        )?;
                    } else {
                        t.text.push_str(text);
                    }
                } else {
                    let t = turn.as_mut().unwrap();
                    running = Some(worker::submit(
                        &worker,
                        std::mem::take(&mut t.text),
                        t.seed,
                        lease.as_ref().unwrap().clone(),
                        audio_slots,
                    )?);
                }
            }
            _ => fail(
                &mut ws,
                "unknown_type",
                "unsupported control in this experiment",
                id,
            )?,
        }
    }
}
pub fn serve(args: &[String]) -> Result<(), Box<dyn std::error::Error>> {
    if args.len() != 6 {
        return Err("usage: sura-rust-native serve LOOPBACK:PORT TALKER CODEC REFERENCE.wav THREADS CODEC_THREADS".into());
    }
    let address: SocketAddr = args[0].parse()?;
    if !address.ip().is_loopback() {
        return Err("experimental listener must use a loopback address".into());
    }
    let threads: i32 = args[4].parse()?;
    let codec_threads: i32 = args[5].parse()?;
    if threads < 1 || codec_threads < 1 {
        return Err("explicit positive thread counts required".into());
    }
    let seed: i64 = std::env::var("SURA_SEED")
        .unwrap_or_else(|_| "-1".into())
        .parse()?;
    if seed < -1 {
        return Err("invalid SURA_SEED".into());
    }
    let audio_bytes: usize = std::env::var("SURA_RUST_AUDIO_QUEUE_BYTES")
        .unwrap_or_else(|_| "1048576".into())
        .parse()?;
    if !(65536..=1048576).contains(&audio_bytes) {
        return Err("SURA_RUST_AUDIO_QUEUE_BYTES must be 65536..1048576".into());
    }
    // Each queue slot budgets 4096 PCM bytes and the largest allowed SURA header.
    let audio_slots = audio_bytes / (4096 + 11 + 128);
    std::env::set_var("GGML_BACKEND", "CPU");
    std::env::set_var("QWEN_CODEC_SYNC", "0");
    unsafe {
        sura_install_signals();
    }
    let listener = TcpListener::bind(address)?;
    listener.set_nonblocking(true)?;
    let (worker, ready_rx, worker_handle) = worker::spawn(args.to_vec(), threads, codec_threads);
    let ready = ready_rx.recv()?;
    let busy = Arc::new(AtomicBool::new(false));
    println!(
        "rust websocket listen={} ready={}",
        listener.local_addr()?,
        ready
    );
    let mut sessions: Vec<thread::JoinHandle<()>> = Vec::new();
    while !stopping() {
        let mut i = 0;
        while i < sessions.len() {
            if sessions[i].is_finished() {
                let _ = sessions.swap_remove(i).join();
            } else {
                i += 1;
            }
        }
        match listener.accept() {
            Ok((s, _)) if sessions.len() < 32 => {
                let worker = worker.clone();
                let busy = busy.clone();
                sessions.push(thread::spawn(move || {
                    if let Err(e) = session(s, ready, worker, busy, seed, audio_slots) {
                        eprintln!("session ended: {e}");
                    }
                }));
            }
            Ok(_) => {}
            Err(e) if e.kind() == io::ErrorKind::WouldBlock => {
                thread::sleep(Duration::from_millis(5))
            }
            Err(e) => {
                eprintln!("accept failed: {e}");
                unsafe {
                    sura_request_stop();
                }
                break;
            }
        }
    }
    for handle in sessions {
        let _ = handle.join();
    }
    drop(worker);
    worker_handle.join().map_err(|_| "worker panicked")?;
    println!("rust websocket shutdown complete");
    Ok(())
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn validates_start_and_seed() {
        let v = json!({"turn_id":"test","delivery_mode":"realtime"});
        assert_eq!(start(&v, 41).unwrap().seed, 41);
        for bad in [json!(null), json!(true), json!(1.5), json!(-2), json!("41")] {
            let mut v = v.clone();
            v["seed"] = bad;
            assert!(start(&v, 41).is_err());
        }
        let mut v = v;
        v["seed"] = json!(42);
        assert_eq!(start(&v, 41).unwrap().seed, 42);
        v["delivery_mode"] = json!("dialogue");
        assert!(start(&v, 41).is_err());
    }
    #[test]
    fn fake_worker_cancellation_fence_and_pressure_recovery() {
        use tungstenite::client::IntoClientRequest;
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let address = listener.local_addr().unwrap();
        let (tx, rx) = std::sync::mpsc::sync_channel::<Job>(1);
        let busy = Arc::new(AtomicBool::new(false));
        let server_busy = busy.clone();
        let server = thread::spawn(move || {
            session(listener.accept().unwrap().0, true, tx, server_busy, 42, 2).unwrap();
        });
        let fake = thread::spawn(move || {
            let first = rx.recv().unwrap();
            first.audio.send(vec![0, 0]).unwrap();
            let deadline = Instant::now() + Duration::from_secs(3);
            while !first.cancel.load(Ordering::Acquire) {
                assert!(Instant::now() < deadline);
                thread::sleep(Duration::from_millis(1));
            }
            // Even late callback data must be discarded before cancelled.
            first.audio.send(vec![1, 0]).unwrap();
            let done = first.done.clone();
            drop(first);
            done.send(Ok(2)).unwrap();
            let second = rx.recv().unwrap();
            second.pressure.store(true, Ordering::Release);
            let done = second.done.clone();
            drop(second);
            done.send(Err("forced queue overflow".into())).unwrap();
        });
        let mut request = format!("ws://{address}/v1/tts")
            .into_client_request()
            .unwrap();
        request
            .headers_mut()
            .insert("Sec-WebSocket-Protocol", "sura.tts.v1".parse().unwrap());
        let (mut client, _) = tungstenite::connect(request).unwrap();
        let receive = |client: &mut WebSocket<tungstenite::stream::MaybeTlsStream<TcpStream>>| {
            let message = client.read().unwrap();
            serde_json::from_str::<Value>(message.to_text().unwrap()).unwrap()
        };
        assert_eq!(receive(&mut client)["type"], "ready");
        for (id, terminal) in [("cancel", "cancelled"), ("pressure", "error")] {
            client
                .send(Message::Text(
                    json!({"type":"start","turn_id":id,"delivery_mode":"realtime"}).to_string(),
                ))
                .unwrap();
            assert_eq!(receive(&mut client)["type"], "turn_accepted");
            client
                .send(Message::Text(
                    json!({"type":"text","turn_id":id,"text":"hello"}).to_string(),
                ))
                .unwrap();
            client
                .send(Message::Text(
                    json!({"type":"end","turn_id":id}).to_string(),
                ))
                .unwrap();
            if id == "cancel" {
                assert!(client.read().unwrap().is_binary());
                client
                    .send(Message::Text(
                        json!({"type":"cancel","turn_id":id}).to_string(),
                    ))
                    .unwrap();
            }
            let result = receive(&mut client);
            assert_eq!(result["type"], terminal);
            if id == "pressure" {
                assert_eq!(result["code"], "output_backpressure");
            }
        }
        client.close(None).unwrap();
        let _ = client.read();
        fake.join().unwrap();
        server.join().unwrap();
        assert!(!busy.load(Ordering::Acquire));
    }
    #[test]
    fn stalled_socket_cancels_worker_and_releases_admission() {
        use tungstenite::client::IntoClientRequest;
        let listener = TcpListener::bind("127.0.0.1:0").unwrap();
        let address = listener.local_addr().unwrap();
        let (tx, rx) = std::sync::mpsc::sync_channel::<Job>(1);
        let busy = Arc::new(AtomicBool::new(false));
        let server_busy = busy.clone();
        let server = thread::spawn(move || {
            session(listener.accept().unwrap().0, true, tx, server_busy, 42, 8).unwrap();
        });
        let fake = thread::spawn(move || {
            let job = rx.recv().unwrap();
            let deadline = Instant::now() + Duration::from_secs(20);
            // The test producer waits on full queues to force socket saturation.
            // Production instead cancels immediately when its audio queue fills.
            while !job.cancel.load(Ordering::Acquire) {
                assert!(Instant::now() < deadline, "stalled socket was not closed");
                match job.audio.try_send(vec![0; 4096]) {
                    Ok(()) => {}
                    Err(std::sync::mpsc::TrySendError::Full(_)) => {
                        thread::sleep(Duration::from_millis(1))
                    }
                    Err(_) => break,
                }
            }
            assert!(job.cancel.load(Ordering::Acquire));
        });
        let mut request = format!("ws://{address}/v1/tts")
            .into_client_request()
            .unwrap();
        request
            .headers_mut()
            .insert("Sec-WebSocket-Protocol", "sura.tts.v1".parse().unwrap());
        let (mut client, _) = tungstenite::connect(request).unwrap();
        assert!(client.read().unwrap().is_text());
        for v in [
            json!({"type":"start","turn_id":"stall","delivery_mode":"realtime"}),
            json!({"type":"text","turn_id":"stall","text":"hello"}),
            json!({"type":"end","turn_id":"stall"}),
        ] {
            client.send(Message::Text(v.to_string())).unwrap();
        }
        // Keep the connection open while deliberately never reading again.
        server.join().unwrap();
        fake.join().unwrap();
        assert!(!busy.load(Ordering::Acquire));
    }
}
