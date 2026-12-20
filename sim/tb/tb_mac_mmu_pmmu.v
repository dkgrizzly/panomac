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

    wire        sel_boot_rom, sel_boot_sram, sel_sys_regs;
    wire        sel_gpio, sel_spi, sel_idt, sel_mac_io, sel_lpddr, is_wp;
    wire [24:0] lpddr_addr;

    mac_mmu_addr u_mmu (
        .cpu_addr     (mmu_cpu_addr),
        .boot_overlay (boot_overlay),
        .rom_overlay  (rom_overlay),
        .rom_wp       (rom_wp),
        .mmu_32bit    (mmu_32bit),
        .sel_boot_rom (sel_boot_rom),
        .sel_boot_sram(sel_boot_sram),
        .sel_sys_regs (sel_sys_regs),
        .sel_gpio     (sel_gpio),
        .sel_spi      (sel_spi),
        .sel_idt      (sel_idt),
        .sel_mac_io   (sel_mac_io),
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
        boot_overlay = 1'b0; rom_overlay = 1'b1; rom_wp = 1'b1; mmu_32bit = 1'b1;
        mmu_cpu_addr = 32'h0000_0004; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_0004 || !is_wp) begin $display("FAIL 32b rom_ovl"); $finish; end
        mmu_cpu_addr = 32'h0008_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h008_0000 || is_wp) begin $display("FAIL 32b bank A"); $finish; end
        mmu_cpu_addr = 32'h0120_0000; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h120_0000 || is_wp) begin $display("FAIL 32b bank B"); $finish; end
        mmu_cpu_addr = 32'h4080_002A; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_002A || !is_wp) begin $display("FAIL 32b mac rom"); $finish; end
        mmu_cpu_addr = 32'hF9FF_0100; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h188_0100 || !is_wp) begin $display("FAIL 32b slot9"); $finish; end
        mmu_cpu_addr = 32'hFAFF_0200; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18C_0200 || !is_wp) begin $display("FAIL 32b slotA"); $finish; end
        mmu_cpu_addr = 32'h50FF_0000; #1;
        if (!sel_sys_regs) begin $display("FAIL 32b 50FF sys alias"); $finish; end
        mmu_cpu_addr = 32'h50F0_0000; #1;
        if (!sel_mac_io) begin $display("FAIL 32b mac_io"); $finish; end

        // 24-bit runtime
        mmu_32bit = 1'b0; rom_overlay = 1'b0;
        mmu_cpu_addr = 32'hAA12_3456; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h012_3456 || is_wp) begin $display("FAIL 24b bank A"); $finish; end
        mmu_cpu_addr = 32'hBB80_002A; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h180_002A || !is_wp) begin $display("FAIL 24b rom"); $finish; end
        mmu_cpu_addr = 32'hCC9F_0010; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h188_0010 || !is_wp) begin $display("FAIL 24b slot9"); $finish; end
        mmu_cpu_addr = 32'hDDAF_0020; #1;
        if (!sel_lpddr || lpddr_addr !== 25'h18C_0020 || !is_wp) begin $display("FAIL 24b slotA"); $finish; end
        mmu_cpu_addr = 32'hEEFF_0000; #1;
        if (!sel_sys_regs) begin $display("FAIL 24b FF sys alias"); $finish; end
        mmu_cpu_addr = 32'hEEF0_0000; #1;
        if (!sel_mac_io) begin $display("FAIL 24b mac_io"); $finish; end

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
