#include "persona/catalog.hpp"
#include "audio/wav.hpp"
#include <boost/json.hpp>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace sura_server {

namespace {
std::string read_transcript(const std::filesystem::path & path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec)
        return {};
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > 16 * 1024)
        throw std::runtime_error("persona transcript exceeds 16 KiB");
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot read persona transcript");
    return std::string(std::istreambuf_iterator<char>(file), {});
}

std::set<std::string> read_emotion_catalog(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("persona catalog is unavailable");
    const std::string data(std::istreambuf_iterator<char>(file), {});
    const auto parsed = boost::json::parse(data);
    if (!parsed.is_object())
        throw std::runtime_error("persona catalog must be a JSON object");
    const auto & object = parsed.as_object();
    const auto emotions_it = object.find("emotion_ids");
    if (emotions_it == object.end() || !emotions_it->value().is_array())
        throw std::runtime_error("persona catalog is missing emotion_ids");
    std::set<std::string> emotions;
    for (const auto & item : emotions_it->value().as_array()) {
        if (!item.is_string() || item.as_string().empty() ||
            !emotions.emplace(item.as_string().c_str()).second)
            throw std::runtime_error("persona catalog has invalid emotion_ids");
    }
    if (emotions.find("neutral") == emotions.end())
        throw std::runtime_error("persona catalog must include neutral");
    return emotions;
}

std::map<std::string, std::string> read_reference_texts(const std::filesystem::path & path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec)
        return {};
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot read persona reference_texts.json");
    const std::string data(std::istreambuf_iterator<char>(file), {});
    const auto parsed = boost::json::parse(data);
    if (!parsed.is_object())
        throw std::runtime_error("reference_texts.json must be a JSON object");
    std::map<std::string, std::string> result;
    for (const auto & item : parsed.as_object()) {
        if (!item.value().is_string())
            throw std::runtime_error("reference_texts.json values must be strings");
        const auto text = item.value().as_string();
        if (text.size() > 16 * 1024)
            throw std::runtime_error("persona transcript exceeds 16 KiB");
        result.emplace(item.key_c_str(), std::string(text.data(), text.size()));
    }
    return result;
}

std::string profile_transcript(const std::filesystem::path & wav,
                               const std::map<std::string, std::string> & manifest) {
    const auto id = wav.stem().string();
    const auto found = manifest.find(id);
    if (found != manifest.end())
        return found->second;
    auto text_path = wav;
    text_path.replace_extension(".txt");
    return read_transcript(text_path);
}

} // namespace

PersonaAssets discover_persona_assets(const std::filesystem::path & root,
                                      const std::string & default_persona_id,
                                      const std::string & reference_wav_override) {
    PersonaAssets assets;
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec) && !ec) {
        assets.emotion_catalog = read_emotion_catalog(root / "catalog.json");
        for (const auto & persona_entry : std::filesystem::directory_iterator(root)) {
            if (!persona_entry.is_directory())
                continue;
            const auto persona_id = persona_entry.path().filename().string();
            auto & profiles = assets.personas[persona_id];
            const auto reference_texts = read_reference_texts(persona_entry.path() / "reference_texts.json");
            for (const auto & profile_entry : std::filesystem::directory_iterator(persona_entry.path())) {
                if (!profile_entry.is_regular_file() || profile_entry.path().extension() != ".wav")
                    continue;
                const auto profile_id = profile_entry.path().stem().string();
                if (assets.emotion_catalog.find(profile_id) == assets.emotion_catalog.end())
                    throw std::runtime_error("persona WAV uses an emotion absent from catalog.json");
                auto profile = std::make_shared<VoiceProfile>();
                profile->wav_path = std::filesystem::canonical(profile_entry.path()).string();
                profile->persona_id = persona_id;
                profile->profile_id = profile_id;
                profile->audio = read_reference_wav(profile->wav_path);
                profile->transcript = profile_transcript(profile_entry.path(), reference_texts);
                profiles.emplace(profile_id, std::move(profile));
            }
            if (profiles.find("neutral") == profiles.end())
                throw std::runtime_error("persona is missing required neutral.wav");
        }
    } else {
        assets.emotion_catalog.insert("neutral");
    }
    if (!reference_wav_override.empty()) {
        auto profile = std::make_shared<VoiceProfile>();
        profile->wav_path = std::filesystem::canonical(reference_wav_override).string();
        profile->persona_id = default_persona_id;
        profile->profile_id = "neutral";
        profile->audio = read_reference_wav(profile->wav_path);
        const auto wav = std::filesystem::path(reference_wav_override);
        const auto manifest = read_reference_texts(wav.parent_path() / "reference_texts.json");
        profile->transcript = profile_transcript(wav, manifest);
        assets.personas[default_persona_id]["neutral"] = std::move(profile);
    }
    const auto fallback = assets.personas.find(default_persona_id);
    if (fallback == assets.personas.end() || fallback->second.find("neutral") == fallback->second.end())
        throw std::runtime_error("default persona requires neutral.wav");
    return assets;
}

} // namespace sura_server
