#pragma once

#include "server/state.hpp"
#include <boost/json.hpp>

namespace sura_server {

boost::json::object catalog_document(const SharedServer & server);
boost::json::object info_document(const SharedServer & server);
boost::json::object discovery_document(const SharedServer & server);
boost::json::object models_document(const SharedServer & server);
boost::json::object cache_status_document(const SharedServer & server);
bool start_cache_refresh(SharedServer & server, std::string & job_id);

} // namespace sura_server
