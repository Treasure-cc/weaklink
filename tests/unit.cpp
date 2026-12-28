#include "link.hpp"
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
  Link link(42);
  link.queue(Bytes(1200), 0, {10, 0, 0, 0});
  REQUIRE(link.empty() && link.dropped == 1);
  std::cout << "PASS\n";
}
