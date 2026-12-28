#include "receiver.hpp"
#include <iostream>
#include <stdexcept>

using namespace wl;
static void require(bool result, const char *what) {
  if (!result)
    throw std::runtime_error(what);
}

int main() {
  av_log_set_level(AV_LOG_ERROR);
  cv::setNumThreads(1);
  // Encode real reference pictures once, then drive the receiver with a virtual
  // clock so the test never depends on the load of the build machine.
  Codec encoder(true);
  uint16_t seq = 0;
  auto a = packetize(encoder.encode(pattern(0), 1200, 0, true), 0, 0, seq);
  auto b = packetize(encoder.encode(pattern(1), 1200, 1, false), 1, 40, seq);
  auto c = packetize(encoder.encode(pattern(2), 1200, 2, true), 2, 80, seq);
  require(a.size() > 3, "expected fragmented IDR");
  Receiver recovered, late, timeout, disabled(false);
  PacketHistory history;
  for (size_t i = 0; i < a.size(); ++i) {
    history.remember(a[i]);
    if (i != 2)
      for (auto rx : {&recovered, &late, &timeout, &disabled})
        rx->accept(a[i], 20);
  }
  for (auto rx : {&recovered, &late, &timeout, &disabled}) {
    for (auto &p : b)
      rx->accept(p, 60);
    require(!rx->play(60) && !rx->play(85), "reorder grace period");
  }
  late.accept(a[2], 85);
  require(!late.play(86) && late.delays.size() == 2 && !late.requests,
          "late original arrived in time");
  require(!disabled.play(86) && disabled.delays.empty() &&
              disabled.report().key,
          "legacy key frame fallback");
  auto n = recovered.play(86);
  require(n && n->id == 0 && n->seq == std::vector<uint16_t>{2},
          "missing fragment");
  auto wire = Nack::read(n->pack());
  require(wire && !Report::read(n->pack()), "feedback demux");
  auto packet = history.take(wire->id, wire->seq.front(), 87);
  require(packet && *packet == a[2], "history lookup");
  recovered.accept(*packet, 116);
  recovered.accept(*packet, 117);
  require(!recovered.play(117) && recovered.delays.size() == 2 &&
              recovered.repaired == 1,
          "decode buffered dependent frame");
  require(!recovered.report().key &&
              cv::norm(recovered.latest, late.latest, cv::NORM_INF) == 0,
          "repaired picture differs");

  require(timeout.play(86).has_value(), "request");
  require(!timeout.play(190) && timeout.requests == 1, "one request per gap");
  require(!timeout.play(191) && timeout.report().key, "deadline fallback");
  timeout.accept(a[2], 192);
  for (auto &p : c)
    timeout.accept(p, 193);
  require(!timeout.play(193) && timeout.delays.size() == 1 &&
              !timeout.report().key,
          "recover at next IDR");
  std::cout << "Recovery tests passed\n";
}
