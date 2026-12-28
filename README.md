# WeakLink · 弱网自适应视频传输

在一台 Linux 电脑上观察带宽骤降时，H.264 视频如何出现卡顿、降低码率、恢复播放。内置测试画面和网络模拟器，无需摄像头、管理员权限或更改系统网络设置。

![15 秒单机实验，阴影为 3 至 9 秒的弱网阶段](docs/example.svg)

图中两组各发送 375 帧。一次本机测试中，自适应模式成功解码 326 帧，固定码率模式解码 215 帧。最长无新解码帧间隔分别为 1.40 秒和 6.28 秒。图中绿色虚线表示自适应，橙色实线表示固定码率。这是一次合成视频实验，结果会随设备、调度和编码器版本变化。

## 在 Ubuntu 上运行

需要 C++17、CMake、OpenCV 4、带 libx264 的 FFmpeg 开发库。以下命令在仓库根目录执行。已安装依赖时可跳过第一行。

```bash
sudo apt install build-essential cmake pkg-config libopencv-dev libavcodec-dev libavutil-dev libswscale-dev python3
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
./build/weaklink --preview
```

左侧是输入，右侧是真实 UDP 回环后的解码画面。留意第 3 秒降速时两边的帧号差距，第 9 秒后观察目标码率如何恢复。按 Q 或 Esc 提前退出。无桌面环境时去掉 `--preview`。

```bash
# 用同一个随机种子依次跑自适应、固定码率，两组共约 30 秒
python3 scripts/compare.py
# 不重跑实验，直接使用已有日志重新绘图
python3 scripts/compare.py --reuse

# 其他实验
./build/weaklink --profile clean --seconds 5 --csv clean.csv
./build/weaklink --profile weak --fixed --seconds 10 --csv weak.csv
./build/weaklink --input sample.mp4 --preview --seconds 30 --csv local.csv
```

对照脚本只依赖 Python 3 标准库，生成 `runs/comparison.svg` 以及两组 CSV 和日志。重新运行会覆盖同名结果。单独启动默认写 `metrics.csv`。`--input` 逐帧循环读取本地视频，统一缩放为 512×288、按 25 fps 发送，忽略原始帧率和音轨。`--seed` 默认 42，规定伪随机数序列。两种策略产生的分片数不同，所以不保证丢失相同的帧。

## 实验设计

默认 `--profile step` 使用以下三段链路。`weak` 将中间一段维持全程，`clean` 使用 6000 kbps、4 ms 基础延迟，无额外抖动或随机丢包。

| 时间 | 容量 | 基础延迟 | 附加抖动 | 随机丢包 |
| --- | ---: | ---: | ---: | ---: |
| 0–3 秒 | 2400 kbps | 10 ms | 0–6 ms | 0 |
| 3–9 秒 | 520 kbps | 24 ms | 0–24 ms | 1% |
| 9 秒以后 | 2400 kbps | 10 ms | 0–6 ms | 0 |

1. **发送端**使用 FFmpeg / libx264 低延迟编码，不使用 B 帧。码率改变时重新打开编码器，发送 SPS、PPS 和 IDR。简单可复现，但可能引入关键帧流量尖峰。
2. **数据链路**按每个 RTP 包字节数计算序列化时间，待发送时长超过 215 ms 时丢弃新包。已排队的包保留原定发送时间。再叠加随机丢包和抖动，最后通过两个绑定在 127.0.0.1 的 UDP 套接字实际传输。拥塞时总丢包率可能远高于 1%。
3. **接收端**按帧号与分片序号重排、去重。发现后一帧已到时给缺包留出 26 ms 重排时间，并将不完整帧等待上限设为自采集起 300 ms。失去参考帧时跳过依赖它的图像，反馈请求 IDR。
4. **反馈控制**每 500 ms 回报包龄均值、估计丢包率和关键帧请求。包龄达到 130 ms 或丢包率达到 8% 时将目标乘以 0.65。包龄低于 76 ms 且丢包率低于 2.5% 持续两个窗口时增加 125 kbps。范围为 200–1200 kbps。固定组保持 1200 kbps，两组都响应关键帧请求。控制器不读取模拟器的容量。

## 如何看指标

- `target_kbps` 是发送目标，`encoded_kbps` 是窗口中的实际 H.264 字节数换算的码率，不含 RTP 头。
- `loss_pct` 根据已结算帧的缺失分片和 RTP 序列间隙估算。`queue_and_random_drops` 是模拟器当窗丢弃的包数，因排队和重排，两者可能落在不同窗口。收尾阶段完全丢失且没有后续帧的包无法仅靠序号推算。
- `packet_age_ms` 为采集起点到接收的平均包龄，包含编码和排队。无样本时以 500 ms 触发降速。`p95_ms` 是成功解码帧从采集起点到交给解码器的第 95 百分位耗时，不含屏幕显示。只看成功帧可能掩盖长时间卡顿。
- `longest_gap_ms` 统计相邻成功帧的最大时间间隔，包含起始等待与末尾停顿。CSV 按半秒统计，结束时排空队列的帧只计入终端总数。

## 从哪里读代码

| 文件 | 关注点 |
| --- | --- |
| [main.cpp](src/main.cpp) | 25 fps 事件循环、预览、反馈与 CSV |
| [video.cpp](src/video.cpp) | RAII 管理 FFmpeg 对象、测试画面、编解码 |
| [rtp.cpp](src/rtp.cpp) | Annex B、单 NAL、FU-A、网络字节序 |
| [link.hpp](src/link.hpp) | UDP、限速、反馈消息、码率控制 |
| [receiver.hpp](src/receiver.hpp) | 乱序重排、丢帧恢复、统计 |
| [unit.cpp](tests/unit.cpp) | 分片回组、序号回绕、畸形包、控制器边界 |

本版是单进程实验，发送与接收共用单调时钟。RTP 使用动态载荷类型 96、90 kHz 时间戳和自定义扩展 `0x574c`（帧号、采集毫秒、分片下标、分片总数），反馈为自定义 12 字节 UDP 消息，反馈方向未模拟弱网。尚未实现标准 RTCP、跨主机时钟同步、重传、FEC 或音频。可先修改 `Controller::update` 的恢复步长，再对照最长停顿和码率曲线观察取舍。

协议参考 [RFC 3550](https://www.rfc-editor.org/rfc/rfc3550) 和 [RFC 6184](https://www.rfc-editor.org/rfc/rfc6184)。
