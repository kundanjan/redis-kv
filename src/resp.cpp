#include "resp.hpp"

#include "util.hpp"

namespace kr {

ParseResult RespParser::parse(const std::string& buf, size_t pos,
                              std::vector<std::string>& out_args,
                              size_t& consumed, std::string& err) {
  out_args.clear();
  consumed = 0;
  if (pos >= buf.size()) return ParseResult::NeedMore;

  size_t i = pos;
  if (buf[i] != '*') {
    err = "expected '*', got '" + std::string(1, buf[i]) + "'";
    return ParseResult::Error;
  }
  ++i;

  // Array length: `*<n>\r\n`.
  size_t crlf = buf.find("\r\n", i);
  if (crlf == std::string::npos) return ParseResult::NeedMore;
  if (crlf + 1 >= buf.size()) return ParseResult::NeedMore;
  if (buf[crlf + 1] != '\n') {
    err = "expected CRLF after multibulk length";
    return ParseResult::Error;
  }
  int64_t nargs = 0;
  if (!parseInt64Strict(buf.substr(i, crlf - i), nargs)) {
    err = "invalid multibulk length";
    return ParseResult::Error;
  }
  i = crlf + 2;

  if (nargs < 0) { err = "invalid multibulk length"; return ParseResult::Error; }
  if (nargs > static_cast<int64_t>(kMaxArgs)) {
    err = "multibulk length out of range";
    return ParseResult::Error;
  }
  out_args.reserve(static_cast<size_t>(nargs));

  for (int64_t a = 0; a < nargs; ++a) {
    if (i >= buf.size()) return ParseResult::NeedMore;
    if (buf[i] != '$') {
      err = "expected '$', got '" + std::string(1, buf[i]) + "'";
      return ParseResult::Error;
    }
    ++i;

    // Bulk length: `$<len>\r\n`.
    size_t crlf2 = buf.find("\r\n", i);
    if (crlf2 == std::string::npos) return ParseResult::NeedMore;
    if (crlf2 + 1 >= buf.size()) return ParseResult::NeedMore;
    if (buf[crlf2 + 1] != '\n') {
      err = "expected CRLF after bulk length";
      return ParseResult::Error;
    }
    int64_t blen = 0;
    if (!parseInt64Strict(buf.substr(i, crlf2 - i), blen)) {
      err = "invalid bulk length";
      return ParseResult::Error;
    }
    i = crlf2 + 2;

    if (blen < 0 || blen > static_cast<int64_t>(kMaxBulk)) {
      err = "invalid bulk length";
      return ParseResult::Error;
    }
    const size_t need = static_cast<size_t>(blen) + 2;  // data + CRLF
    if (i + need > buf.size()) return ParseResult::NeedMore;
    if (buf[i + blen] != '\r' || buf[i + blen + 1] != '\n') {
      err = "expected CRLF after bulk data";
      return ParseResult::Error;
    }
    out_args.emplace_back(buf, i, static_cast<size_t>(blen));
    i += need;
  }

  consumed = i - pos;
  return ParseResult::Complete;
}

}  // namespace kr
