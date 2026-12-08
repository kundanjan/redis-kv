#include "server.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <iostream>
#include <netinet/in.h>
#include <signal.h>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace kr {

namespace {
constexpr size_t kReadChunk = 16384;
constexpr size_t kMaxInbuf = 64u * 1024 * 1024;   // drop abusive clients
constexpr size_t kMaxOutbuf = 512u * 1024 * 1024; // client output buffer limit
constexpr int kEventMax = 1024;
constexpr int kSweepEveryMs = 25;
constexpr int kSweepBudgetUs = 500;               // active expiry budget/tick
constexpr size_t kSweepChecksPerTick = 256;       // max slots inspected per tick
constexpr int kListenBacklog = 1024;

volatile sig_atomic_t g_stop = 0;
void onSignal(int) { g_stop = 1; }

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
int64_t nowUs() {
  return std::chrono::duration_cast<std::chrono::microseconds>(
             std::chrono::steady_clock::now().time_since_epoch())
      .count();
}
void logLine(const std::string& msg) {
  std::cout << "[" << nowMs() << "] " << msg << std::endl;
}
}  // namespace

int Server::createListener(const Options& opt) {
  int fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  if (fd < 0) { logLine("socket() failed: " + std::string(std::strerror(errno))); return -1; }
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons(uint16_t(opt.port));
  if (::inet_pton(AF_INET, opt.host.c_str(), &addr.sin_addr) != 1) {
    logLine("bad listen address: " + opt.host);
    ::close(fd);
    return -1;
  }
  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof addr) < 0) {
    logLine("bind() failed: " + std::string(std::strerror(errno)));
    ::close(fd);
    return -1;
  }
  if (::listen(fd, opt.backlog) < 0) {
    logLine("listen() failed: " + std::string(std::strerror(errno)));
    ::close(fd);
    return -1;
  }
  return fd;
}

int Server::run(const Options& opt) {
  signal(SIGPIPE, SIG_IGN);
  signal(SIGINT, onSignal);
  signal(SIGTERM, onSignal);
  g_stop = 0;

  listener_ = createListener(opt);
  if (listener_ < 0) return 1;
  epfd_ = epoll_create1(EPOLL_CLOEXEC);
  if (epfd_ < 0) { logLine("epoll_create1 failed"); ::close(listener_); return 1; }

  epoll_event ev{};
  ev.events = EPOLLIN;
  ev.data.ptr = this;
  epoll_ctl(epfd_, EPOLL_CTL_ADD, listener_, &ev);

  start_ms_ = Store::realNowMs();
  env_.store = &store_;
  env_.start_ms = start_ms_;
  env_.tcp_port = opt.port;

  logLine("kredis-server listening on " + opt.host + ":" + std::to_string(opt.port));

  int64_t next_sweep = nowMs() + kSweepEveryMs;
  std::vector<epoll_event> events(kEventMax);

  while (!g_stop) {
    int timeout = int(std::max<int64_t>(1, next_sweep - nowMs()));
    int n = epoll_wait(epfd_, events.data(), int(events.size()), timeout);
    if (n < 0) {
      if (errno == EINTR) continue;
      logLine("epoll_wait failed: " + std::string(std::strerror(errno)));
      break;
    }
    for (int i = 0; i < n; ++i) {
      void* ptr = events[i].data.ptr;
      if (ptr == this) {
        if (events[i].events & EPOLLIN) acceptLoop();
        continue;
      }
      Conn* c = static_cast<Conn*>(ptr);
      const uint32_t evs = events[i].events;
      if (evs & (EPOLLERR | EPOLLHUP)) { closeConn(c); continue; }
      bool alive = true;
      if (evs & EPOLLIN) alive = readConn(c);
      if (alive && (evs & EPOLLOUT)) alive = tryFlush(c);
    }
    if (nowMs() >= next_sweep) {
      activeSweep();
      next_sweep = nowMs() + kSweepEveryMs;
    }
  }

  logLine("shutting down");
  std::vector<int> fds;
  fds.reserve(conns_.size());
  for (auto& [fd, c] : conns_) fds.push_back(fd);
  for (int fd : fds) closeConn(conns_[fd]);
  ::close(listener_);
  ::close(epfd_);
  return 0;
}

