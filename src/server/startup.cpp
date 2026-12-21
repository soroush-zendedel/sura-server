#include "server/startup.hpp"
#include "persona/cache.hpp"
#include <iostream>
#include <stdexcept>

namespace sura_server {

std::shared_ptr<SharedServer> initialize_server(const ServerConfig & config) {
        auto server = std::make_shared<SharedServer>();
        server->default_persona_id = config.persona_id;
        server->max_queued_audio_bytes = config.max_queued_audio_bytes;
        server->websocket_idle_timeout_seconds = config.websocket_idle_timeout_seconds;
        server->api_key = config.api_key;
        server->listen_host = config.bind_address;
        server->listen_port = config.port;
        server->backend = config.runtime.backend == Backend::blas ? "blas" : "cpu";
        server->reference_conditioning = config.runtime.reference_conditioning ==
            ReferenceConditioning::icl ? "icl" : "speaker_only";
        server->execution_mode = config.runtime.execution_mode == ExecutionMode::serialized
            ? "serialized" : "overlap";
        server->talker_threads = config.cpu_threads;
        server->codec_threads = config.codec_threads;
        server->stream_frames = config.stream_frames;
        server->cache_dir = config.cache_dir;
        server->reference_wav_override = config.reference_wav;
        server->models_search_directory = absolute_config_path(config.models_dir);
        server->talker_path = absolute_config_path(config.talker);
        server->codec_path = absolute_config_path(config.codec);
        std::filesystem::path persona_root(config.personas_dir);
        std::error_code persona_ec;
        if (!std::filesystem::is_directory(persona_root, persona_ec) &&
            config.personas_dir == "/app/personas") {
            persona_root = "personas";
            if (!std::filesystem::is_directory(persona_root, persona_ec)) persona_root = "../personas";
        }
        server->personas_directory = absolute_config_path(persona_root.string());
        try {
            if (config.talker.empty() || config.codec.empty())
                throw std::runtime_error("no local compatible model pair found; run the explicit model setup command");
            auto assets = discover_persona_assets(persona_root, config.persona_id,
                                                               config.reference_wav);
            server->personas = std::move(assets.personas);
            server->emotion_catalog = std::move(assets.emotion_catalog);
            server->runtime.initialize(config.runtime, config.talker, config.codec,
                                       config.cpu_threads, config.stream_frames, config.codec_threads);
            for (auto & persona : server->personas) {
                for (auto & profile : persona.second) {
                    auto & voice = *profile.second;
                    const auto codebooks = server->runtime.num_codebooks();
                    const auto key = conditioning_key(voice.wav_path, config.talker, config.codec,
                        server->runtime.version(), codebooks);
                    bool cache_hit = false;
                    try { cache_hit = load_conditioning_cache(
                        config.cache_dir, key, codebooks, voice.conditioning); }
                    catch (...) { cache_hit = false; }
                    if (!cache_hit) {
                        std::string extraction_error;
                        if (!server->runtime.extract_voice_conditioning(voice.audio, voice.conditioning,
                                                                        extraction_error))
                            throw std::runtime_error("persona conditioning failed: " + extraction_error);
                        try { save_conditioning_cache(config.cache_dir, key,
                            persona.first, profile.first, voice.wav_path, voice.conditioning); }
                        catch (const std::exception &) {
                            std::cerr << "sura-server conditioning cache write failed; continuing without persistence\n";
                        }
                    }
                    voice.audio.clear();
                    voice.audio.shrink_to_fit();
                    std::cerr << "sura-server conditioning cache " << (cache_hit ? "hit" : "miss") << '\n';
                }
            }
            server->ready = server->runtime.ready();
            if (!server->ready) server->startup_error = "native runtime did not become ready";
        } catch (const std::exception & exception) {
            (void) exception;
            server->startup_error = "configured model or reference audio is unavailable or invalid";
            std::cerr << "sura-server not_ready code=model_unavailable\n";
        }

    return server;
}

} // namespace sura_server
