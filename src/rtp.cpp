#include "rtp.hpp"
#include <algorithm>
#include <stdexcept>

namespace wl {
void put16(Bytes &b, uint16_t x) {
  b.push_back(x >> 8);
  b.push_back(x);
}
void put32(Bytes &b, uint32_t x) {
  put16(b, x >> 16);
  put16(b, x);
}
uint16_t get16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
uint32_t get32(const uint8_t *p) {
  return (uint32_t(get16(p)) << 16) | get16(p + 2);
}

// Accept both forms of Annex B start code. Positions point past each prefix.
static size_t nextNal(const Bytes &b, size_t start, size_t &end) {
  for (size_t i = start + 2; i < b.size(); ++i) {
    if (b[i] == 1 && b[i - 1] == 0 && b[i - 2] == 0) {
      end = i - 2;
      while (end > start && !b[end - 1])
        --end;
      return i + 1;
    }
  }
  end = b.size();
  return end;
}
std::vector<Bytes> packetize(const Bytes &annex, uint32_t id, uint32_t sent,
                             uint16_t &seq) {
  std::vector<Bytes> out;
  size_t end = 0;
  for (size_t pos = nextNal(annex, 0, end); pos < annex.size();) {
    size_t next = nextNal(annex, pos, end);
    if (end > pos && end - pos <= mtu - header) {
      out.emplace_back(annex.begin() + pos, annex.begin() + end);
    } else if (end > pos) {
      const uint8_t nal = annex[pos];
      for (size_t offset = pos + 1; offset < end;) {
        const size_t stop = std::min(end, offset + mtu - header - 2);
        Bytes fu{uint8_t((nal & 0xe0) | 28),
                 uint8_t((nal & 31) | (offset == pos + 1 ? 128 : 0) |
                         (stop == end ? 64 : 0))};
        fu.insert(fu.end(), annex.begin() + offset, annex.begin() + stop);
        out.push_back(std::move(fu));
        offset = stop;
      }
    }
    pos = next;
  }
  if (out.empty() || out.size() > 1024)
    throw std::runtime_error("Invalid Annex B access unit");
  for (size_t i = 0; i < out.size(); ++i) {
    // RTP V2, X=1, dynamic PT 96. 90 kHz / 25 fps. Local extension "WL".
    Bytes b{0x90, uint8_t(96 | (i + 1 == out.size() ? 128 : 0))};
    put16(b, seq++);
    put32(b, id * 3600u);
    put32(b, 0x574c0001);
    put16(b, 0x574c);
    put16(b, 3);
    put32(b, id);
    put32(b, sent);
    put16(b, i);
    put16(b, out.size());
    b.insert(b.end(), out[i].begin(), out[i].end());
    out[i] = std::move(b);
  }
  return out;
}
std::optional<Part> parse(const Bytes &b) {
  auto p = b.data();
  if (b.size() <= header || b.size() > mtu || b[0] != 0x90 ||
      (b[1] & 127) != 96 || get32(p + 8) != 0x574c0001 ||
      get32(p + 12) != 0x574c0003)
    return {};
  uint16_t idx = get16(p + 24), n = get16(p + 26);
  if (n > 1024 || idx >= n || bool(b[1] & 128) != (idx + 1 == n) ||
      get32(p + 4) != get32(p + 16) * 3600u)
    return {};
  int type = b[header] & 31;
  if (b[header] & 128 || type == 0 || (type > 23 && type != 28))
    return {};
  if (type == 28) {
    if (b.size() < header + 3)
      return {};
    auto f = b[header + 1];
    if ((f & 0xc0) == 0xc0 || (f & 32) || !(f & 31) || (f & 31) > 23)
      return {};
  }
  return Part{get32(p + 16),
              get32(p + 20),
              uint16_t(get16(p + 2) - idx),
              idx,
              n,
              Bytes(p + header, p + b.size())};
}
bool Frame::add(Part p) {
  if (p.first != first || p.sent != sent || p.count != parts.size() ||
      p.index >= parts.size() || !parts[p.index].empty())
    return false;
  parts[p.index] = std::move(p.data);
  ++got;
  return true;
}
Bytes Frame::assemble() const {
  if (!complete())
    return {};
  Bytes out;
  int fragment = -1;
  for (auto &p : parts) {
    if ((p[0] & 31) != 28) {
      if (fragment >= 0)
        return {};
      out.insert(out.end(), {0, 0, 0, 1});
      out.insert(out.end(), p.begin(), p.end());
    } else {
      int nal = (p[0] & 0xe0) | (p[1] & 31);
      if (p[1] & 128) {
        if (fragment >= 0)
          return {};
        fragment = nal;
        out.insert(out.end(), {0, 0, 0, 1, uint8_t(nal)});
      } else if (nal != fragment)
        return {};
      out.insert(out.end(), p.begin() + 2, p.end());
      if (p[1] & 64)
        fragment = -1;
    }
  }
  return fragment < 0 ? out : Bytes{};
}
} // namespace wl
