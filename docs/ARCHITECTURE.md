# PanoMac Architecture

**PanoMac** implements a **Macintosh IIci** (`68020` / 24-bit and 32-bit clean, RBV onboard video, Apple Sound Chip I2S audio, VIA1/RBV, persistent PRAM, power management, and NuBus Slot `$9` USB + Slot `$A` Ethernet + Slot `$C` `16-bit` RGB555 video / hardware cursor / 2D QuickDraw blitter expansion) on a **Panologic G1** zero client (`XC3S1600E-5FGG320C`) upgraded with a `4 MB` SPI flash. It replaces the RISC-V processor used in PanoTune, PanoVNC, and PanoBSD with **TG68K.C** in 68020 mode, while reusing proven G1 hardware controllers for LPDDR SDRAM, SPI flash, clocks, USB, audio codec control, and Ethernet.

---

## 1. Target FPGA & Resource Budget (`XC3S1600E-5FGG320C`)

The Spartan-3E `XC3S1600E-5FGG320C` provides `36` 18 Kbit block RAMs (`RAMB16`, `2 KB` each), `36` hardware multipliers (`MULT18X18SIO`), `29,504` 4-input LUTs, and `32 MB` of external Mobile LPDDR SDRAM (`MT46H8M32LFB5-6`).

Actual Xilinx ISE 14.7 `map` utilization of the current G1 SoC:

- **Slice Flip-Flops:** `7,543 / 29,504` (`25%`)
- **4-input LUTs:** `23,500 / 29,504` (`79%`, `24,428` / `82%` total including route-thru)
- **Occupied Slices:** `13,260 / 14,752` (`89%`)
- **RAMB16s:** `36 / 36` (`100%`)
- **MULT18X18SIOs:** `18 / 36` (`50%`)
- **Timing (`trce`):** `0` errors (`52.951 ns` min period / `18.885 MHz` max CPU frequency at `16.67 MHz` target)

| Subsystem | Implementation | Status | `RAMB16` Usage |
| :--- | :--- | :--- | :--- |
| **TG68K.C CPU + L1 Cache** | TG68K.C (`CPU="11"`, 68020 32-bit addr / 16-bit bus @ `16.67 MHz` on G1, `25 MHz` sim) + `32 KB` 2-way set-associative LRU cache (`1024×2×16 B`, 2-cycle hits) and `16 B` posted Write-Combining Buffer (`BL=4` burst writes) | Implemented | `18` (`16` data + `2` tag) |
| **Boot ROM & Boot SRAM** | Internal `4 KB` Boot ROM BRAM + `2 KB` Boot SRAM (`$F000_0000–$F000_27FF`) | Implemented | `4` (`2` ROM + `2` SRAM) |
| **RBV Slot `$0` + Slot `$C` Video / CLUT / HW Cursor** | Single-BRAM scanline buffer (`512×32`) + dual-port `256×24` shared Ariel/Slot `$C` CLUT (`512×32`) + `16×16` hardware cursor BRAM (`dp_bram_512x32` reused for Slot `$C` pixel stream + cursor overlay) | Implemented | `2` (`1` scanline + `1` dual-port CLUT) |
| **Apple Sound Chip (`ASC`)** | Dual-port `2048×8` BRAM (dual `1 KB` stereo FIFOs / 4×512 B wavetable) -> `WM8750BL` I2S | Implemented | `1` |
| **NuBus Slot `$9` USB (`ISP1760`)** | `isp1760_bridge.v` + `USB2513` I2C init in NuBus slot space; Decl ROM resides in LPDDR | Implemented | `0` |
| **NuBus Slot `$A` Ethernet (`KSZ8721BL`)** | `eth_mac.v` (`10/100` MII + MDIO, `8 RX / 1 TX` `dp_bram_8x32` BRAM slots, HW BE mode, DDP csum check, `BL=4` DMA) + `.ENET` Decl ROM | Implemented | `9` (`8` RX + `1` TX) |
| **NuBus Slot `$C` QuickDraw Blitter** | `mac_blitter.v` (`OP_FILL`, `OP_BLIT`, `OP_EXPAND`, `OP_SCALE`, `OP_YUV2RGB`, `16-bpp` `addPin`/`subPin`/`blend`, `512×32` row BRAM, WCB drain + snoop inv, 8× `MULT18X18SIO`) + `.PanoQD` Decl ROM | Implemented | `1` (+`1` shared cursor/palette BRAM above -> `3` total video+blitter BRAMs) |
| **VIA1 / RBV / MMU Stub / SPI / UART** | Registers & distributed logic (`256 B` PRAM shadow, `68030` PMMU stub, Z8530 SCC stub, SPI master, power/button FSM) | Implemented | `0` |
| **Total G1 SoC Build** | | **Implemented** | **`36 / 36` (100%)** |

