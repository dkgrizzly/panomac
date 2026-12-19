# PanoMac

**PanoMac** turns the unmodified **Panologic G1** zero client (`XC3S1600E-5FGG320C`) into a **Macintosh IIci** running Motorola **68020** software (`TG68K.C`), Macintosh **System 6** (24-bit) and **System 7** (24-bit / 32-bit), native **RBV** `512×384` / `640×480` color & grayscale VGA video, **Apple Sound Chip** I2S audio, and **NuBus** USB & Ethernet expansion.

## Highlights

- **CPU & Memory:** `TG68K.C` in 68020 mode (`25 MHz` synchronous to `100 MHz` LPDDR), `24 MB` Mac RAM in 32-bit mode (`8 MB` in 24-bit mode), lightweight `68030` PMMU stub + 24/32-bit hardware address translator.
- **Unpatched Mac IIci ROM (`368CADFE`):** User-supplied `build/mac_iici.rom` (`524288` bytes, expected Apple ROM checksum `0x368CADFE` / CRC32 `0x46ADBF74`, never committed to git) and LZ4-compressed alongside the FPGA bitstream inside G1's stock `1 MB` `M25P80` SPI flash.
- **RBV Slot `$0` Video + Single-BRAM Scanline Buffer:** Native `1/2/4/8-bit` grayscale & color via Ariel CLUT; `512×384` mode double-scans to `1024×768@60Hz` (`65 MHz`) with zero LPDDR reads on odd lines, alongside `640×480@60Hz`.
- **NuBus Slot `$9` USB (Pure 68k Decl ROM):** Reuses G1's `ISP1760BE` + `USB2513` hub to adapt USB keyboards/mice (ADB), USB UFI floppies (`.Sony`), and USB flash drives (`_SCSIDispatch` / NuBus boot driver).
- **NuBus Slot `$A` Ethernet & ASC Audio:** `KSZ8721BL` `10/100` MII `.ENET` driver + `ASC` wavetable/FIFO audio to `WM8750BL`.

See [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) for the complete hardware design and [docs/MILESTONES.md](docs/MILESTONES.md) for the **M0–M9** roadmap.

## Quick Start (M0)

```sh
# Verify user-supplied Mac IIci ROM at build/mac_iici.rom (never committed)
make check-rom

# Run M0 RTL simulation and repository hygiene checks
make test-smoke check-licenses check-privacy

# Build G1 smoke bitstream and check TG68K.C synthesis (requires Xilinx ISE 14.7)
make smoke-g1-bit tg68k-xst-check
```

## License

GNU General Public License v3.0 or later (`GPL-3.0-or-later`). See [LICENSE](LICENSE). TG68K.C is copyright Tobias Gubener (`GPL-3.0-or-later` / GPLv3 compatible); see [rtl/third_party/tg68k/UPSTREAM.md](rtl/third_party/tg68k/UPSTREAM.md).
