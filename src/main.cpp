#include "receiver.hpp"
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <opencv2/highgui.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>
#include <thread>

using namespace wl;
using Clock = std::chrono::steady_clock;
struct Options {
  int seconds = 15, seed = 42;
  std::string profile = "step", csv = "metrics.csv", input;
  bool fixed = false, preview = false, nack = true, fast = true;
  Network network(int ms) const {
    if (profile == "lossy")
      return {3000, 18, 12, 20};
    if (profile == "clean")
      return {6000, 4, 0, 0};
    if (profile == "weak" || (ms >= 3000 && ms < 9000))
      return {520, 24, 24, 10};
    return {2400, 10, 6, 0};
  }
};
Options options(int argc, char **argv) {
  Options o;
  for (int i = 1; i < argc; i++) {
    std::string k = argv[i];
    auto arg = [&]() -> std::string {
      if (++i >= argc)
        throw std::runtime_error("Missing value for " + k);
      return argv[i];
    };
    auto num = [&] {
      auto v = arg();
      size_t n;
      int x = std::stoi(v, &n);
      if (n != v.size())
        throw std::runtime_error("Expected integer");
      return x;
    };
    if (k == "--seconds")
      o.seconds = num();
    else if (k == "--profile")
      o.profile = arg();
    else if (k == "--seed")
      o.seed = num();
    else if (k == "--csv")
      o.csv = arg();
    else if (k == "--input")
      o.input = arg();
    else if (k == "--legacy") {
      o.nack = false;
      o.fast = false;
    } else if (k == "--no-nack")
      o.nack = false;
    else if (k == "--fixed")
      o.fixed = true;
    else if (k == "--preview")
      o.preview = true;
    else if (k == "--help") {
      std::cout << "weaklink [--seconds 1..3600] [--profile "
                   "step|clean|weak|lossy] [--seed "
                   "N] [--legacy] [--no-nack] [--fixed] [--preview] [--input "
                   "file] [--csv file]\n";
      std::exit(0);
    } else
      throw std::runtime_error("Unknown option " + k);
  }
  if (o.seconds < 1 || o.seconds > 3600 ||
      (o.profile != "lossy" && o.profile != "step" && o.profile != "weak" &&
       o.profile != "clean"))
    throw std::runtime_error("Invalid duration/profile. See --help");
  return o;
}

struct Sample {
  int target;
  unsigned decoded;
};

