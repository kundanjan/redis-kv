#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "resp.hpp"

using kr::ParseResult;
using kr::RespParser;

namespace {

ParseResult parse(const std::string& buf, std::vector<std::string>& args,
                  size_t& consumed, std::string& err,
                  size_t pos = 0) {
  return RespParser().parse(buf, pos, args, consumed, err);
}

}  // namespace

TEST(RespParser, SimpleCommand) {
  const std::string frame = "*2\r\n$3\r\nGET\r\n$3\r\nkey\r\n";
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  EXPECT_EQ(parse(frame, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "GET");
  EXPECT_EQ(args[1], "key");
  EXPECT_EQ(consumed, frame.size());
  EXPECT_TRUE(err.empty());
}

TEST(RespParser, EmptyBulk) {
  const std::string frame = "*2\r\n$3\r\nSET\r\n$0\r\n\r\n";
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  EXPECT_EQ(parse(frame, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "SET");
  EXPECT_EQ(args[1], "");
}

TEST(RespParser, InlineCommands) {
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;

  EXPECT_EQ(parse("PING\r\n", args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(args[0], "PING");
  EXPECT_EQ(consumed, 6u);

  EXPECT_EQ(parse("SET k v\r\n", args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 3u);
  EXPECT_EQ(args[0], "SET");
  EXPECT_EQ(args[1], "k");
  EXPECT_EQ(args[2], "v");

  // Tabs count as whitespace; CR is trimmed before the newline.
  EXPECT_EQ(parse("GET\tkey\r\n", args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "GET");
  EXPECT_EQ(args[1], "key");

  // Partial inline: no newline yet.
  EXPECT_EQ(parse("PING", args, consumed, err), ParseResult::NeedMore);
  // Empty line is a protocol error.
  EXPECT_EQ(parse("\r\n", args, consumed, err), ParseResult::Error);

  // Mixed inline commands in one buffer.
  const std::string two = "PING\r\nECHO hi\r\n";
  EXPECT_EQ(parse(two, args, consumed, err), ParseResult::Complete);
  EXPECT_EQ(args[0], "PING");
  EXPECT_EQ(parse(two, args, consumed, err, consumed), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "ECHO");
  EXPECT_EQ(args[1], "hi");
}

TEST(RespParser, EmptyArray) {
  const std::string frame = "*0\r\n";
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  EXPECT_EQ(parse(frame, args, consumed, err), ParseResult::Complete);
  EXPECT_TRUE(args.empty());
}

TEST(RespParser, PartialReads_everyPrefix) {
  const std::string frame = "*3\r\n$5\r\nLPUSH\r\n$3\r\nmyl\r\n$3\r\nfoo\r\n";
  for (size_t cut = 0; cut < frame.size(); ++cut) {
    std::vector<std::string> args;
    size_t consumed = 0;
    std::string err;
    EXPECT_EQ(parse(frame.substr(0, cut), args, consumed, err), ParseResult::NeedMore)
        << "cut at " << cut;
  }
}

TEST(RespParser, PipelinedCommands) {
  const std::string cmd1 = "*2\r\n$3\r\nGET\r\n$1\r\na\r\n";
  const std::string cmd2 = "*3\r\n$3\r\nSET\r\n$1\r\nb\r\n$1\r\n1\r\n";
  const std::string cmd3 = "*1\r\n$4\r\nPING\r\n";
  const std::string all = cmd1 + cmd2 + cmd3;

  RespParser p;
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  size_t pos = 0;

  EXPECT_EQ(p.parse(all, pos, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "GET");
  pos += consumed;

  EXPECT_EQ(p.parse(all, pos, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 3u);
  EXPECT_EQ(args[0], "SET");
  pos += consumed;

  EXPECT_EQ(p.parse(all, pos, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 1u);
  EXPECT_EQ(args[0], "PING");
  pos += consumed;

  EXPECT_EQ(pos, all.size());
}

TEST(RespParser, SplitAtEveryByte) {
  const std::string frame = "*2\r\n$3\r\nGET\r\n$5\r\nhello\r\n";
  for (size_t cut = 1; cut < frame.size(); ++cut) {
    std::vector<std::string> args;
    size_t consumed = 0;
    std::string err;
    EXPECT_EQ(parse(frame, args, consumed, err, 0), ParseResult::Complete);
    EXPECT_EQ(consumed, frame.size());
  }
}

TEST(RespParser, RejectsFragments) {
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;

  // "PING\r\n" is now a valid inline command, not a fragment.
  EXPECT_EQ(parse("PING\r\n", args, consumed, err), ParseResult::Complete);
  EXPECT_EQ(parse("*", args, consumed, err), ParseResult::NeedMore);
  EXPECT_EQ(parse("*x\r\n", args, consumed, err), ParseResult::Error);
  EXPECT_EQ(parse("*-1\r\n", args, consumed, err), ParseResult::Error);
  EXPECT_EQ(parse("*1\r\n$abc\r\n", args, consumed, err), ParseResult::Error);
  EXPECT_EQ(parse("*2\r\n$3\r\nGET\r\n", args, consumed, err), ParseResult::NeedMore);
  EXPECT_EQ(parse("*2\r\n$3\r\nGET\r\n$3\r\nkey", args, consumed, err), ParseResult::NeedMore);
  EXPECT_EQ(parse("*1\r\n$-1\r\n", args, consumed, err), ParseResult::Error);
  // Only 5 of 6 expected bytes ("$4\r\nGET\r\n") are present: still incomplete.
  EXPECT_EQ(parse("*1\r\n$4\r\nGET\r\n", args, consumed, err), ParseResult::NeedMore);
  // Bulk terminator is wrong: data is fully buffered, so this must be an error.
  EXPECT_EQ(parse("*1\r\n$3\r\nGET\rX", args, consumed, err), ParseResult::Error);
  EXPECT_EQ(parse("*1\r\n$3\r\nGET\rQ", args, consumed, err), ParseResult::Error);
}

TEST(RespParser, HugeBulkRoundtrip) {
  const size_t n = 8u * 1024 * 1024;  // 8 MB
  std::string value(n, 'x');
  std::string frame = "*2\r\n$3\r\nSET\r\n$" + std::to_string(n) + "\r\n" + value + "\r\n";
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  EXPECT_EQ(parse(frame, args, consumed, err), ParseResult::Complete);
  ASSERT_EQ(args.size(), 2u);
  EXPECT_EQ(args[0], "SET");
  EXPECT_EQ(args[1].size(), n);
  EXPECT_EQ(args[1], value);
  EXPECT_EQ(consumed, frame.size());
}

TEST(RespParser, OversizedBulkRejected) {
  std::string frame = "*1\r\n$" + std::to_string(RespParser::kMaxBulk + 1) + "\r\n";
  std::vector<std::string> args;
  size_t consumed = 0;
  std::string err;
  EXPECT_EQ(parse(frame, args, consumed, err), ParseResult::Error);
}
