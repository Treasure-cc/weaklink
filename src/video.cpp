#include "video.hpp"
#include <opencv2/imgproc.hpp>
extern "C" {
#include <libavutil/opt.h>
}

namespace wl {
static void check(int rc) {
  if (rc < 0) {
    char err[AV_ERROR_MAX_STRING_SIZE];
    av_strerror(rc, err, sizeof err);
    throw std::runtime_error(err);
  }
}
Codec::Codec(bool encoder) {
  if (!frame || !pkt)
    throw std::bad_alloc();
  if (encoder) {
    frame->width = width;
    frame->height = height;
    frame->format = AV_PIX_FMT_YUV420P;
    check(av_frame_get_buffer(frame.get(), 32));
    convert.reset(sws_getContext(width, height, AV_PIX_FMT_BGR24, width, height,
                                 AV_PIX_FMT_YUV420P, SWS_BILINEAR, nullptr,
                                 nullptr, nullptr));
    if (!convert)
      throw std::runtime_error("BGR conversion failed");
  } else {
    auto codec = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!codec)
      throw std::runtime_error("Missing H.264 decoder");
    ctx.reset(avcodec_alloc_context3(codec));
    if (!ctx)
      throw std::bad_alloc();
    ctx->thread_count = 1;
    check(avcodec_open2(ctx.get(), codec, nullptr));
  }
}
Bytes Codec::encode(const cv::Mat &input, int rate, int id, bool key) {
  if (rate != current) {
    // Start each bitrate epoch with fresh SPS/PPS and an IDR.
    auto codec = avcodec_find_encoder_by_name("libx264");
    if (!codec)
      throw std::runtime_error("FFmpeg must include libx264");
    ctx.reset(avcodec_alloc_context3(codec));
    if (!ctx)
      throw std::bad_alloc();
    ctx->width = width;
    ctx->height = height;
    ctx->pix_fmt = AV_PIX_FMT_YUV420P;
    ctx->time_base = {1, 25};
    ctx->framerate = {25, 1};
    ctx->gop_size = 50;
    ctx->thread_count = 1;
    ctx->max_b_frames = 0;
    ctx->bit_rate = rate * 1000;
    ctx->rc_max_rate = ctx->bit_rate;
    ctx->rc_buffer_size = rate * 160;
    check(av_opt_set(ctx->priv_data, "preset", "ultrafast", 0));
    check(av_opt_set(ctx->priv_data, "tune", "zerolatency", 0));
    check(av_opt_set(ctx->priv_data, "forced-idr", "1", 0));
    check(av_opt_set(ctx->priv_data, "x264-params",
                     "annexb=1:repeat-headers=1:scenecut=0", 0));
    check(avcodec_open2(ctx.get(), codec, nullptr));
    current = rate;
  }
  check(av_frame_make_writable(frame.get()));
  const uint8_t *src[] = {input.data};
  int stride[] = {int(input.step)};
  check(sws_scale(convert.get(), src, stride, 0, height, frame->data,
                  frame->linesize));
  frame->pts = id;
  frame->pict_type = key ? AV_PICTURE_TYPE_I : AV_PICTURE_TYPE_NONE;
  check(avcodec_send_frame(ctx.get(), frame.get()));
  check(avcodec_receive_packet(ctx.get(), pkt.get()));
  Bytes out(pkt->data, pkt->data + pkt->size);
  av_packet_unref(pkt.get());
  return out;
}
bool Codec::decode(const Bytes &data, cv::Mat &image) {
  check(av_new_packet(pkt.get(), data.size()));
  std::copy(data.begin(), data.end(), pkt->data);
  int rc = avcodec_send_packet(ctx.get(), pkt.get());
  av_packet_unref(pkt.get());
  if (rc < 0 || avcodec_receive_frame(ctx.get(), frame.get()) < 0)
    return false;
  convert.reset(sws_getCachedContext(
      convert.release(), frame->width, frame->height,
      AVPixelFormat(frame->format), width, height, AV_PIX_FMT_BGR24,
      SWS_BILINEAR, nullptr, nullptr, nullptr));
  if (!convert)
    throw std::runtime_error("YUV conversion failed");
  image.create(height, width, CV_8UC3);
  uint8_t *dst[] = {image.data};
  int stride[] = {int(image.step)};
  check(sws_scale(convert.get(), frame->data, frame->linesize, 0, frame->height,
                  dst, stride));
  return true;
}

// A textured test card with independent motion and a visible frame counter.
cv::Mat pattern(int id) {
  cv::Mat img(height, width, CV_8UC3);
  cv::RNG noise(2026 + id);
  noise.fill(img, cv::RNG::NORMAL, cv::Scalar(57, 37, 20), cv::Scalar(9, 9, 9));
  for (int y = 0; y < height; y += 24)
    cv::line(img, {0, y}, {width, y}, {75, 55, 38});
  for (int x = id * 3 % 24; x < width; x += 24)
    cv::line(img, {x, 0}, {x, height}, {75, 55, 38});
  const cv::Scalar ink(69, 235, 178), gold(63, 175, 255);
  for (int i = 0; i < 16; ++i) {
    int x = (id * (i % 4 + 2) + i * 137) % (width + 80) - 40;
    int y = 145 + int(87 * std::sin(id * 0.058 + i * 1.18));
    cv::circle(img, {x, y}, 10 + i % 5 * 4, i % 2 ? gold : ink, 2, cv::LINE_AA);
  }
  cv::rectangle(img, {16, 15, 480, 36}, {38, 25, 14}, -1);
  cv::putText(img, "WEAKLINK    /    25 FPS", {28, 39},
              cv::FONT_HERSHEY_SIMPLEX, 0.52, ink, 1, cv::LINE_AA);
  cv::putText(img, cv::format("# %05d", id), {395, 39},
              cv::FONT_HERSHEY_SIMPLEX, 0.56, {245, 246, 247}, 1, cv::LINE_AA);
  for (int x = 0; x < width; ++x)
    cv::line(img, {x, height - 4},
             {x, height - 9 - int(8 * std::sin(x * 0.043 - id * 0.18))}, ink);
  return img;
}
} // namespace wl
