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
| **M9** | 4 MB SPI Flash Packaging, Timing Closure & G1 Hardware Bring-Up | **Complete** |
| **M10** | On-Demand 4 MB Writable RAM Disk, `'R'` Key Boot & `PanoRAM` Extension | **Complete** |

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
  - Map G1's `eth_mac` (`KSZ8721BL` 10/100 MII + MDIO, `8 RX / 1 TX` `dp_bram_8x32` BRAM slots, `9 RAMB16`) into NuBus Slot `$A` (`$FA00_0000`, 24-bit `$00A0_0000`) with `eth_refclk` `ODDR2` (`25 MHz`), hardware big-endian mode (`ETH_CTRL[5]`), wire-speed 802.3 SNAP DDP checksum verifier, and `BL=4` LPDDR DMA (`OWN_ETH`).
  - Build the interrupt-driven 68k `.ENET` Slot `$A` Decl ROM driver (`fw/slotA_enet/`) using a Level 2 `_SIntInstall` RX ISR + 8-slot SW RX ring + 32-bit word copies, supporting `EGetInfo`, `EWrite` (WDS), `ERead`, `EAttachPH`/`EDetachPH` (`ReadPacket`/`ReadRest` trampolines), multicast tables, and MII loopback self-test (`'PMAR'`).
  - Complete Z8530 SCC dummy registers in `mac_io_stubs.v` so AppleTalk MPP and EtherTalk initialize cleanly.
- **Verification:**
  - `make slotA-decl test-m8-unit test-m8-verilator` passes cleanly (`tb_slotA_eth`: 16-bit BE -> AHB, HW BE mode, DDP checksum verifier, `BL=4` DMA, MDIO `0x0022`/`0x1100`, 60B ARP & 64B EtherTalk/DDP loopback, `eth_irq`; `tb_panomac_m8`: Slot `$9`/`$A` `PrimaryInit`, `_OpenSlot`, MII loopback `'PMAR'`, and dynamic boot-block `_Control` `EGetInfo`/`EWrite`/`ERead` `'PMA8'`, `0` Slot `$9`/`$A` BERRs).
  - Verified live on G1 hardware with EtherTalk Chooser probing and AFP server transfers against `netatalk`.

## M9 — 4 MB SPI Flash Packaging, Timing Closure & G1 Hardware Bring-Up — Complete
- **Completed:**
  - Pack uncompressed `XC3S1600E` bitstream (`746 KB`), LZ4-compressed `368CADFE` ROM, Slot `$9`/`$A`/`$C` Decl ROMs (`PMDR` + `PMC1`), `PTCF` default monitor sense, and optional LZ4-compressed `PMRD` HFS ROM disk into a `4 MB` SPI flash layout (`tools/pack_panomac.py`), preserving `0x3F_0000–0x3F_FFFF` for runtime `PTCF` + PRAM persistence.
  - Close ISE `XC3S1600E-5FGG320C` timing constraints (`0` errors, `18.178 MHz` Fmax > `16.67 MHz` CPU clock, `26/36 RAMB16`).
  - Full on-hardware verification on Panologic G1: System 6.0.8 and System 7 desktop boot, USB keyboard/mouse, multi-partition USB flash drive (with DDM driver detection), USB floppy read/write, SPI ROM disk (`macrd.dsk` / `macrd6.dsk` / `macrd7.dsk`), M7 startup chime and alert audio, M8 EtherTalk/AFP networking, Slot `$C` QuickDraw acceleration, Restart, Shut Down standby, Pano button power/reset control, persistent PRAM auto-save, and the `PanoMac` Control Panel + standalone `PanoMac App` (`fw/cdev_panomac/`, `tools/mk_cdev_pkg.py`, `make test-cdev-unit`).

