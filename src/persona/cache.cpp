#include "persona/cache.hpp"
#include "sha256.hpp"
#include <algorithm>
#include <boost/json.hpp>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <sys/stat.h>

namespace sura_server {

namespace {
struct FileSignature {
    std::string path;
    std::uintmax_t size;
    std::int64_t mtime_ns;
};

FileSignature file_signature(const std::filesystem::path & source) {
    const auto path = std::filesystem::canonical(source);
    struct stat st {};
    if (::stat(path.c_str(), &st) != 0)
        throw std::runtime_error("cannot stat asset for cache key");
    return {path.string(), static_cast<std::uintmax_t>(st.st_size),
            static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec};
}

std::string python_json_string(const std::string & input) {
    std::ostringstream out;
    out << '"';
    for (std::size_t i = 0; i < input.size();) {
        const auto c = static_cast<unsigned char>(input[i]);
        if (c == '"' || c == '\\') {
            out << '\\' << static_cast<char>(c);
            ++i;
        } else if (c < 0x20) {
            static constexpr char hex[] = "0123456789abcdef";
            out << "\\u00" << hex[c >> 4] << hex[c & 15];
            ++i;
        } else if (c < 0x80) {
            out << static_cast<char>(c);
            ++i;
        } else {
            std::uint32_t cp = c & (c < 0xe0 ? 0x1f : c < 0xf0 ? 0x0f : 0x07);
            const std::size_t count = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            if (i + count > input.size())
                throw std::runtime_error("invalid UTF-8 path");
            for (std::size_t j = 1; j < count; ++j)
                cp = (cp << 6) | (static_cast<unsigned char>(input[i + j]) & 0x3f);
            auto emit16 = [&out](std::uint16_t x) {
                static constexpr char h[] = "0123456789abcdef";
                out << "\\u" << h[(x >> 12) & 15] << h[(x >> 8) & 15] << h[(x >> 4) & 15] << h[x & 15];
            };
            if (cp <= 0xffff)
                emit16(static_cast<std::uint16_t>(cp));
            else {
                cp -= 0x10000;
                emit16(static_cast<std::uint16_t>(0xd800 + (cp >> 10)));
                emit16(static_cast<std::uint16_t>(0xdc00 + (cp & 0x3ff)));
            }
            i += count;
        }
    }
    out << '"';
    return out.str();
}

std::string signature_json(const FileSignature & s) {
    return "{\"mtime_ns\":" + std::to_string(s.mtime_ns) + ",\"path\":" + python_json_string(s.path) +
           ",\"size\":" + std::to_string(s.size) + "}";
}

std::string sha256_file(const std::filesystem::path & path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot read asset for cache key");
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    return detail::sha256(bytes.data(), bytes.size());
}

std::vector<std::uint8_t> pack_rvq(const std::vector<std::int32_t> & codes) {
    constexpr int bits = 11;
    std::vector<std::uint8_t> out((codes.size() * bits + 7) / 8, 0);
    std::uint64_t acc = 0;
    int acc_bits = 0;
    std::size_t pos = 0;
    for (const auto code : codes) {
        if (code < 0 || code >= 2048)
            throw std::runtime_error("invalid RVQ code for cache");
        acc |= static_cast<std::uint64_t>(code) << acc_bits;
        acc_bits += bits;
        while (acc_bits >= 8) {
            out[pos++] = static_cast<std::uint8_t>(acc);
            acc >>= 8;
            acc_bits -= 8;
        }
    }
    if (acc_bits)
        out[pos] = static_cast<std::uint8_t>(acc);
    return out;
}

} // namespace

std::string conditioning_key(const std::string & profile_path, const std::string & talker,
                             const std::string & codec, const std::string & runtime_version,
                             int num_codebooks) {
    const auto profile = file_signature(profile_path);
    const auto talker_sig = file_signature(talker);
    const auto codec_sig = file_signature(codec);
    const auto audio_hash = sha256_file(profile.path);
    const std::string identity = "{\"audio_sha256\":" + python_json_string(audio_hash) +
                                 ",\"cache_version\":1,\"codec\":" + signature_json(codec_sig) +
                                 ",\"num_codebooks\":" + std::to_string(num_codebooks) +
                                 ",\"profile\":" + signature_json(profile) +
                                 ",\"runtime_version\":" + python_json_string(runtime_version) +
                                 ",\"talker\":" + signature_json(talker_sig) + "}";
    return detail::sha256(reinterpret_cast<const std::uint8_t *>(identity.data()), identity.size());
}

bool load_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             int expected_codebooks, VoiceConditioning & value) {
    const auto stem = dir / key;
    const auto spk = stem.string() + ".spk";
    const auto rvq = stem.string() + ".rvq";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(spk, ec) || ec || !std::filesystem::is_regular_file(rvq, ec) || ec)
        return false;
    const auto spk_size = std::filesystem::file_size(spk, ec);
    if (ec || spk_size != 1024 * sizeof(float))
        return false;
    std::ifstream speaker(spk, std::ios::binary);
    value.speaker_embedding.resize(1024);
    speaker.read(reinterpret_cast<char *>(value.speaker_embedding.data()), 1024 * sizeof(float));
    if (!speaker || std::any_of(value.speaker_embedding.begin(), value.speaker_embedding.end(),
                                [](float x) { return !std::isfinite(x); })) {
        value = {};
        return false;
    }
    const auto size = std::filesystem::file_size(rvq, ec);
    if (ec || size == 0 || size > 1024 * 1024) {
        value = {};
        return false;
    }
    std::ifstream codes_file(rvq, std::ios::binary);
    std::vector<std::uint8_t> packed((std::istreambuf_iterator<char>(codes_file)), {});
    const std::size_t n_codes = packed.size() * 8 / 11;
    if (expected_codebooks <= 0 || n_codes == 0 || n_codes % expected_codebooks != 0 ||
        (n_codes + 10000ULL * expected_codebooks < n_codes) || n_codes / expected_codebooks > 10000 ||
        (n_codes * 11 + 7) / 8 != packed.size()) {
        value = {};
        return false;
    }
    value.codes.resize(n_codes);
    std::uint64_t acc = 0;
    int acc_bits = 0;
    std::size_t pos = 0;
    for (std::size_t i = 0; i < n_codes; ++i) {
        while (acc_bits < 11 && pos < packed.size()) {
            acc |= std::uint64_t(packed[pos++]) << acc_bits;
            acc_bits += 8;
        }
        value.codes[i] = static_cast<std::int32_t>(acc & 2047);
        acc >>= 11;
        acc_bits -= 11;
    }
    value.codebooks = expected_codebooks;
    value.frames = static_cast<int>(n_codes / expected_codebooks);
    return true;
}

