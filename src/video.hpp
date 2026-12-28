#pragma once
#include "rtp.hpp"
#include <memory>
#include <opencv2/core.hpp>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

namespace wl {
constexpr int width = 512, height = 288;
struct FreeAV {
  void operator()(AVCodecContext *p) const { avcodec_free_context(&p); }
  void operator()(AVFrame *p) const { av_frame_free(&p); }
  void operator()(AVPacket *p) const { av_packet_free(&p); }
  void operator()(SwsContext *p) const { sws_freeContext(p); }
};
class Codec {
  std::unique_ptr<AVCodecContext, FreeAV> ctx;
  std::unique_ptr<AVFrame, FreeAV> frame{av_frame_alloc()};
  std::unique_ptr<AVPacket, FreeAV> pkt{av_packet_alloc()};
  std::unique_ptr<SwsContext, FreeAV> convert;
  int current = 0;

public:
  explicit Codec(bool encoder);
  Bytes encode(const cv::Mat &input, int rate, int id, bool key);
  bool decode(const Bytes &data, cv::Mat &image);
};
cv::Mat pattern(int id);
} // namespace wl
