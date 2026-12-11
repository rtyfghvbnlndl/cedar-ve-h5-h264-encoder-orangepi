# cedar-ve-h5

Out-of-tree **Allwinner Video Engine (VE) driver for the H5 (`sun50iw2p1`)**,
patched so that the vendor CedarC/CedarX userspace H.264 **encoder** actually
works on mainline Linux 5.4.

Tested on: **Orange Pi Zero Plus 2 (Allwinner H5)**, `5.4.65-sunxi64`, aarch64.

---

## Status

Working (hardware H.264 encode, High profile, 4:2:0):

| resolution | encode time | equivalent headroom |
|-----------:|------------:|--------------------:|
| 640x480    | 1.84 ms     | ~540 fps            |
| 1280x720   | 5.4-6.1 ms  | ~165 fps            |
| 1920x1080  | 11.9 ms     | ~84 fps             |

End-to-end with the on-board OV5640 camera:

```
OV5640 -> sun6i-csi (YU12) -> /dev/video0 -> encoder -> H.264
1280x720, 300 frames in 10.5 s  (= 28 fps, sensor-limited at ~28.6 fps)
~4.2 Mbit/s, decodes cleanly (PSNR 38.6 dB / SSIM 0.998 vs source)
```

The encoder is essentially free: 5.4 ms per 720p frame (~17% of a 33 ms frame
period). The bottleneck on that board is the sensor/CSI path, not the VE.

---

## The three bugs this driver fixes

The vendor driver imported for mainline 5.4 could configure the VE and write
H.264 headers, but `VE_ENC_AVC_STATUS_FINISH` never appeared and every encode
ended with `h264 encoder wait interrupt overtime`. Three independent defects:

### 1. The interrupt was never requested

`request_irq()` simply did not exist in the source. `/proc/interrupts` had no
VE entry at all, so the userspace library's completion wait could never be
satisfied. Fixed by registering the handler that was already written:

```c
request_irq(cedar_devp->irq, VideoEngineInterupt, IRQF_SHARED, "cedar-ve", cedar_devp);
```

### 2. `SET_VE_FREQ` used the AHB clock as the PLL parent

```c
struct clk *const ve_parent_pll_clk = cedar_devp->ahb_clk;   /* wrong */
```

`clk_set_rate()` on the AHB clock failed, so the VE stayed at 200 MHz while the
library asked for 360 MHz (`ioctl` returned 200000000). It now sets `pll-ve`
and the `ve` module clock. Verified:

```
pll-ve   360000000
ve       360000000
```

### 3. `IOCTL_WAIT_VE_EN` was a register-polling hack

It sampled `STM_BIT_LEN` / `STATUS` and reported success only if they *changed*
during the ioctl, which races with the (very fast) encoder and returns a false
timeout. It now waits on the interrupt wait queue, with a status fallback:

```
cedar-ve irq: modual=c01300c0 raw=00000261 ie=00000007
cedar-ve: WAIT_EN st=00000260 irq=1 len=0000cff8
```

`raw=0x261` shows `FINISH` (bit 0) was set all along; it was being cleared by
the driver's write-1-to-clear ack without anybody waking the waiter.

There is also a fourth, userspace-side issue documented in
[`docs/USERSPACE.md`](docs/USERSPACE.md): the CedarC library uses the 64-bit
`aw_ion` ioctl ABI (`_IOWR('I',0,0x20)`), which the old 32-bit shim rejected.
`ion_shim` now serves both ABIs.

---

## Layout

```
kernel/cedar_ve/    the VE driver (Allwinner BSP code, GPL-2.0+)
kernel/ion_shim/    CMA-backed /dev/ion shim (32- and 64-bit ABI)
tools/ve_probe.c    standalone sanity checker (env info, registers, clock)
scripts/            build / load / camera example
docs/               technical notes and userspace notes
```

## Build

Requirements: kernel headers for your running kernel, `gcc`, `make`.

```sh
make KDIR=/lib/modules/$(uname -r)/build
# or: KDIR=/path/to/linux-5.4.65 make
```

Cross-compiling:

```sh
make KDIR=/path/to/linux \
     ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
```

Modules are produced at
`kernel/cedar_ve/cedar_ve.ko` and `kernel/ion_shim/ion_shim.ko`.

## Load

```sh
sudo insmod kernel/ion_shim/ion_shim.ko
sudo insmod kernel/cedar_ve/cedar_ve.ko
```

`ion_shim` must be loaded first: the userspace encoder allocates its buffers
through `/dev/ion`.

> **Do not `rmmod cedar_ve`.** Its `__exit` path is intentionally a no-op
> (teardown deadlocks on this SoC). Reboot to replace the module.

## Verify

```sh
sudo tools/ve_probe /dev/cedar_dev
```

Expected output includes the IC version (`0x1718` for H5), the CMA pool
address, the MACC register base and the current VE clock.

`dmesg` should show:

```
cedar-ve: irq 34 registered
cedar-ve: freq req 360 MHz -> 360000000 Hz
```

and `/proc/interrupts` should grow for `cedar-ve` while encoding.

Verbose per-frame/per-interrupt diagnostics (the raw status words used to
debug the encoder) are off by default:

```sh
sudo insmod kernel/cedar_ve/cedar_ve.ko debug=1
```

---

## What is **not** in this repository

The userspace encoder itself — `libvencoder.so`, `libVE.so`, the CedarC
`base/` / `memory/` sources and `vencoder.h` — is **Allwinner proprietary
code** (`Copyright (c) 2008-2016 Allwinner Technology Co. Ltd. All rights
reserved`), published without any license grant. It is therefore **not**
redistributed here.

This repository contains only the kernel side, which is GPL-2.0+ and can be
shared freely. See [`docs/USERSPACE.md`](docs/USERSPACE.md) for what the
userspace stack needs and the legal caveat.

Nothing here is affiliated with or endorsed by Allwinner.

## License

GPL-2.0-or-later. See [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE) for the
provenance chain of the driver source.
