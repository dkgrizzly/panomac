# PanoMac

**PanoMac** turns a **Panologic G1** zero client (`XC3S1600E-5FGG320C`, upgraded with a `4 MB` SPI flash) into a **Macintosh IIci**. It runs Motorola **68020** software on the `TG68K.C` CPU core with an unpatched Macintosh IIci ROM (`368CADFE`).

## What Works

- **CPU and Memory:** `TG68K.C` 68020 core (`25 MHz`) with a `32 KB` 2-way L1 cache (2-cycle hits and critical-word-first miss fills), `16 B` posted write-combining buffer (`BL=4` LPDDR burst writes) with tightened LPDDR read latency, `68030` PMMU instruction stub, and `24-bit` (`8 MB`) / `32-bit` (`24 MB`) addressing.
- **Floating-Point and SANE Acceleration:** NuBus Slot `$D` hardware mantissa math accelerator (`mac_fpu_math.v` using `8×` `MULT18X18SIO` multipliers for 3-cycle `64×64 -> 128` multiply, 33-cycle radix-4 `64-bit` divide/sqrt, and combinational `CLZ64`) with the slot-independent `.PanoFPU` `68882` F-Line coprocessor driver (`68020` fast paths) and the Classic Mac OS `PanoMath` Control Panel / `INIT` accelerating SANE `_FP68K` (`PACK 4`) and `_Elems68K` (`PACK 5`) with `68020` assembly fast paths.
- **Macintosh IIci ROM and Operating Systems:** Boots an unpatched user-supplied `512 KB` Macintosh IIci ROM (`368CADFE`), Macintosh **System 6**, and Macintosh **System 7**.
- **Video and 2D QuickDraw Acceleration:** Native RBV Slot `$0` video (`640x480` and `512x384` doubled to `1024x768`, `1-bit` to `8-bit` color and grayscale), NuBus Slot `$C` video (`.Display_Video_Pano`, `512x384` pixel-doubled to `1024x768` at `60 Hz`, `640x480` at `60 Hz`, and `800x600` at `60 Hz`, `1-bit` to `16-bit` RGB555 with a `16x16` hardware cursor overlay), and the Slot `$C` hardware 2D QuickDraw blitter (`OP_FILL`, `OP_BLIT`, `OP_EXPAND`, cached `OP_SCALE`, `16-bit` `addPin`/`subPin`/`blend`, and BT.601 YUV-to-RGB conversion) with the `.PanoQD` driver (`EraseRect`, `PaintRect`, `InvertRect`, `FillRect`, `FrameRect`, `ScrollRect`, `LineTo`, `Line`, `CopyBits`, `Color2Index` caching, and Control Panel toggles).
- **Sound:** Apple Sound Chip (`ASC`) stereo FIFO and 4-voice wavetable audio through the `WM8750BL` I2S codec.
- **USB Keyboard, Mouse, and UART KVM:** NuBus Slot `$9` `ISP1760` host driver (`.PanoUSB9`, backed by a hardware byte-swap MMIO alias and `16 B` burst LPDDR DMA engine) supports USB hubs, USB keyboards, USB mice, composite HID devices, Logitech Unifying receivers, and framed binary **UART KVM** keyboard/mouse/control injection.
- **USB Drives and 4 MB RAM/ROM Disk:** Supports USB flash drives (`_SCSIDispatch`, `32-bit` PIO / `16 B` burst LPDDR DMA, `32 KB` BOT transfers, multi-partition Apple Partition Map support, DDM driver detection, and Blue read / Red write activity LEDs), USB floppy drives (read, write, format, `2 MB` read-ahead/write-back cache, and boot auto-mount), and an up to `4 MB` warm-persistent LPDDR RAM disk loaded on demand from SPI flash when you hold `'R'` at startup or press `'R'` at the `"Press R for ROM Disk"` prompt (with progress bar).
- **Ethernet and AppleTalk:** NuBus Slot `$A` `KSZ8721BL` `10/100` MII controller (`8 RX / 1 TX` BRAM slots, hardware big-endian mode, DDP checksum check, and LPDDR burst DMA) and interrupt-driven `.ENET` driver (`EGetInfo`, `EWrite`, `ERead`, protocol handlers, multicast filters, and EtherTalk / AFP networking).
- **Power, Reset, Extensions, and Settings:** Supports Restart (keeping RAM disk contents), Shut Down low-power standby (VGA DPMS Off, clock gating, and LPDDR reset), front button control (wake, short-press Shut Down, `4-10 s` hard reset, `>=10 s` forced power-off), automatic persistent `256 B` PRAM in SPI flash, compile-time and PRAM-gated UART debug controls, the `PanoRAM` system extension, the `PanoMath` SANE accelerator Control Panel / `INIT`, and both the Classic Mac OS `PanoMac` Control Panel and standalone `PanoMac App` for video mode, QuickDraw acceleration, hardware cursor, UART debug, and RAM disk control.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the hardware design and [docs/MILESTONES.md](docs/MILESTONES.md) for full roadmap status.