---

## 2. CPU, MMU Shim, and Clocking

- **Processor & L1 Cache (`TG68K.C` + `mac_l1_cache.v`):** **TG68K.C** configured in **68020 mode** (`CPU = "11"`, full 32-bit address space, 16-bit external data bus, hardware `MULT18X18SIO` multiply/divide) paired with a `32 KB` 2-way set-associative write-through L1 cache (`1024 sets × 2 ways × 16 B`, distributed LRU, 2-cycle read/write hits) and a `16 B` posted Write-Combining Buffer (`WCB`) that coalesces consecutive CPU writes into `BL=4` LPDDR burst writes (`lpddr_ctrl.v`). The cache exposes `wcb_drain_req`/`wcb_busy` and `snoop_inv_valid`/`snoop_inv_index` coherence hooks (invalidating both ways per set) used by Slot `$C` blitter and Slot `$A` Ethernet DMA.
- **Clocking (`clock_reset_gen.v`):**
  - System DCM (`DCM_SP`, `CLKIN_DIVIDE_BY_2="TRUE"` on the `100 MHz` oscillator) generates `50 MHz` controller clock (`CLK0`), `100 MHz` (`CLK2X`) LPDDR PHY clock, and the synchronous CPU/SoC clock: **`16.67 MHz`** on G1 (`CLKDV_DIV=3.0`, `60 ns` period; `trce` closes at `52.951 ns` / `18.885 MHz` with `0` timing errors) and `25 MHz` (`1:4`) in Verilator simulation.
  - USB/IDT/Audio DCM generates **`24 MHz`** (`12/25 × 50 MHz`) for the `USB2513` hub (`uhub_clkin`), `IDT ICS307M` (`idt_iclk`), and `mac_asc` I2S logic, and divides by 2 in fabric (`clk_12_q`) to drive `12 MHz` to `ISP1760BE` (`usb_clkin`) and `WM8750BL` (`audio_mclk`).
  - Pixel clock (`pix_clk`) uses `BUFGMUX` between internal `25 MHz` (`640×480` fallback) and external `idt_clk1` (`25.175 MHz` for `640×480@60Hz`, `40.000 MHz` for `800×600@60Hz`, or `65.000 MHz` for `512×384` double-scanned to `1024×768@60Hz`).
