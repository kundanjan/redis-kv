#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>

#include "commands.hpp"
#include "resp.hpp"
#include "store.hpp"

namespace kr {

// Single-threaded, epoll-driven TCP server. All sockets are non-blocking;
// per-connection read/write buffers carry partial input and pending replies,
// with EPOLLOUT registered only while a connection has data to send.
class Server {
 public:
  struct Options {
    std::string host = "0.0.0.0";
    int port = 6379;
    int backlog = 1024;
  };

  int run(const Options& opt);

 private:
  struct Conn {
    int fd = -1;
    std::string inbuf;
    std::string outbuf;
    bool want_out = false;   // EPOLLOUT currently registered
    bool dead = false;       // close after flushing
    std::string addr;
  };

  int createListener(const Options& opt);
  int acceptLoop();
  bool readConn(Conn* c);   // returns false if c was closed/freed
  void processInput(Conn* c);
  bool tryFlush(Conn* c);   // returns false if c was closed/freed
  void setEvents(Conn* c, bool wantOut);
  void closeConn(Conn* c);
  void activeSweep();

  int listener_ = -1;
  int epfd_ = -1;
  bool stop_ = false;
  int64_t start_ms_ = 0;
  std::unordered_map<int, Conn*> conns_;
  RespParser parser_;
  Store store_;
  CommandEnv env_;
};

}  // namespace kr