## M10 — On-Demand 4 MB Writable RAM Disk, `'R'` Key Boot & `PanoRAM` Extension — Complete
- **Scope:**
  - **4 MB Writable Warm-Persistent RAM Disk (`0x0190_0000–0x01CF_FFFF`):** Lift the read/write ROM disk into a full read/write up to `4 MB` (`8192` sectors) LPDDR RAM disk packed from `macrd.dsk`, `macrd6.dsk`, or `macrd7.dsk`. `boot_main.c` probes only the 16-byte `PMRD` flash header at cold boot (`SYS_ROMDISK[30]` `FLASH=1`, bit `29` `LOADED=0`) so normal boots skip decompressing ~2 MB from SPI flash; `.PanoUSB9` (`usb9_ramdisk_load_from_flash()`) streams and decompresses `PMRD` via pipelined 32-bit `SPI_XFER32` (`clk_div=0`) and 32 KB paged LPDDR writes only on demand. Track active (`SYS_ROMDISK[31]`), flash-prefilled (`[30]`), and loaded (`[29]`) state across Mac OS warm resets (`Restart`) without erasing LPDDR contents.
  - **Normal Cold Boot (no `'R'` held):** `attach_storage_drives()` leaves the RAM/ROM disk hidden/unmounted when booting from USB drives or floppies (and pressing `'R'` once a volume is mounted does nothing while `usb9_vol_mounted()` is true).
  - **Warm Reset (`Restart`):** If `SYS_ROMDISK[31]` (`ACTIVE`) and `SYS_ROMDISK[29]` (`LOADED`) are set and block 2 contains a valid HFS MDB (`'BD'`), `attach_storage_drives()` auto-mounts the RAM disk after USB HDs (without stealing startup unless `'R'` is held, in which case it is placed first).
  - **Holding `'R'` During Startup & PRAM Recovery (`slot9_primary.S`, `slot9_bootrec.S`, `usb9_driver_open`):** Keep PRAM `DefaultStartup` (`0x7A..0x7B`) pointing to the dynamically detected `seSlot` / `sRsrcId $80` (preserving any user-chosen SCSI refnum in `PRAM[0x79]` and disabling the 20 s `InternalWait` via `PRAM[0x01] |= 0x80`) so `.PanoUSB9` always opens before SCSI ID scanning. Poll attached HID keyboard endpoints via HID `GET_REPORT` Input + brief interrupt-IN polling; if `'R'` is held and `SYS_ROMDISK[15:0] > 0`, unpack flash `PMRD` if needed, set `ACTIVE`, and register the RAM/ROM disk first in `DrvQHdr` ahead of USB drives.
  - **`'?'` Floppy Screen Prompt (`usb9_ramdisk_vbl_prompt`):** While `SYS_ROMDISK[15:0] > 0` and `!usb9_vol_mounted()` (checking `VCBQHdr.qHead != 0 && != 0xFFFFFFFF && FSFCBLen != 0xFFFF`), detect the ROM `StartBoot` waiting loop via `_SCSIDispatch` probe misses (`scsi_boot_misses >= 16` with ongoing delta) instead of pixel scanning. Render `"Press R for ROM Disk"` inside a centered `176×24` white box with a 1px black border `16 px` below the centered `32×32` `'?'` floppy icon across `1/2/4/8 bpp` and `640×480` / `512×384`, keeping it visible across the 1 s `StartBoot` poll cycle; on `'R'` press, expand the box (`176×36`) to show `"Loading ROM Disk..."` with a live progress bar while polling USB mouse movement (`usb9_poll_mouse_now`) at 60 Hz during deferred flash decompression/verification, erase the box matching surrounding desktop stipple polarity via adjacent pixel sampling, set `ACTIVE`, and register in `DrvQHdr` + `0x0B0E` so the ROM boots it immediately without rebooting.
  - **`68882` F-Line Coprocessor Emulator (`fw/slot9_usb/fpu_emu.c`):** Initially intercepted Vector 11 F-Line traps in `.PanoUSB9` so ROM PACK 4/5 (`FP881`/`Elems881`), `Gestalt('fpu ')`, and System 7.1 apps/Installers work cleanly with `HWCfgFlags hwCbFPU` (subsequently promoted to dedicated NuBus Slot `$D` `.PanoFPU` with hardware math acceleration).
  - **PRAM Auto-Save & Debug Controls:** Automatically re-install `JGNEFilter` if cleared during System 7 boot, auto-save dirty PRAM to SPI flash `0x3F_0000` (5 s debounce and Shutdown/Restart flush), support `PANOMAC_UART_DEBUG` compile-time log stripping + PRAM `0x97` runtime UART debug toggle (`csCode 0x5004`), and retry Block 0 DDM reads cleanly for multi-partition USB drives.
  - **`PanoRAM` System 6/7 Extension (`fw/init_panoram/`):** Classic `'INIT'` packaged on `panomac_tools.dsk` + `PanoRAM.bin` that enables the 4 MB RAM disk on 1 MB and 4 MB flash G1s, silently quick-formats a clean 4 MB HFS `"PanoRAM"` volume (`fw/common/hfs_fmt.c`) if block 2 lacks `'BD'`, or mounts existing contents without erasing.
  - **`PanoMac` Control Panel (`cdev`) & `PanoMac App` (`APPL`) Controls:** Include monitor sense toggle, QuickDraw acceleration toggle, UART Debug toggle, and RAM Disk status line plus **Mount**, **Erase** (quick-format clean 4 MB HFS `"PanoRAM"`), and **Reload** (streaming SPI LZ4 decompress of flash `PMRD` without rebooting) buttons backed by `.PanoUSB9` `0x5001..0x5012` csCodes, safely refusing Erase/Reload when busy or booted from the RAM disk.
  - **SCSI Activity LEDs & USB/VBL Performance:** Turn off the Green LED and light Blue (`GPIO_OUT` `0x04`) on USB flash / SCSI reads or Red (`0x01`) on writes with a `0.25 s` minimum hold (`scsi_led_ticks = 15`) before returning to steady Green (`0x02`) idle; stagger `usb_poll_hotplug()` to 1 port per call every 15 VBLs, slow idle UFI polling to 180 VBLs (3 s), cut fallback HID PIO traffic by 75%, and raise USB BOT transfer chunks to 16 KB (`32` blocks).
