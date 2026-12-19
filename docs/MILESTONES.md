# PanoMac Milestone Roadmap

Each milestone is verified in simulation and/or Xilinx ISE 14.7 before committing with an ASD-STE100 commit message.

---

## M0 — Repository, Architecture Docs, G1 Gateware Skeleton & TG68K.C
- **Scope:**
  - Initialize `~/panologic/panomac` (`GPL-3.0-or-later`), `.gitignore` (excluding `build/` and all ROM/binary artifacts), `docs/ARCHITECTURE.md`, `docs/MILESTONES.md`, and `README.md`.
  - Copy reusable G1 RTL (`clock_reset_gen.v`, `smoke_top.v`, `lpddr_ctrl.v`, `lpddr_phy_s3e.v`, `spi_master.v`, `boot_sram.v`, `idt_i2c_ctrl.v`, `isp1760_bridge.v`, `eth_mac.v`, `eth_mdio.v`, `eth_crc32.v`, `eth_crc32_8b.v`, `dp_bram_8x32.v`, `uart_dbg.v`, `gpio_ctrl.v`), `constraints/pano_g1.ucf`, `constraints/smoke_g1.ucf`, and flashing/hygiene tools.
  - Vendor `TobiFlex/TG68K.C` VHDL sources under `rtl/third_party/tg68k/`.
  - Add `tools/check_rom.py` (`make check-rom`) to verify that user-supplied `build/mac_iici.rom` is present and `524288` bytes (printing a warning if Apple ROM checksum `0x368CADFE` or CRC32 `0x46ADBF74` differs).
- **Verification:**
  - `make test-smoke check-licenses check-privacy` passes.
  - `make check-rom` passes when `build/mac_iici.rom` is supplied.
  - `make smoke-g1-bit` closes XC3S1600E timing with `0` errors.
  - `make tg68k-xst-check` synthesizes `TG68KdotC_Kernel` in ISE `xst` cleanly for `xc3s1600e-5-fg320`.

## M1 — TG68K.C SoC, 32 MB LPDDR, L1 Cache, 24/32-Bit MMU Stub & 68k Boot Stub
- **Scope:**
  - Set up `ghdl` (VHDL -> Verilog netlist for Verilator) and `m68k-linux-gnu-gcc` + `vasm68k_mot`.
  - Wrap `TG68K.C` (`CPU="11"`, 68020 32-bit bus @ `25 MHz`) with an L1 cache (`~10 RAMB16`), `lpddr_ctrl` bridge (`100 MHz`), 24-bit/32-bit hardware address translator, lightweight `68030` PMMU instruction stub (`PMOVE`/`PFLUSH`/`PTEST`), and ROM write-protection.
  - Implement 68k internal BRAM boot stub that calibrates LPDDR, configures `IDT ICS307M` + `USB2513`, unpacks LZ4-compressed `368CADFE` ROM into upper LPDDR (`$4080_0000`), and transfers control to the Mac IIci reset vector.
- **Verification:**
  - Verilator SoC testbench verifies 68k boot stub, LZ4 ROM decompress, 24-bit/32-bit address translation, PMMU stub, and L1 cache coherency against LPDDR.

## M2 — VIA1, RBV/VIA2, Persistent PRAM/RTC & Unpatched Mac IIci ROM Boot
- **Scope:**
  - Implement `6522` VIA1 (`$50F00000`, `60.15 Hz` VBL, timers, RTC/PRAM shift, `SwapMMUMode`), RBV/VIA2 (`$50F26000`), persistent `256 B` PRAM SPI flash sector, and minimal `SCC`/`SWIM`/`53C80` probe stubs.
- **Verification:**
  - Boot the unpatched `368CADFE` Mac IIci ROM in Verilator through hardware diagnostics, Happy/Sad Mac checks, and Slot Manager scan until it enters the blinking `?` floppy search loop (`0` bus-error traps).

