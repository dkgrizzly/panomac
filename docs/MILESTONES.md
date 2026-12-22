# PanoMac Milestone Roadmap

Each milestone is verified in simulation, Xilinx ISE 14.7 synthesis/timing, and/or Panologic G1 hardware before committing with an ASD-STE100 commit message.

---

## Status Summary

| Milestone | Scope | Status |
| :--- | :--- | :--- |
| **M0** | Repository, Architecture Docs, G1 Gateware Skeleton & TG68K.C | **Complete** |
| **M1** | TG68K.C SoC, 32 MB LPDDR, L1 Cache, 24/32-Bit MMU Stub & 68k Boot Stub | **Complete** |
| **M2** | VIA1, RBV/VIA2, Persistent PRAM/RTC, Power/Reset Control & Unpatched Mac IIci ROM Boot | **Complete** |
| **M3** | Native RBV Slot `$0` Video, Ariel CLUT & Single-BRAM Scanline Buffer | **Complete** |
| **M4** | NuBus Interconnect & Slot `$9` USB Bridge + Decl ROM Framework | **Complete** |
| **M5** | 68k USB Stack: HID Keyboard & Mouse (ADB / Event Shim) | **Complete** |
| **M6** | 68k USB Stack: Mass Storage (SCSI Shim), USB Floppy (`.PanoUSB9`) & ROM Disk | **Complete** |
| **M7** | Apple Sound Chip (`ASC`) -> `WM8750BL` I2S Audio | **Complete** |
| **M8** | NuBus Slot `$A` Ethernet (`KSZ8721BL` + `.ENET` Decl ROM) | **Complete** |
| **M9** | 4 MB SPI Flash Packaging, Timing Closure & G1 Hardware Bring-Up | **In Progress (Core G1 Bring-Up Complete)** |
| **M10** | On-Demand ROM Disk (`'R'` Key Boot & `'?'` Screen Prompt) | **Remaining** |
| **M11** | *(Optional)* FAT32 Disk Image Mounting from USB Sticks | **Remaining** |

---

## M0 — Repository, Architecture Docs, G1 Gateware Skeleton & TG68K.C — Complete
- **Scope:**
  - Initialize `~/panologic/panomac` (`GPL-3.0-or-later`), `.gitignore` (excluding `build/` and all ROM/disk/binary artifacts), `docs/ARCHITECTURE.md`, `docs/MILESTONES.md`, and `README.md`.
  - Copy reusable G1 RTL (`clock_reset_gen.v`, `smoke_top.v`, `lpddr_ctrl.v`, `lpddr_phy_s3e.v`, `spi_master.v`, `idt_i2c_ctrl.v`, `isp1760_bridge.v`, `eth_mac.v`, `eth_mdio.v`, `eth_crc32.v`, `eth_crc32_8b.v`, `dp_bram_8x32.v`, `uart_dbg.v`, `gpio_ctrl.v`), `constraints/smoke_g1.ucf`, and flashing/hygiene tools.
  - Vendor `TobiFlex/TG68K.C` VHDL sources under `rtl/third_party/tg68k/`.
  - Add `tools/check_rom.py` (`make check-rom`) to verify that user-supplied `build/mac_iici.rom` is present and `524288` bytes (printing a warning if Apple ROM checksum `0x368CADFE` or CRC32 `0x46ADBF74` differs).
- **Verification:**
  - `make test-smoke check-licenses check-privacy` passes.
  - `make check-rom` passes when `build/mac_iici.rom` is supplied.
  - `make smoke-g1-bit` closes XC3S1600E timing with `0` errors.
  - `make tg68k-xst-check` synthesizes `TG68KdotC_Kernel` in ISE `xst` cleanly for `xc3s1600e-5-fg320`.

