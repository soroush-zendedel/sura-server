#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace sura_server {

struct Outgoing {
    std::string turn_id;
    bool binary = false;
    std::vector<std::uint8_t> payload;
    std::size_t audio_bytes = 0;
    std::size_t control_bytes = 0;
};

constexpr std::size_t kAudioHeaderBytes = 11;
Outgoing make_audio_frame(const std::string & id, std::uint32_t sequence,
                              const float * samples, int count);

} // namespace sura_server
