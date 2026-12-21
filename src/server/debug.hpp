#pragma once

#include "server/state.hpp"
#include <boost/json.hpp>

namespace sura_server {

void debug_begin_turn(SharedServer & server, const std::string & turn_id,
                      const std::string & persona_id, const std::string & emotion_id,
                      const std::string & effective_persona_id,
                      const std::string & effective_emotion_id);
void debug_add_text(SharedServer & server, const std::string & turn_id, const std::string & text);
void debug_set_phase(SharedServer & server, const std::string & turn_id, const std::string & phase);
void debug_change_profile(SharedServer & server, const std::string & turn_id,
                          const std::string & persona_id, const std::string & emotion_id);
void debug_set_segment(SharedServer & server, const std::string & turn_id, const std::string & segment);
void debug_add_audio(SharedServer & server, const std::string & turn_id, int sample_count);
void debug_finish_turn(SharedServer & server, const std::string & turn_id, const std::string & phase);
void debug_add_observer(SharedServer & server);
void debug_remove_observer(SharedServer & server);
boost::json::object debug_snapshot(SharedServer & server, std::size_t & text_cursor);

} // namespace sura_server
