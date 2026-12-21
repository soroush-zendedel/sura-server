#include "audio/wav.hpp"
#include "check.hpp"
#include "persona/cache.hpp"
#include "persona/catalog.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>

using namespace sura_server;
namespace fs = std::filesystem;

namespace {
struct Fixture {
    fs::path root;
    Fixture() {
        auto pattern = (fs::temp_directory_path() / "sura-assets-XXXXXX").string();
        if (!mkdtemp(pattern.data()))
            throw std::runtime_error("cannot create test directory");
        root = pattern;
    }
    ~Fixture() {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }
};
} // namespace

int main(int argc, char **argv) {
    CHECK(argc == 2);
    Fixture fixture;
    const auto catalog = fixture.root / "personas";
    const auto profile = catalog / "default";
    fs::create_directories(profile);
    const auto wav = profile / "neutral.wav";
    fs::copy_file(argv[1], wav);
    std::ofstream(catalog / "catalog.json") << R"({"emotion_ids":["neutral"]})";
    std::ofstream(profile / "neutral.txt") << "fallback";
    auto assets = discover_persona_assets(catalog, "default", "");
    const auto voice = assets.personas.at("default").at("neutral");
    CHECK(!voice->audio.empty());
    CHECK(voice->transcript == "fallback");
    std::ofstream(profile / "reference_texts.json") << R"({"neutral":"preferred"})";
    assets = discover_persona_assets(catalog, "default", "");
    CHECK(assets.personas.at("default").at("neutral")->transcript == "preferred");

    const auto cache = fixture.root / "cache";
    const auto key = conditioning_key(wav, wav, wav, "test", 2);
    CHECK(key != conditioning_key(wav, wav, wav, "test", 4));
    VoiceConditioning value;
    CHECK(!load_conditioning_cache(cache, key, 2, value));
    VoiceConditioning original{std::vector<float>(1024, 0.125f), {0, 2047, 42, 1024}, 2, 2};
    save_conditioning_cache(cache, key, "default", "neutral", wav, original);
    CHECK(load_conditioning_cache(cache, key, 2, value));
    CHECK(value.frames == 2 && value.codebooks == 2);
    CHECK(value.codes == original.codes);
    CHECK(value.speaker_embedding == original.speaker_embedding);
    CHECK(!load_conditioning_cache(cache, key, 3, value));
    fs::resize_file(cache / (key + ".rvq"), 1);
    CHECK(!load_conditioning_cache(cache, key, 2, value));
    original.speaker_embedding.front() = std::numeric_limits<float>::quiet_NaN();
    save_conditioning_cache(cache, key, "default", "neutral", wav, original);
    CHECK(!load_conditioning_cache(cache, key, 2, value));

    fs::resize_file(wav, 22);
    try {
        read_reference_wav(wav);
        CHECK(false);
    } catch (const std::runtime_error & error) {
        CHECK(std::string(error.what()).find("RIFF") != std::string::npos);
    }
}