- **Verification:**
  - `make test-ramdisk-unit test-cdev-unit test-fpu-unit test-fcache-unit test-m5-unit test-m6-unit check-decl-roms check-licenses check-privacy` pass cleanly (`slot9_decl.bin <= 65,536 B`).
  - `make test-romdisk-verilator test-m8-verilator test-m6-verilator` pass cleanly.
  - Verified live on Panologic G1 hardware: cold/warm boot PRAM persistence, single-mounted multi-partition Lido USB flash stick, `Special -> Erase Disk` on RAM disk, `PanoRAM` extension, and 4 MB `macrd6.dsk` / `macrd7.dsk` packing.

## Post-M10 Hardware Acceleration & System Upgrades
- **Completed — Video Acceleration Option 1 (`mac_l1_cache.v`, `lpddr_ctrl.v`):** Added `BL=4` (16-byte) LPDDR burst writes and a 16-byte posted Write-Combining Buffer (`WCB`) to `mac_l1_cache.v`.
- **Completed — Video Acceleration Option 2 (`mac_blitter.v`, `fw/slotC_qd/`):** Added a NuBus Slot `$C` hardware 2D QuickDraw blitter (`1 RAMB16` row buffer, `OP_FILL`, `OP_BLIT`, `OP_EXPAND`, WCB drain + snoop invalidation) with a slot-independent `.PanoQD` Decl ROM driver and Control Panel toggle (`make test-blitter-unit test-blitter-verilator`).
- **Completed — CPU L1 Cache Upgrade (`mac_l1_cache.v`):** Upgraded from `16 KB` direct-mapped (`9 RAMB16`, 3-cycle hit) to `32 KB` 2-way set-associative with distributed LRU and 2-cycle hits (`18 RAMB16`, `35/36` total BRAMs, `0` timing errors at `52.481 ns` / `19.055 MHz` Fmax), verified via `make test-m1-unit test-blitter-unit test-m8-unit` + Verilator and live G1 System 7 boot.
- **Completed — Slot `$C` Graphics Upgrade (Option 3):**
  - **Sub-Stage C1 (`rtl/video/mac_rbv_video.v`, `rtl/top/panomac_soc.v`, `rtl/mac/mac_mmu_addr.v`):** Added `640×480` & `800×600` Slot `$C` `1/2/4/8/16-bpp` RGB555 video scanout sharing the `512×32` dual-port CLUT BRAM, `16×16` hardware cursor overlay (`36/36 RAMB16` total), Slot `$C` VBL IRQ (`rbv_slot_irq[3]`), and `1 MB` Slot `$C` VRAM aperture (`$FC00_8000` -> `0x01F0_0000`) (`make test-m3-unit test-blitter-unit test-m4-verilator test-blitter-verilator`).
  - **Sub-Stage C2 (`fw/slotC_qd/`, `boot/rom/boot_main.c`, `fw/cdev_panomac/`, `tools/mk_decl_rom.py`):** Added slot-independent `.Display_Video_Pano` NuBus video driver (`0x80..0x84` `VPBlock`, `sGammaDir`, Level 4 `_SIntInstall`), `.PanoQD` hardware cursor traps/`jCrsrTask`, `40 MHz` `800×600` boot (`PTCF 10/11`), Control Panel resolution & `HW Cursor` UI, and `vram_32k == 0` linear 24 MB RAM mapping (`make test-slotc-video-verilator test-blitter-verilator test-m3-verilator`).
  - **Sub-Stage C3 (`rtl/video/mac_blitter.v`, `fw/slotC_qd/qd_accel.c`, `sim/tb/tb_mac_blitter.v`):** Added `16-bit` RGB555 support, `8×` `MULT18X18SIO`-accelerated `addPin`/`subPin`/`blend`, cached-row `8/16-bpp` `OP_SCALE`, and BT.601 YUYV `OP_YUV2RGB` (`PANOMAC_CS_QD_YUV2RGB = 0x5014`) with `0` extra BRAMs (`36/36` `RAMB16`, `18/36` `MULT18X18SIO`, `13,260/14,752` slices `89%`, `0` timing errors at `52.951 ns` / `18.885 MHz` Fmax), verified via all unit/Verilator suites and live Panologic G1 System 7 boot.
  - **Sub-Stage C4 (`rtl/video/mac_rbv_video.v`, `fw/slotC_qd/`, `tools/pnm2icn.py`, `tools/pack_fw.py`, `tools/mk_cdev_pkg.py`):** Fixed `800×600` 24-bit VRAM addressing and tightened `640×480` VGA VBP timing; added Slot `$C` pixel-doubled `512×384` (`1024×768@60Hz`, `65 MHz`, `PTCF 12`, sResource `0x83`, `1–16bpp`) mode; expanded `.PanoQD` acceleration with `FrameRect`, axis-aligned `LineTo`/`Line`, 1-entry FG/BG `Color2Index` caching, and lean caller-saved trap trampolines; added PNM -> Mac `ICN#`/`icl4`/`icl8` icon build pipeline (`tools/pnm2icn.py`), BinHex (`.hqx`) packaging, and LZ4HC level 12 flash packing (`tools/pack_fw.py`).
