[English](README.md) | **简体中文**

# 全志 H5 硬件 H.264 编码器（内核驱动）

> **AI agent / 自动化工具：** 请直接看 [`AGENTS.md`](AGENTS.md)，那里是给 agent
> 的工作规则、构建/测试流程和故障对照表，不必读这份面向人的说明。

本仓库是 **全志 H5（`sun50iw2p1`）Video Engine** 的 Linux 内核驱动。装上它，
主线的 Linux 5.4 就能用上芯片里的硬件 H.264 编码器：720p 每帧约 6 ms，
1080p 每帧约 12 ms，占用的 CPU 不到一个核。

已在 **Orange Pi Zero Plus 2（H5）**、内核 `5.4.65-sunxi64`、aarch64 上验证。

这个仓库要解决的是一个很实际的问题：H5 是 2016 年前后的芯片，官方固件多年没有
更新，常见的社区镜像也不再提供可用的硬件编码。这些板子物理上还好好的，但一涉及
视频就只能用 CPU 软编，功耗和发热都跟着上来。这个驱动把芯片自带的 H.264 编码器
重新接回主线内核，让这批旧硬件继续干活，把 CPU 留给别的任务。

---

## 为什么需要这个驱动

全志 BSP 驱动本来就会操作 VE，但移植到主线 5.4 之后有三个缺陷，导致编码器
永远编不完一帧，每次都停在：

```
h264 encoder wait interrupt overtime
```

| # | 缺陷 | 修复 |
|---|------|------|
| 1 | 驱动里**从未调用 `request_irq()`**，完成中断根本不存在 | 注册已有的中断处理函数（IRQ 34） |
| 2 | `SET_VE_FREQ` 把 **AHB 时钟**当成 PLL 父时钟，VE 一直停在 200 MHz | 正确设置 `pll-ve` 与 `ve` 到 360 MHz |
| 3 | `IOCTL_WAIT_VE_EN` 靠**轮询两个寄存器有没有变化**，与编码器抢跑 | 改成等待中断队列，并用 `FINISH` 位兜底 |

还有第四个问题在用户态：aarch64 版编码库用的是 **64 位 `aw_ion` ioctl ABI**，
旧的 shim 直接返回 ENOTTY，库拿到空指针就崩了。现在 `ion_shim` 两种 ABI 都支持。

完整的排查过程、寄存器细节和实测数据见
[`docs/H5-ENCODER.md`](docs/H5-ENCODER.md)。

## 仓库内容

| 组件 | 作用 |
|---|---|
| `kernel/cedar_ve/` | VE 驱动：`/dev/cedar_dev`、CMA 内存池、寄存器 mmap、中断、时钟 |
| `kernel/ion_shim/` | 基于 CMA 的 `/dev/ion`，编码器从它这里分配缓冲 |
| `tools/ve_probe.c` | 打印 IC 版本、CMA 池、VE 时钟、编码器状态 |
| `scripts/build.sh`、`scripts/load.sh` | 编译与加载脚本 |
| `docs/` | 编码器技术笔记、用户态说明 |

实测编码性能（High profile，4:2:0，360 MHz）：

| 分辨率 | 每帧耗时 | 理论余量 |
|-------:|---------:|---------:|
| 640x480 | 1.8 ms | 约 540 fps |
| 1280x720 | 5.4 – 6.1 ms | 约 165 fps |
| 1920x1080 | 11.9 ms | 约 84 fps |

接板上 OV5640 摄像头端到端：1280x720 约 28 fps（这块板子上摄像头自身上限约
28.6 fps），码率约 4.2 Mbit/s，解码无错误。

## 环境要求

- 全志 H5 开发板，使用主线 `sun50i-h5` 设备树（VE 节点已经存在：
  `video-codec@1c0e000` / `allwinner,sun50i-h5-video-engine`）
- Linux 5.4 及其头文件（其他版本可能可以，但只在 5.4 上验证过）
- `gcc`、`make`

## 快速开始

```sh
# 1. 编译
make KDIR=/lib/modules/$(uname -r)/build

# 2. 加载（顺序不能反，ion 先）
sudo insmod kernel/ion_shim/ion_shim.ko
sudo insmod kernel/cedar_ve/cedar_ve.ko

# 3. 确认硬件有响应
sudo tools/ve_probe
```

期望输出：

```
device      : /dev/cedar_dev
env.size    : 32 MiB
ve clock    : 360000000 Hz
ic version  : 0x1718 (0xf0=0x17180040 0xe0=0x00000000)
summary     : VE 0x1718, 360 MHz
```

此时 `/proc/interrupts` 里应该出现一行 `cedar-ve`。

> **不要 `rmmod cedar_ve`。** 它的卸载路径是故意留空的——在这颗芯片上完整拆除
> 会死锁。要换模块就重启。

[`scripts/load.sh`](scripts/load.sh) 是带内核日志输出的加载脚本。

## 真正编出一段视频

本仓库只是**内核那一半**。编码器本身是全志的用户态库，不能放在这里分发。

想本地试跑：

```sh
cp scripts/fetch-userspace.sh.example /tmp/fetch-userspace.sh
sh /tmp/fetch-userspace.sh --yes      # 从上游下载并编译到 ./userspace/
sudo LD_LIBRARY_PATH=./userspace/lib ./userspace/demoVencoder \
     -i frames.yuv -o out.264 -f 0 -s 720 -d 720 -n 30
```

[`docs/USERSPACE.md`](docs/USERSPACE.md) 里写了上游的**确切路径**、许可证状况，
以及驱动实现的 ion ABI。摄像头取流的示例见
`scripts/camera_to_h264.sh.example`：

```
OV5640 -> sun6i-csi (YU12) -> /dev/video0 -> 编码器 -> H.264
```

## 常见问题

| 现象 | 原因 |
|---|---|
| `h264 encoder wait interrupt overtime` | VE 中断没注册，先看 `grep cedar-ve /proc/interrupts` |
| 能编，但画面全黑/纯色 | VE 时钟低于 300 MHz，`ve_probe` 应显示 360 MHz |
| 内核内存被写坏、用户态随机段错误 | 往 AVC 段写了完整 32 位地址——那段寄存器要的是 `addr >> 8` |
| `open /dev/cedar_dev: No such file` | `cedar_ve.ko` 没加载 |
| `ION_IOC_ALLOC` 失败 / 库内部崩溃 | `/dev/ion` 缺失，或用的不是本仓库的 shim |

需要详细的调试输出（每次中断、每帧一行）：

```sh
sudo insmod kernel/cedar_ve/cedar_ve.ko debug=1
```

## 目录结构

```
kernel/cedar_ve/    VE 驱动            （全志 BSP，GPL-2.0+）
kernel/ion_shim/    /dev/ion shim      （本项目，GPL-2.0）
tools/              ve_probe
scripts/            编译 / 加载 / 摄像头示例
docs/               编码器笔记、用户态说明
AGENTS.md           给 AI 编码 agent 的工作说明
```

## 许可证

**GPL-2.0-or-later**，详见 [`LICENSE`](LICENSE) 与 [`NOTICE`](NOTICE)。

驱动源自全志的 `drivers/media/cedar_ve`，其本身以 GPL-2.0-or-later 发布，
因此本仓库沿用同一许可证，并保留原始版权声明。

全志的用户态编码器（`libvencoder.so`、`libVE.so`、CedarC 源码、`vencoder.h`）
是专有代码，**不在**本仓库内。

本项目与全志公司无关，未获其背书。"Allwinner" 是全志科技股份有限公司的商标。
