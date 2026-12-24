// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 24-bit / 32-bit Address Translator & Region Decoder (M2)
// Implements Macintosh IIci 256 KB mirrored I/O decoding across $5000_0000-$50FF_FFFF
// (VIA1 at +0x00000 / +0x40000, RBV at +0x26000, SCC/SCSI/ASC/SWIM/Ariel/DTACK stubs),
// SCC/SCSI/ASC/SWIM/Ariel stubs), board I/O window, NuBus BERR/Decl ROM, and LPDDR.

`timescale 1ns / 1ps

module mac_mmu_addr (
    input  wire [31:0] cpu_addr,
    input  wire        boot_overlay,
    input  wire        rom_overlay,
    input  wire        rom_wp,
    input  wire        mmu_32bit,
    input  wire        mmu_active,
    input  wire [4:0]  vram_32k,
    input  wire        slot9_en,
    input  wire        slotA_en,
    input  wire        slotC_en,
    input  wire        slotD_en,
    input  wire [6:0]  rd_page,
    input  wire [2:0]  slot9_cache_page,

    output reg         sel_boot_rom,
    output reg         sel_boot_sram,
    output reg         sel_sys_regs,
    output reg         sel_gpio,
    output reg         sel_spi,
    output reg         sel_idt,
    output reg         sel_via1,
    output reg         sel_rbv,
    output reg         sel_asc,
    output reg         sel_ariel,
    output reg         sel_slot9_usb,
    output reg         sel_slotA_eth,
    output reg         sel_slotC_qd,
    output reg         sel_slotD_fpu,
    output reg         sel_io_stubs,
    output reg         sel_mac_io,
    output reg         sel_berr,
    output reg         sel_lpddr,
    output reg         is_wp,
    output reg  [24:0] lpddr_addr
);

    wire [23:0] a24        = cpu_addr[23:0];
    wire        in_pano_io = (cpu_addr[31:17] == 15'h7800); // $F000_0000 - $F001_FFFF

    // Mac IIci post-SetupMMU logical->physical translation parameters
    wire [24:0] vram_bytes  = {5'd0, vram_32k, 15'd0};
    wire [24:0] b_main_end  = 25'h080_0000 - vram_bytes;
    wire [24:0] a_end       = 25'h180_0000 - {vram_bytes[23:0], 1'b0};
    wire [24:0] ram_top     = 25'h180_0000 - vram_bytes;
    wire [19:0] vram_hi_end = 20'h08000 + vram_bytes[19:0];
    wire [19:0] vram_pg_end = 20'h10000 + vram_bytes[19:0];
    wire [5:0]  sc_vram_blk32 = cpu_addr[20:15] - 6'd1;
    wire [4:0]  sc_vram_blk24 = a24[19:15] - 5'd1;

    task translate_iici_ram;
        input [24:0] log_addr;
        begin
            if (vram_32k == 5'd0) begin
                if (log_addr < 25'h180_0000) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = log_addr;
                end else begin
                    sel_berr = 1'b1;
                end
            end else if (log_addr < b_main_end) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = 25'h100_0000 + log_addr;
            end else if (log_addr < a_end) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = (log_addr - b_main_end) + vram_bytes;
            end else if (log_addr < ram_top) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = log_addr + vram_bytes;
            end else begin
                sel_berr = 1'b1;
            end
        end
    endtask

    task translate_rbv_vram;
        input [19:0] lo20;
        begin
            if (lo20 < 20'h08000) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {10'd0, lo20[14:0]};
            end else if (lo20 < vram_hi_end) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {5'd0, lo20 - 20'h08000};
            end else if (lo20 < vram_pg_end) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {10'd0, lo20[14:0]};
            end else begin
                sel_berr = 1'b1;
            end
        end
    endtask

    task decode_mac_io;
        input [23:0] io_lo;
        reg   [17:0] io_18;
        begin
            io_18 = io_lo[17:0];
            if (io_lo[23:12] == 12'hFF0) begin
                sel_sys_regs = 1'b1;
            end else if (io_lo[23:12] == 12'hFF1) begin
                sel_gpio = 1'b1;
            end else if (io_lo[23:12] == 12'hFF2) begin
                sel_spi = 1'b1;
            end else if (io_lo[23:12] == 12'hFF3) begin
                sel_idt = 1'b1;
            end else if (io_lo[23:15] == 9'h1FF) begin
                // $50FF_8000-$50FF_FFFF (32b) & $FF_8000-$FF_FFFF (24b): 32 KB paged ROM disk window
                sel_lpddr  = 1'b1;
                lpddr_addr = 25'h190_0000 + {3'd0, rd_page, io_lo[14:0]};
            end else if (io_18[17:13] == 5'b0_0000) begin
                // $0_0000 - $0_1FFF within 256 KB block (e.g. $50F0_0000 & $50F4_0000): VIA1
                sel_via1 = 1'b1;
            end else if (io_18[17:13] == 5'b0_1010) begin
                // $1_4000 - $1_5FFF within 256 KB block: Apple Sound Chip (ASC)
                sel_asc = 1'b1;
            end else if (io_18[17:13] == 5'b1_0010) begin
                // $2_4000 - $2_5FFF within 256 KB block: Ariel CLUT VDAC
                sel_ariel = 1'b1;
            end else if (io_18[17:13] == 5'b1_0011) begin
                // $2_6000 - $2_7FFF within 256 KB block: RBV
                sel_rbv = 1'b1;
            end else begin
                // Remaining 256 KB I/O block: VIA2 absent (0x00 DTACK), SCC, SCSI, SWIM stubs
                sel_io_stubs = 1'b1;
            end
        end
    endtask

    always @(*) begin
        sel_boot_rom  = 1'b0;
        sel_boot_sram = 1'b0;
        sel_sys_regs  = 1'b0;
        sel_gpio      = 1'b0;
        sel_spi       = 1'b0;
        sel_idt       = 1'b0;
        sel_via1      = 1'b0;
        sel_rbv       = 1'b0;
        sel_asc       = 1'b0;
        sel_ariel     = 1'b0;
        sel_slot9_usb = 1'b0;
        sel_slotA_eth = 1'b0;
        sel_slotC_qd  = 1'b0;
        sel_slotD_fpu = 1'b0;
        sel_io_stubs  = 1'b0;
        sel_mac_io    = 1'b0;
        sel_berr      = 1'b0;
        sel_lpddr     = 1'b0;
        is_wp         = 1'b0;
        lpddr_addr    = 25'd0;

        if (in_pano_io && (mmu_32bit || boot_overlay)) begin
            // PanoMac boot/board window ($F000_0000 - $F001_FFFF)
            if (cpu_addr[16:12] == 5'h00) begin
                sel_boot_rom = 1'b1;
                is_wp        = 1'b1;
            end else if (cpu_addr[16:11] == 6'h02) begin
                sel_boot_sram = 1'b1;
            end else if (cpu_addr[16:12] == 5'h10) begin
                sel_sys_regs = 1'b1;
            end else if (cpu_addr[16:12] == 5'h11) begin
                sel_gpio = 1'b1;
            end else if (cpu_addr[16:12] == 5'h12) begin
                sel_spi = 1'b1;
            end else if (cpu_addr[16:12] == 5'h13) begin
                sel_idt = 1'b1;
            end else begin
                sel_mac_io = 1'b1;
            end
        end else if (!mmu_32bit && !boot_overlay) begin
            // 24-bit Macintosh IIci mode
            if (!a24[23]) begin
                // $00_0000 - $7F_FFFF: Bank A (physical) or logical Bank B / A RAM (MMU active)
                if (rom_overlay && (a24[22:19] == 4'd0)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {6'b11_0000, a24[18:0]};
                    is_wp      = rom_wp;
                end else if (mmu_active) begin
                    translate_iici_ram({2'b00, a24[22:0]});
                end else begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {2'b00, a24[22:0]};
                end
            end else if (a24[23:20] == 4'h8) begin
                // $80_0000 - $8F_FFFF: 512 KB Mac IIci ROM mirrored
                sel_lpddr  = 1'b1;
                lpddr_addr = {6'b11_0000, a24[18:0]};
                is_wp      = rom_wp;
            end else if (a24[23:20] != 4'hF) begin
                // $90_0000 - $EF_FFFF: NuBus Slots $9 - $E (incl. RBV VRAM at $B0_0000)
                if (slot9_en && (a24[23:19] == 5'b1001_0)) begin
                    sel_slot9_usb = 1'b1;
                end else if (slot9_en && (a24[23:18] == 6'b1001_10)) begin
                    // $0098_0000 - $009B_FFFF: 256 KB paged Slot $9 cache window (8 x 256 KB = 2 MB @ LPDDR $01D0_0000..$01EF_FFFF)
                    sel_lpddr  = 1'b1;
                    lpddr_addr = 25'h1D0_0000 + {4'd0, slot9_cache_page, a24[17:0]};
                end else if (slot9_en && (a24[23:16] == 8'h9F)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {9'b1_1000_1000, a24[15:0]};
                    is_wp      = rom_wp;
                end else if (slotA_en && (a24[23:16] == 8'hA0)) begin
                    sel_slotA_eth = 1'b1;
                end else if (slotA_en && (a24[23:16] == 8'hAF)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {9'b1_1000_1100, a24[15:0]};
                    is_wp      = rom_wp;
                end else if (slotC_en && (a24[23:15] == 9'b1100_0000_0)) begin
                    sel_slotC_qd = 1'b1;
                end else if (slotC_en && (a24[23:15] == 9'b1100_1111_1)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {10'b1_1000_1110_1, a24[14:0]};
                    is_wp      = rom_wp;
                end else if (slotC_en && (a24[23:20] == 4'hC)) begin
                    // $00C0_8000 - $00CF_7FFF: 960 KB Slot $C VRAM -> LPDDR $01F0_0000..$01FE_FFFF
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {5'b1_1111, sc_vram_blk24, a24[14:0]};
                end else if (slotD_en && (a24[23:16] == 8'hD0)) begin
                    sel_slotD_fpu = 1'b1;
                end else if (slotD_en && (a24[23:16] == 8'hDF)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {9'b1_1000_1111, a24[15:0]};
                    is_wp      = rom_wp;
                end else if (mmu_active && (vram_32k != 5'd0) && (a24[23:20] == 4'hB)) begin
                    translate_rbv_vram(a24[19:0]);
                end else begin
                    sel_berr = 1'b1;
                end
            end else begin
                // $F0_0000 - $FF_FFFF -> $50F0_0000 - $50FF_FFFF Mac I/O
                decode_mac_io({4'hF, a24[19:0]});
            end
        end else begin
            // 32-bit Macintosh IIci mode (or boot_overlay active)
            if (cpu_addr[31:26] == 6'd0) begin
                // $0000_0000 - $03FF_FFFF: Bank A (physical) or contiguous IIci logical RAM (MMU active)
                if (boot_overlay && (cpu_addr[25:12] == 14'd0)) begin
                    sel_boot_rom = 1'b1;
                    is_wp        = 1'b1;
                end else if (boot_overlay && (cpu_addr[31:24] == 8'h01) && (cpu_addr[23:20] >= 4'h9)) begin
                    // Bootloader DMA / LZ4 staging scratch ($0190_0000 - $01FF_FFFF)
                    sel_lpddr  = 1'b1;
                    lpddr_addr = cpu_addr[24:0];
                end else if (rom_overlay && (cpu_addr[25:19] == 7'd0)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {6'b11_0000, cpu_addr[18:0]};
                    is_wp      = rom_wp;
                end else if (mmu_active && !boot_overlay) begin
                    if (cpu_addr[25])
                        sel_berr = 1'b1;
                    else
                        translate_iici_ram(cpu_addr[24:0]);
                end else begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {1'b0, cpu_addr[23:0]};
                end
            end else if (cpu_addr[31:26] == 6'd1) begin
                // $0400_0000 - $07FF_FFFF: Bank B (physical) -> BERR once MMU remaps Bank B to $0000_0000
                if (mmu_active && !boot_overlay) begin
                    sel_berr = 1'b1;
                end else begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {2'b10, cpu_addr[22:0]};
                end
            end else if (cpu_addr[31:28] == 4'h4) begin
                // $4000_0000 - $4FFF_FFFF: 512 KB Mac IIci ROM mirrored
                sel_lpddr  = 1'b1;
                lpddr_addr = {6'b11_0000, cpu_addr[18:0]};
                is_wp      = rom_wp;
            end else if (cpu_addr[31:24] == 8'h50) begin
                // $5000_0000 - $50FF_FFFF: Mac IIci Motherboard I/O + $50FF_0000 SYS_REGS alias
                decode_mac_io(cpu_addr[23:0]);
            end else if (slot9_en && (cpu_addr[31:19] == 13'h1F20)) begin
                // $F900_0000 - $F907_FFFF: NuBus Slot $9 USB Host (ISP1760 + USB2513)
                sel_slot9_usb = 1'b1;
            end else if (slot9_en && (cpu_addr[31:18] == 14'b1111_1001_0000_10)) begin
                // $F908_0000 - $F90B_FFFF: 256 KB paged Slot $9 cache window (8 x 256 KB = 2 MB @ LPDDR $01D0_0000..$01EF_FFFF)
                sel_lpddr  = 1'b1;
                lpddr_addr = 25'h1D0_0000 + {4'd0, slot9_cache_page, cpu_addr[17:0]};
            end else if (slot9_en && (cpu_addr[31:16] == 16'hF9FF)) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1000, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else if (slotA_en && (cpu_addr[31:16] == 16'hFA00)) begin
                // $FA00_0000 - $FA00_FFFF: NuBus Slot $A Ethernet (eth_mac)
                sel_slotA_eth = 1'b1;
            end else if (slotA_en && (cpu_addr[31:16] == 16'hFAFF)) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1100, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else if (slotC_en && (cpu_addr[31:15] == 17'h1F800)) begin
                // $FC00_0000 - $FC00_7FFF: NuBus Slot $C MMIO (mac_blitter + video/cursor)
                sel_slotC_qd = 1'b1;
            end else if (slotC_en && (cpu_addr[31:24] == 8'hFC) &&
                         (cpu_addr[23:15] >= 9'h001) && (cpu_addr[23:15] <= 9'h020)) begin
                // $FC00_8000 - $FC10_7FFF: 1 MB Slot $C VRAM -> LPDDR $01F0_0000..$01FF_FFFF
                sel_lpddr  = 1'b1;
                lpddr_addr = {5'b1_1111, sc_vram_blk32[4:0], cpu_addr[14:0]};
            end else if (slotC_en && (cpu_addr[31:16] == 16'hFCFF)) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1110, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else if (slotD_en && (cpu_addr[31:16] == 16'hFD00)) begin
                // $FD00_0000 - $FD00_FFFF: NuBus Slot $D FPU Math Unit
                sel_slotD_fpu = 1'b1;
            end else if (slotD_en && (cpu_addr[31:16] == 16'hFDFF)) begin
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1111, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else if (mmu_active && (vram_32k != 5'd0) && (cpu_addr[31:20] == 12'hFBB)) begin
                // $FBB0_0000 - $FBBF_FFFF: Logical RBV Slot $0 VRAM -> Bank A physical $0000_0000
                translate_rbv_vram(cpu_addr[19:0]);
            end else begin
                // Unpopulated NuBus Slots ($F900_0000 - $FEFF_FFFF) & unmapped space -> BERR
                sel_berr = 1'b1;
            end
        end
    end

endmodule
