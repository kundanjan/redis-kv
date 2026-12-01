#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace kr {

enum class ParseResult { NeedMore, Complete, Error };

// Incremental RESP2 (multibulk request) parser.
//
// It is fed the raw bytes a connection has received so far and parses one
// command at a time from a given offset, which makes both partial reads
// (NeedMore) and pipelining (call again from the new offset) natural.
class RespParser {
 public:
  // Attempt to parse one command starting at `pos` inside `buf`.
  //   Complete -> out_args filled, `consumed` = bytes taken by this command.
  //   NeedMore -> not enough bytes yet (out_args empty, consumed == 0).
  //   Error    -> protocol violation; `err` holds a human-readable reason.
  ParseResult parse(const std::string& buf, size_t pos,
                    std::vector<std::string>& out_args,
                    size_t& consumed, std::string& err);

  static constexpr size_t kMaxBulk = 64u * 1024 * 1024;   // 64 MB per value
  static constexpr size_t kMaxArgs = 1024u * 1024;         // cap on arguments
 private:
};

}  // namespace kr
