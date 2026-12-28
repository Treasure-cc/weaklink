#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace wl {
using Bytes = std::vector<uint8_t>;
constexpr size_t mtu = 1200, header = 28;
void put16(Bytes &b, uint16_t x);
void put32(Bytes &b, uint32_t x);
uint16_t get16(const uint8_t *p);
uint32_t get32(const uint8_t *p);
struct Part {
  uint32_t id, sent;
  uint16_t first, index, count;
  Bytes data;
};
std::vector<Bytes> packetize(const Bytes &annex, uint32_t id, uint32_t sent,
                             uint16_t &seq);
std::optional<Part> parse(const Bytes &bytes);
struct Frame {
  uint32_t sent;
  uint16_t first;
  size_t got = 0;
  std::vector<Bytes> parts;
  explicit Frame(const Part &p)
      : sent(p.sent), first(p.first), parts(p.count) {}
  bool add(Part p);
  bool complete() const { return got == parts.size(); }
  Bytes assemble() const;
};
} // namespace wl
