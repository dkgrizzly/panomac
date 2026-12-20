// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 24-bit / 32-bit Address Translator & Region Decoder
// Translates TG68K.C 32-bit addresses into internal boot/board I/O,
// Mac IIci I/O space, NuBus Decl ROM shadows, and 32 MB LPDDR offsets.

`timescale 1ns / 1ps

module mac_mmu_addr (
    input  wire [31:0] cpu_addr,
    input  wire        boot_overlay,
    input  wire        rom_overlay,
    input  wire        rom_wp,
    input  wire        mmu_32bit,

    output reg         sel_boot_rom,
    output reg         sel_boot_sram,
    output reg         sel_sys_regs,
    output reg         sel_gpio,
    output reg         sel_spi,
    output reg         sel_idt,
    output reg         sel_mac_io,
    output reg         sel_lpddr,
    output reg         is_wp,
    output reg  [24:0] lpddr_addr
);

    wire [23:0] a24        = cpu_addr[23:0];
    wire        in_pano_io = (cpu_addr[31:17] == 15'h7800); // $F000_0000 - $F001_FFFF

    always @(*) begin
        sel_boot_rom  = 1'b0;
        sel_boot_sram = 1'b0;
        sel_sys_regs  = 1'b0;
        sel_gpio      = 1'b0;
        sel_spi       = 1'b0;
        sel_idt       = 1'b0;
        sel_mac_io    = 1'b0;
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
                // $00_0000 - $7F_FFFF: Bank A RAM (8 MB) or ROM overlay ($00_0000 - $07_FFFF)
                sel_lpddr = 1'b1;
                if (rom_overlay && (a24[22:19] == 4'd0)) begin
                    lpddr_addr = {6'b11_0000, a24[18:0]}; // 0x0180_0000 + offset
                    is_wp      = rom_wp;
                end else begin
                    lpddr_addr = {2'b00, a24[22:0]};      // 0x0000_0000 - 0x007F_FFFF
                end
            end else if (a24[23:20] == 4'h8) begin
                // $80_0000 - $8F_FFFF: 512 KB Mac IIci ROM mirrored
                sel_lpddr  = 1'b1;
                lpddr_addr = {6'b11_0000, a24[18:0]};
                is_wp      = rom_wp;
            end else if (a24[23:20] != 4'hF) begin
                // $90_0000 - $EF_FFFF: NuBus Slots $9 - $E ({4'hF, slot, 4'h0, a24[19:0]})
                if (a24[23:16] == 8'h9F) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {9'b1_1000_1000, a24[15:0]}; // 0x0188_0000 Slot $9 Decl ROM
                    is_wp      = rom_wp;
                end else if (a24[23:16] == 8'hAF) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {9'b1_1000_1100, a24[15:0]}; // 0x018C_0000 Slot $A Decl ROM
                    is_wp      = rom_wp;
                end else begin
                    sel_mac_io = 1'b1;
                end
            end else begin
                // $F0_0000 - $FF_FFFF -> $50F0_0000 - $50FF_FFFF Mac I/O
                // Mirror SYS_CTRL..SYS_SCRATCH at $50FF_0000 ($FF_0000) so 24-bit code
                // can restore 32-bit mode cleanly.
                if (a24[19:12] == 8'hF0) begin
                    sel_sys_regs = 1'b1;
                end else begin
                    sel_mac_io = 1'b1;
                end
            end
        end else begin
            // 32-bit Macintosh IIci mode (or boot_overlay active)
            if (cpu_addr[31:24] == 8'h00) begin
                if (boot_overlay && (cpu_addr[23:12] == 12'd0)) begin
                    sel_boot_rom = 1'b1;
                    is_wp        = 1'b1;
                end else if (rom_overlay && (cpu_addr[23:19] == 5'd0)) begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {6'b11_0000, cpu_addr[18:0]};
                    is_wp      = rom_wp;
                end else begin
                    sel_lpddr  = 1'b1;
                    lpddr_addr = {1'b0, cpu_addr[23:0]};
                end
            end else if (cpu_addr[31:23] == 9'b0000_0001_0) begin
                // $0100_0000 - $017F_FFFF: Bank B Main RAM (8 MB)
                sel_lpddr  = 1'b1;
                lpddr_addr = {2'b10, cpu_addr[22:0]};
            end else if ((cpu_addr[31:24] == 8'h01) && (cpu_addr[23:20] >= 4'h9)) begin
                // $0190_0000 - $01FF_FFFF: Bootloader / DMA Scratch (7 MB)
                sel_lpddr  = 1'b1;
                lpddr_addr = cpu_addr[24:0];
            end else if (cpu_addr[31:23] == 9'h081) begin
                // $4080_0000 - $40FF_FFFF: Mac IIci ROM shadow (0x0180_0000)
                sel_lpddr  = 1'b1;
                lpddr_addr = {6'b11_0000, cpu_addr[18:0]};
                is_wp      = rom_wp;
            end else if (cpu_addr[31:24] == 8'h50) begin
                // $5000_0000 - $50FF_FFFF: Mac I/O space + $50FF_0000 SYS_REGS alias
                if (cpu_addr[23:12] == 12'hFF0) begin
                    sel_sys_regs = 1'b1;
                end else begin
                    sel_mac_io = 1'b1;
                end
            end else if (cpu_addr[31:16] == 16'hF9FF) begin
                // Slot $9 Decl ROM shadow -> 0x0188_0000
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1000, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else if (cpu_addr[31:16] == 16'hFAFF) begin
                // Slot $A Decl ROM shadow -> 0x018C_0000
                sel_lpddr  = 1'b1;
                lpddr_addr = {9'b1_1000_1100, cpu_addr[15:0]};
                is_wp      = rom_wp;
            end else begin
                sel_mac_io = 1'b1;
            end
        end
    end

endmodule
