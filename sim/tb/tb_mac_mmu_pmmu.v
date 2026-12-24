// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_mmu_addr and mac_pmmu_stub

`timescale 1ns / 1ps

module tb_mac_mmu_pmmu;
    reg         clk = 1'b0;
    always #20 clk = ~clk;

    // -------------------------------------------------------------------------
    // mac_mmu_addr signals
    // -------------------------------------------------------------------------
    reg  [31:0] mmu_cpu_addr = 32'd0;
    reg         boot_overlay = 1'b1;
    reg         rom_overlay  = 1'b0;
    reg         rom_wp       = 1'b0;
    reg         mmu_32bit    = 1'b1;
    reg         mmu_active   = 1'b0;
    reg  [4:0]  vram_32k     = 5'd0;
    reg         slot9_en     = 1'b0;
    reg         slotA_en     = 1'b0;
    reg         slotC_en     = 1'b0;
    reg         slotD_en     = 1'b0;
    reg  [6:0]  rd_page      = 7'd0;
    reg  [2:0]  slot9_cache_page = 3'd0;

    wire        sel_boot_rom, sel_boot_sram, sel_sys_regs;
    wire        sel_gpio, sel_spi, sel_idt, sel_via1, sel_rbv, sel_asc, sel_ariel;
    wire        sel_slot9_usb, sel_slotA_eth, sel_slotC_qd, sel_slotD_fpu, sel_io_stubs;
    wire        sel_mac_io, sel_berr, sel_lpddr, is_wp;
    wire [24:0] lpddr_addr;

    mac_mmu_addr u_mmu (
        .cpu_addr     (mmu_cpu_addr),
        .boot_overlay (boot_overlay),
        .rom_overlay  (rom_overlay),
        .rom_wp       (rom_wp),
        .mmu_32bit    (mmu_32bit),
        .mmu_active   (mmu_active),
        .vram_32k     (vram_32k),
        .slot9_en     (slot9_en),
        .slotA_en     (slotA_en),
        .slotC_en     (slotC_en),
        .slotD_en     (slotD_en),
        .rd_page      (rd_page),
        .slot9_cache_page(slot9_cache_page),
        .sel_boot_rom (sel_boot_rom),
        .sel_boot_sram(sel_boot_sram),
        .sel_sys_regs (sel_sys_regs),
        .sel_gpio     (sel_gpio),
        .sel_spi      (sel_spi),
        .sel_idt      (sel_idt),
        .sel_via1     (sel_via1),
        .sel_rbv      (sel_rbv),
        .sel_asc      (sel_asc),
        .sel_ariel    (sel_ariel),
        .sel_slot9_usb(sel_slot9_usb),
        .sel_slotA_eth(sel_slotA_eth),
        .sel_slotC_qd (sel_slotC_qd),
        .sel_slotD_fpu(sel_slotD_fpu),
        .sel_io_stubs (sel_io_stubs),
        .sel_mac_io   (sel_mac_io),
        .sel_berr     (sel_berr),
        .sel_lpddr    (sel_lpddr),
        .is_wp        (is_wp),
        .lpddr_addr   (lpddr_addr)
    );

    // -------------------------------------------------------------------------
    // mac_pmmu_stub signals
    // -------------------------------------------------------------------------
    reg         rst_n = 1'b0;
    reg         pmmu_stub_en = 1'b1;
    reg         pmmu_op = 1'b0;
    wire [31:0] pmmu_cnt;

    mac_pmmu_stub u_pmmu (
        .clk          (clk),
        .rst_n        (rst_n),
        .pmmu_stub_en (pmmu_stub_en),
        .pmmu_op      (pmmu_op),
        .pmmu_cnt     (pmmu_cnt)
    );

    task pulse_pmmu_op;
        input en;
        begin
            @(negedge clk);
            pmmu_stub_en = en;
            pmmu_op      = 1'b1;
            @(posedge clk);
            @(negedge clk);
            pmmu_op      = 1'b0;
        end
    endtask

    initial begin
        // --- MMU Address Translator checks ---
        #1;
        // Reset state: boot_overlay=1, mmu_32bit=1
        mmu_cpu_addr = 32'h0000_0004; #1;
        if (!sel_boot_rom || !is_wp) begin $display("FAIL boot overlay"); $finish; end
        mmu_cpu_addr = 32'hF000_0100; #1;
        if (!sel_boot_rom || !is_wp) begin $display("FAIL boot rom hi"); $finish; end
        mmu_cpu_addr = 32'hF000_1200; #1;
        if (!sel_boot_sram || is_wp) begin $display("FAIL boot sram"); $finish; end
        mmu_cpu_addr = 32'hF001_0000; #1;
        if (!sel_sys_regs) begin $display("FAIL sys_regs"); $finish; end
        mmu_cpu_addr = 32'hF001_1010; #1;
        if (!sel_gpio) begin $display("FAIL gpio"); $finish; end
        mmu_cpu_addr = 32'hF001_200C; #1;
        if (!sel_spi) begin $display("FAIL spi"); $finish; end
        mmu_cpu_addr = 32'hF001_3000; #1;
        if (!sel_idt) begin $display("FAIL idt"); $finish; end

        // 32-bit runtime
        boot_overlay = 1'b0; rom_overlay = 1'b1; rom_wp = 1'b1; mmu_32bit = 1'b1; slot9_en = 1'b1; slotA_en = 1'b1;
        mmu_cpu_addr = 32'h0000_0004; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_0004 || !is_wp) begin $display("FAIL 32b rom_ovl"); $finish; end
        mmu_cpu_addr = 32'h0008_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h008_0000 || is_wp) begin $display("FAIL 32b bank A"); $finish; end
        mmu_cpu_addr = 32'h0420_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h120_0000 || is_wp) begin $display("FAIL 32b bank B"); $finish; end
        mmu_cpu_addr = 32'h4080_002A; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_002A || !is_wp) begin $display("FAIL 32b mac rom"); $finish; end
        mmu_cpu_addr = 32'hF900_030C; #1;
        if (!sel_slot9_usb || sel_berr) begin $display("FAIL 32b slot9 usb"); $finish; end
        slot9_cache_page = 3'd0;
        mmu_cpu_addr = 32'hF908_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1D0_0000 || is_wp) begin $display("FAIL 32b slot9 cache p0=%x", lpddr_addr); $finish; end
        slot9_cache_page = 3'd7;
        mmu_cpu_addr = 32'hF90B_FFFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1EF_FFFF || is_wp) begin $display("FAIL 32b slot9 cache p7=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hF9FF_0100; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h188_0100 || !is_wp) begin $display("FAIL 32b slot9"); $finish; end
        mmu_cpu_addr = 32'hFA00_0004; #1;
        if (!sel_slotA_eth || sel_berr) begin $display("FAIL 32b slotA eth"); $finish; end
        mmu_cpu_addr = 32'hFAFF_0200; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18C_0200 || !is_wp) begin $display("FAIL 32b slotA"); $finish; end
        slotA_en = 1'b0;
        mmu_cpu_addr = 32'hFAFF_FFFF; #1;
        if (!sel_berr || sel_lpddr) begin $display("FAIL 32b slot9_en=1 slotA_en=0 berr"); $finish; end
        slotA_en = 1'b1;
        slotC_en = 1'b1;
        mmu_cpu_addr = 32'hFC00_0000; #1;
        if (!sel_slotC_qd || sel_berr) begin $display("FAIL 32b slotC qd"); $finish; end
        mmu_cpu_addr = 32'hFC00_8000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1F0_0000 || is_wp) begin $display("FAIL 32b slotC vram0=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFC10_7FFC; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1FF_FFFC || is_wp) begin $display("FAIL 32b slotC vram1=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFCFF_0300; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18E_0300 || !is_wp) begin $display("FAIL 32b slotC rom"); $finish; end
        slotC_en = 1'b0;
        mmu_cpu_addr = 32'hFC00_0000; #1;
        if (!sel_berr || sel_slotC_qd) begin $display("FAIL 32b slotC_en=0 berr"); $finish; end
        slotC_en = 1'b1;
        slotD_en = 1'b1;
        mmu_cpu_addr = 32'hFD00_0020; #1;
        if (!sel_slotD_fpu || sel_berr) begin $display("FAIL 32b slotD fpu"); $finish; end
        mmu_cpu_addr = 32'hFDFF_0400; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18F_0400 || !is_wp) begin $display("FAIL 32b slotD rom"); $finish; end
        slotD_en = 1'b0;
        mmu_cpu_addr = 32'hFD00_0000; #1;
        if (!sel_berr || sel_slotD_fpu) begin $display("FAIL 32b slotD_en=0 berr"); $finish; end
        slotD_en = 1'b1;
        mmu_cpu_addr = 32'h50FF_0000; #1;
        if (!sel_sys_regs) begin $display("FAIL 32b 50FF sys alias"); $finish; end
        mmu_cpu_addr = 32'h50FF_1000; #1;
        if (!sel_gpio) begin $display("FAIL 32b 50FF gpio alias"); $finish; end
        mmu_cpu_addr = 32'h50FF_2000; #1;
        if (!sel_spi) begin $display("FAIL 32b 50FF spi alias"); $finish; end
        mmu_cpu_addr = 32'h50FF_3000; #1;
        if (!sel_idt) begin $display("FAIL 32b 50FF idt alias"); $finish; end
        mmu_cpu_addr = 32'h50F0_0000; #1;
        if (!sel_via1) begin $display("FAIL 32b via1"); $finish; end
        mmu_cpu_addr = 32'h50F4_1C00; #1;
        if (!sel_via1) begin $display("FAIL 32b via1 mirror +0x40000"); $finish; end
        mmu_cpu_addr = 32'h50F2_1C00; #1;
        if (!sel_io_stubs || sel_via1) begin $display("FAIL 32b +0x20000 must not alias via1"); $finish; end
        mmu_cpu_addr = 32'h50F0_2000; #1;
        if (!sel_io_stubs || sel_berr) begin $display("FAIL 32b via2 dtack stub"); $finish; end
        mmu_cpu_addr = 32'h50F0_3FFF; #1;
        if (!sel_io_stubs || sel_berr) begin $display("FAIL 32b scc -1 dtack"); $finish; end
        mmu_cpu_addr = 32'h5800_0000; #1;
        if (!sel_berr) begin $display("FAIL 32b diagrom berr"); $finish; end
        mmu_cpu_addr = 32'h50F2_6000; #1;
        if (!sel_rbv) begin $display("FAIL 32b rbv"); $finish; end
        mmu_cpu_addr = 32'h50F2_4004; #1;
        if (!sel_ariel || sel_io_stubs) begin $display("FAIL 32b ariel"); $finish; end
        mmu_cpu_addr = 32'h50F0_4000; #1;
        if (!sel_io_stubs) begin $display("FAIL 32b io_stubs"); $finish; end
        slot9_en = 1'b0; slotA_en = 1'b0;
        mmu_cpu_addr = 32'hF9FF_FFFF; #1;
        if (!sel_berr) begin $display("FAIL 32b empty slot9 berr"); $finish; end
        slot9_en = 1'b1; slotA_en = 1'b1;

        // 24-bit runtime
        mmu_32bit = 1'b0; rom_overlay = 1'b0;
        mmu_cpu_addr = 32'hAA12_3456; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h012_3456 || is_wp) begin $display("FAIL 24b bank A"); $finish; end
        mmu_cpu_addr = 32'hCC90_030C; #1;
        if (!sel_slot9_usb || sel_berr) begin $display("FAIL 24b slot9 usb"); $finish; end
        mmu_cpu_addr = 32'h00C0_0008; #1;
        if (!sel_slotC_qd || sel_berr) begin $display("FAIL 24b slotC qd"); $finish; end
        mmu_cpu_addr = 32'h00C0_8000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1F0_0000 || is_wp) begin $display("FAIL 24b slotC vram0=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h00CF_7FFC; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1FE_FFFC || is_wp) begin $display("FAIL 24b slotC vram1=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h00CF_8400; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18E_8400 || !is_wp) begin $display("FAIL 24b slotC rom"); $finish; end
        mmu_cpu_addr = 32'hBB80_002A; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_002A || !is_wp) begin $display("FAIL 24b rom"); $finish; end
        slot9_cache_page = 3'd0;
        mmu_cpu_addr = 32'h0098_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1D0_0000 || is_wp) begin $display("FAIL 24b slot9 cache p0=%x", lpddr_addr); $finish; end
        slot9_cache_page = 3'd7;
        mmu_cpu_addr = 32'h009B_FFFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h1EF_FFFF || is_wp) begin $display("FAIL 24b slot9 cache p7=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hCC9F_0010; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h188_0010 || !is_wp) begin $display("FAIL 24b slot9"); $finish; end
        mmu_cpu_addr = 32'hDDAF_0020; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18C_0020 || !is_wp) begin $display("FAIL 24b slotA"); $finish; end
        mmu_cpu_addr = 32'hDDA0_0008; #1;
        if (!sel_slotA_eth || sel_berr) begin $display("FAIL 24b slotA eth"); $finish; end
        mmu_cpu_addr = 32'h00D0_0010; #1;
        if (!sel_slotD_fpu || sel_berr) begin $display("FAIL 24b slotD fpu"); $finish; end
        mmu_cpu_addr = 32'h00DF_0100; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18F_0100 || !is_wp) begin $display("FAIL 24b slotD rom"); $finish; end
        mmu_cpu_addr = 32'hEEFF_0000; #1;
        if (!sel_sys_regs) begin $display("FAIL 24b FF sys alias"); $finish; end
        mmu_cpu_addr = 32'hEEFF_1000; #1;
        if (!sel_gpio) begin $display("FAIL 24b FF gpio alias"); $finish; end
        mmu_cpu_addr = 32'hEEFF_2000; #1;
        if (!sel_spi) begin $display("FAIL 24b FF spi alias"); $finish; end
        mmu_cpu_addr = 32'hEEFF_3000; #1;
        if (!sel_idt) begin $display("FAIL 24b FF idt alias"); $finish; end
        mmu_cpu_addr = 32'hEEF0_4000; #1;
        if (!sel_io_stubs) begin $display("FAIL 24b mac_io"); $finish; end
        rd_page = 7'd5;
        mmu_cpu_addr = 32'h00FF_8200; #1;
        if (!sel_lpddr || lpddr_addr !== (25'h190_0000 + (25'd5 << 15) + 25'h200)) begin $display("FAIL 24b romdisk=%x", lpddr_addr); $finish; end

        // --- Mac IIci Post-SetupMMU logical translation (vram_32k = 10 -> 320 KB) ---
        mmu_active = 1'b1; vram_32k = 5'd10; mmu_32bit = 1'b1;
        rd_page = 7'd17;
        mmu_cpu_addr = 32'h50FF_9400; #1;
        if (!sel_lpddr || lpddr_addr !== (25'h190_0000 + (25'd17 << 15) + 25'h1400)) begin $display("FAIL 32b romdisk=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h0000_0108; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h100_0108) begin $display("FAIL mmu log low=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h007A_FFFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h17A_FFFF) begin $display("FAIL mmu log b_main_end=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h007B_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h005_0000) begin $display("FAIL mmu log bank A start=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h0175_FFFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h0FF_FFFF) begin $display("FAIL mmu log bank A end=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h0176_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h17B_0000) begin $display("FAIL mmu log bank B tail=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h017A_FFE4; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h17F_FFE4) begin $display("FAIL mmu log fp=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFBB0_8000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h000_0000) begin $display("FAIL mmu vram start=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFBB5_7FFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h004_FFFF) begin $display("FAIL mmu vram end=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFBB0_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h000_0000) begin $display("FAIL mmu vram preguard=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFBFF_FFFF; #1;
        if (!sel_berr) begin $display("FAIL mmu vram oob berr"); $finish; end
        mmu_32bit = 1'b0;
        mmu_cpu_addr = 32'h00B0_8000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h000_0000) begin $display("FAIL 24b mmu vram=%x", lpddr_addr); $finish; end

        // Zero RBV VRAM (mon_sense=7, linear 24 MB contiguous RAM: Bank A + Bank B)
        mmu_active = 1'b1; vram_32k = 5'd0; mmu_32bit = 1'b1;
        mmu_cpu_addr = 32'h0000_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h000_0000) begin $display("FAIL 0vram bankA=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h00FF_FFFF; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h0FF_FFFF) begin $display("FAIL 0vram bankA top=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h0100_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h100_0000) begin $display("FAIL 0vram bankB=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'h017F_FFE4; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h17F_FFE4) begin $display("FAIL 0vram fp=%x", lpddr_addr); $finish; end
        mmu_cpu_addr = 32'hFBB0_8000; #1;
        if (!sel_berr) begin $display("FAIL 0vram rbv berr"); $finish; end
        mmu_active = 1'b0; vram_32k = 5'd0; mmu_32bit = 1'b1;

        // --- PMMU Stub counter checks ---
        repeat (3) @(posedge clk);
        rst_n = 1'b1;

        pulse_pmmu_op(1'b1);
        pulse_pmmu_op(1'b1);
        pulse_pmmu_op(1'b0); // disabled: must not increment
        pulse_pmmu_op(1'b1);

        if (pmmu_cnt !== 32'd3) begin
            $display("FAIL pmmu_cnt=%d expected=3", pmmu_cnt);
            $finish;
        end

        $display("PASS: tb_mac_mmu_pmmu");
        $finish;
    end
endmodule