## M3 — Native RBV Slot `$0` Video, Ariel CLUT & Single-BRAM Scanline Buffer
- **Scope:**
  - Implement RBV onboard video + Ariel `256×24` CLUT DAC driving G1's `TI THS8135` VGA DAC (`IDT ICS307M` dynamic clock selection).
  - Single-BRAM (`1 RAMB16`, `2 KB`) scanline buffer supporting:
    - `512×384` (Apple 12" RGB sense `2`) double-scanned to `1024×768@60Hz` (`65.000 MHz`) with **zero LPDDR reads on odd scanlines**.
    - `640×480@60Hz` (Apple 13" RGB sense `6`, `25.175 MHz`).
  - Full `1-bit`, `4-bit`, and `8-bit` grayscale & color modes selectable via persistent sense config / front button.
- **Verification:**
  - Capture rendered Mac IIci QuickDraw screen frames (boot gray desktop + `?` floppy icon) from Verilator in `512×384` (doubled) and `640×480` across `1/4/8-bit` color & grayscale, and verify ISE `65 MHz` pixel-domain timing closure.

## M4 — NuBus Interconnect & Slot `$9` USB Bridge + Decl ROM Framework
- **Scope:**
  - Implement NuBus slot decoder (`$F900_0000–$FAFF_FFFF`), Slot `$9` `isp1760_bridge` + `USB2513` I2C interface, and Slot `$9` Decl ROM shadow (`$F9FF_0000`, valid Apple sResources + FHeader CRC).
- **Verification:**
  - Unpatched `368CADFE` Mac IIci ROM Slot Manager detects Slot `$9`, executes PrimaryInit/SecondaryInit, and opens the skeleton Slot `$9` driver in Verilator.

## M5 — 68k USB Stack: HID Keyboard & Mouse (ADB / Event Shim)
- **Scope:**
  - Port ISP1760 + `USB2513` hub enumeration and USB HID keyboard/mouse polling directly into the 68k Slot `$9` Decl ROM (`60 Hz` VBL/VIA poll + event injection into Mac OS ADB/Event Manager).
- **Verification:**
  - Verilator USB HID device test confirms keystrokes and mouse movements appear cleanly inside Mac OS System 6 & 7.

## M6 — 68k USB Stack: Mass Storage (SCSI Shim) & USB Floppy (`.Sony` Shim)
- **Scope:**
  - Implement USB Mass Storage Bulk-Only Transport (`BOT`) in the 68k Slot `$9` Decl ROM exposing raw Apple Partition Map / HFS USB flash drives via `_SCSIDispatch` + bootable NuBus block driver.
  - Implement USB UFI floppy support in the Slot `$9` Decl ROM hooking `.Sony` (`1.44 MB` HD / `720 KB` DD).
- **Verification:**
  - Boot real Macintosh System 6 (`24-bit`) and System 7 (`32-bit`) disk images via simulated USB flash & USB UFI floppy in Verilator to the Finder desktop.

## M7 — Apple Sound Chip (`ASC`) -> `WM8750BL` Audio
- **Scope:**
  - Implement `ASC` (`$50F14000`) dual `1 KB` stereo FIFOs + 4-voice wavetable synthesizer bridged to `WM8750BL` over I2S (`audio_i2s_dma`-derived transmitter).
- **Verification:**
  - Icarus + Verilator verify Mac IIci startup chime and System 7 alert sound waveforms at I2S pins (`DACLRC`/`DACDAT`).

## M8 — NuBus Slot `$A` Ethernet (`KSZ8721BL` + `.ENET` Decl ROM)
- **Scope:**
  - Map G1's `eth_mac` (`KSZ8721BL` 10/100 MII) into NuBus Slot `$A` (`$FA00_0000`) and build a `68k` `.ENET` Slot `$A` Decl ROM driver compatible with MacTCP, Open Transport, and AppleTalk.
- **Verification:**
  - Icarus + Verilator loopback and AppleTalk/ARP frame transmit/receive tests pass.

## M9 — Unified 1 MB SPI Flash Packaging, Timing Closure & G1 Hardware Bring-Up
- **Scope:**
  - Pack compressed `XC3S1600E` bitstream, LZ4-compressed `368CADFE` ROM, Decl ROMs, and `PTCF`/PRAM sectors into stock `1 MB` `M25P80` SPI flash image (`tools/pack_panomac.py`), plus optional uncompressed `4 MB` flash layout.
  - Close all ISE `XC3S1600E-5FGG320C` timing constraints (`0` errors, `<= 36 RAMB16`).
  - Hardware bring-up & System 6/7 verification on a connected Panologic G1 unit.

## M10 (Optional) — FAT32 Disk Image Mounting from USB Sticks
- **Scope:**
  - Add read/write FAT32 container parsing in the Slot `$9` Decl ROM to mount `.hda`/`.dsk`/`.img` files from standard FAT32 USB flash drives as SCSI disks and `.Sony` floppies.
