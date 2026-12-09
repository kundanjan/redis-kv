#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "resp.hpp"

// libFuzzer harness for the RESP parser. Feed arbitrary bytes; the parser must
// never crash (ASan/UBSan catch any UB), must only ever return NeedMore,
// Complete, or Error, and consumed must stay in bounds.
//
// Build:
//   g++ -std=c++17 -fsanitize=fuzzer,address,undefined \
//       -Isrc src/resp.cpp tests/fuzz_resp.cpp -o fuzz_resp
// Run:
//   ./fuzz_resp -max_len=65536 -timeout=5 -runs=1000000

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  kr::RespParser parser;
  const std::string buf(reinterpret_cast<const char*>(data), size);

  size_t pos = 0;
  while (pos < buf.size()) {
    std::vector<std::string> args;
    size_t consumed = 0;
    std::string err;
    const kr::ParseResult r = parser.parse(buf, pos, args, consumed, err);
    if (r == kr::ParseResult::Complete) {
      if (consumed == 0 || consumed > buf.size() - pos) return 1;  // invariant
      pos += consumed;
    } else {
      break;  // NeedMore or Error: stop for this input
    }
  }
  return 0;
}