## M1 — TG68K.C SoC, 32 MB LPDDR, L1 Cache, 24/32-Bit MMU Stub & 68k Boot Stub — Complete
- **Scope:**
  - Set up `ghdl` (VHDL -> Verilog netlist for Verilator) and `m68k-linux-gnu-gcc` / `m68k-linux-gnu-as` (`binutils-m68k-linux-gnu`).
  - Wrap `TG68K.C` (`CPU="11"`, 68020 32-bit addressing @ `16.67 MHz` on G1 / `25 MHz` in Verilator) with a `16 KB` unified direct-mapped write-through L1 cache (`9 RAMB16`), `lpddr_ctrl` bridge (`100 MHz` PHY / `50 MHz` controller), 24-bit/32-bit hardware address translator (`mac_mmu_addr.v`), lightweight `68030` PMMU instruction stub (`PMOVE`/`PFLUSH`/`PTEST`), and ROM write-protection.
  - Implement 68k internal `4 KB` Boot ROM BRAM + `2 KB` Boot SRAM (`boot/rom/`) that calibrates LPDDR, initializes `IDT ICS307M` + `USB2513`, unpacks LZ4-compressed `368CADFE` ROM into upper LPDDR (`$4080_0000`), and transfers control to the Mac IIci reset vector.
- **Verification:**
  - `make test-m1-unit test-m1-verilator` passes (L1 cache, MMU/PMMU stub, 68k boot stub, LZ4 ROM decompress, and LPDDR coherency).

## M2 — VIA1, RBV/VIA2, Persistent PRAM/RTC, Power/Reset Control & Unpatched Mac IIci ROM Boot — Complete
- **Scope:**
  - Implement `6522` VIA1 (`$50F00000`, `60.15 Hz` VBL, timers, RTC/PRAM shift, `SwapMMUMode`, virtual ADB keyboard at addr `2`), RBV/VIA2 (`$50F26000`, including `BufB[2]` `_PowerOff`), persistent `256 B` PRAM + `PTCF` SPI flash config at `0x3F_0000`, and minimal `SCC`/`SWIM`/`53C80` probe stubs.
  - Support warm Mac reset on 68k `RESET` (`cpu_nreset_out`), low-power standby on `_PowerOff`, and an always-on front Pano button (`<4 s` Power Key / Shut Down, `4–10 s` amber-blink hard reset, `>=10 s` forced power-off, and wake from standby).
- **Verification:**
  - `make test-m2-unit test-m2-verilator` passes: unpatched `368CADFE` Mac IIci ROM boots cleanly in Verilator (`0` unexpected bus-error traps).