int Server::acceptLoop() {
  for (;;) {
    sockaddr_in addr{};
    socklen_t alen = sizeof addr;
    int fd = ::accept4(listener_, reinterpret_cast<sockaddr*>(&addr), &alen,
                       SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK) break;
      if (errno == EINTR) continue;
      logLine("accept4 failed: " + std::string(std::strerror(errno)));
      break;
    }
    auto* c = new Conn();
    c->fd = fd;
    char buf[INET_ADDRSTRLEN];
    c->addr = inet_ntop(AF_INET, &addr.sin_addr, buf, sizeof buf);

    epoll_event ev{};
    ev.events = EPOLLIN;
    ev.data.ptr = c;
    if (epoll_ctl(epfd_, EPOLL_CTL_ADD, fd, &ev) != 0) {
      logLine("epoll_ctl ADD failed: " + std::string(std::strerror(errno)));
      delete c;
      ::close(fd);
      continue;
    }
    conns_[fd] = c;
    ++env_.total_connections;
  }
  return 0;
}

bool Server::readConn(Conn* c) {
  char chunk[kReadChunk];
  for (;;) {
    ssize_t r = ::recv(c->fd, chunk, sizeof chunk, 0);
    if (r > 0) {
      c->inbuf.append(chunk, size_t(r));
      if (c->inbuf.size() > kMaxInbuf) {
        c->outbuf += "-ERR Protocol error: request too large\r\n";
        c->dead = true;
        break;
      }
    } else if (r == 0) {
      closeConn(c);
      return false;
    } else {
      const int e = errno;
      if (e == EAGAIN || e == EWOULDBLOCK) break;
      if (e == EINTR) continue;
      closeConn(c);
      return false;
    }
  }
  processInput(c);
  // Flush replies (including protocol-error responses) even if the connection
  // is marked for closing, so the client sees the error before we drop it.
  if (!tryFlush(c)) return false;
  if (c->dead) {
    closeConn(c);
    return false;
  }
  return true;
}

void Server::processInput(Conn* c) {
  size_t pos = 0;
  while (pos < c->inbuf.size()) {
    std::vector<std::string> args;
    size_t consumed = 0;
    std::string err;
    const ParseResult pr = parser_.parse(c->inbuf, pos, args, consumed, err);
    if (pr == ParseResult::Complete) {
      bool close_conn = false;
      executeCommand(env_, args, c->outbuf, close_conn);
      ++env_.total_commands;
      pos += consumed;  // advance past the completed command
      if (c->outbuf.size() > kMaxOutbuf) {
        // Client is consuming replies slower than we produce them; drop it
        // rather than let memory grow without bound (Redis does the same via
        // client-output-buffer-limit).
        c->outbuf = "-ERR client output buffer limit exceeded\r\n";
        c->dead = true;
        break;
      }
      if (close_conn) { c->dead = true; break; }
    } else if (pr == ParseResult::Error) {
      c->outbuf += "-ERR Protocol error: " + err + "\r\n";
      c->dead = true;
      break;
    } else {
      break;  // NeedMore
    }
  }
  if (pos > 0) c->inbuf.erase(0, pos);
}

void Server::setEvents(Conn* c, bool wantOut) {
  epoll_event ev{};
  ev.events = EPOLLIN | (wantOut ? uint32_t(EPOLLOUT) : uint32_t(0));
  ev.data.ptr = c;
  epoll_ctl(epfd_, EPOLL_CTL_MOD, c->fd, &ev);
}

bool Server::tryFlush(Conn* c) {
  while (!c->outbuf.empty()) {
    ssize_t n = ::send(c->fd, c->outbuf.data(), c->outbuf.size(), MSG_NOSIGNAL);
    if (n > 0) {
      c->outbuf.erase(0, size_t(n));
      continue;
    }
    if (n < 0) {
      const int e = errno;
      if (e == EINTR) continue;
      if (e == EAGAIN || e == EWOULDBLOCK) {
        if (!c->want_out) { c->want_out = true; setEvents(c, true); }
        return true;
      }
    }
    closeConn(c);
    return false;
  }
  if (c->want_out) { c->want_out = false; setEvents(c, false); }
  return true;
}

void Server::activeSweep() {
  // Nothing carries a TTL: skip entirely (the benchmark / normal workload
  // pays zero cost for active expiry).
  if (store_.expires() == 0) return;
  const int64_t deadline = nowUs() + kSweepBudgetUs;
  ++env_.store->stats().active_sweeps;
  while (nowUs() < deadline) {
    std::string victim;
    if (store_.sweepStep(kSweepChecksPerTick, &victim) < 0) return;  // pass done
  }
}

void Server::closeConn(Conn* c) {
  if (!c) return;
  epoll_ctl(epfd_, EPOLL_CTL_DEL, c->fd, nullptr);
  conns_.erase(c->fd);
  ::close(c->fd);
  delete c;
}

}  // namespace kr
