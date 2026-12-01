#pragma once

#include <cstdint>
#include <limits>
#include <string>

namespace kr {

// Strictly parse an optionally-signed decimal integer. Rejects empty strings,
// junk characters and anything outside the int64 range. This mirrors how Redis
// validates integers for INCR / EXPIRE / SET EX etc. (no leading/trailing
// whitespace is tolerated).
inline bool parseInt64Strict(const std::string& s, int64_t& out) {
  if (s.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (s[0] == '-') { neg = true; i = 1; }
  else if (s[0] == '+') { i = 1; }
  if (i == s.size()) return false;

  constexpr uint64_t kMinMag = uint64_t(1) << 63;  // |-INT64_MIN|
  const uint64_t lim = neg ? kMinMag : uint64_t(std::numeric_limits<int64_t>::max());
  uint64_t v = 0;
  for (; i < s.size(); ++i) {
    const char c = s[i];
    if (c < '0' || c > '9') return false;
    const uint64_t d = uint64_t(c - '0');
    if (v > (lim - d) / 10) return false;  // would overflow
    v = v * 10 + d;
  }
  if (!neg) { out = int64_t(v); return true; }
  if (v == kMinMag) { out = std::numeric_limits<int64_t>::min(); return true; }
  out = -int64_t(v);
  return true;
}

}  // namespace kr