int preview(const cv::Mat &src, const Receiver &rx, Network net, int rate,
            Report report, const Options &opts, unsigned resent,
            const std::deque<Sample> &samples) {
  cv::Mat board(height + 236, 2 * width + 36, CV_8UC3, cv::Scalar(28, 22, 18));
  auto label = [&](const std::string &s, int x, int y, cv::Scalar color,
                   double size = 0.51) {
    cv::putText(board, s, {x, y}, cv::FONT_HERSHEY_SIMPLEX, size, color, 1,
                cv::LINE_AA);
  };
  const cv::Scalar green(150, 235, 112), white(236, 227, 214),
      muted(177, 162, 148), gold(86, 199, 255);
  constexpr int right = width + 24;
  label("01   SOURCE", 12, 26, white);
  label("02   UDP RECEIVER", right, 26, green);
  label(cv::format("LINK   %d kbps   /   %.1f%% loss", net.kbps,
                   net.lossPermille / 10.),
        220, 26, muted);
  label(cv::format("AGE   %u ms    /    %zu frames", report.delayMs,
                   rx.delays.size()),
        right + 220, 26, muted);
  src.copyTo(board({12, 40, width, height}));
  if (!rx.latest.empty())
    rx.latest.copyTo(board({right, 40, width, height}));
  const char *mode = opts.fixed ? "FIXED" : opts.fast ? "ADAPTIVE" : "LEGACY";
  label(cv::format("%s    /    Target %d kbps", mode, rate), 12, 358, green);
  label(cv::format("Decoded per 0.5 s    /    Residual loss %.1f%%",
                   report.lossPermille / 10.),
        right, 358, gold);
  for (int x : {12, right}) {
    cv::rectangle(board, {x, 371, width, 64}, {43, 35, 30}, -1);
    cv::line(board, {x, 403}, {x + width - 1, 403}, {67, 55, 45});
  }
  // Each column represents one completed reporting window, up to 15 seconds.
  for (size_t i = 0; i < samples.size(); ++i) {
    int x = static_cast<int>(i) * 17;
    int h = 60 * samples[i].target / 1200;
    cv::rectangle(board, {14 + x, 435 - h, 14, h}, green, -1);
    int count = std::min(60u, 4 * samples[i].decoded);
    if (count)
      cv::rectangle(board, {right + 2 + x, 435 - count, 14, count}, gold, -1);
  }
  label(opts.nack ? cv::format("NACK   %u requests     %u packets resent     "
                               "%u frames repaired",
                               rx.requests, resent, rx.repaired)
                  : "NACK   off",
        12, 466, white);
  label(cv::format("Longest gap   %u ms", rx.longestGap), right + 220, 466,
        white);
  label("0  Original profile      1  Clean      2  Lossy      3  Weak link     "
        " Q  Exit",
        12, 504, muted);
  cv::imshow("WeakLink", board);
  int key = cv::waitKey(1);
  return cv::getWindowProperty("WeakLink", cv::WND_PROP_VISIBLE) == 0 ? 27
                                                                      : key;
}
int main(int argc, char **argv) try {
  Options o = options(argc, argv);
  const auto originalProfile = o.profile;
  std::deque<Sample> samples;
  av_log_set_level(AV_LOG_ERROR);
  cv::setNumThreads(1);
  if (!o.input.empty() && std::filesystem::exists(o.csv) &&
      std::filesystem::equivalent(o.input, o.csv))
    throw std::runtime_error(
        "CSV destination must differ from the input video");
  cv::VideoCapture file;
  if (!o.input.empty() && !file.open(o.input))
    throw std::runtime_error("Cannot open input");
  std::ofstream csv;
  csv.exceptions(std::ios::failbit | std::ios::badbit);
  csv.open(o.csv);
  csv << "end_ms,capacity_kbps,target_kbps,encoded_kbps,loss_pct,packet_age_ms,"
         "decoded_frames,need_idr,queue_and_random_drops,nack_requests,resent_"
         "packets,repaired_frames\n";
  Socket tx, rx;
  tx.peer(rx);
  rx.peer(tx);
  Link link(o.seed);
  Codec encoder(true);
  Receiver receiver(o.nack);
  PacketHistory history;
  unsigned resent = 0, lastResent = 0, lastRequests = 0, lastRepaired = 0;
  Controller control;
  uint16_t seq = 0;
  int frames = 0, bytes = 0, reportAt = 500;
  unsigned lastDecoded = 0, lastDropped = 0;
  bool key = true, stop = false;
  cv::Mat src;
  Report last{};
  if (o.preview) {
    cv::namedWindow("WeakLink", cv::WINDOW_AUTOSIZE);
    cv::waitKey(1);
  }
  auto start = Clock::now();
  auto elapsed = [&]() {
    return int(std::chrono::duration_cast<std::chrono::milliseconds>(
                   Clock::now() - start)
                   .count());
  };
  const int end = o.seconds * 1000;
  for (;;) {
    int now = elapsed();
    link.deliver(now, tx);
    while (auto b = rx.read())
      receiver.accept(*b, now);
    bool done = (now >= end || stop) && link.empty();
    if (auto request = receiver.play(now, done))
      rx.send(request->pack());
    if (now >= reportAt && reportAt <= end) {
      last = receiver.report();
      rx.send(last.pack());
      auto decoded = receiver.delays.size();
      csv << reportAt << ',' << o.network(reportAt - 1).kbps << ','
          << control.kbps << ',' << bytes * 8 / 500.0 << ','
          << last.lossPermille / 10.0 << ',' << last.delayMs << ','
          << decoded - lastDecoded << ',' << last.key << ','
          << link.dropped - lastDropped << ','
          << receiver.requests - lastRequests << ',' << resent - lastResent
          << ',' << receiver.repaired - lastRepaired << '\n';
      lastResent = resent;
      lastRequests = receiver.requests;
      lastRepaired = receiver.repaired;
      std::cout << reportAt << " ms   target " << control.kbps
                << " kbps   packet age " << last.delayMs << " ms   loss "
                << last.lossPermille / 10.0 << "%   decoded "
                << decoded - lastDecoded << std::endl;
      if (o.preview) {
        if (samples.size() == 30)
          samples.pop_front();
        samples.push_back({control.kbps, unsigned(decoded - lastDecoded)});
      }
      lastDecoded = decoded;
      lastDropped = link.dropped;
      bytes = 0;
      reportAt += 500;
    }
    while (auto b = tx.read()) {
      if (auto r = Report::read(*b)) {
        if (!o.fixed)
          control.update(*r, o.fast);
        key = key || r->key;
      } else if (auto request = Nack::read(*b); o.nack && request) {
        for (auto s : request->seq) {
          if (auto packet = history.take(request->id, s, now)) {
            // Retransmissions compete with the original stream and may be lost.
            link.queue(std::move(*packet), now, o.network(now));
            ++resent;
          }
        }
      }
    }
    if (done)
      break;
    if (!stop && now < end && now >= frames * 40) {
      if (o.input.empty())
        src = pattern(frames);
      else {
        cv::Mat raw;
        if (!file.read(raw)) {
          file.set(cv::CAP_PROP_POS_FRAMES, 0);
          if (!file.read(raw))
            throw std::runtime_error("Cannot read video");
        }
        cv::resize(raw, src, {width, height});
      }
      auto data = encoder.encode(src, control.kbps, frames, key);
      bytes += int(data.size());
      key = false;
      auto packets = packetize(data, frames, now, seq);
      int ready = elapsed();
      for (auto &b : packets) {
        if (o.nack)
          history.remember(b);
        link.queue(std::move(b), ready, o.network(now));
      }
      ++frames;
      if (o.preview) {
        int action = preview(src, receiver, o.network(now), control.kbps, last,
                             o, resent, samples);
        switch (action) {
        case '0':
          o.profile = originalProfile;
          break;
        case '1':
          o.profile = "clean";
          break;
        case '2':
          o.profile = "lossy";
          break;
        case '3':
          o.profile = "weak";
          break;
        case 'q':
        case 'Q':
        case 27:
          stop = true;
          break;
        }
      }
    } else
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  receiver.longestGap =
      std::max(receiver.longestGap, uint32_t(elapsed()) - receiver.lastPicture);
  csv.close();
  auto &d = receiver.delays;
  std::sort(d.begin(), d.end());
  std::cout << "mode=" << (o.fixed ? "fixed" : "adaptive")
            << " sent_frames=" << frames << " decoded=" << d.size()
            << " dropped_packets=" << link.dropped << "/" << link.sent
            << " nack_requests=" << receiver.requests
            << " resent_packets=" << resent
            << " repaired_frames=" << receiver.repaired
            << " longest_gap_ms=" << receiver.longestGap
            << " p95_ms=" << (d.empty() ? -1 : d[(95 * d.size() - 1) / 100])
            << std::endl;
  return d.empty() ? 2 : 0;
} catch (const std::exception &e) {
  std::cerr << "weaklink: " << e.what() << '\n';
  return 1;
}
