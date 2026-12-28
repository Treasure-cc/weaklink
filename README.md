# WeakLink · 弱网自适应视频传输

在一台 Linux 电脑上观察带宽骤降时，H.264 视频如何出现卡顿、降低码率、恢复播放。内置测试画面和网络模拟器，无需摄像头、管理员权限或更改系统网络设置。

## 丢包恢复实验

新版在短时间内缺少少量分片时请求选择性重传（NACK），遇到明显拥塞则快速降低码率。下表为默认测试画面、种子 42 的两组独立对照。每次运行 15 秒，发送 375 帧。

| 场景 | 模式 | 成功解码 | 最长无新解码帧间隔 | 成功帧 P95 |
| --- | --- | ---: | ---: | ---: |
| 带宽骤降 | 旧版策略 | 329 | 1401 ms | 97 ms |
| 带宽骤降 | 新版策略 | 353 | 832 ms | 104 ms |
| 全程 2% 随机丢包 | 关闭 NACK | 163 | 1729 ms | 91 ms |
| 全程 2% 随机丢包 | 开启 NACK | 370 | 193 ms | 140 ms |

![降速和恢复对比，阴影为第 3 至 9 秒的弱网阶段](docs/recovery.svg)

第二组只切换重传机制，链路容量保持 3000 kbps。开启后有 41 帧在请求补包后成功解码。等待分片和保留较晚到达的画面都会影响 P95，评估时需结合帧数和停顿。两组均为单机合成视频实验，无法直接预测公网表现。

[查看 2% 随机丢包曲线](docs/lossy.svg) · [查看初版固定码率对照](docs/example.svg)

## 在 Ubuntu 上运行

需要 C++17、CMake、OpenCV 4、带 libx264 的 FFmpeg 开发库。以下命令在仓库根目录执行。已安装依赖时可跳过第一行。

```bash
sudo apt install build-essential cmake pkg-config libopencv-dev libavcodec-dev libavutil-dev libswscale-dev python3
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j2
ctest --test-dir build --output-on-failure
./build/weaklink --preview
```

左侧是输入，右侧是真实 UDP 回环后的解码画面。留意第 3 秒降速时两边的帧号差距，第 9 秒后观察目标码率如何恢复。下方显示近 15 秒的目标码率、每半秒解码帧数（柱高上限 15 帧）以及累积的请求、重传和恢复计数。按 Q 或 Esc 提前退出。无桌面环境时去掉 `--preview`。

**交互演示**可运行 `./build/weaklink --preview --seconds 90`，在预览窗口中按数字键切换网络。按 `1` 切到无丢包，`2` 切到随机丢包，`3` 切到持续弱网，`0` 恢复启动时的配置。手动切换不会重置实验计时，CSV 中的容量取每个窗口结束时的配置。

```bash
# 每条对照命令都依次运行两次，各 15 秒
python3 scripts/compare.py --baseline legacy
python3 scripts/compare.py --profile lossy --baseline no-nack
# 默认对照为自适应与固定码率，双方都启用重传
python3 scripts/compare.py
# 不重跑实验，直接使用已有日志重新绘图
python3 scripts/compare.py --reuse

# 其他实验
./build/weaklink --profile clean --seconds 5 --csv clean.csv
./build/weaklink --profile weak --fixed --seconds 10 --csv weak.csv
./build/weaklink --input sample.mp4 --preview --seconds 30 --csv local.csv
```

对照脚本只依赖 Python 3 标准库，生成 `runs/comparison.svg` 以及两组 CSV 和日志。非默认对照保存在 `runs/step-vs-legacy/` 或 `runs/lossy-vs-no-nack/` 等对应目录。复用时保留原来的场景和对照选项并加上 `--reuse`。重新运行会覆盖同名结果。单独启动默认写 `metrics.csv`。`--input` 逐帧循环读取本地视频，统一缩放为 512×288、按 25 fps 发送，忽略原始帧率和音轨。`--seed` 默认 42，规定伪随机数序列。两种策略产生的分片数不同，所以不保证丢失相同的帧。

## 实验设计

默认 `--profile step` 使用以下三段链路。`lossy` 全程为 3000 kbps、18 ms 基础延迟、0–12 ms 抖动和 2% 随机丢包。`weak` 将中间一段维持全程，`clean` 使用 6000 kbps、4 ms 基础延迟，无额外抖动或随机丢包。

| 时间 | 容量 | 基础延迟 | 附加抖动 | 随机丢包 |
| --- | ---: | ---: | ---: | ---: |
| 0–3 秒 | 2400 kbps | 10 ms | 0–6 ms | 0 |
| 3–9 秒 | 520 kbps | 24 ms | 0–24 ms | 1% |
| 9 秒以后 | 2400 kbps | 10 ms | 0–6 ms | 0 |

