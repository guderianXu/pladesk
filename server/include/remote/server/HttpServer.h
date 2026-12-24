#pragma once

#include "remote/server/ApiService.h"
#include "remote/server/Config.h"

namespace remote::server {

class HttpServer {
  public:
    HttpServer(Config config, ApiService &api);
    int run();

  private:
    Config m_config;
    ApiService &m_api;
};

} // namespace remote::server