## M3 — Native RBV Slot `$0` Video, Ariel CLUT & Single-BRAM Scanline Buffer — Complete
- **Scope:**
  - Implement RBV onboard video + Ariel `256×24` CLUT DAC driving G1's `TI THS8135` VGA DAC (`IDT ICS307M` dynamic clock selection via `BUFGMUX`, with VGA DPMS Off in standby).
  - Single-BRAM (`1 RAMB16`, `2 KB`) scanline buffer supporting:
    - `512×384` (Apple 12" RGB sense `2`) double-scanned to `1024×768@60Hz` (`65.000 MHz`) with **zero LPDDR reads on odd scanlines**.
    - `640×480@60Hz` (Apple 13" RGB sense `6`, `25.175 MHz`).
  - Full `1-bit`, `2-bit`, `4-bit`, and `8-bit` grayscale & color modes selectable via the `PanoMac` Control Panel (`cdev`) + `0x3F_0000` SPI config sector.
- **Verification:**
  - `make test-m3-unit test-m3-verilator` passes for both `640×480` and `512×384@1024×768`.

## M4 — NuBus Interconnect & Slot `$9` USB Bridge + Decl ROM Framework — Complete
- **Scope:**
  - Implement NuBus slot decoder (`$F900_0000–$FAFF_FFFF`), Slot `$9` `isp1760_bridge` + `USB2513` SMBus/I2C interface, and Slot `$9` Decl ROM shadow (`$F9FF_0000`, valid Apple sResources + FHeader CRC).
- **Verification:**
  - `make test-m4-unit test-m4-verilator` passes: unpatched `368CADFE` ROM Slot Manager detects Slot `$9`, executes PrimaryInit/SecondaryInit, and opens `.PanoUSB9`.

## M5 — 68k USB Stack: HID Keyboard & Mouse (ADB / Event Shim) — Complete
- **Scope:**
  - Port ISP1760 + `USB2513` hub enumeration, HID report descriptor parser (supporting composite devices and multi-interface Logitech Unifying receivers), and keyboard/mouse polling into the 68k Slot `$9` Decl ROM (`60 Hz` VBL/VIA poll + event injection into Mac OS low-memory globals and `JGNEFilter` Power Key / `_ShutDown` trampoline).
- **Verification:**
  - `make test-m5-unit test-m5-verilator` passes cleanly.

## M6 — 68k USB Stack: Mass Storage (SCSI Shim), USB Floppy (`.PanoUSB9`) & ROM Disk — Complete
- **Scope:**
  - Implement USB Mass Storage Bulk-Only Transport (`BOT`) in the 68k Slot `$9` Decl ROM exposing Apple Partition Map / HFS USB flash drives via both Drive Queue and `_SCSIDispatch` (`SCSI ID 0`).
  - Implement USB UFI/CBI floppy support in `.PanoUSB9` (`1.44 MB` HD / `720 KB` DD), CBI reset recovery on failed writes, Finder boot auto-mount (`EVT_DISK_INSERT`), and SWIM active-low `SENSE=1` probing.
  - Add optional LZ4-compressed `PMRD` HFS ROM disk booted via the `$50FF_8000` `32 KB` paged window in LPDDR.
- **Verification:**
  - `make test-m6-unit test-m6-verilator test-romdisk-verilator` pass cleanly.

## M7 — Apple Sound Chip (`ASC`) -> `WM8750BL` Audio — Complete
- **Scope:**
  - Implement `ASC` (`$50F1_4000`, `rtl/audio/mac_asc.v`) with a single dual-port `2048×8` BRAM (`1 RAMB16`) supporting dual `1 KB` stereo FIFOs (`asc_mode=1`, half/empty RBV interrupts) and a 4-voice `9.15` wavetable synthesizer (`asc_mode=2`), shift-and-add volume scaling, and a `clk_24` Philips I2S transmitter (`44.118 kHz` `DACLRC`/`BCLK`) wired to G1's `WM8750BL` (`12 MHz` `audio_mclk` via `ODDR2`, initialized via I2C in `boot_main.c`).
- **Verification:**
  - `make test-m7-unit` passes (`TestASC` register readback, 4-voice wavetable, stereo FIFO + RBV IRQ, and Philips I2S decode).
  - `make test-m7-verilator` passes (boots unpatched `368CADFE` ROM through the Mac IIci startup chime and captures non-zero time-varying stereo I2S frames).

## M8 — NuBus Slot `$A` Ethernet (`KSZ8721BL` + `.ENET` Decl ROM) — Complete
- **Scope:**
  - Map G1's `eth_mac` (`KSZ8721BL` 10/100 MII + MDIO, 4 RX / 1 TX `dp_bram_8x32` BRAM slots, `5 RAMB16`) into NuBus Slot `$A` (`$FA00_0000`, 24-bit `$00A0_0000`) with `eth_refclk` `ODDR2` (`25 MHz`) and build the 68k `.ENET` Slot `$A` Decl ROM driver (`fw/slotA_enet/`) supporting `EGetInfo`, `EWrite` (WDS), `ERead`, `EAttachPH`/`EDetachPH` (`ReadPacket`/`ReadRest` trampolines), multicast tables, VBL protocol dispatch, and MII loopback self-test (`'PMAR'`).
- **Verification:**
  - `make slotA-decl test-m8-unit test-m8-verilator` passes cleanly (`tb_slotA_eth`: 16-bit BE -> AHB, MDIO `0x0022`/`0x1100`, 60B ARP & 64B EtherTalk/DDP loopback, `eth_irq`; `tb_panomac_m8`: Slot `$9`/`$A` `PrimaryInit`, `_OpenSlot`, MII loopback `'PMAR'`, and dynamic boot-block `_Control` `EGetInfo`/`EWrite`/`ERead` `'PMA8'`, `0` Slot `$9`/`$A` BERRs).
  - Full `XC3S1600E-5FGG320C` G1 bitstream closes timing with `0` errors (`21.522 MHz` max CPU Fmax > `16.67 MHz` target, `21 / 36 RAMB16`, `4,422` FFs, `16,699` LUTs) and packs both `--slot9` and `--slotA` in `make panomac-g1-images`.

## M9 — 4 MB SPI Flash Packaging, Timing Closure & G1 Hardware Bring-Up — In Progress (Core G1 Bring-Up Complete)
- **Completed:**
  - Pack uncompressed `XC3S1600E` bitstream (`746 KB`), LZ4-compressed `368CADFE` ROM, Slot `$9` Decl ROM, `PTCF` default monitor sense, and optional LZ4-compressed `PMRD` HFS ROM disk into a `4 MB` SPI flash layout (`tools/pack_panomac.py`), preserving `0x3F_0000–0x3F_FFFF` for runtime `PTCF` + PRAM persistence.
  - Close ISE `XC3S1600E-5FGG320C` timing constraints (`0` errors, `19.937 MHz` Fmax > `16.67 MHz` CPU clock, `16/36 RAMB16`).
  - Hardware bring-up on Panologic G1: verified System 6.0.8 and System 7 desktop boot, USB keyboard/mouse, USB flash drive, USB floppy read/write, SPI ROM disk (`macrd` / `macrd7`), Restart, Shut Down standby, Pano button power/reset control, and the `PanoMac` Control Panel + standalone `PanoMac App` (`fw/cdev_panomac/`, `tools/mk_cdev_pkg.py`, `make test-cdev-unit`).
- **Remaining:**
  - Final on-hardware G1 verification of M7 audio and M8 Ethernet on a physical network (`M9` sign-off).

## M10 — On-Demand ROM Disk (`'R'` Key Boot & `'?'` Screen Prompt) — Remaining
- **Scope:**
  - **Normal boot (no `'R'` held):** `attach_storage_drives()` skips mounting the `PMRD` ROM disk so it stays hidden/unmounted when booting from USB drives or floppies (and pressing `'R'` once booted does nothing while `MAC_VCB_QHDR_HEAD != 0`).
  - **Holding `'R'` during startup (`usb9_driver_open`):** Poll attached HID keyboard endpoints via HID `GET_REPORT` Input + brief interrupt-IN polling after `attach_hid_endpoints()`; if `'R'` is held and `SYS_RD_BLOCKS > 0`, register the ROM disk first in `DrvQHdr` ahead of USB drives (temporarily deferring non-Slot-`$9` SCSI boot selection until `MAC_VCB_QHDR_HEAD != 0` if PRAM `DefaultStartup` was changed).
  - **`'?'` Floppy screen prompt (`usb9_vbl_poll`):** While `SYS_RD_BLOCKS > 0` and `MAC_VCB_QHDR_HEAD == 0`, detect the centered `32×32` floppy icon bitmap header (`0x7FFFFFF0` / `0x81000108`) in `ScrnBase` (`0x0824`) across `1/2/4/8 bpp` (`SYS_VIDEO_REG[5:4]`) and `640×480` / `512×384` (`SYS_VIDEO_REG[2:0]`). Render `"Press R for ROM Disk"` inside a centered `176×24` white box with a 1px black border `16 px` below the icon, erase the box back to 50% gray desktop stipple on `'R'` press or when the `'?'` icon disappears, and dynamically add the ROM disk to `DrvQHdr` (with boot-eligible bit set in `0x0B0E`) so the ROM boots it immediately without rebooting. Hot-plugging a USB keyboard while waiting at `'?'` works natively via VBL hotplug polling.
- **Verification:**
  - Update `sim/verilator/tb_panomac_romdisk.cpp` to verify `'?'` prompt rendering when booted without `'R'` and `'R'`-triggered `PM9R` boot, and update `sim/verilator/tb_panomac_m8.cpp` to hold `'R'` at startup via a shared `sim/verilator/isp1760_kbd_model.h` with no simulation backdoors in firmware.

## M11 (Optional) — FAT32 Disk Image Mounting from USB Sticks — Remaining
- **Scope:**
  - Add read/write FAT32 container parsing in the Slot `$9` Decl ROM to mount `.hda`/`.dsk`/`.img` files from standard FAT32 USB flash drives as SCSI disks and floppy drives.
