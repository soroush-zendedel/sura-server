#include "audio/wav.hpp"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace sura_server {

std::vector<float> read_reference_wav(const std::string & path) {
    std::error_code size_error;
    const auto file_size = std::filesystem::file_size(path, size_error);
    if (size_error || file_size > 20 * 1024 * 1024) {
        throw std::runtime_error("reference WAV is unavailable or exceeds the 20 MiB limit");
    }
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open reference WAV");
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), {});
    if (data.size() < 44 || std::string(data.begin(), data.begin() + 4) != "RIFF" ||
        std::string(data.begin() + 8, data.begin() + 12) != "WAVE") {
        throw std::runtime_error("reference must be a RIFF/WAVE PCM16 file");
    }
    auto u16 = [&data](std::size_t i) -> std::uint16_t {
        if (i + 2 > data.size())
            throw std::runtime_error("truncated WAV header");
        return static_cast<std::uint16_t>(data[i] | (std::uint16_t(data[i + 1]) << 8));
    };
    auto u32 = [&data](std::size_t i) -> std::uint32_t {
        if (i + 4 > data.size())
            throw std::runtime_error("truncated WAV header");
        return std::uint32_t(data[i]) | (std::uint32_t(data[i + 1]) << 8) |
               (std::uint32_t(data[i + 2]) << 16) | (std::uint32_t(data[i + 3]) << 24);
    };
    std::uint16_t format = 0, channels = 0, bits = 0;
    std::uint32_t rate = 0;
    std::size_t pcm_offset = 0, pcm_size = 0;
    for (std::size_t pos = 12; pos + 8 <= data.size();) {
        const std::string chunk(data.begin() + pos, data.begin() + pos + 4);
        const std::size_t size = u32(pos + 4);
        const std::size_t start = pos + 8;
        if (size > data.size() - start)
            throw std::runtime_error("truncated WAV chunk");
        if (chunk == "fmt ") {
            if (size < 16)
                throw std::runtime_error("invalid WAV format chunk");
            format = u16(start);
            channels = u16(start + 2);
            rate = u32(start + 4);
            bits = u16(start + 14);
        } else if (chunk == "data") {
            pcm_offset = start;
            pcm_size = size;
        }
        pos = start + size + (size & 1U);
    }
    if (format != 1 || channels != 1 || rate != 24000 || bits != 16 || pcm_size < 2 || (pcm_size & 1U)) {
        throw std::runtime_error("reference WAV must be mono, 24 kHz, signed PCM16 little-endian");
    }
    std::vector<float> samples(pcm_size / 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const std::int16_t sample = static_cast<std::int16_t>(u16(pcm_offset + i * 2));
        samples[i] = static_cast<float>(sample) / 32768.0f;
    }
    return samples;
}

} // namespace sura_server