- **24-bit / 32-bit Address Translator (`mac_mmu_addr.v`) & 68030 PMMU Stub:**
  - Intercepts `68030` PMMU opcodes (`PMOVE`, `PFLUSH`, `PTEST`) via `mac_pmmu_stub.v` so unpatched Mac IIci ROM probes pass without a full hardware page-table walker.
  - Translates VIA1/MMU `SwapMMUMode` (`24-bit` for System 6 / `32-bit` for System 7) and models Mac IIci post-`SetupMMU` logical RAM/VRAM layout: when onboard RBV video is active (`vram_32k > 0`), Bank B maps before Bank A above RBV VRAM (`$FBB0_8000` -> LPDDR `0x0000_0000`); when onboard RBV video is absent (`vram_32k == 0`, monitor sense `7` in Slot `$C` primary video modes), `SetupMMU` skips the swap so logical RAM maps linearly (`$0000_0000–$017F_FFFF` -> LPDDR `0x000_0000–0x17F_FFFF`). The DMA translators in `enet_mac.c` and `qd_accel.c` mirror both layouts identically.
  - Maps `$F000_0000–$F001_FFFF` (and `$50FF_0xxx–$50FF_3xxx` in Mac I/O space) to PanoMac system/board registers (`SYS_CTRL`, `SYS_PWR`, `GPIO/UART`, `SPI`, `IDT`), maps `$50FF_8000–$50FF_FFFF` (`$FF_8000–$FF_FFFF` in 24-bit mode) to a **`32 KB` paged window** into the decompressed `PMRD` ROM disk in upper LPDDR, and maps Slot `$C` `1 MB` VRAM (`$FC00_8000–$FC10_7FFF` / 24-bit `$00C0_8000–$00CF_7FFF`) to LPDDR `0x01F0_0000–0x01FF_FFFF`.

---

## 3. 32 MB LPDDR Memory Map (`MT46H8M32LFB5-6`)

Reuses `lpddr_ctrl.v` (`50 MHz` controller / `100 MHz` PHY, `32 MB` contiguous):

| LPDDR Offset Range | Size | Mac IIci Bus Mapping | Purpose |
| :--- | :--- | :--- | :--- |
| `0x0000_0000 – 0x00FF_FFFF` | `16 MB` | `$0000_0000 – $00FF_FFFF` (Bank A) | RBV VRAM base + Bank A Main RAM (`8 MB` total in 24-bit mode) |
| `0x0100_0000 – 0x017F_FFFF` | `8 MB` | `$0100_0000 – $017F_FFFF` (Bank B) | Bank B Main RAM (`24 MB` total Mac RAM in 32-bit mode) |
| `0x0180_0000 – 0x0187_FFFF` | `512 KB` | `$4080_0000 – $4087_FFFF` (24-bit `$80_0000`) | Unpatched `368CADFE` Mac IIci ROM shadow (write-protected after boot load) |
| `0x0188_0000 – 0x018F_FFFF` | `512 KB` | `$F9FF_0000` (Slot `$9`) / `$FAFF_0000` (Slot `$A`) / `$FCFF_0000` (Slot `$C`) | NuBus Decl ROM shadows (write-protected after boot load) |
| `0x0190_0000 – 0x01CF_FFFF` | `4 MB` | `$50FF_8000` (`32 KB` `SYS_RD_PAGE` window) | Writable up to `4 MB` (`8192`-sector) warm-persistent RAM disk (optionally prefilled at cold boot from `PMRD` in SPI flash) |
| `0x01D0_0000 – 0x01EF_FFFF` | `2 MB` | `$F908_0000` (24-bit `$98_0000`, `256 KB` `USB_CACHE_PAGE` `+0x4000C` window) | Slot `$9` paged LPDDR cache (full-disk floppy read-ahead / write-back cache, shared with boot-time SPI LZ4 staging) |
| `0x01F0_0000 – 0x01FF_FFFF` | `1 MB` | `$FC00_8000 – $FC10_7FFF` (24-bit `$00C0_8000`) | Slot `$C` framebuffer VRAM (`640×480` & `800×600` up to 16-bpp RGB555; also used at boot for `calibrate_lpddr`) |

Onboard RBV video uses physical Bank A base RAM (`0x0000_0000`), avoiding dedicated VRAM BRAMs.

---

## 4. 4 MB SPI Flash Layout (`tools/pack_panomac.py`)

Panologic G1 targets use a `4 MB` (`32 Mbit`) SPI flash organized by `tools/pack_panomac.py` (`boot_main.c` retains a `0x09_0000` ROM fallback for compact simulation flash):