## Quick Start

### Required Software

Install these tools on your build host:

- **Xilinx ISE 14.7** (must include `xst`, `ngdbuild`, `map`, `par`, `trce`, and `bitgen`, sourced from `/opt/Xilinx/14.7/ISE_DS/settings64.sh`)
- **68k Cross-Compiler:** `gcc-m68k-linux-gnu` and `binutils-m68k-linux-gnu` (`m68k-linux-gnu-gcc`, `m68k-linux-gnu-as`, `m68k-linux-gnu-objcopy`)
- **Build Utilities:** GNU `make` and `python3` (optional `python3-lz4` enables LZ4HC level 12 flash packing; a pure-Python LZ4 fallback is built in)
- **FPGA Programmer:** `openFPGALoader`

### Required Hardware and ROM

- A **Panologic G1** zero client upgraded to a `4 MB` SPI flash, with a JTAG programmer such as DirtyJTAG connected.
- A user-supplied `512 KB` Macintosh IIci ROM image saved at `build/mac_iici.rom` (expected Apple checksum `0x368CADFE` / CRC32 `0x46ADBF74`; never committed to git).

### Build Instructions

1. Copy your Macintosh IIci ROM to `build/mac_iici.rom`.
2. *(Optional)* Copy a bootable HFS disk image to `build/macrd6.dsk` (for System 6) or `build/macrd7.dsk` (for System 7); `build/macrd.dsk` is also supported.
3. Run the build targets:

```sh
make panomac-g1-bit slot9-decl slotA-decl slotC-decl slotD-decl panomac-g1-images spi-over-jtag-g1-bit panomac-cdev
```

This creates:

- `build/panomac_g1_base.bin` (base flash image without ROM disk)
- `build/panomac_g1_macrd6.bin` / `build/panomac_g1_macrd7.bin` / `build/panomac_g1_macrd.bin` (flash images with ROM disk, if `.dsk` files exist)
- `build/spi_over_jtag_g1.bit` (JTAG-to-SPI flash bridge bitstream)
- `build/mactools/` (`PanoMac.cdev.bin`, `PanoMacApp.bin`, `PanoRAM.bin`, `PanoMath.bin`, `PanoMac.cdev.hqx`, `PanoMacApp.hqx`, `PanoRAM.hqx`, `PanoMath.hqx`) and `build/panomac_tools.dsk` (`1.44 MB` floppy image with the `PanoMac` Control Panel, standalone `PanoMac App`, `PanoRAM` extension, and `PanoMath` SANE accelerator Control Panel / `INIT`)

### Flash Instructions

1. Flash the image to the Panologic G1 SPI flash (use `build/panomac_g1_base.bin`, `build/panomac_g1_macrd6.bin`, `build/panomac_g1_macrd7.bin`, or `build/panomac_g1_macrd.bin`):

```sh
openFPGALoader -c dirtyJtag -B build/spi_over_jtag_g1.bit -f --verify build/panomac_g1_base.bin
```

2. Reset the Panologic G1 to start from SPI flash:

```sh
openFPGALoader -c dirtyJtag -r
```

3. *(Optional)* Copy `PanoMac`, `PanoMac App`, `PanoRAM`, or `PanoMath` from `build/panomac_tools.dsk` (or unpack the `.bin` or `.hqx` files in `build/mactools/`) onto Mac OS to switch between `640x480` (RBV or Slot `$C`), `512x384` (RBV or Slot `$C` 2x), and `800x600` (Slot `$C`) video modes, toggle QuickDraw acceleration and hardware cursor, accelerate SANE floating-point math, and manage the `4 MB` RAM disk.

## License

GNU General Public License v3.0 or later (`GPL-3.0-or-later`). See [LICENSE](LICENSE). `TG68K.C` is copyright Tobias Gubener (`GPL-3.0-or-later`); see [rtl/third_party/tg68k/UPSTREAM.md](rtl/third_party/tg68k/UPSTREAM.md).
