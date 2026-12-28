#include "link.hpp"
#include "recovery.hpp"
#include <iostream>
#include <stdexcept>
using namespace wl;
#define REQUIRE(x)                                                             \
  do {                                                                         \
    if (!(x))                                                                  \
      throw std::runtime_error(#x);                                            \
  } while (false)
int main() {
  Bytes b{0, 0, 0, 1, 0x67, 8, 0, 0, 0, 1, 0x65};
  b.resize(4500, 17);
  uint16_t seq = 65534;
  auto packets = packetize(b, 99, 50, seq);
  REQUIRE(packets.size() == 5 && seq == 3);
  Frame f(*parse(packets.back()));
  for (auto it = packets.rbegin(); it != packets.rend(); ++it) {
    REQUIRE(it->size() <= mtu);
    auto p = parse(*it);
    REQUIRE(p && p->first == 65534 && p->id == 99);
    REQUIRE(f.assemble().empty());
    REQUIRE(f.add(*p) && !f.add(*p));
  }
  REQUIRE(f.assemble() == b);
  auto bad = packets.back();
  bad[1] = 96;
  REQUIRE(!parse(bad));
  bad = packets[0];
  bad[26] = bad[27] = 0;
  REQUIRE(!parse(bad));
  bad = packets[1];
  bad.resize(header + 2);
  REQUIRE(!parse(bad));
  REQUIRE(!parse({}) && !Report::read({0, 1, 2}));
  auto report = Report::read(Report{120, 170, true}.pack());
  REQUIRE(report && report->lossPermille == 120 && report->delayMs == 170 &&
          report->key);
  Controller c;
  c.update(*report);
  REQUIRE(c.kbps == 780);
  for (int i = 0; i < 15; ++i)
    c.update({0, 200, false});
  REQUIRE(c.kbps == 200);
  c.update({0, 15, false});
  REQUIRE(c.kbps == 200);
  for (int i = 0; i < 20; ++i)
    c.update({0, 15, false});
  REQUIRE(c.kbps == 1200);
  Controller modern, legacy;
  modern.update({200, 175, true});
  legacy.update({200, 175, true}, false);
  REQUIRE(modern.kbps == 456 && legacy.kbps == 780);
  auto malformed = Nack{99, {12, 12}}.pack();
  REQUIRE(!Nack::read(malformed));
  malformed.pop_back();
  REQUIRE(!Nack::read(malformed) && !Nack::read(Report{0, 0, false}.pack()));
  REQUIRE(!Nack::read(Nack{99, {1, 2, 3, 4}}.pack()));
  Frame fragmented(*parse(packets[0]));
  REQUIRE(!Nack::missing(99, 65534, 99, fragmented));
  REQUIRE(fragmented.add(*parse(packets[0])) &&
          fragmented.add(*parse(packets[4])));
  auto missing = Nack::missing(99, 65534, 99, fragmented);
  REQUIRE(missing && missing->seq == std::vector<uint16_t>({65535, 0, 1}));
  auto whole = Nack::missing(98, 65532, 99, fragmented);
  REQUIRE(whole && whole->seq == std::vector<uint16_t>({65532, 65533}));
  REQUIRE(!Nack::missing(97, 65532, 99, fragmented));
  PacketHistory history;
  for (auto &p : packets)
    history.remember(p);
  REQUIRE(!history.take(98, 0, 60) && !history.take(99, 512, 60));
  REQUIRE(history.take(99, 0, 100) == packets[2] && !history.take(99, 0, 101));
  REQUIRE(!history.take(99, 1, 250));
  Link link(42);
  link.queue(Bytes(1200), 0, {10, 0, 0, 0});
  REQUIRE(link.empty() && link.dropped == 1);
  std::cout << "PASS\n";
}