void save_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             const std::string & persona_id, const std::string & profile_id,
                             const std::string & wav_path, const VoiceConditioning & value) {
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    const auto packed = pack_rvq(value.codes);
    const auto suffix = ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto stem = dir / key;
    auto write_bytes = [](const std::filesystem::path & path, const void *data, std::size_t size) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out)
            throw std::runtime_error("cannot create voice cache file");
        out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
        out.close();
        if (!out)
            throw std::runtime_error("cannot write voice cache file");
        std::filesystem::permissions(path,
                                     std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace);
    };
    const auto spk_tmp = stem.string() + ".spk" + suffix;
    const auto rvq_tmp = stem.string() + ".rvq" + suffix;
    const auto json_tmp = stem.string() + ".json" + suffix;
    write_bytes(spk_tmp, value.speaker_embedding.data(), value.speaker_embedding.size() * sizeof(float));
    write_bytes(rvq_tmp, packed.data(), packed.size());
    boost::json::object metadata{{"persona_id", persona_id},
                                 {"emotion_id", profile_id},
                                 {"reference_wav", std::filesystem::canonical(wav_path).string()},
                                 {"cache_key", key}};
    const auto metadata_text = boost::json::serialize(metadata) + "\n";
    write_bytes(json_tmp, metadata_text.data(), metadata_text.size());
    std::filesystem::rename(spk_tmp, stem.string() + ".spk");
    std::filesystem::rename(rvq_tmp, stem.string() + ".rvq");
    std::filesystem::rename(json_tmp, stem.string() + ".json");
}

} // namespace sura_server
