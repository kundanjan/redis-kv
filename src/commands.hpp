#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "store.hpp"

namespace kr {

struct CommandEnv {
  Store* store = nullptr;
  int64_t start_ms = 0;
  int connected_clients = 0;
  uint64_t total_connections = 0;
  uint64_t total_commands = 0;
  int tcp_port = 6379;
  std::string client_addr;
};

// Execute one parsed command, appending the RESP2 reply to `out`.
// Sets `close_conn` if the connection must be closed afterwards (QUIT,
// protocol errors are handled by the caller).
void executeCommand(const CommandEnv& env, const std::vector<std::string>& args,
                    std::string& out, bool& close_conn);

}  // namespace kr
