use crate::native::Engine;
use std::io::{self, Write};
use std::sync::{
    atomic::{AtomicBool, Ordering},
    mpsc::{self, Receiver, SyncSender},
    Arc,
};
use std::thread;

pub struct Lease(pub Arc<AtomicBool>);
impl Drop for Lease {
    fn drop(&mut self) {
        self.0.store(false, Ordering::Release);
    }
}
pub struct Job {
    pub text: String,
    pub seed: i64,
    pub cancel: Arc<AtomicBool>,
    pub pressure: Arc<AtomicBool>,
    pub audio: SyncSender<Vec<u8>>,
    pub done: SyncSender<Result<usize, String>>,
    pub _lease: Arc<Lease>,
}
struct Output<'a>(&'a Job);
impl Write for Output<'_> {
    fn write(&mut self, bytes: &[u8]) -> io::Result<usize> {
        if self.0.cancel.load(Ordering::Acquire) {
            return Err(io::Error::other("cancelled"));
        }
        if self.0.audio.try_send(bytes.to_vec()).is_err() {
            self.0.pressure.store(true, Ordering::Release);
            self.0.cancel.store(true, Ordering::Release);
            return Err(io::Error::other("output queue full or disconnected"));
        }
        Ok(bytes.len())
    }
    fn flush(&mut self) -> io::Result<()> {
        Ok(())
    }
}
pub fn spawn(
    args: Vec<String>,
    threads: i32,
    codec_threads: i32,
) -> (SyncSender<Job>, Receiver<bool>, thread::JoinHandle<()>) {
    let (tx, rx) = mpsc::sync_channel::<Job>(1);
    let (ready_tx, ready) = mpsc::sync_channel(1);
    let handle = thread::spawn(move || {
        let engine = (|| {
            let audio = crate::reference(&args[3]).map_err(|e| e.to_string())?;
            let mut engine = Engine::open(&args[1], &args[2], threads, codec_threads)?;
            engine.condition(&audio)?;
            Ok::<_, String>(engine)
        })();
        if let Err(e) = &engine {
            eprintln!("native initialization failed: {e}");
        }
        let _ = ready_tx.send(engine.is_ok());
        let mut engine = match engine {
            Ok(e) => e,
            Err(_) => return,
        };
        while let Ok(job) = rx.recv() {
            let result = if job.cancel.load(Ordering::Acquire) || job.text.trim().is_empty() {
                Ok(0)
            } else {
                engine.speak_cancel(&job.text, job.seed, &mut Output(&job), &job.cancel)
            };
            let done = job.done.clone();
            drop(job);
            let _ = done.send(result);
        }
    });
    (tx, ready, handle)
}
pub struct Running {
    pub cancel: Arc<AtomicBool>,
    pub pressure: Arc<AtomicBool>,
    pub audio: Receiver<Vec<u8>>,
    pub done: Receiver<Result<usize, String>>,
    pub result: Option<Result<usize, String>>,
    pub cancelling: bool,
}
impl Drop for Running {
    fn drop(&mut self) {
        self.cancel.store(true, Ordering::Release);
    }
}
pub fn submit(
    tx: &SyncSender<Job>,
    text: String,
    seed: i64,
    lease: Arc<Lease>,
    audio_slots: usize,
) -> Result<Running, String> {
    let (audio_tx, audio) = mpsc::sync_channel(audio_slots);
    let (done_tx, done) = mpsc::sync_channel(1);
    let cancel = Arc::new(AtomicBool::new(false));
    let pressure = Arc::new(AtomicBool::new(false));
    tx.try_send(Job {
        text,
        seed,
        cancel: cancel.clone(),
        pressure: pressure.clone(),
        audio: audio_tx,
        done: done_tx,
        _lease: lease,
    })
    .map_err(|e| e.to_string())?;
    Ok(Running {
        cancel,
        pressure,
        audio,
        done,
        result: None,
        cancelling: false,
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn full_audio_queue_cancels_without_blocking() {
        let (audio, _rx) = mpsc::sync_channel(1);
        let (done, _) = mpsc::sync_channel(1);
        let busy = Arc::new(AtomicBool::new(true));
        let job = Job {
            text: String::new(),
            seed: 42,
            cancel: Arc::new(AtomicBool::new(false)),
            pressure: Arc::new(AtomicBool::new(false)),
            audio,
            done,
            _lease: Arc::new(Lease(busy.clone())),
        };
        assert_eq!(Output(&job).write(&[0; 4096]).unwrap(), 4096);
        assert!(Output(&job).write(&[0; 4096]).is_err());
        assert!(job.cancel.load(Ordering::Acquire));
        assert!(job.pressure.load(Ordering::Acquire));
        drop(job);
        assert!(!busy.load(Ordering::Acquire));
    }
    #[test]
    fn worker_retains_reservation_after_session_disconnects() {
        let busy = Arc::new(AtomicBool::new(true));
        let session = Arc::new(Lease(busy.clone()));
        let worker = session.clone();
        drop(session);
        assert!(busy.load(Ordering::Acquire));
        drop(worker);
        assert!(!busy.load(Ordering::Acquire));
    }
}
