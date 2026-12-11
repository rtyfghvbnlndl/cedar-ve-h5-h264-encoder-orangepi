# H5 (sun50iw2p1) hardware H.264 encoder - notes

These are the findings that turned a driver that could configure the VE but
never completed a frame into a working encoder on mainline 5.4.

## Hardware as seen from userspace

- VE register block at `0x01c0e000`, 4 KiB, mappable through
  `/dev/cedar_dev` at offset `0x0F000000`.
- IC version `0x1718` (H5). Reported in `VE_TOP` at `0xf0` (or `0xe0` on some
  parts); the userspace library accepts either.
- Encoder sub-blocks:
  - `0xa00` - ISP (input staging / format conversion)
  - `0xb00` - AVC/H.264 encoder
  - `0xe00` - JPEG encoder

## Symptom

`VE_MODE` accepted the configuration, the bit writer worked
(`VE_ENC_AVC_STATUS_PUT_BITS_READY`, bit 9, was set, `STM_BIT_LEN = 0x4e`
after the SPS/PPS/slice header), but `FINISH` (bit 0) never appeared and the
coded buffer contained only the headers. The library reported:

```
error: h264EncFrame: h264 encoder wait interrupt overtime
```

The same happened with JPEG, and with the vendor H3 userspace library, which
is why it looked like an "H5 encoder is different" problem. It was not.

## Root cause 1 - no interrupt was ever requested

`grep request_irq` on the driver returned nothing. The handler existed
(`VideoEngineInterupt()`), it was simply never registered, so:

- `/proc/interrupts` had no `cedar-ve` line;
- `IOCTL_WAIT_VE_EN` could never be satisfied by an interrupt;
- the driver acked status bits write-1-to-clear *without* waking anyone.

Registering it fixed the wait. The interrupt does fire:

```
cedar-ve irq: modual=c01300c0 raw=00000261 ie=00000007
```

`0x261`: bit 0 (`FINISH`) **was set** - the hardware had finished. It was
being cleared by the W1C ack before anybody looked.

## Root cause 2 - wrong clock

`SET_VE_FREQ` used `cedar_devp->ahb_clk` as the "PLL parent":

```c
struct clk *const ve_parent_pll_clk = cedar_devp->ahb_clk;  /* AHB! */
```

`clk_set_rate(ahb, 360 MHz)` fails, so the VE stayed at 200 MHz while
`libvencoder` asked for 360 MHz (the ioctl returned `200000000`). With
`pll-ve` set correctly:

```
pll-ve   360000000
ve       360000000
```

## Root cause 3 - the wait was a polling hack

The driver's `IOCTL_WAIT_VE_EN` sampled `STM_BIT_LEN` and `STATUS` and
reported success only if they *changed during the ioctl*. A 352x288 frame
finishes faster than the ioctl is entered, so nothing changed and the library
saw a timeout. It now waits on the IRQ wait queue and falls back to reading
`FINISH`:

```
cedar-ve: WAIT_EN st=00000260 irq=1 len=0000cff8
```

`irq=1` = woken by the interrupt; `len` grows every frame.

## Register quirks worth knowing

- The AVC block takes addresses **shifted right by 8** (units of 256 bytes):
  a buffer at physical `0x5be00000` is programmed as `0x001be000`. The ISP
  block at `0xa00` takes full 32-bit addresses. Writing full addresses to the
  AVC block points the DMA far outside the buffer and corrupts memory - which
  is exactly what happened during the first experiments.
- `VE_MODE` must have `DEC_DISABLED` (bits 3:0 = 7), `ENC_ENABLE` (bit 7) and
  `ENC_ISP_ENABLE` (bit 6); the vendor library also sets `RAMPD` (bit 31).
- Buffer sizes (from the Bootlin cedrus encoder, they match H5):

```
mb_info   = ceil(width_mbs / 32) * 4096
subpix_w  = ALIGN_DOWN((width_mbs + 47) * 2 / 3, 32) + ALIGN(width_mbs, 32) * 2
subpix_h  = (height_mbs * 16 + 72) / 8
rec_luma  = ALIGN(width_mbs, 2) * 16 * ALIGN(height_mbs + 1, 4) * 16
rec_chroma= ALIGN(width_mbs, 2) * 16 * ALIGN(ceil(height_mbs / 2), 4) * 16
```

## Measured

High profile, 4:2:0, 360 MHz:

| resolution | per frame | headroom |
|-----------:|----------:|---------:|
| 640x480    | 1.84 ms   | ~540 fps |
| 1280x720   | 5.4-6.1 ms| ~165 fps |
| 1920x1080  | 11.9 ms   | ~84 fps  |

720p output at default settings is ~4.2 Mbit/s for camera content; decoded
output matches the source at PSNR 38.6 dB / SSIM 0.998 (testsrc) and
54.5 dB (static photo).

## Camera path

`OV5640 -> sun6i-csi` can deliver `YU12` (I420) directly, which is the
encoder's native input format, so no colour conversion is needed. On the test
board 1280x720 caps at ~28.6 fps and 1920x1080 at ~26.7 fps; 1080p from this
sensor produced corrupt raw frames on this driver, independently of the
encoder.

## References

- Bootlin `cedrus` H.264 encoder driver (`cedrus/h264-encoding` branch) -
  register map and status bits.
- Allwinner BSP `drivers/media/cedar_ve` (GPL-2.0+) - the driver itself.
- Jens Kuske's cedar experiments - early sequence probing.
