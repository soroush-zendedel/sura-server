#include "qwen.h"
#include <new>
#include <csignal>
#include <atomic>

// Only opaque handles and C scalar types cross into Rust.
// Native defaults and all versioned structure layouts come from qwen.h.
struct RustVoice { qt_context *context; qt_voice_ref voice{}; };
static_assert(std::atomic<bool>::is_always_lock_free);
static std::atomic<bool> stopping{false};
static void stop_signal(int) { stopping.store(true, std::memory_order_relaxed); }
extern "C" {
void sura_install_signals() { std::signal(SIGINT, stop_signal); std::signal(SIGTERM, stop_signal); }
void sura_request_stop() { stopping.store(true, std::memory_order_relaxed); }
bool sura_stopping() { return stopping.load(std::memory_order_relaxed); }
void *sura_native_open(const char *talker, const char *codec, int threads, int codec_threads) {
    qt_init_params p;
    qt_init_default_params(&p);
    p.talker_path = talker;
    p.codec_path = codec;
    p.cpu_threads = threads;
    p.cpu_codec_threads = codec_threads;
    p.cpu_stream_frames = 4;
    auto *v = new (std::nothrow) RustVoice{};
    if (!v) return nullptr;
    v->context = qt_init(&p);
    if (!v->context) { delete v; return nullptr; }
    return v;
}
int sura_native_condition(void *handle, const float *samples, int count) {
    auto *v = static_cast<RustVoice *>(handle);
    qt_voice_ref_free(&v->voice);
    return qt_extract_voice_ref(v->context, samples, count, &v->voice);
}
int sura_native_speak(void *handle, const char *text, int64_t seed,
                      bool (*chunk)(const float *, int, void *), void *user,
                      bool (*cancel)(void *), void *cancel_user) {
    auto *v = static_cast<RustVoice *>(handle);
    qt_tts_params p;
    qt_tts_default_params(&p);
    p.text = text;
    p.seed = seed;
    p.ref_spk_emb = v->voice.ref_spk_emb;
    p.ref_spk_dim = v->voice.ref_spk_dim;
    p.cancel = cancel;
    p.cancel_user_data = cancel_user;
    p.on_chunk = chunk;
    p.on_chunk_user_data = user;
    qt_audio audio{};
    const int status = qt_synthesize(v->context, &p, &audio);
    qt_audio_free(&audio);
    return status;
}
const char *sura_native_error() { return qt_last_error(); }
void sura_native_close(void *handle) {
    if (!handle) return;
    auto *v = static_cast<RustVoice *>(handle);
    qt_voice_ref_free(&v->voice);
    qt_free(v->context);
    delete v;
}
}