- **Completed — NuBus Slot `$D` Hardware FPU Accelerator (`rtl/periph/mac_fpu_math.v`, `fw/slotD_fpu/`, `fw/common/fp_math.c`):**
  - Promoted the `68881/68882` F-Line coprocessor emulator out of Slot `$9` into a dedicated slot-independent NuBus Slot `$D` card (`.PanoFPU`, `$FD00_0000` MMIO, `$FDFF_0000` Decl ROM, `PMCD` flash container at `0x11_6000`).
  - Added `mac_fpu_math.v` (`0 RAMB16`, `8× MULT18X18SIO`) implementing 3-cycle pipelined `64×64 -> 128` multiply (`OP_MUL64`), 33-cycle radix-4 restoring `64-bit` divide (`OP_DIV64`) and square root (`OP_SQRT64`), and combinational `CLZ64`.
  - Accelerated `.PanoFPU` with `68020` assembly fast paths (`bfffo`, register-to-register ALU, cached 24/32-bit MMIO base), optimized transcendentals, and `FPU_CS_INFO` (`csCode 100`) telemetry (`make slotD-decl test-fpu-math test-fpu-unit`).
- **Completed — `PanoMath` SANE Accelerator Control Panel & `INIT` (`fw/cdev_panomath/`):**
  - Added Classic Mac OS `PanoMath` `'cdev'` + `'INIT'` (packaged as `build/mactools/PanoMath.{bin,hqx}` and on `build/panomac_tools.dsk`) patching `_FP68K` (`$A9EB` / `PACK 4`) and `_Elems68K` (`$A9EC` / `PACK 5`) with `68020` assembly fast paths (`sane_traps.S`) and shared `fp_math.c` accelerated by the Slot `$D` hardware math unit (`tas`-locked), with live toggle, counters, and built-in self-test/benchmark (`make panomath-cdev test-panomath-unit test-panomath-m68k test-cdev-unit`).
- **Completed — Slot `$9` USB Throughput, Burst LPDDR DMA & UART KVM Input (`rtl/usb/isp1760_bridge.v`, `fw/slot9_usb/`):**
  - Added `32-bit` PIO, `32 KB` (`64`-block) BOT transfers, `32-bit` SCSI TIB copy loops, tightened ISP1760 async wait states, a hardware byte-swap MMIO alias (`+0x50000..+0x5FFFF`), and a `16-byte` burst LPDDR DMA engine (`OWN_USB` with WCB drain + L1 snoop invalidation) in `isp1760_bridge.v`.
  - Fixed duplicate USB drive icons and added framed binary **UART KVM** keyboard/mouse/control input (`fw/slot9_usb/usb_uart_kvm.c`, `make test-uart-kvm-unit test-m4-unit test-m6-unit`).
- **Completed — L1 Critical-Word-First Fill, Tightened LPDDR Latency & `25 MHz` SoC Clock Upgrade (`mac_l1_cache.v`, `lpddr_ctrl.v`, `panomac_g1_top.v`, `panomac_soc.v`):**
  - Added critical-word-first (`CWF`) miss fills to `mac_l1_cache.v` and tightened `lpddr_ctrl.v` read/write turnarounds (`WAIT_TRP=0`, `WAIT_TRCD=0`, `WAIT_TWR=0`).
  - Raised the Panologic G1 SoC CPU clock from `16.67 MHz` -> `20 MHz` -> **`25 MHz`** (`CLKDV_DIV=2.0`) with `CPU_CLK_MHZ`-matched peripheral dividers across `mac_via1`, `mac_rbv`, `mac_asc`, and `gpio_ctrl`, closing XC3S1600E timing with `0` errors (`39.871 ns` min period / `25.081 MHz` Fmax, `14,567 / 14,752` slices `98%`, `36 / 36` `RAMB16`, `26 / 36` `MULT18X18SIO`).
