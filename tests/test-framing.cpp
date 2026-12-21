#include "check.hpp"
#include "protocol/audio_framing.hpp"

int main() {
    const float samples[] = {-2, -1, -0.5f, 0, 0.5f, 1, 2};
    const auto frame = sura_server::make_audio_frame("id", 0x01020304, samples, 7);
    CHECK(frame.binary && frame.turn_id == "id");
    // Network byte order for header fields, little-endian for signed PCM.
    const std::vector<std::uint8_t> expected = {'S', 'U', 'R', 'A', 1,   0, 2, 1,   2,  3,   4,   'i', 'd', 0,
                                                128, 0,   128, 0,   192, 0, 0, 255, 63, 255, 127, 255, 127};
    CHECK(frame.payload == expected);
}