1. **发送端**使用 FFmpeg / libx264 低延迟编码，不使用 B 帧。码率改变时重新打开编码器，发送 SPS、PPS 和 IDR。简单可复现，但可能引入关键帧流量尖峰。
2. **数据链路**按每个 RTP 包字节数计算序列化时间，待发送时长超过 215 ms 时丢弃新包。已排队的包保留原定发送时间。再叠加随机丢包和抖动，最后通过两个绑定在 127.0.0.1 的 UDP 套接字实际传输。拥塞时总丢包率可能远高于 1%。
3. **接收端**按帧号与分片序号重排、去重。发现后一帧已到时给缺包留出 26 ms 重排时间，并将不完整帧等待上限设为自采集起 300 ms。对缺失的分片尝试一次限时重传。失去参考帧时跳过依赖它的图像，反馈请求 IDR。
4. **反馈控制**每 500 ms 回报包龄均值、估计丢包率和关键帧请求。当平均包龄达到 150 ms 且残余丢包率达到 15% 时，下一轮目标设为原来的 38%。其他情况下，包龄达到 130 ms 或残余丢包率达到 8% 时设为原来的 65%。包龄低于 76 ms 且丢包率低于 2.5% 持续两个窗口时增加 125 kbps。范围为 200–1200 kbps。固定组保持 1200 kbps，两组都响应关键帧请求。控制器不读取模拟器的容量。

## 选择性重传如何工作

- 接收端用分片编号定位缺口。如果恰好丢失一整帧，也能通过前后帧的 RTP 序号推断缺失范围。序号按 16 位回绕计算。
- 重排等待结束后，只有估计帧龄低于 175 ms、缺少 1–3 包时才发请求。每个缺口只请求一次，额外最多等待 105 ms。超出预算就回退到关键帧恢复。
- 发送端以 512 个槽位缓存近期包。取包时核对帧号、序号和 200 ms 有效期。每包最多重发一次，同样受限速、排队和丢包影响。
- `--no-nack` 关闭重传，保留快速降速。`--legacy` 同时关闭重传和快速降速，用于与初版对照。`--fixed` 仅固定目标码率。
- 反馈走反向 UDP。常规报告为 12 字节。自定义 NACK 使用 `WL`、类型 2、包数、32 位帧号与 1–3 个 16 位序号，使用网络字节序。

## 如何看指标

- `target_kbps` 是发送目标，`encoded_kbps` 是窗口中的实际 H.264 字节数换算的码率，不含 RTP 头。
- `nack_requests` 是补包请求数，`resent_packets` 是重传入队尝试数，`repaired_frames` 是请求后成功解码的目标帧数。迟到的原始包也可能补齐缺口。
- `loss_pct` 为重排和恢复后的残余丢包率，根据已结算帧的缺失分片和 RTP 序列间隙估算。`queue_and_random_drops` 是模拟器当窗丢弃的包数，因排队和重排，两者可能落在不同窗口。收尾阶段完全丢失且没有后续帧的包无法仅靠序号推算。
- `packet_age_ms` 为采集起点到接收的平均包龄，包含编码和排队。无样本时以 500 ms 触发降速。`p95_ms` 是成功解码帧从采集起点到交给解码器的第 95 百分位耗时，不含屏幕显示。只看成功帧可能掩盖长时间卡顿。
- `longest_gap_ms` 统计相邻成功帧的最大时间间隔，包含起始等待与末尾停顿。CSV 按半秒统计，结束时排空队列的帧只计入终端总数。

## 从哪里读代码

| 文件 | 关注点 |
| --- | --- |
| [main.cpp](src/main.cpp) | 25 fps 事件循环、预览、反馈与 CSV |
| [video.cpp](src/video.cpp) | RAII 管理 FFmpeg 对象、测试画面、编解码 |
| [rtp.cpp](src/rtp.cpp) | Annex B、单 NAL、FU-A、网络字节序 |
| [link.hpp](src/link.hpp) | UDP、限速、反馈消息、码率控制 |
| [recovery.hpp](src/recovery.hpp) | 缺包识别、NACK 解析、限时发送缓存 |
| [receiver.hpp](src/receiver.hpp) | 乱序重排、丢帧恢复、统计 |
| [unit.cpp](tests/unit.cpp) | 分片回组、序号回绕、畸形包、控制器边界 |

[恢复测试](tests/recovery.cpp) 使用真实 H.264 编解码和可控时钟，注入缺包、迟到、重复以及重传超时，并检查恢复画面与完整码流解码结果一致。

本版是单进程实验，发送与接收共用单调时钟。RTP 使用动态载荷类型 96、90 kHz 时间戳和自定义扩展 `0x574c`（帧号、采集毫秒、分片下标、分片总数），反馈方向未模拟弱网。尚未实现标准 RTCP、跨主机时钟同步、FEC 或音频。可先修改 `Controller::update` 的恢复步长，再对照最长停顿和码率曲线观察取舍。

协议参考 [RFC 3550](https://www.rfc-editor.org/rfc/rfc3550) 和 [RFC 6184](https://www.rfc-editor.org/rfc/rfc6184)。