| SPI Flash Offset Range | Size | Header / Contents |
| :--- | :--- | :--- |
| `0x00_0000 – 0x0B_FFFF` | `768 KB` | Uncompressed `XC3S1600E` FPGA configuration bitstream (`~746 KB`) |
| `0x0C_0000 – 0x11_BFFF` | `368 KB` | `PMRM` header + LZ4-compressed `512 KB` `368CADFE` Mac IIci ROM |
| `0x11_C000 – 0x12_9FFF` | `56 KB` | `PMDR` header + LZ4-compressed Slot `$9`, Slot `$A`, and Slot `$C` (`PMC1`) Decl ROMs |
| `0x12_A000 – 0x12_FFFF` | `24 KB` | Build-time `PTCF` header (default mode: `6` = `640×480` RBV, `2` = `512×384` RBV, `10` = `640×480` Slot `$C`, `11` = `800×600` Slot `$C`) |
| `0x13_0000 – 0x3E_FFFF` | `2.75 MB` | Optional `PMRD` header + LZ4-compressed HFS ROM disk (`macrd.dsk` / `macrd6.dsk` / `macrd7.dsk`) |
| `0x3F_0000 – 0x3F_FFFF` | `64 KB` | Persistent runtime `PTCF` monitor sense + `PRAM` (`256 B` Mac PRAM + checksum) sector |

At power-on or hard reset, the `4 KB` internal Boot ROM calibrates LPDDR (`calibrate_lpddr`), configures `IDT ICS307M` and `USB2513`, reads the `0x3F_0000` config/PRAM sector (falling back to `0x12_A000` if erased), sets `PRAM[0x01] |= 0x80` on default PRAM to skip the 20 s internal SCSI wait, decompresses `PMRM`/`PMDR` into LPDDR, probes the `16 B` `PMRD` flash header (`SYS_ROMDISK` bits `[15:0]` block count and bit `30` `FLASH`, leaving bit `29` `LOADED=0` so cold boot defers LZ4 unpack until needed), write-protects the ROM shadows, and jumps to the Mac IIci ROM reset vector (`+4`). On warm Mac reset (`SYS_PWR[8]` / `SYS_PWR[16]`), seeded PRAM in `mac_rtc_pram`, LPDDR contents, and `SYS_ROMDISK` flags (`[31]` `ACTIVE`, `[30]` `FLASH`, `[29]` `LOADED`) are preserved.

---

## 5. Native RBV Slot `$0` & NuBus Slot `$C` Video (`mac_rbv_video.v`)

PanoMac drives G1's `TI THS8135` 8-bit triple VGA DAC from a unified display scanout engine (`mac_rbv_video.v`) supporting both the Mac IIci's built-in **RBV Slot `$0`** display (`368CADFE` ROM driver) and **NuBus Slot `$C` `.Display_Video_Pano`**:

- **Resolutions & Clocks (`IDT ICS307M-02LF` + `TI THS8135`):**
  - **512×384 (RBV, PTCF `2`):** Line-doubled and column-doubled in hardware to **`1024×768@60Hz`** (`65.000 MHz` pixel clock), `1/2/4/8-bpp`.
  - **640×480 (RBV, PTCF `6`):** Native **`640×480@60Hz`** (`25.175 MHz` pixel clock), `1/2/4/8-bpp`.
  - **640×480 (Slot `$C`, PTCF `10`):** Native **`640×480@60Hz`** (`25.175 MHz` pixel clock, RBV `mon_sense = 7`), `1/2/4/8/16-bpp` (`RGBDirect` RGB555) + `16×16` hardware cursor overlay (`CUR_CTRL`/`CUR_POS`/`CUR_DATA0..7`/`CUR_MASK0..7`) + Slot `$C` VBL IRQ (`rbv_slot_irq[3]`).
  - **800×600 (Slot `$C`, PTCF `11`):** Native **`800×600@60Hz`** (`40.000 MHz` pixel clock, RBV `mon_sense = 7`), `1/2/4/8/16-bpp` (`RGBDirect` RGB555) + `16×16` hardware cursor overlay + Slot `$C` VBL IRQ.
  - **Runtime Mode Selection:** Switched in Mac OS via the **`PanoMac` Control Panel (`cdev`)** or standalone System 7+ **`PanoMac App` (`APPL`)**, saved to the persistent `0x3F_0000` SPI config sector, and applied on reboot.
