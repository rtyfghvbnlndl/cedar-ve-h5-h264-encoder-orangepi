# AGENTS.md

Working instructions for AI coding agents in this repository.

> If you are a **human**, read [`README.md`](README.md) (English) or
> [`README.zh-CN.md`](README.zh-CN.md) (简体中文) instead — this file is about
> build/test loops and repo rules, not about using the driver.

## What this repository is

An out-of-tree Linux kernel driver for the Allwinner **H5 (`sun50iw2p1`)**
Video Engine, plus a CMA `/dev/ion` shim. Together they let Allwinner's
proprietary userspace H.264 encoder run on mainline Linux 5.4.

The interesting engineering is in `docs/H5-ENCODER.md`: three driver bugs that
prevented the encoder from ever finishing a frame. Read it before changing the
IRQ, clock or wait paths.

## Non-negotiable rules

1. **Never add Allwinner userspace material to the tree.** These files are
   proprietary ("All rights reserved", no license grant) and must not be
   committed, vendored, or pasted into this repository:

   ```
   libvencoder.so  libVE.so  libvideoengine.so
   libcdc_base.so  libMemAdapter.so  libcdc_*.so
   vencoder.h  veAdapter.h  memoryAdapter.h  veInterface.h  ve.h
   EncoderTest.c  h5enc  h5enc.c
   any file copied from a libcedarc / CedarC / CedarX tree
   ```

   They are only referenced by path in `docs/USERSPACE.md`. `.gitignore`
   blocks `*.so`, `*.a`, `userspace/` and captured media — keep it that way.

2. **Never remove `request_irq()`** and never restore the old
   `IOCTL_WAIT_VE_EN` polling loop. Both caused the original "wait interrupt
   overtime" failure. `cedar_ve.c` must keep:
   - `request_irq(cedar_devp->irq, VideoEngineInterupt, IRQF_SHARED, ...)`
   - the write-1-to-clear status ack in the IRQ handler
   - `SET_VE_FREQ` touching `pll-ve` and `ve`, never `ahb`

3. **Keep the GPL headers intact.** `kernel/cedar_ve/cedar_ve.c` must keep the
   Allwinner copyright + "GNU General Public License ... version 2 or later"
   block; `kernel/ion_shim/ion_shim.c` must keep its SPDX line. Changes to
   provenance belong in `NOTICE`.

4. **Never `rmmod cedar_ve`** on a test board. `__exit` is a deliberate no-op;
   teardown deadlocks. Reboot instead.

5. Do not commit build output (`*.ko`, `*.o`, `*.mod*`, `modules.order`) or
   captured video (`*.264`, `*.yuv`).

## Build

```sh
make KDIR=/lib/modules/$(uname -r)/build        # native
make -C tools                                   # ve_probe
```

Cross build:

```sh
make KDIR=/path/to/linux ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
```

The build must be **warning-free**. `-DMMAP_UNCACHABLE` is already defined in
the source; no extra `KCFLAGS` are needed.

## Test loop on real hardware

You need a board plus the Allwinner userspace encoder (not in this repo — see
`docs/USERSPACE.md` for the exact upstream paths and
`scripts/fetch-userspace.sh.example`).

```sh
# copy the tree to the board, then:
cd cedar-ve-h5
make KDIR=/path/to/linux-5.4.65
sudo insmod kernel/ion_shim/ion_shim.ko
sudo insmod kernel/cedar_ve/cedar_ve.ko
sudo tools/ve_probe
```

`ve_probe` must report `ic version 0x1718` and `ve clock 360000000 Hz`.

Then encode a few frames (needs the userspace stack):

```sh
ffmpeg -f lavfi -i testsrc=size=640x480:rate=30 -pix_fmt yuv420p \
       -frames:v 5 -y /tmp/t.yuv
LD_LIBRARY_PATH=<userspace>/lib ./demoVencoder -i /tmp/t.yuv -o /tmp/t.264 \
       -f 0 -s 480 -d 480 -n 5
ffprobe -count_frames -show_streams /tmp/t.264      # expect 5 frames, High profile
ffmpeg -loglevel warning -i /tmp/t.264 -f null -    # must print no decoder errors
```

Expected encoder timing on an H5 at 360 MHz: ~1.8 ms/frame at 640x480,
~5.5-6 ms at 720p, ~12 ms at 1080p.

## Failure signatures

| observation | meaning |
|---|---|
| `h264 encoder wait interrupt overtime` | no VE interrupt: check `grep cedar-ve /proc/interrupts`, then rule 2 |
| `WAIT_EN ... irq=0` with `debug=1` | the ISR is not waking the waiter |
| output is a flat/black picture | VE clock is not 360 MHz (`ve_probe`) |
| encoded size grows but frames are unreadable | input/plane layout wrong, not the encoder |
| kernel oops, or random userland segfaults after an encode | DMA wrote outside the buffer — usually full 32-bit addresses programmed into the AVC block, which takes `addr >> 8` |
| `ION_IOC_ALLOC` failure / crash at `si_addr=0x50` | `/dev/ion` missing or wrong ABI; this repo's shim handles both 32- and 64-bit layouts |
| `open /dev/cedar_dev: No such file` | module not loaded |

With `insmod cedar_ve.ko debug=1` the driver prints, per frame:

```
cedar-ve irq: modual=c01300c0 raw=00000261 ie=00000007
cedar-ve: WAIT_EN st=00000260 irq=1 len=0000cff8
```

`raw & 0x1` is `FINISH`; `irq=1` means the interrupt woke the waiter.

## File map

```
kernel/cedar_ve/cedar_ve.c   driver; vendor style, do not reformat wholesale
kernel/cedar_ve/cedar_ve.h   ioctl numbers, env-info struct, register bases
kernel/ion_shim/ion_shim.c   /dev/ion; dispatch on _IOC_SIZE() for 32/64-bit
tools/ve_probe.c             standalone, no external headers
docs/H5-ENCODER.md           root causes, register quirks, buffer formulas
docs/USERSPACE.md            what the userspace stack is, where to get it
NOTICE                       provenance chain (Allwinner -> aodzip -> here)
```

## Style

- `cedar_ve.c` is vendor code. Make surgical changes with `/* ... */` comments
  explaining *why*; do not reindent or restructure it.
- New code (shim, tools, scripts) should look like the existing files in this
  repo, not like the vendor driver.
- Shell scripts: `#!/bin/sh`, LF endings, `set -e`.
- Anything user-visible goes in `README.md`; agent-facing detail goes here.

## Definition of done

A change is complete when:

1. `make KDIR=...` and `make -C tools` build with no warnings;
2. on hardware, `ve_probe` shows `0x1718` and 360 MHz, and `cedar-ve` appears in
   `/proc/interrupts`;
3. an encode produces a stream that `ffprobe` counts correctly and `ffmpeg`
   decodes without errors;
4. `git status` shows no binaries, no `userspace/`, no captured media;
5. `NOTICE`/`LICENSE` were not weakened.
