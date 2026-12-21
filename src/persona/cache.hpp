#pragma once

#include "sura-server/runtime.hpp"
#include <filesystem>
#include <string>

namespace sura_server {

std::string conditioning_key(const std::string & profile_path, const std::string & talker,
                             const std::string & codec, const std::string & runtime_version,
                             int num_codebooks);
bool load_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             int expected_codebooks, VoiceConditioning & value);
void save_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             const std::string & persona_id, const std::string & profile_id,
                             const std::string & wav_path, const VoiceConditioning & value);

} // namespace sura_server