- **BRAM Organization (`3 RAMB16` total for Video + Blitter):** `mac_rbv_video.v` uses `1` scanline buffer (`dp_bram_512x32`), `1` dual-port `256×24` CLUT RAM (`dp_bram_512x32`, shared between Ariel `$50F24000` and Slot `$C` `VID_CLUT_*`), and `1` cursor/pixel BRAM; in `512×384` doubled `1024×768` mode, each physical Mac scanline is fetched once into BRAM and replayed on the odd line with **zero LPDDR reads**.
- **Standby Blanking:** When `_PowerOff` enters standby (`power_off`), `mac_rbv_video.v` drives VGA DPMS Off (`vga_hsync=0`, `vga_vsync=0`, `vga_blank_n=0`) and `panomac_g1_top.v` gates `vga_clk` via `ODDR2`.

---

## 6. NuBus Expansion Slots & 68k Decl ROM Drivers

### Slot `$9`: USB Host Controller (`ISP1760BE` + `USB2513` Hub)
- **Hardware:** `isp1760_bridge.v` in NuBus Slot `$9` space (`$F900_0000`), `USB2513` I2C/SMBus init, and `$F9FF_0000` Decl ROM shadow.
- **68k `.PanoUSB9` Driver (`fw/slot9_usb/`):** Compiled with `m68k-linux-gnu-gcc` (`-m68020 -Os -mpcrel`) + GNU `as`:
  - **USB HID Keyboard & Mouse -> Event / ADB Shim (`usb_hid.c`, `usb_mac_shim.c`):** Enumerates root hubs and external hubs, parses full HID report descriptors (supporting composite devices and multi-interface Logitech Unifying receivers), and injects keycodes/modifiers and mouse deltas during VBL ticks.
  - **Power Key, PRAM Recovery, FPU & Control Panel Integration:** `PrimaryInit` (`slot9_primary.S`) disables `InternalWait` (`PRAM[0x01] |= 0x80`) and keeps `DefaultStartup` (`PRAM[0x7A..0x7B]`) aimed at its dynamic `seSlot` / `sRsrcId $80` (saving any Startup Disk SCSI refnum in `PRAM[0x79]` for `slot9_bootrec.S`) so `.PanoUSB9` opens on every boot. `.PanoUSB9` embeds a `68882` F-Line coprocessor emulator (`fpu_emu.c`), automatically restores a cleared/ROM `JGNEFilter` (`$029A`) trampoline during VBL polling for Pano button Power Key / `_ShutDown` + debounced/Shutdown SPI PRAM auto-save, provides compile-time `PANOMAC_UART_DEBUG` log stripping + runtime PRAM `0x97` UART debug gating, and exposes Control/Status csCodes (`0x5001` GET_CFG, `0x5002` SET_SENSE, `0x5003` SAVE_PRAM, `0x5004` SET_DBG, `0x5010` RD_INFO, `0x5011` RD_ENABLE, `0x5012` RD_RELOAD) for the Classic Mac OS **`PanoMac` Control Panel** and standalone System 7+ **`PanoMac App`** (`fw/cdev_panomac/`, `tools/mk_cdev_pkg.py`, gracefully showing `"PanoMac not detected."` if `.PanoUSB9` is absent).
  - **USB UFI/CBI Floppy Drives:** Attaches USB floppy drives to the Mac Drive Queue (`1.44 MB` HD / `720 KB` DD), with a full-disk `2 MB` Slot `$9` paged LPDDR read-ahead / write-back cache (track-level `18`-sector read-ahead, ~`1 s` VBL idle flush, and synchronous flush on Eject, Format/Verify, Driver Close, and Mac OS ShutDown Manager), CBI reset recovery on write errors, Finder boot auto-mount (`EVT_DISK_INSERT`), slowed 3 s idle media polling (`180` VBLs), and active-low SWIM `SENSE=1` probing.
  - **USB BOT Flash Drives & SCSI Activity LEDs:** Attaches Apple Partition Map / HFS USB flash drives (`16 KB` BOT chunking, multi-partition APM support, and retried Block 0 DDM driver detection to avoid double-mounting) via both the NuBus Drive Queue and `_SCSIDispatch` (`SCSI ID 0..6`, with boot block driver support), turning off the Green LED and holding Blue (`GPIO_OUT` `0x04`) on USB flash / SCSI reads or Red (`0x01`) on writes for at least `0.25 s` (`15` VBL ticks) before returning to steady Green (`0x02`) idle.
  - **On-Demand 4 MB Warm-Persistent RAM/ROM Disk (`PMRD` + `PanoRAM`):** Exposes up to `4 MB` (`8192` sectors) via the `32 KB` `$50FF_8000` paged LPDDR window (`SYS_RD_PAGE`). On cold boot with no `'R'` key held, the flash ROM disk remains hidden until either `'R'` is held at startup or pressed on the `'?'` screen (detected pixel-independently via `StartBoot` `_SCSIDispatch` misses while `!usb9_vol_mounted()`), at which point `.PanoUSB9` streams and decompresses `PMRD` from SPI flash (`SYS_ROMDISK[29]` `LOADED=1`, `[31]` `ACTIVE=1`, Cyan LED during unpack) and boots it immediately. On warm reset, loaded active HFS RAM disks auto-mount after USB HDs, while `PanoRAM` (`fw/init_panoram/`) and the `PanoMac` RAM Disk controls (`Mount`, `Erase`, `Reload`) enable or format clean `4 MB` `"PanoRAM"` volumes on `1 MB` and `4 MB` flash G1s.

