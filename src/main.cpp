#include "receiver.hpp"
#include <chrono>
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
  bool fixed = false, preview = false;
  Network network(int ms) const {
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
    else if (k == "--fixed")
      o.fixed = true;
    else if (k == "--preview")
      o.preview = true;
    else if (k == "--help") {
      std::cout
          << "weaklink [--seconds 1..3600] [--profile step|clean|weak] [--seed "
             "N] [--fixed] [--preview] [--input file] [--csv file]\n";
      std::exit(0);
    } else
      throw std::runtime_error("Unknown option " + k);
  }
  if (o.seconds < 1 || o.seconds > 3600 ||
      (o.profile != "step" && o.profile != "weak" && o.profile != "clean"))
    throw std::runtime_error("Invalid duration/profile. See --help");
  return o;
}

bool preview(const cv::Mat &src, const cv::Mat &dst, int cap, int rate,
             int decoded, Report report, bool fixed) {
  cv::Mat board(height + 98, 2 * width + 36, CV_8UC3, cv::Scalar(28, 22, 18));
  auto label = [&](std::string s, int x, int y, cv::Scalar color) {
    cv::putText(board, s, {x, y}, cv::FONT_HERSHEY_SIMPLEX, 0.55, color, 1,
                cv::LINE_AA);
  };
  cv::Scalar green(150, 235, 112), white(236, 227, 214);
  label("01   SOURCE", 12, 26, white);
  label("02   UDP RECEIVER", width + 24, 26, green);
  src.copyTo(board({12, 40, width, height}));
  if (!dst.empty())
    dst.copyTo(board({width + 24, 40, width, height}));
  label(cv::format("%s   /   %d kbps target     %d kbps link",
                   fixed ? "FIXED" : "ADAPTIVE", rate, cap),
        12, height + 74, green);
  label(cv::format("Loss %.1f%%    Age %u ms    Frames %d",
                   report.lossPermille / 10., report.delayMs, decoded),
        width + 24, height + 74, white);
  cv::imshow("WeakLink", board);
  int key = cv::waitKey(1);
  return key != 27 && key != 'q' &&
         cv::getWindowProperty("WeakLink", cv::WND_PROP_VISIBLE) != 0;
}
int main(int argc, char **argv) try {
  const Options o = options(argc, argv);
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
         "decoded_frames,need_idr,queue_and_random_drops\n";
  Socket tx, rx;
  tx.peer(rx);
  rx.peer(tx);
  Link link(o.seed);
  Codec encoder(true);
  Receiver receiver;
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
    receiver.play(now, done);
    if (now >= reportAt && reportAt <= end) {
      last = receiver.report();
      rx.send(last.pack());
      auto decoded = receiver.delays.size();
      csv << reportAt << ',' << o.network(reportAt - 1).kbps << ','
          << control.kbps << ',' << bytes * 8 / 500.0 << ','
          << last.lossPermille / 10.0 << ',' << last.delayMs << ','
          << decoded - lastDecoded << ',' << last.key << ','
          << link.dropped - lastDropped << '\n';
      std::cout << reportAt << " ms   target " << control.kbps
                << " kbps   packet age " << last.delayMs << " ms   loss "
                << last.lossPermille / 10.0 << "%   decoded "
                << decoded - lastDecoded << std::endl;
      lastDecoded = decoded;
      lastDropped = link.dropped;
      bytes = 0;
      reportAt += 500;
    }
    while (auto b = tx.read()) {
      if (auto r = Report::read(*b)) {
        if (!o.fixed)
          control.update(*r);
        key = key || r->key;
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
      for (auto &b : packets)
        link.queue(std::move(b), ready, o.network(now));
      ++frames;
      if (o.preview &&
          !preview(src, receiver.latest, o.network(now).kbps, control.kbps,
                   receiver.delays.size(), last, o.fixed))
        stop = true;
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
            << " longest_gap_ms=" << receiver.longestGap
            << " p95_ms=" << (d.empty() ? -1 : d[(95 * d.size() - 1) / 100])
            << std::endl;
  return d.empty() ? 2 : 0;
} catch (const std::exception &e) {
  std::cerr << "weaklink: " << e.what() << '\n';
  return 1;
}
