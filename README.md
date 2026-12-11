**English** | [简体中文](README.zh-CN.md)

# Hardware H.264 encoder for Allwinner H5 (kernel driver)

> **AI agents:** stop here and read [`AGENTS.md`](AGENTS.md) instead — it has
> the rules, the build/test loop, and the failure signatures for this repo.

This repository contains a Linux kernel driver for the **Allwinner Video
Engine (VE) on the H5 / `sun50iw2p1`**. With it, the on-chip H.264 encoder
works on mainline Linux 5.4 — it encodes 720p in about 6 ms per frame and
1080p in about 12 ms, using a fraction of one CPU core.

Tested on an **Orange Pi Zero Plus 2 (H5)**, kernel `5.4.65-sunxi64`, aarch64.

This repository exists for a practical reason: the H5 dates from around 2016,
official firmware has not been updated in years, and the usual community images
ship no working hardware encoder. The boards themselves are still fine, but
anything involving video falls back to software encoding, with the power draw
and heat that implies. This driver brings the chip's own H.264 encoder back to
mainline Linux, so these old boards keep working and the CPU stays free for
other things.

---

## Why this exists

The Allwinner BSP driver already knew how to talk to the VE, but in its
mainline 5.4 form three defects kept the encoder from ever finishing a frame.
Every encode ended with `h264 encoder wait interrupt overtime`.

| # | Defect | Fix |
|---|--------|-----|
| 1 | `request_irq()` was never called, so the completion interrupt did not exist | register the existing handler (IRQ 34) |
| 2 | `SET_VE_FREQ` used the AHB clock as the PLL parent, so the VE stayed at 200 MHz | set `pll-ve` + `ve` to the requested 360 MHz |
| 3 | `IOCTL_WAIT_VE_EN` polled two registers for *changes*, racing with the encoder | wait on the interrupt queue, fall back to `FINISH` |

There is a fourth, userspace-side issue: the aarch64 encoder library speaks
the 64-bit `aw_ion` ioctl ABI, which the old shim rejected. `ion_shim` now
serves both ABIs.

The full debugging story, register notes and measurements are in
[`docs/H5-ENCODER.md`](docs/H5-ENCODER.md).

## What you get

| component | what it does |
|---|---|
| `kernel/cedar_ve/` | the VE driver: `/dev/cedar_dev`, CMA pool, register mmap, IRQ, clock |
| `kernel/ion_shim/` | CMA-backed `/dev/ion` that the encoder allocates buffers from |
| `tools/ve_probe.c` | prints IC version, CMA pool, VE clock, encoder status |
| `scripts/build.sh`, `scripts/load.sh` | build and load helpers |
| `docs/` | encoder notes and the userspace situation |

Measured encode throughput (High profile, 4:2:0, 360 MHz):

| resolution | per frame | headroom |
|-----------:|----------:|---------:|
| 640x480    | 1.8 ms    | ~540 fps |
| 1280x720   | 5.4 – 6.1 ms | ~165 fps |
| 1920x1080  | 11.9 ms   | ~84 fps  |

End-to-end from the on-board OV5640: 1280x720 at ~28 fps (the sensor's own
ceiling on this board is ~28.6 fps), ~4.2 Mbit/s, decodes cleanly.

## Requirements

- Allwinner H5 board with the mainline `sun50i-h5` device tree (the VE node is
  already present as `video-codec@1c0e000` / `allwinner,sun50i-h5-video-engine`)
- Linux 5.4 with headers for that kernel (other versions may work; only 5.4
  was tested)
- `gcc`, `make`

## Quick start

```sh
# 1. build
make KDIR=/lib/modules/$(uname -r)/build

# 2. load (order matters: ion first)
sudo insmod kernel/ion_shim/ion_shim.ko
sudo insmod kernel/cedar_ve/cedar_ve.ko

# 3. check that the hardware answers
sudo tools/ve_probe
```

Expected:

```
device      : /dev/cedar_dev
env.size    : 32 MiB
ve clock    : 360000000 Hz
ic version  : 0x1718 (0xf0=0x17180040 0xe0=0x00000000)
summary     : VE 0x1718, 360 MHz
```

`/proc/interrupts` should now contain a `cedar-ve` line.

> **Do not `rmmod cedar_ve`.** Its exit path is a no-op on purpose; teardown
> deadlocks on this SoC. Reboot to reload the module.

See [`scripts/load.sh`](scripts/load.sh) for a version that also prints the
kernel log.

## Actually encoding something

This repository is the **kernel half**. The encoder itself is an Allwinner
userspace library that cannot be redistributed here.

To try it locally:

```sh
cp scripts/fetch-userspace.sh.example /tmp/fetch-userspace.sh
sh /tmp/fetch-userspace.sh --yes      # downloads upstream, builds ./userspace/
sudo LD_LIBRARY_PATH=./userspace/lib ./userspace/demoVencoder \
     -i frames.yuv -o out.264 -f 0 -s 720 -d 720 -n 30
```

[`docs/USERSPACE.md`](docs/USERSPACE.md) lists the exact upstream paths, the
licence situation, and the ion ABI the driver implements. For a starting point
on feeding it from the camera, see `scripts/camera_to_h264.sh.example`:

```
OV5640 -> sun6i-csi (YU12) -> /dev/video0 -> encoder -> H.264
```

## Troubleshooting

| symptom | likely cause |
|---|---|
| `h264 encoder wait interrupt overtime` | VE interrupt not registered — check `grep cedar-ve /proc/interrupts` |
| encoder runs but output is a black / flat picture | VE clock below ~300 MHz — `ve_probe` should report 360 MHz |
| kernel memory corruption, random segfaults | something writing full 32-bit addresses into the AVC block; those registers take `addr >> 8` |
| `open /dev/cedar_dev: No such file` | `cedar_ve.ko` not loaded |
| `ION_IOC_ALLOC` / crash inside the library | `/dev/ion` missing or the shim is not the one from this repo |

Enable verbose diagnostics (one line per interrupt and per frame):

```sh
sudo insmod kernel/cedar_ve/cedar_ve.ko debug=1
```

## Repository layout

```
kernel/cedar_ve/    VE driver          (Allwinner BSP, GPL-2.0+)
kernel/ion_shim/    /dev/ion shim      (this project, GPL-2.0)
tools/              ve_probe
scripts/            build / load / camera example
docs/               encoder notes, userspace notes
AGENTS.md           working notes for AI coding agents
```

## License

**GPL-2.0-or-later.** See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE).

The driver derives from Allwinner's `drivers/media/cedar_ve`, which is
published under GPL-2.0-or-later, so this repository stays under the same
license and includes the original copyright notices.

The Allwinner userspace encoder (`libvencoder.so`, `libVE.so`, CedarC sources,
`vencoder.h`) is proprietary and is **not** part of this repository.

Not affiliated with or endorsed by Allwinner. "Allwinner" is a trademark of
Allwinner Technology Co., Ltd.
