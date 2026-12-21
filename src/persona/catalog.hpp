#pragma once

#include "sura-server/runtime.hpp"
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace sura_server {

struct VoiceProfile {
    std::string wav_path;
    std::string persona_id;
    std::string profile_id;
    std::vector<float> audio;
    std::string transcript;
    VoiceConditioning conditioning;
};

using PersonaMap = std::map<std::string,
    std::map<std::string, std::shared_ptr<VoiceProfile>>>;

struct PersonaAssets {
    PersonaMap personas;
    std::set<std::string> emotion_catalog;
};

PersonaAssets discover_persona_assets(const std::filesystem::path & root,
                                      const std::string & default_persona_id,
                                      const std::string & reference_wav_override);

} // namespace sura_server
