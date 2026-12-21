#pragma once

#include "server/state.hpp"

namespace sura_server {

std::shared_ptr<SharedServer> initialize_server(const ServerConfig & config);

} // namespace sura_server