### Slot `$A`: Ethernet Controller (`KSZ8721BL`)
- **Hardware:** `eth_mac.v` (`10/100` MII + MDIO, `8 RX / 1 TX` `dp_bram_8x32` BRAM slots, `9 RAMB16`, `eth_refclk` `25 MHz` via `ODDR2`, hardware big-endian mode `ETH_CTRL[5]`, wire-speed 802.3 SNAP DDP checksum verifier, and `BL=4` LPDDR DMA `OWN_ETH`) mapped at NuBus Slot `$A` (`$FA00_0000`, 24-bit `$00A0_0000`) with RX interrupts routed to `mac_rbv` slot IRQ bit `1` and a `$FAFF_0000` Decl ROM shadow.
- **68k `.ENET` Driver (`fw/slotA_enet/`):** PIC zero-`.data`/`.bss` driver using Level 2 `_SIntInstall` interrupt-driven RX + an 8-slot SW RX ring + 32-bit word copies, supporting `EGetInfo` (`csCode 242`), `EWrite` WDS (`244`), `ERead` (`243`), `EAttachPH`/`EDetachPH` (`245`/`246` with `ReadPacket`/`ReadRest` `A4` trampolines and VBL/ISR dispatch), `EAddMulti`/`EDelMulti` (`247`/`248`), `ERdCancel` (`249`), `ESetGeneral` (`250`), and boot-time MII loopback self-test (`'PMAR'`).

