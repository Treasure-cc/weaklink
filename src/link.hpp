#pragma once
#include "rtp.hpp"
#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <map>
#include <random>
#include <system_error>
#include <unistd.h>

namespace wl {
class Socket {
  int fd = ::socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
  sockaddr_in addr{};
  static void fail(const char *what) {
    throw std::system_error(errno, std::generic_category(), what);
  }

public:
  Socket() {
    if (fd < 0)
      fail("socket");
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof addr;
    if (bind(fd, (sockaddr *)&addr, len) < 0 ||
        getsockname(fd, (sockaddr *)&addr, &len) < 0) {
      int err = errno;
      close(fd);
      throw std::system_error(err, std::generic_category(), "bind");
    }
  }
  Socket(const Socket &) = delete;
  Socket &operator=(const Socket &) = delete;
  ~Socket() { close(fd); }
  void peer(const Socket &s) {
    if (connect(fd, (const sockaddr *)&s.addr, sizeof addr) < 0)
      fail("connect");
  }
  void send(const Bytes &b) {
    if (::send(fd, b.data(), b.size(), 0) < 0)
      fail("send");
  }
  std::optional<Bytes> read() {
    uint8_t b[mtu + 1];
    ssize_t n = recv(fd, b, sizeof b, 0);
    if (n < 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return {};
      fail("recv");
    }
    return Bytes(b, b + n);
  }
};

struct Network {
  int kbps, baseMs, jitterMs, lossPermille;
};
class Link {
  std::mt19937 rng;
  double freeAt = 0;
  std::multimap<double, Bytes> pending;

public:
  unsigned dropped = 0, sent = 0;
  explicit Link(unsigned seed) : rng(seed) {}
  void queue(Bytes b, int now, Network net) {
    ++sent;
    double finish = std::max(freeAt, double(now)) + 8.0 * b.size() / net.kbps;
    // Bounded FIFO for serialization; random loss still uses link capacity.
    if (finish - now > 215) {
      ++dropped;
      return;
    }
    freeAt = finish;
    if (int(rng() % 1000) < net.lossPermille) {
      ++dropped;
      return;
    }
    pending.emplace(finish + net.baseMs + rng() % (net.jitterMs + 1),
                    std::move(b));
  }
  void deliver(int now, Socket &tx) {
    while (!pending.empty() && pending.begin()->first <= now) {
      tx.send(pending.begin()->second);
      pending.erase(pending.begin());
    }
  }
  bool empty() const { return pending.empty(); }
};

struct Report {
  uint32_t lossPermille, delayMs;
  bool key;
  Bytes pack() const {
    Bytes b{'W', 'L', 1, uint8_t(key)};
    put32(b, lossPermille);
    put32(b, delayMs);
    return b;
  }
  static std::optional<Report> read(const Bytes &b) {
    if (b.size() != 12 || b[0] != 'W' || b[1] != 'L' || b[2] != 1 || b[3] > 1 ||
        get32(b.data() + 4) > 1000)
      return {};
    return Report{get32(b.data() + 4), get32(b.data() + 8), bool(b[3])};
  }
};
class Controller {
  int good = 0;

public:
  int kbps = 1200;
  void update(Report r, bool fast = true) {
    if (r.delayMs >= 130 || r.lossPermille >= 80) {
      // A high loss rate together with rising packet age indicates a
      // saturated queue. Isolated losses alone should not trigger this cut.
      const bool severe = fast && r.delayMs >= 150 && r.lossPermille >= 150;
      kbps = std::max(200, kbps * (severe ? 38 : 65) / 100);
      good = 0;
    } else if (r.delayMs < 76 && r.lossPermille < 25) {
      if (++good >= 2) {
        kbps = std::min(1200, kbps + 125);
        good = 0;
      }
    } else
      good = 0;
  }
};
} // namespace wl
