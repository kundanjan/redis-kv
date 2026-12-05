#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>

#include "server.hpp"

namespace {

void usage(const char* prog) {
  std::cout << "usage: " << prog << " [--host HOST] [--port PORT] [--help]\n"
            << "  Redis-compatible KV server (RESP2, single-threaded epoll)\n"
            << "  default host: 0.0.0.0  default port: 6379\n";
}

}  // namespace

int main(int argc, char** argv) {
  kr::Server::Options opt;
  for (int i = 1; i < argc; ++i) {
    const std::string a = argv[i];
    if (a == "--help" || a == "-h") { usage(argv[0]); return 0; }
    if (a == "--port" && i + 1 < argc) { opt.port = std::atoi(argv[++i]); continue; }
    if (a == "--host" && i + 1 < argc) { opt.host = argv[++i]; continue; }
    std::cerr << "unknown option: " << a << "\n";
    usage(argv[0]);
    return 2;
  }
  if (opt.port <= 0 || opt.port > 65535) {
    std::cerr << "invalid port: " << opt.port << "\n";
    return 2;
  }
  kr::Server server;
  return server.run(opt);
}
