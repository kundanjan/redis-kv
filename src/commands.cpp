#include "commands.hpp"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <unordered_map>

#include "util.hpp"

namespace kr {

namespace {

void replySimple(std::string& out, const std::string& s) {
  out += '+'; out += s; out += "\r\n";
}
void replyError(std::string& out, const std::string& msg) {
  out += "-ERR "; out += msg; out += "\r\n";
}
void replyInt(std::string& out, int64_t n) {
  out += ':'; out += std::to_string(n); out += "\r\n";
}
void replyBulk(std::string& out, const std::string& s) {
  out += '$'; out += std::to_string(s.size()); out += "\r\n";
  out += s; out += "\r\n";
}
void replyNullBulk(std::string& out) { out += "$-1\r\n"; }
void replyEmptyArray(std::string& out) { out += "*0\r\n"; }

std::string lower(const std::string& s) {
  std::string r = s;
  for (char& c : r) c = char(std::tolower(static_cast<unsigned char>(c)));
  return r;
}

bool getOneInt(const std::vector<std::string>& args, size_t idx, int64_t& out) {
  if (idx >= args.size()) return false;
  return parseInt64Strict(args[idx], out);
}

std::string errWrongArgs(const std::string& cmd) {
  return "wrong number of arguments for '" + cmd + "' command";
}

struct InfoBuilder {
  std::string text;
  void section(const char* name) {
    text += "# " + std::string(name) + "\r\n";
  }
  void line(const char* k, const std::string& v) {
    text += std::string(k) + ":" + v + "\r\n";
  }
};

std::string humanBytes(size_t bytes) {
  char buf[64];
  if (bytes < 1024) std::snprintf(buf, sizeof buf, "%zuB", bytes);
  else if (bytes < 1024 * 1024) std::snprintf(buf, sizeof buf, "%.2fK", bytes / 1024.0);
  else std::snprintf(buf, sizeof buf, "%.2fM", bytes / (1024.0 * 1024.0));
  return buf;
}

void cmdInfo(const CommandEnv& env, std::string& out) {
  InfoBuilder b;
  b.section("Server");
  b.line("redis_version", "0.1.0");
  b.line("kredis_version", "0.1.0");
  b.line("tcp_port", std::to_string(env.tcp_port));
  b.line("uptime_in_seconds", std::to_string((Store::realNowMs() - env.start_ms) / 1000));
  b.section("Clients");
  b.line("connected_clients", std::to_string(env.connected_clients));
  b.section("Stats");
  b.line("total_connections_received", std::to_string(env.total_connections));
  b.line("total_commands_processed", std::to_string(env.total_commands));
  b.line("keyspace_hits", std::to_string(env.store->stats().keyspace_hits));
  b.line("keyspace_misses", std::to_string(env.store->stats().keyspace_misses));
  b.line("expired_keys", std::to_string(env.store->stats().expired_keys));
  b.line("active_sweeps", std::to_string(env.store->stats().active_sweeps));
  b.section("Memory");
  const size_t mem = env.store->memoryEstimate();
  b.line("used_memory", std::to_string(mem));
  b.line("used_memory_human", humanBytes(mem));
  b.section("Keyspace");
  b.line("db0", "keys=" + std::to_string(env.store->size()) +
                  ",expires=" + std::to_string(env.store->expires()));
  replyBulk(out, b.text);
}

}  // namespace

void executeCommand(const CommandEnv& env, const std::vector<std::string>& args,
                    std::string& out, bool& close_conn) {
  if (args.empty()) return;  // defensive; parser never yields an empty command
  const std::string cmd = lower(args[0]);
  const size_t argc = args.size();
  Store& db = *env.store;

  if (cmd == "ping") {
    if (argc == 1) replySimple(out, "PONG");
    else if (argc == 2) replyBulk(out, args[1]);
    else replyError(out, errWrongArgs("ping"));
  } else if (cmd == "echo") {
    if (argc != 2) replyError(out, errWrongArgs("echo"));
    else replyBulk(out, args[1]);
  } else if (cmd == "set") {
    if (argc != 3 && argc != 5) {
      replyError(out, errWrongArgs("set"));
      return;
    }
    Store::Entry e;
    e.value = args[2];
    if (argc == 5) {
      const std::string opt = lower(args[3]);
      int64_t n = 0;
      if (!getOneInt(args, 4, n) || n <= 0) {
        replyError(out, "invalid expire time in 'set' command");
        return;
      }
      if (opt == "ex") e.expiresAtMs = Store::realNowMs() + n * 1000;
      else if (opt == "px") e.expiresAtMs = Store::realNowMs() + n;
      else { replyError(out, "syntax error"); return; }
    }
    db.set(args[1], std::move(e));
    replySimple(out, "OK");
  } else if (cmd == "get") {
    if (argc != 2) { replyError(out, errWrongArgs("get")); return; }
    Store::Entry e;
    if (db.get(args[1], &e)) replyBulk(out, e.value);
    else replyNullBulk(out);
  } else if (cmd == "del") {
    if (argc < 2) { replyError(out, errWrongArgs("del")); return; }
    replyInt(out, int64_t(db.del(std::vector<std::string>(args.begin() + 1, args.end()))));
  } else if (cmd == "exists") {
    if (argc < 2) { replyError(out, errWrongArgs("exists")); return; }
    replyInt(out, int64_t(db.exists(std::vector<std::string>(args.begin() + 1, args.end()))));
  } else if (cmd == "expire") {
    if (argc != 3) { replyError(out, errWrongArgs("expire")); return; }
    int64_t secs = 0;
    if (!getOneInt(args, 2, secs)) { replyError(out, "value is not an integer or out of range"); return; }
    replyInt(out, db.expire(args[1], secs) ? 1 : 0);
  } else if (cmd == "ttl") {
    if (argc != 2) { replyError(out, errWrongArgs("ttl")); return; }
    replyInt(out, db.ttl(args[1]));
  } else if (cmd == "incr" || cmd == "decr") {
    if (argc != 2) { replyError(out, errWrongArgs(cmd)); return; }
    int64_t result = 0;
    switch (db.incrby(args[1], cmd == "incr" ? 1 : -1, &result)) {
      case Store::IncrStatus::Ok: replyInt(out, result); break;
      case Store::IncrStatus::NotInteger: replyError(out, "value is not an integer or out of range"); break;
      case Store::IncrStatus::Overflow: replyError(out, "increment or decrement would overflow"); break;
    }
  } else if (cmd == "command") {
    // Stub for redis-cli / redis-benchmark startup probes.
    replyEmptyArray(out);
  } else if (cmd == "config") {
    if (argc >= 2 && lower(args[1]) == "get") replyEmptyArray(out);
    else if (argc >= 2 && lower(args[1]) == "set") replySimple(out, "OK");
    else replyError(out, "unknown subcommand or wrong number of arguments for 'config'");
  } else if (cmd == "client") {
    if (argc < 2) { replyError(out, errWrongArgs("client")); return; }
    const std::string sub = lower(args[1]);
    if (sub == "setinfo") replySimple(out, "OK");
    else if (sub == "setname") replySimple(out, "OK");
    else if (sub == "getname") replyBulk(out, "");
    else replyError(out, "unknown subcommand for 'client'");
  } else if (cmd == "quit") {
    replySimple(out, "OK");
    close_conn = true;
  } else if (cmd == "info") {
    cmdInfo(env, out);
  } else if (cmd == "dbsize") {
    if (argc != 1) { replyError(out, errWrongArgs("dbsize")); return; }
    replyInt(out, int64_t(db.size()));
  } else if (cmd == "flushall" || cmd == "flushdb") {
    db.flushAll();
    replySimple(out, "OK");
  } else {
    // Match Redis' phrasing closely enough for clients to recognize it.
    std::string msg = "unknown command '" + args[0] + "'";
    if (argc > 1) {
      msg += ", with args beginning with: ";
      for (size_t i = 1; i < argc && i <= 4; ++i) {
        if (i > 1) msg += ", ";
        msg += "`" + args[i] + "`";
      }
      msg += ", ";
    }
    replyError(out, msg);
  }
}

}  // namespace kr
