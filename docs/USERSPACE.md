# Userspace side (not included - and why)

This repository ships the **kernel** driver only. To get H.264 out of the VE
you also need a userspace encoder, and that part is Allwinner proprietary code.

## What the userspace stack is

| component | role | license |
|---|---|---|
| `libvencoder.so` | public encoder API (`VideoEncCreate`, `VideoEncodeOneFrame`, ...) | proprietary, no license grant |
| `libVE.so` | talks to `/dev/cedar_dev`, maps registers | proprietary |
| `libMemAdapter.so` | buffer allocation through `/dev/ion` | proprietary |
| `libcdc_base.so` | logging/utilities | proprietary |
| `vencoder.h` | API header | `All rights reserved` |

Sources for the last two exist (`base/`, `memory/`) and can be compiled, but
they carry `Copyright (c) 2008-2016 Allwinner Technology Co. Ltd. All rights
reserved` and the upstream mirror has **no LICENSE file at all**. The encoder
core itself (`libvenc_codec`), which actually programs the encoder registers,
is only distributed as a binary.

Because there is no license grant, those files cannot be redistributed here.

## What the driver expects from userspace

The kernel side is a stable, documented-by-code interface; anything that
speaks it will work:

1. open `/dev/cedar_dev`
2. `ioctl(0x101, &env)` - `{u32 phymem_start; u32 size; u32 macc;}`
3. `ioctl(0x107, mhz)` - set VE clock, returns the real rate
4. `mmap(NULL, 0x1000, ..., fd, 0x0F000000)` - register block
5. mmap the CMA pool / allocate through `/dev/ion` (`ion_shim`) for input,
   reconstruction, reference, sub-pixel, MB-info and bitstream buffers
6. `ioctl(0x103, timeout)` - wait for encoder completion (IRQ driven)

See [`H5-ENCODER.md`](H5-ENCODER.md) for the register programming sequence if
you want to write your own client instead of using the vendor library.

## Obtaining the vendor stack for testing

It circulates in Allwinner BSP trees and in the (unofficial) mirror
`github.com/aodzip/libcedarc`, which carries an aarch64 glibc build under
`library/toolchain-sunxi-aarch64-glibc/`. Use it at your own risk:

- for personal experimentation this is the usual practice;
- for a product you need a licence from Allwinner - the binaries come with no
  grant, and "it was on GitHub" is not a licence.

## Practical alternative if you need a redistributable stack

Use the mainline `cedrus` driver (GPL-2.0) with the V4L2 stateless encoder
uAPI and a GPL userspace. That path is entirely open, but the H5 encoder
variant is not supported by the current `cedrus` encoder code, so it means
writing the register sequence yourself (the notes in `H5-ENCODER.md` are a
starting point).

## Notes on the ion ABI

The aarch64 CedarC build uses the 64-bit `aw_ion` ioctl layout:

```
alloc   _IOWR('I', 0, 0x20)   {u64 len; u64 align; u32 heap_mask; u32 flags; u64 handle;}
free    _IOWR('I', 1, 0x08)   {u64 handle;}
map     _IOWR('I', 2, 0x10)   {u64 handle; s32 fd;}
custom  _IOWR('I', 6, 0x10)   {u32 cmd; u64 arg;}
```

`ion_shim` serves this and the older 32-bit layout, dispatching on
`_IOC_SIZE()`. The `custom` command `7` (`SUNXI_PHYS_ADDR`) is what the
encoder uses to learn the physical address of each buffer.
