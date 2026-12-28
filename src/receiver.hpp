#pragma once
#include "link.hpp"
#include "recovery.hpp"
#include "video.hpp"
#include <map>

namespace wl {
class Receiver {
  Codec decoder{false};
  std::map<uint32_t, Frame> buffer;
  uint32_t expected = 0;
  uint16_t nextSeq = 0;
  uint32_t lost = 0, received = 0, age = 0, samples = 0;
  bool waiting = true;
  std::optional<uint32_t> blockedSince, requestedAt;
  bool recovery;
  uint32_t requestedId = 0;
  static bool idr(const Bytes &b) {
    for (size_t i = 4; i < b.size(); ++i)
      if ((b[i] & 31) == 5 && b[i - 1] == 1 && b[i - 2] == 0 && b[i - 3] == 0)
        return true;
    return false;
  }

public:
  explicit Receiver(bool recovery = true) : recovery(recovery) {}
  uint32_t requests = 0, repaired = 0;
  cv::Mat latest;
  std::vector<int> delays;
  uint32_t lastPicture = 0, longestGap = 0;
  void accept(const Bytes &b, uint32_t now) {
    auto part = parse(b);
    if (!part || part->id < expected || part->sent > now)
      return;
    auto it = buffer.try_emplace(part->id, *part).first;
    if (it->second.add(std::move(*part))) {
      age += now - it->second.sent;
      ++samples;
    }
  }
  std::optional<Nack> play(uint32_t now, bool drain = false) {
    while (!buffer.empty()) {
      auto it = buffer.begin();
      auto &f = it->second;
      bool gap = it->first != expected;
      // Reorder first, then spend at most one bounded round trip on repair.
      // During congestion there is no time for a resend before playout.
      if (!drain && (gap || !f.complete()) && now - f.sent < 300) {
        if (buffer.size() < 2 && (!gap || !recovery))
          break;
        if (!blockedSince)
          blockedSince = now;
        if (now - *blockedSince < 26)
          break;
        const uint32_t estimate = now - f.sent + (gap ? 40 : 0);
        if (recovery && !requestedAt && estimate < 175) {
          if (auto n = Nack::missing(expected, nextSeq, it->first, f)) {
            requestedAt = now;
            requestedId = expected;
            ++requests;
            return n;
          }
        }
        if (requestedAt && now - *requestedAt < 105)
          break;
      }
      const bool repairedFrame = requestedAt && requestedId == it->first;
      blockedSince.reset();
      requestedAt.reset();
      lost += uint16_t(f.first - nextSeq) + f.parts.size() - f.got;
      received += f.got;
      nextSeq = uint16_t(f.first + f.parts.size());
      expected = it->first + 1;
      Bytes b = f.assemble();
      if (gap || b.empty())
        waiting = true;
      if (!b.empty() && (!waiting || idr(b))) {
        waiting = !decoder.decode(b, latest);
        if (!waiting) {
          if (repairedFrame)
            ++repaired;
          delays.push_back(now - f.sent);
          longestGap = std::max(longestGap, now - lastPicture);
          lastPicture = now;
        }
      }
      buffer.erase(it);
    }
    return {};
  }
  Report report() {
    Report r{lost + received ? 1000 * lost / (lost + received) : 0,
             samples ? age / samples : 500, waiting};
    lost = received = age = samples = 0;
    return r;
  }
};
} // namespace wl