### Slot `$C`: NuBus Video, Hardware Cursor & 2D QuickDraw Blitter (`mac_rbv_video.v`, `mac_blitter.v`)
- **Hardware:** Mapped at NuBus Slot `$C` (`$FC00_0000`, 24-bit `$00C0_0000`) with `1 MB` Slot `$C` VRAM at `$FC00_8000` -> LPDDR `0x01F0_0000` and a `$FCFF_0000` multi-function Decl ROM shadow (`0x01` Board, `0x80` 640×480 Video, `0x81` 800×600 Video, `0x82` `.PanoQD`).
  - `m_haddr[8] == 1` (`+0x100..+0x15C`): Slot `$C` `VID_CTRL`, `VID_STAT` (W1C VBL IRQ), `VID_CLUT_IDX`/`VID_CLUT_RGB`, and hardware `16×16` cursor (`CUR_CTRL`, `CUR_POS`, `CUR_DATA0..7`, `CUR_MASK0..7`).
  - `m_haddr[8] == 0` (`+0x00..+0x48`): `mac_blitter.v` uses a single synchronous `512×32` row staging BRAM (`1 RAMB16`), `BL=4` LPDDR DMA (`OWN_BLT`), and `8` `MULT18X18SIO` multipliers to accelerate `1/2/4/8/16-bpp` `OP_FILL`, `OP_BLIT`, `OP_EXPAND`, cached-row `8/16-bpp` `OP_SCALE`, `16-bpp` RGB555 `addPin`/`subPin`/`blend` arithmetic modes, and BT.601 YUYV `OP_YUV2RGB` conversion, keeping coherent with `mac_l1_cache` via WCB drain and per-burst tag snoop invalidation.
- **68k `.Display_Video_Pano` & `.PanoQD` Drivers (`fw/slotC_qd/`):** PIC zero-`.data`/`.bss` multi-function Decl ROM (`slotC_decl.bin`). `PrimaryInit` (`slotC_primary.S`) checks `SYS_VIDEO[9:8]` and prunes inactive video sResources (`_SDeleteSRTRec`), `.Display_Video_Pano` (`vid_drvr.c`) implements Apple Video `Control` (`0..9`) / `Status` (`2..12`) csCodes (`0x80..0x84` `VPBlock`, `sGammaDir`, Level 4 `_SIntInstall` VBL queue), and `.PanoQD` (`qd_accel.c`) patches QuickDraw bottleneck/trap paths (`EraseRect`, `PaintRect`, `InvertRect`, `FillRect`, `ScrollRect`, `CopyBits` 1–16bpp / `addPin` / `subPin` / `blend` / scaled, `PANOMAC_CS_QD_YUV2RGB` `0x5014`) plus `16×16` hardware cursor hooks (`InitCursor`, `SetCursor`, `HideCursor`, `ShowCursor`, `ShieldCursor`, `ObscureCursor`, `jCrsrTask`) with `PanoMac` / `PanoMac App` toggles (`PRAM[0x96]` / `PRAM[0x98]`).

### Slot-Independence & Physical NuBus / PDS Portability Rule
- Neither Decl ROM hard-codes its own NuBus slot MMIO address (`$Fs00_0000` / `$00s0_0000`): `PrimaryInit` derives it from `SEBlock.seSlot` (`0(%a0)`), `sRsrcBootRec` reads `seSlot`, and `.DRVR` `Open` reads `AuxDCE.dCtlSlot` (`40(%a1)`) and computes the 24-bit (`slot << 20`) or 32-bit (`0xF0000000 | (slot << 24)`) slot base dynamically per `MMU32Bit` (`0x0CB2`).
- `make check-decl-roms` (`tools/check_decl_roms.py`) enforces that no Decl ROM firmware file under `fw/slot*` re-introduces hard-coded NuBus slot base addresses, keeping the drivers portable across any NuBus slot (`$9`–`$E`) or future physical NuBus / pseudo-slot PDS hardware.

---

## 7. Motherboard I/O, Power Management & Pano Button

