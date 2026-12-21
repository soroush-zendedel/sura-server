mod native;
mod session;
mod worker;
use std::io::{Read, Seek, SeekFrom, Write};

fn reference(path: &str) -> Result<Vec<f32>, Box<dyn std::error::Error>> {
    let f = std::fs::File::open(path)?;
    if f.metadata()?.len() > 20 * 1024 * 1024 {
        return Err("reference exceeds 20 MiB".into());
    }
    let mut b = Vec::new();
    f.take(20 * 1024 * 1024 + 1).read_to_end(&mut b)?;
    if b.len() < 12 || &b[..4] != b"RIFF" || &b[8..12] != b"WAVE" {
        return Err("invalid WAV".into());
    }
    let mut pos = 12;
    let mut valid = false;
    let mut audio = None;
    while pos + 8 <= b.len() {
        let n = u32::from_le_bytes(b[pos + 4..pos + 8].try_into()?) as usize;
        let start = pos + 8;
        let end = start.checked_add(n).ok_or("WAV length overflow")?;
        if end > b.len() {
            return Err("truncated WAV".into());
        }
        match &b[pos..pos + 4] {
            b"fmt " => {
                valid = n >= 16
                    && b[start..start + 4] == [1, 0, 1, 0]
                    && b[start + 4..start + 8] == 24000u32.to_le_bytes()
                    && b[start + 14..start + 16] == [16, 0]
            }
            b"data" => audio = Some(&b[start..end]),
            _ => {}
        }
        pos = end + (n & 1);
    }
    let a = audio.ok_or("missing PCM")?;
    if !valid || a.is_empty() || a.len() % 2 != 0 {
        return Err("expected mono 24 kHz PCM16 WAV".into());
    }
    Ok(a.chunks_exact(2)
        .map(|p| i16::from_le_bytes([p[0], p[1]]) as f32 / 32768.0)
        .collect())
}
fn run() -> Result<(), Box<dyn std::error::Error>> {
    let args: Vec<_> = std::env::args().skip(1).collect();
    if args.first().map(String::as_str) == Some("serve") {
        return session::serve(&args[1..]);
    }
    if args.len() != 8 {
        return Err("usage: sura-rust-native TALKER CODEC REFERENCE.wav OUTPUT.wav TEXT SEED THREADS CODEC_THREADS".into());
    }
    let threads: i32 = args[6].parse()?;
    let codec_threads: i32 = args[7].parse()?;
    let seed: i64 = args[5].parse()?;
    if threads < 1 || codec_threads < 1 || seed < -1 {
        return Err("invalid seed or explicit thread count".into());
    }
    // CPU backend selection occurs before engine initialization.
    std::env::set_var("GGML_BACKEND", "CPU");
    std::env::set_var("QWEN_CODEC_SYNC", "0");
    let samples = reference(&args[2])?;
    let mut engine = native::Engine::open(&args[0], &args[1], threads, codec_threads)?;
    engine.condition(&samples)?;
    let mut f = std::fs::OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(&args[3])?;
    f.write_all(&[0; 44])?;
    let count = engine.speak(&args[4], seed, &mut f)?;
    let size = u32::try_from(count.checked_mul(2).ok_or("audio size overflow")?)?;
    let mut header = Vec::new();
    header.extend(b"RIFF");
    header.extend((size.checked_add(36).ok_or("WAV too large")?).to_le_bytes());
    header.extend(b"WAVEfmt ");
    header.extend(16u32.to_le_bytes());
    header.extend([1, 0, 1, 0]);
    header.extend(24000u32.to_le_bytes());
    header.extend(48000u32.to_le_bytes());
    header.extend([2, 0, 16, 0]);
    header.extend(b"data");
    header.extend(size.to_le_bytes());
    f.seek(SeekFrom::Start(0))?;
    f.write_all(&header)?;
    println!("sample_rate=24000 channels=1 samples={count} seed={seed}");
    Ok(())
}
#[no_mangle]
pub extern "C" fn sura_rust_main() -> i32 {
    match run() {
        Ok(()) => 0,
        Err(e) => {
            eprintln!("{e}");
            1
        }
    }
}
