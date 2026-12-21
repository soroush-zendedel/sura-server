#include "protocol/audio_framing.hpp"
#include <algorithm>

namespace sura_server {

Outgoing make_audio_frame(const std::string & id, std::uint32_t sequence,
                          const float * samples, int count) {
    Outgoing frame;
    frame.turn_id = id;
    frame.binary = true;
    frame.audio_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
    frame.payload.reserve(kAudioHeaderBytes + id.size() + frame.audio_bytes);
    frame.payload.insert(frame.payload.end(), {'S', 'U', 'R', 'A', 1,
        static_cast<std::uint8_t>((id.size() >> 8) & 0xff), static_cast<std::uint8_t>(id.size() & 0xff),
        static_cast<std::uint8_t>((sequence >> 24) & 0xff), static_cast<std::uint8_t>((sequence >> 16) & 0xff),
        static_cast<std::uint8_t>((sequence >> 8) & 0xff), static_cast<std::uint8_t>(sequence & 0xff)});
    frame.payload.insert(frame.payload.end(), id.begin(), id.end());
    for (int i = 0; i < count; ++i) {
        const float clipped = std::max(-1.0f, std::min(1.0f, samples[i]));
        const auto pcm = static_cast<std::int16_t>(clipped < 0 ? clipped * 32768.0f : clipped * 32767.0f);
        const auto bits = static_cast<std::uint16_t>(pcm);
        frame.payload.push_back(static_cast<std::uint8_t>(bits & 0xff));
        frame.payload.push_back(static_cast<std::uint8_t>((bits >> 8) & 0xff));
    }
    return frame;
}

} // namespace sura_server
