# The userspace encoder (not included here)

This repository is the **kernel half** of the puzzle. To actually produce an
H.264 stream you also need Allwinner's userspace encoder, and that code is
proprietary — it cannot be redistributed from here.

This page tells you exactly where it lives upstream, how to build the two
libraries that are shipped only as sources, and what the legal situation is.

## Why nothing is bundled

| file | license status |
|---|---|
| `libvencoder.so`, `libVE.so`, `libvideoengine.so` | binary only, no license grant |
| `libvenc_codec` (the actual encoder core) | binary only, no license grant |
| `vencoder.h`, `veAdapter.h`, `memoryAdapter.h`, … | `Copyright (c) 2008-2016 Allwinner Technology Co. Ltd. All rights reserved` |
| `base/`, `memory/` sources | same header, "All rights reserved" |
| `EncoderTest.c` (reference demo) | same header |

The mirror repository below has **no LICENSE file at all** — `github.com/...`
API reports `license: null`. Without an explicit grant the default is "all
rights reserved", so none of it may be redistributed. Referencing paths is
fine; copying files into this repository is not.

`.gitignore` blocks `*.so`, `*.a` and `userspace/` so a local checkout cannot
be committed by accident.

## Where it lives upstream (exact paths)

Base: `https://github.com/aodzip/libcedarc` (unofficial mirror of an Allwinner
CedarC tree with an aarch64 glibc build).

```
library/toolchain-sunxi-aarch64-glibc/libvencoder.so     high-level encoder API
library/toolchain-sunxi-aarch64-glibc/libVE.so           /dev/cedar_dev ioctls + registers
include/vencoder.h                                       API header
include/veAdapter.h  include/memoryAdapter.h
include/cdc_config.h include/typedef.h include/sc_interface.h include/veInterface.h
base/include/log.h  base/include/CdcUtil.h
base/include/CdcMessageQueue.h  base/include/cdc_version.h  base/include/CdcSysinfo.h
base/CdcIonUtil.c  base/CdcMessageQueue.c  base/CdcSysinfo.c
memory/memoryAdapter.c
memory/ionMemory/ionAlloc.c
memory/ionMemory/ionAllocEntry.h  memory/ionMemory/ionAllocList.h
memory/secureMemory/secureAllocEntry.h
demo/vencoderDemo/EncoderTest.c
```

`avtimer.c` / `avtimer.h`, used by the demo, are in a sibling mirror:

```
https://github.com/CalvinXu17/libcedarc/tree/master/demo/vencoderDemo/
```

The aarch64 build expects glibc 2.17+, which any current distro has.

## Fetch + build for local testing

`scripts/fetch-userspace.sh.example` does the whole thing: downloads the files
above into `./userspace/`, builds the two missing libraries
(`libcdc_base.so`, `libMemAdapter.so`) from source, and links the demo.

```sh
cp scripts/fetch-userspace.sh.example /tmp/fetch-userspace.sh
sh /tmp/fetch-userspace.sh --yes            # creates ./userspace/
```

If the target board has no direct internet, run it on a PC and copy the
`userspace/` directory over. Behind a proxy:

```sh
HTTPS_PROXY=http://host:port sh /tmp/fetch-userspace.sh --yes
```

Then:

```sh
sudo insmod kernel/ion_shim/ion_shim.ko
sudo insmod kernel/cedar_ve/cedar_ve.ko
sudo LD_LIBRARY_PATH=./userspace/lib ./userspace/demoVencoder \
     -i frames.yuv -o out.264 -f 0 -s 720 -d 720 -n 30
```

`-f 0` selects H.264, `1` is JPEG, `-s`/`-d` accept 2160/1080/720/480/288.

## What the driver expects from a client

The kernel interface is small and stable; anything that speaks it works:

1. open `/dev/cedar_dev`
2. `ioctl(0x101, &env)` — `{u32 phymem_start; u32 size; u32 macc;}`
3. `ioctl(0x107, mhz)` — set VE clock, returns the real rate
4. `mmap(NULL, 0x1000, PROT_READ|PROT_WRITE, MAP_SHARED, fd, 0x0F000000)` —
   register block
5. allocate buffers through `/dev/ion` (this repo's `ion_shim`): input,
   reconstruction, reference, sub-pixel, MB info, bitstream
6. `ioctl(0x103, timeout)` — wait for encoder completion (interrupt driven)

Register programming and buffer-size formulas are documented in
[`H5-ENCODER.md`](H5-ENCODER.md) if you would rather write your own client.

### ion ABI

`ion_shim` accepts both layouts, dispatching on `_IOC_SIZE()`:

```
32-bit:  alloc _IOWR('I',0,20)  {u32 len,align,mask,flags,handle}
64-bit:  alloc _IOWR('I',0,32)  {u64 len; u64 align; u32 mask; u32 flags; u64 handle;}
both:    free  _IOWR('I',1,..)  map/share _IOWR('I',2|4,..)  custom _IOWR('I',6,..)
custom 7 = SUNXI_PHYS_ADDR  -> the encoder asks for each buffer's physical address
```

## Legal summary

- Personal experimentation / internal evaluation: the usual practice, at your
  own risk.
- Shipping it in a product: you need a licence from Allwinner. "It was on
  GitHub" is not a licence.
- If you need a licence-clean stack: the mainline `cedrus` driver is GPL-2.0
  and can be combined with your own client, but it does not currently implement
  the H5 encoder variant — you would write the register sequence yourself,
  starting from [`H5-ENCODER.md`](H5-ENCODER.md).
