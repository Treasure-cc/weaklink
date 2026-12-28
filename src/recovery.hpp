#pragma once
#include "rtp.hpp"
#include <algorithm>
#include <array>

namespace wl {
// Local feedback format: WL, version 2, count, frame id, RTP sequence list.
// One request per blocked frame. A large hole is cheaper to repair via IDR.
struct Nack {
  static constexpr size_t limit = 3;
  uint32_t id;
  std::vector<uint16_t> seq;

  Bytes pack() const {
    Bytes b{'W', 'L', 2, uint8_t(seq.size())};
    put32(b, id);
    for (auto s : seq)
      put16(b, s);
    return b;
  }

  static std::optional<Nack> read(const Bytes &b) {
    if (b.size() < 10 || b[0] != 'W' || b[1] != 'L' || b[2] != 2 || !b[3] ||
        b[3] > limit || b.size() != 8u + 2u * b[3])
      return {};
    Nack n{get32(b.data() + 4), {}};
    for (size_t i = 8; i < b.size(); i += 2) {
      auto s = get16(b.data() + i);
      if (std::find(n.seq.begin(), n.seq.end(), s) != n.seq.end())
        return {};
      n.seq.push_back(s);
    }
    return n;
  }
  static std::optional<Nack> missing(uint32_t expected, uint16_t first,
                                     uint32_t front, const Frame &f) {
    Nack n{expected, {}};
    if (front == expected) {
      if (f.complete() || f.parts.size() - f.got > limit)
        return {};
      for (size_t i = 0; i < f.parts.size(); ++i)
        if (f.parts[i].empty())
          n.seq.push_back(uint16_t(f.first + i));
    } else if (front == expected + 1) {
      // Infer the sequence range for a completely missing single frame.
      uint16_t count = uint16_t(f.first - first);
      if (!count || count > limit)
        return {};
      for (unsigned i = 0; i < count; ++i)
        n.seq.push_back(uint16_t(first + i));
    } else
      return {};
    return n;
  }
};

class PacketHistory {
  // A packet may be replayed at most once. Check both the frame and the
  // 16-bit sequence number before touching a slot that might have wrapped.
  std::array<Bytes, 512> slots;

public:
  void remember(const Bytes &packet) {
    if (packet.size() > header && packet.size() <= mtu)
      slots[get16(packet.data() + 2) % slots.size()] = packet;
  }
  std::optional<Bytes> take(uint32_t id, uint16_t seq, uint32_t now) {
    auto &b = slots[seq % slots.size()];
    if (b.empty() || get16(b.data() + 2) != seq || get32(b.data() + 16) != id ||
        now - get32(b.data() + 20) >= 200)
      return {};
    Bytes copy;
    copy.swap(b);
    return copy;
  }
};
} // namespace wl
