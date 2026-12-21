use std::ffi::{c_char, c_void, CStr, CString};
use std::marker::PhantomData;
use std::ptr::NonNull;
use std::rc::Rc;
use std::sync::atomic::{AtomicBool, Ordering};

extern "C" {
    fn sura_native_open(t: *const c_char, c: *const c_char, n: i32, m: i32) -> *mut c_void;
    fn sura_native_condition(h: *mut c_void, s: *const f32, n: i32) -> i32;
    fn sura_native_speak(
        h: *mut c_void,
        t: *const c_char,
        seed: i64,
        cb: extern "C" fn(*const f32, i32, *mut c_void) -> bool,
        user: *mut c_void,
        cancel: extern "C" fn(*mut c_void) -> bool,
        cancel_user: *mut c_void,
    ) -> i32;
    fn sura_native_error() -> *const c_char;
    fn sura_native_close(h: *mut c_void);
}

// Rc marker makes the context neither Send nor Sync. All native calls and
// destruction remain on the owning thread.
pub struct Engine(NonNull<c_void>, PhantomData<Rc<()>>);
fn error() -> String {
    unsafe {
        let p = sura_native_error();
        if p.is_null() {
            "native operation failed".into()
        } else {
            CStr::from_ptr(p).to_string_lossy().into_owned()
        }
    }
}
impl Engine {
    pub fn open(
        talker: &str,
        codec: &str,
        threads: i32,
        codec_threads: i32,
    ) -> Result<Self, String> {
        let t = CString::new(talker).map_err(|e| e.to_string())?;
        let c = CString::new(codec).map_err(|e| e.to_string())?;
        let p = unsafe { sura_native_open(t.as_ptr(), c.as_ptr(), threads, codec_threads) };
        NonNull::new(p)
            .map(|p| Self(p, PhantomData))
            .ok_or_else(error)
    }
    pub fn condition(&mut self, samples: &[f32]) -> Result<(), String> {
        if samples.is_empty() {
            return Err("empty reference audio".into());
        }
        let count = i32::try_from(samples.len()).map_err(|e| e.to_string())?;
        if unsafe { sura_native_condition(self.0.as_ptr(), samples.as_ptr(), count) } != 0 {
            return Err(error());
        }
        Ok(())
    }
    pub fn speak(
        &mut self,
        text: &str,
        seed: i64,
        output: &mut dyn std::io::Write,
    ) -> Result<usize, String> {
        self.speak_cancel(text, seed, output, &AtomicBool::new(false))
    }
    pub fn speak_cancel(
        &mut self,
        text: &str,
        seed: i64,
        output: &mut dyn std::io::Write,
        cancel: &AtomicBool,
    ) -> Result<usize, String> {
        if text.is_empty() || seed < -1 {
            return Err("invalid text or seed".into());
        }
        let text = CString::new(text).map_err(|e| e.to_string())?;
        let mut state = Callback {
            output,
            samples: 0,
            failed: false,
        };
        let status = unsafe {
            sura_native_speak(
                self.0.as_ptr(),
                text.as_ptr(),
                seed,
                chunk,
                (&mut state as *mut Callback<'_>).cast(),
                cancelled,
                (cancel as *const AtomicBool).cast_mut().cast(),
            )
        };
        if state.failed {
            return Err("audio callback failed or received nonfinite samples".into());
        }
        if status != 0 {
            return Err(error());
        }
        if state.samples == 0 {
            return Err("native synthesis returned no audio".into());
        }
        Ok(state.samples)
    }
}
impl Drop for Engine {
    fn drop(&mut self) {
        unsafe { sura_native_close(self.0.as_ptr()) }
    }
}
extern "C" fn cancelled(user: *mut c_void) -> bool {
    unsafe { &*user.cast::<AtomicBool>() }.load(Ordering::Acquire)
}
struct Callback<'a> {
    output: &'a mut dyn std::io::Write,
    samples: usize,
    failed: bool,
}
pub fn pcm(sample: f32) -> [u8; 2] {
    let v = sample.clamp(-1.0, 1.0);
    (if v < 0.0 {
        (v * 32768.0) as i16
    } else {
        (v * 32767.0) as i16
    })
    .to_le_bytes()
}
extern "C" fn chunk(samples: *const f32, count: i32, user: *mut c_void) -> bool {
    // The blocking native call retains this stack state and sample slice until
    // return. No Rust panic may unwind through the native callback.
    let state = unsafe { &mut *user.cast::<Callback<'_>>() };
    let result = std::panic::catch_unwind(std::panic::AssertUnwindSafe(|| {
        if samples.is_null() || count <= 0 {
            return false;
        }
        let samples = unsafe { std::slice::from_raw_parts(samples, count as usize) };
        let mut block = [0u8; 4096];
        for part in samples.chunks(2048) {
            for (i, &v) in part.iter().enumerate() {
                if !v.is_finite() {
                    return false;
                }
                block[i * 2..i * 2 + 2].copy_from_slice(&pcm(v));
            }
            if state.output.write_all(&block[..part.len() * 2]).is_err() {
                return false;
            }
            state.samples += part.len();
        }
        true
    }));
    let ok = result.unwrap_or(false);
    state.failed |= !ok;
    ok
}
#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn pcm_matches_cpp_fixture() {
        let actual: Vec<_> = [-2.0, -1.0, -0.5, 0.0, 0.5, 1.0, 2.0]
            .map(pcm)
            .into_iter()
            .flatten()
            .collect();
        assert_eq!(
            actual,
            [0, 128, 0, 128, 0, 192, 0, 0, 255, 63, 255, 127, 255, 127]
        );
    }
    #[test]
    fn callback_reports_write_failure() {
        struct Broken;
        impl std::io::Write for Broken {
            fn write(&mut self, _: &[u8]) -> std::io::Result<usize> {
                Err(std::io::Error::new(std::io::ErrorKind::BrokenPipe, "test"))
            }
            fn flush(&mut self) -> std::io::Result<()> {
                Ok(())
            }
        }
        let mut out = Broken;
        let mut state = Callback {
            output: &mut out,
            samples: 0,
            failed: false,
        };
        assert!(!chunk(
            [0.5].as_ptr(),
            1,
            (&mut state as *mut Callback<'_>).cast()
        ));
        assert!(state.failed);
    }
    #[test]
    fn callback_rejects_nonfinite_audio() {
        let mut out = Vec::new();
        let mut state = Callback {
            output: &mut out,
            samples: 0,
            failed: false,
        };
        assert!(!chunk(
            [f32::NAN].as_ptr(),
            1,
            (&mut state as *mut Callback<'_>).cast()
        ));
        assert!(state.failed);
    }
}
