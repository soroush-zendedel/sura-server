#include "persona/cache.hpp"
#include "server/documents.hpp"
#include <stdexcept>

namespace sura_server {

namespace {
void refresh_persona_cache(SharedServer *server, std::string job_id) noexcept {
    try {
        auto assets = discover_persona_assets(server->personas_directory, server->default_persona_id,
                                              server->reference_wav_override);
        std::size_t total = 0;
        for (const auto & persona : assets.personas)
            total += persona.second.size();
        {
            std::lock_guard<std::mutex> lock(server->cache_status_mutex);
            server->cache_refresh_total = total;
            server->cache_refresh_completed = 0;
        }
        for (auto & persona : assets.personas) {
            for (auto & profile : persona.second) {
                auto & voice = *profile.second;
                const auto codebooks = server->runtime.num_codebooks();
                const auto key = conditioning_key(voice.wav_path, server->talker_path, server->codec_path,
                                                  server->runtime.version(), codebooks);
                std::string extraction_error;
                if (!server->runtime.extract_voice_conditioning(voice.audio, voice.conditioning,
                                                                extraction_error))
                    throw std::runtime_error("conditioning extraction failed");
                save_conditioning_cache(server->cache_dir, key, persona.first, profile.first, voice.wav_path,
                                        voice.conditioning);
                voice.audio.clear();
                voice.audio.shrink_to_fit();
                std::lock_guard<std::mutex> lock(server->cache_status_mutex);
                ++server->cache_refresh_completed;
            }
        }
        {
            std::lock_guard<std::mutex> lock(server->assets_mutex);
            server->personas.swap(assets.personas);
            server->emotion_catalog.swap(assets.emotion_catalog);
        }
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "completed";
        server->cache_refresh_error.clear();
        (void)job_id;
    } catch (const std::exception &) {
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "failed";
        server->cache_refresh_error = "cache_refresh_failed";
    } catch (...) {
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "failed";
        server->cache_refresh_error = "cache_refresh_failed";
    }
    server->cache_refreshing.store(false, std::memory_order_release);
    server->admission->release_maintenance();
}

} // namespace

bool start_cache_refresh(SharedServer & server, std::string & job_id) {
    if (!server.ready || !server.admission->try_acquire_maintenance())
        return false;
    if (server.cache_refresh_thread.joinable())
        server.cache_refresh_thread.join();
    {
        std::lock_guard<std::mutex> lock(server.cache_status_mutex);
        job_id = "refresh-" + std::to_string(++server.cache_refresh_sequence);
        server.cache_refresh_job_id = job_id;
        server.cache_refresh_state = "running";
        server.cache_refresh_error.clear();
        server.cache_refresh_total = 0;
        server.cache_refresh_completed = 0;
        server.cache_refreshing.store(true, std::memory_order_release);
    }
    try {
        server.cache_refresh_thread = std::thread(refresh_persona_cache, &server, job_id);
    } catch (...) {
        server.cache_refreshing.store(false, std::memory_order_release);
        server.admission->release_maintenance();
        std::lock_guard<std::mutex> lock(server.cache_status_mutex);
        server.cache_refresh_state = "failed";
        server.cache_refresh_error = "cache_refresh_failed";
        return false;
    }
    return true;
}

} // namespace sura_server