- **VIA1 (`mac_via1.v`, `$50F00000`):** `60.15 Hz` VBL interrupt, 1-second tick, `6522` Timer 1 & Timer 2, `SwapMMUMode`, RTC/PRAM shift register, and virtual ADB keyboard at address `2` (supporting `Talk Reg 3`, `Talk Reg 0` Power Key `0x7F 0x7F` / `0xFF 0xFF`, and `vFDBInt` SRQ).
- **RBV / VIA2 (`mac_rbv.v`, `$50F26000`):** NuBus slot IRQ aggregation, video monitor-sense bits, VBL slot interrupt, and `BufB[2]` `_PowerOff` signal (`rbv_power_off`).
- **Warm Reset & Low-Power Standby (`panomac_soc.v` + `panomac_g1_top.v`):**
  - 68k `RESET` instruction (`cpu_nreset_out`) triggers a warm Mac reset (`mac_warm_rst_n`) that preserves LPDDR, `PMRD` ROM disk, and seeded `mac_rtc_pram`.
  - Mac OS Shut Down (`rbv_power_off`) places the system in low-power standby: VGA DPMS Off + gated `vga_clk`, LPDDR reset (`lpddr_rst_n=0`), USB/hub resets asserted with `uhub_clkin`/`usb_clkin` gated via `ODDR2`, and RGB LED off.
- **Always-On Front Pano Button:**
  - In standby: pressing the button wakes the unit and runs a clean cold boot.
  - While running: **`<4 s`** short press sends an ADB Power Key / Shut Down request to Mac OS; **`4–10 s`** hold blinks the amber LED and releases into a hardware cold reset; **`>=10 s`** hold forces immediate power-off standby.
- **Persistent PRAM (`256 B`):** Backed by `mac_rtc_pram.v` (including classic `0x41..0x7D` -> `0x10..0x1F` and `0x21..0x2D` -> `0x08..0x0B` mapping) during runtime and auto-flushed to SPI flash `0x3F_0000` via `.PanoUSB9` csCode `0x5003`, debounced dirty polling, and Shutdown/Restart.
- **Apple Sound Chip (`ASC`, `mac_asc.v`, `$50F14000`):** Dual-port `2048×8` BRAM (`1 RAMB16`) supporting dual `1 KB` stereo FIFOs (latched half/empty RBV interrupts and unconditional FIFO B drain) and 4-voice `9.15` wavetable synthesis, shift-and-add volume control, and `clk_24` Philips I2S TX (`44.118 kHz` `DACLRC`/`BCLK`) driving `WM8750BL` (`12 MHz` `USB` mode initialized over I2C in `boot_main.c`).
- **Probed Stubs (`mac_io_stubs.v`):** Register responses for `SCC Z8530` (dummy RTxC/status/WR registers sufficient for AppleTalk MPP/EtherTalk), `SWIM` (active-low `SENSE=1`), and `NCR 53C80` so unpatched IIci ROM probes and AppleTalk initialize cleanly without bus errors.

---

## 8. Synthesis, Simulation & 68k Toolchain

- **FPGA Synthesis & Bitstream:** Xilinx ISE 14.7 (`xst`, `ngdbuild`, `map`, `par`, `trce`, `bitgen`) targeting `XC3S1600E-5FGG320C`.
- **68k Firmware & Control Panel:** `gcc-m68k-linux-gnu` (`m68k-linux-gnu-gcc -m68020 -Os`) + `binutils-m68k-linux-gnu` (`as`, `ld`, `objcopy`), Python 3 (`tools/pack_panomac.py`, `tools/mk_decl_rom.py`, `tools/mk_cdev_pkg.py`), and `openFPGALoader` for DirtyJTAG flashing.
- **Simulation (Optional):** `ghdl` (exports `TG68K.C` VHDL to Verilog), `verilator` (full-ROM SoC simulation), and `iverilog` / `vvp` (fast RTL unit testbenches).
