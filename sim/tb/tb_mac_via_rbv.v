// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_via1, mac_rtc_pram, mac_rbv, and mac_io_stubs

`timescale 1ns / 1ps

module tb_mac_via_rbv;
    reg clk = 1'b0;
    always #20 clk = ~clk;

    reg rst_n = 1'b0;

    // -------------------------------------------------------------------------
    // VIA1 + RTC/PRAM
    // -------------------------------------------------------------------------
    reg         v_valid = 1'b0;
    reg         v_write = 1'b0;
    reg  [12:0] v_addr  = 13'd0;
    reg         v_we_hi = 1'b0;
    reg         v_we_lo = 1'b0;
    reg  [15:0] v_wdata = 16'd0;
    wire        v_ack;
    wire [15:0] v_rdata;
    wire        rtc_enb_n, rtc_clk, rtc_data_out, rtc_data_in, tick_1hz, via1_irq;

    reg  [7:0]  mmio_addr = 8'd0;
    reg  [7:0]  mmio_wdata = 8'd0;
    reg         mmio_we = 1'b0;
    reg         mmio_clear_dirty = 1'b0;
    wire [7:0]  mmio_rdata;
    wire        pram_dirty;

    mac_rtc_pram u_rtc (
        .clk             (clk),
        .rst_n           (rst_n),
        .tick_1hz        (tick_1hz),
        .rtc_enb_n       (rtc_enb_n),
        .rtc_clk         (rtc_clk),
        .rtc_data_in     (rtc_data_out),
        .rtc_data_out    (rtc_data_in),
        .mmio_addr       (mmio_addr),
        .mmio_wdata      (mmio_wdata),
        .mmio_we         (mmio_we),
        .mmio_clear_dirty(mmio_clear_dirty),
        .mmio_rdata      (mmio_rdata),
        .pram_dirty      (pram_dirty)
    );

    reg        adb_pwr_trig = 1'b0;

    mac_via1 #(.SIM_FAST_TICK(1)) u_via1 (
        .clk         (clk),
        .rst_n       (rst_n),
        .req_valid   (v_valid),
        .req_write   (v_write),
        .addr        (v_addr),
        .we_hi       (v_we_hi),
        .we_lo       (v_we_lo),
        .wdata       (v_wdata),
        .req_ack     (v_ack),
        .rdata       (v_rdata),
        .rtc_enb_n   (rtc_enb_n),
        .rtc_clk     (rtc_clk),
        .rtc_data_out(rtc_data_out),
        .rtc_data_in (rtc_data_in),
        .tick_1hz    (tick_1hz),
        .porta_strap (8'h56),
        .adb_pwr_trig(adb_pwr_trig),
        .via1_irq    (via1_irq)
    );

    // -------------------------------------------------------------------------
    // RBV
    // -------------------------------------------------------------------------
    reg         r_valid = 1'b0;
    reg         r_write = 1'b0;
    reg  [4:0]  r_addr  = 5'd0;
    reg         r_we_hi = 1'b0;
    reg         r_we_lo = 1'b0;
    reg  [15:0] r_wdata = 16'd0;
    wire        r_ack;
    wire [15:0] r_rdata;
    wire        rbv_power_off;
    wire        rbv_irq;

    wire [1:0] rbv_depth_unused;
    wire       rbv_blank_unused;

    mac_rbv #(.SIM_FAST_TICK(1)) u_rbv (
        .clk          (clk),
        .rst_n        (rst_n),
        .req_valid    (r_valid),
        .req_write    (r_write),
        .addr         (r_addr),
        .we_hi        (r_we_hi),
        .we_lo        (r_we_lo),
        .wdata        (r_wdata),
        .req_ack      (r_ack),
        .rdata        (r_rdata),
        .mon_sense    (3'b110),
        .slot_irqs    (6'b000000),
        .asc_irq      (1'b0),
        .vid_en       (1'b0),
        .vid_vblank   (1'b0),
        .rbv_depth    (rbv_depth_unused),
        .rbv_vid_blank(rbv_blank_unused),
        .rbv_power_off(rbv_power_off),
        .rbv_irq      (rbv_irq)
    );

    // -------------------------------------------------------------------------
    // I/O Stubs (SCC)
    // -------------------------------------------------------------------------
    reg         s_valid = 1'b0;
    reg         s_write = 1'b0;
    reg  [23:0] s_addr  = 24'd0;
    reg         s_we_hi = 1'b0;
    reg         s_we_lo = 1'b0;
    reg  [15:0] s_wdata = 16'd0;
    wire        s_ack;
    wire [15:0] s_rdata;

    mac_io_stubs u_stubs (
        .clk       (clk),
        .rst_n     (rst_n),
        .req_valid (s_valid),
        .req_write (s_write),
        .addr      (s_addr),
        .we_hi     (s_we_hi),
        .we_lo     (s_we_lo),
        .wdata     (s_wdata),
        .req_ack   (s_ack),
        .rdata     (s_rdata)
    );

    task via_wr;
        input [12:0] a;
        input [7:0]  val;
        begin
            @(negedge clk);
            v_valid = 1'b1; v_write = 1'b1; v_addr = a;
            v_we_hi = !a[0]; v_we_lo = a[0]; v_wdata = {val, val};
            @(posedge clk); while (!v_ack) @(posedge clk);
            @(negedge clk); v_valid = 1'b0;
        end
    endtask

    task via_rd;
        input  [12:0] a;
        output [7:0]  val;
        begin
            @(negedge clk);
            v_valid = 1'b1; v_write = 1'b0; v_addr = a;
            v_we_hi = 1'b0; v_we_lo = 1'b0;
            @(posedge clk); while (!v_ack) @(posedge clk);
            val = a[0] ? v_rdata[7:0] : v_rdata[15:8];
            @(negedge clk); v_valid = 1'b0;
        end
    endtask

    task rbv_wr;
        input [4:0] a;
        input [7:0] val;
        begin
            @(negedge clk);
            r_valid = 1'b1; r_write = 1'b1; r_addr = a;
            r_we_hi = !a[0]; r_we_lo = a[0]; r_wdata = {val, val};
            @(posedge clk); while (!r_ack) @(posedge clk);
            @(negedge clk); r_valid = 1'b0;
        end
    endtask

    task rbv_rd;
        input  [4:0] a;
        output [7:0] val;
        begin
            @(negedge clk);
            r_valid = 1'b1; r_write = 1'b0; r_addr = a;
            r_we_hi = 1'b0; r_we_lo = 1'b0;
            @(posedge clk); while (!r_ack) @(posedge clk);
            val = a[0] ? r_rdata[7:0] : r_rdata[15:8];
            @(negedge clk); r_valid = 1'b0;
        end
    endtask

    task stub_wr;
        input [23:0] a;
        input [7:0]  val;
        begin
            @(negedge clk);
            s_valid = 1'b1; s_write = 1'b1; s_addr = a;
            s_we_hi = !a[0]; s_we_lo = a[0]; s_wdata = {val, val};
            @(posedge clk); while (!s_ack) @(posedge clk);
            @(negedge clk); s_valid = 1'b0;
        end
    endtask

    task stub_rd;
        input  [23:0] a;
        output [7:0]  val;
        begin
            @(negedge clk);
            s_valid = 1'b1; s_write = 1'b0; s_addr = a;
            s_we_hi = 1'b0; s_we_lo = 1'b0;
            @(posedge clk); while (!s_ack) @(posedge clk);
            val = a[0] ? s_rdata[7:0] : s_rdata[15:8];
            @(negedge clk); s_valid = 1'b0;
        end
    endtask

    task rtc_shift_byte_out;
        input [7:0] b;
        integer k;
        begin
            for (k = 7; k >= 0; k = k - 1) begin
                via_wr(13'h0000, {5'b11111, 1'b0, 1'b0, b[k]});
                via_wr(13'h0000, {5'b11111, 1'b0, 1'b1, b[k]});
            end
        end
    endtask

    task rtc_shift_byte_in;
        output [7:0] b;
        reg [7:0] pb;
        integer k;
        begin
            b = 8'd0;
            for (k = 7; k >= 0; k = k - 1) begin
                via_wr(13'h0000, 8'hF8); // clk=0
                via_rd(13'h0000, pb);
                b[k] = pb[0];
                via_wr(13'h0000, 8'hFA); // clk=1
            end
        end
    endtask

    reg [7:0] v;

    initial begin
        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        // 1. VIA1 Port A ID strap = 0x56 & IER sequence (matching 40803122)
        via_rd(13'h1E00, v);
        if (v !== 8'h56) begin $display("FAIL via1 strap=%h", v); $finish; end
        via_wr(13'h1C00, 8'h7F);
        via_rd(13'h1C00, v);
        if (v !== 8'h80) begin $display("FAIL via1 ier clear=%h", v); $finish; end
        via_wr(13'h1C00, 8'hFF);
        via_rd(13'h1C00, v);
        if (v !== 8'hFF) begin $display("FAIL via1 ier set=%h", v); $finish; end
        via_wr(13'h1C00, 8'h7D); // leave VBL IFR[1] enabled
        // Wait for fast VBL tick
        while (!via1_irq) @(posedge clk);
        via_wr(13'h1A00, 8'h02); // clear IFR[1]
        @(posedge clk);
        if (via1_irq !== 1'b0) begin $display("FAIL via1 ifr clear"); $finish; end

        // 2. RTC/PRAM: unprotect, write/read 256B extended PRAM (addr 0x55 = {cmd1[2:0]=2, cmd2[6:2]=0x15})
        via_wr(13'h0400, 8'hFF); // dirB all output
        via_wr(13'h0000, 8'hFF); // enb_n=1
        // Write WP reg (0x35) = 0x00
        rtc_shift_byte_out(8'h35);
        rtc_shift_byte_out(8'h00);
        via_wr(13'h0000, 8'hFF);
        // Write XPRAM addr 0x55 -> cmd1=0x3A, cmd2=0x54 (0x15 << 2)
        rtc_shift_byte_out(8'h3A);
        rtc_shift_byte_out(8'h54);
        rtc_shift_byte_out(8'hA7);
        via_wr(13'h0000, 8'hFF);
        // Read back XPRAM addr 0x55 -> cmd1=0xBA, cmd2=0x54
        rtc_shift_byte_out(8'hBA);
        rtc_shift_byte_out(8'h54);
        via_wr(13'h0400, 8'hFE); // Port B[0] input
        rtc_shift_byte_in(v);
        via_wr(13'h0400, 8'hFF);
        via_wr(13'h0000, 8'hFF);
        if (v !== 8'hA7 || !pram_dirty) begin $display("FAIL xpram read=%h dirty=%b", v, pram_dirty); $finish; end

        // 2b. Classic PRAM write/read via 0x41..0x7D (pram[0x10..0x1F]) and 0x21..0x2D (pram[0x08..0x0B])
        // plus verification that XPRAM "NuMc" signature (0x0C..0x0F) is NOT overwritten.
        // Write "NuMc" to XPRAM 0x0C..0x0F (cmd1=0x38, cmd2=0x30..0x3C)
        rtc_shift_byte_out(8'h38); rtc_shift_byte_out(8'h30); rtc_shift_byte_out(8'h4E); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h38); rtc_shift_byte_out(8'h34); rtc_shift_byte_out(8'h75); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h38); rtc_shift_byte_out(8'h38); rtc_shift_byte_out(8'h4D); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h38); rtc_shift_byte_out(8'h3C); rtc_shift_byte_out(8'h63); via_wr(13'h0000, 8'hFF);

        via_wr(13'h0400, 8'hFF); // dirB all output
        via_wr(13'h0000, 8'hFF); // enb_n=1
        // Write all 16 classic 0x41..0x7D bytes (0xA8 at 0x10, 0x10+idx at 0x11..0x1F)
        rtc_shift_byte_out(8'h41); rtc_shift_byte_out(8'hA8); via_wr(13'h0000, 8'hFF);
        for (v = 8'd1; v < 8'd16; v = v + 8'd1) begin
            rtc_shift_byte_out(8'h41 | (v << 2));
            rtc_shift_byte_out(8'h10 + v);
            via_wr(13'h0000, 8'hFF);
        end
        // Write all 4 classic 0x21..0x2D bytes (0x13 at 0x08, 0x08+idx at 0x09..0x0B)
        rtc_shift_byte_out(8'h21); rtc_shift_byte_out(8'h13); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h25); rtc_shift_byte_out(8'h88); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h29); rtc_shift_byte_out(8'h00); via_wr(13'h0000, 8'hFF);
        rtc_shift_byte_out(8'h2D); rtc_shift_byte_out(8'h4C); via_wr(13'h0000, 8'hFF);

        // Read back via classic 0xC1 / 0xA1
        rtc_shift_byte_out(8'hC1);
        via_wr(13'h0400, 8'hFE); // Port B[0] input
        rtc_shift_byte_in(v);
        via_wr(13'h0400, 8'hFF);
        via_wr(13'h0000, 8'hFF);
        if (v !== 8'hA8) begin $display("FAIL classic pram 0x10=%h", v); $finish; end
        rtc_shift_byte_out(8'hA1);
        via_wr(13'h0400, 8'hFE); // Port B[0] input
        rtc_shift_byte_in(v);
        via_wr(13'h0400, 8'hFF);
        via_wr(13'h0000, 8'hFF);
        if (v !== 8'h13) begin $display("FAIL classic pram 0x08=%h", v); $finish; end

        // Verify ReadXPRam on 0x10 (0xB840) -> 0xA8 and 0x08 (0xB820) -> 0x13
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h40);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'hA8) begin $display("FAIL xpram 0x10=%h", v); $finish; end
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h20);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'h13) begin $display("FAIL xpram 0x08=%h", v); $finish; end

        // Verify XPRAM "NuMc" signature (0x0C..0x0F) stayed intact
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h30);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'h4E) begin $display("FAIL NuMc[0]=%h", v); $finish; end
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h34);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'h75) begin $display("FAIL NuMc[1]=%h", v); $finish; end
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h38);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'h4D) begin $display("FAIL NuMc[2]=%h", v); $finish; end
        rtc_shift_byte_out(8'hB8); rtc_shift_byte_out(8'h3C);
        via_wr(13'h0400, 8'hFE); rtc_shift_byte_in(v); via_wr(13'h0400, 8'hFF); via_wr(13'h0000, 8'hFF);
        if (v !== 8'h63 || !pram_dirty) begin $display("FAIL NuMc[3]=%h dirty=%b", v, pram_dirty); $finish; end

        // 2c. VIA1 ADB ST1:ST0 shift-in completion and active-low vFDBInt (Port B[3])
        via_wr(13'h1C00, 8'h7F); // disable all IRQs
        via_wr(13'h1A00, 8'h7F); // clear all IFR
        via_wr(13'h0400, 8'h30); // Port B[5:4] outputs, [3] input
        via_wr(13'h0000, 8'h30); // ST=11 idle before starting ADB transaction
        via_wr(13'h1600, 8'h0C); // ACR[3:2]=11 (external shift clock, shift-in)
        via_wr(13'h1C00, 8'h84); // enable SR IRQ (IER[2])
        via_wr(13'h0000, 8'h00); // ST=00 command
        while (!via1_irq) @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b1) begin $display("FAIL adb ST=00 pin_b[3]=%b", v[3]); $finish; end
        via_rd(13'h1400, v);     // read SR, clears IFR[2]
        via_wr(13'h0000, 8'h10); // ST=01 even byte
        while (!via1_irq) @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b0) begin $display("FAIL adb ST=01 pin_b[3]=%b", v[3]); $finish; end
        via_rd(13'h1400, v);     // read SR, clears IFR[2]
        via_wr(13'h0000, 8'h30); // ST=11 idle
        @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b1 || via1_irq !== 1'b0) begin
            $display("FAIL adb ST=11 pin_b[3]=%b irq=%b", v[3], via1_irq);
            $finish;
        end
        via_wr(13'h1C00, 8'h7F); // restore disabled IRQs

        // 2d. Virtual ADB Keyboard: Talk Reg 3 (0x2F -> 0x62 0x01) + Power-Key (0x2C -> 0x7F 0x7F -> 0xFF 0xFF)
        via_wr(13'h1A00, 8'h7F);
        via_wr(13'h0400, 8'h30);
        via_wr(13'h0000, 8'h30); // ST=11 idle
        via_wr(13'h1C00, 8'h84); // enable SR IRQ
        via_wr(13'h1600, 8'h1C); // shift out
        via_wr(13'h1400, 8'h2F); // Talk Reg 3 addr 2
        via_wr(13'h0000, 8'h00); // ST=00 cmd
        while (!via1_irq) @(posedge clk);
        via_wr(13'h1600, 8'h0C); // shift in
        via_rd(13'h1400, v);
        via_wr(13'h0000, 8'h10); // ST=01 byte 0
        while (!via1_irq) @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b1) begin $display("FAIL adb talk3 b0 no data"); $finish; end
        via_rd(13'h1400, v);
        if (v !== 8'h62) begin $display("FAIL adb talk3 b0=%h", v); $finish; end
        via_wr(13'h0000, 8'h20); // ST=10 byte 1
        while (!via1_irq) @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b1) begin $display("FAIL adb talk3 b1 no data"); $finish; end
        via_rd(13'h1400, v);
        if (v !== 8'h01) begin $display("FAIL adb talk3 b1=%h", v); $finish; end
        via_wr(13'h0000, 8'h10); // ST=01 end
        while (!via1_irq) @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b0) begin $display("FAIL adb talk3 expected eop pin_b[3]=%b", v[3]); $finish; end
        via_rd(13'h1400, v);
        via_wr(13'h0000, 8'h30); // ST=11 idle

        @(negedge clk); adb_pwr_trig = 1'b1; @(posedge clk); @(negedge clk); adb_pwr_trig = 1'b0;
        via_rd(13'h0000, v);
        if (v[3] !== 1'b0) begin $display("FAIL adb srq pin_b[3]=%b", v[3]); $finish; end
        // Read press packet (0x7F, 0x7F)
        via_wr(13'h1600, 8'h1C);
        via_wr(13'h1400, 8'h2C);
        via_wr(13'h0000, 8'h00);
        while (!via1_irq) @(posedge clk);
        via_wr(13'h1600, 8'h0C);
        via_rd(13'h1400, v);
        via_wr(13'h0000, 8'h10);
        while (!via1_irq) @(posedge clk);
        via_rd(13'h1400, v);
        if (v !== 8'h7F) begin $display("FAIL adb pwr press0=%h", v); $finish; end
        via_wr(13'h0000, 8'h20);
        while (!via1_irq) @(posedge clk);
        via_rd(13'h1400, v);
        if (v !== 8'h7F) begin $display("FAIL adb pwr press1=%h", v); $finish; end
        via_wr(13'h0000, 8'h30);
        // Read release packet (0xFF, 0xFF)
        via_wr(13'h1600, 8'h1C);
        via_wr(13'h1400, 8'h2C);
        via_wr(13'h0000, 8'h00);
        while (!via1_irq) @(posedge clk);
        via_wr(13'h1600, 8'h0C);
        via_rd(13'h1400, v);
        via_wr(13'h0000, 8'h10);
        while (!via1_irq) @(posedge clk);
        via_rd(13'h1400, v);
        if (v !== 8'hFF) begin $display("FAIL adb pwr rel0=%h", v); $finish; end
        via_wr(13'h0000, 8'h20);
        while (!via1_irq) @(posedge clk);
        via_rd(13'h1400, v);
        if (v !== 8'hFF) begin $display("FAIL adb pwr rel1=%h", v); $finish; end
        via_wr(13'h0000, 8'h30);
        @(posedge clk);
        via_rd(13'h0000, v);
        if (v[3] !== 1'b1) begin $display("FAIL adb srq still asserted"); $finish; end
        via_wr(13'h1C00, 8'h7F);

        // 3. RBV IER probe (matching 40803150 masked with 0x9F) & VBL IRQ
        rbv_wr(5'h13, 8'h7F);
        rbv_rd(5'h13, v);
        if (v !== 8'h80) begin $display("FAIL rbv ier clr=%h", v); $finish; end
        rbv_wr(5'h13, 8'hFF);
        rbv_rd(5'h13, v);
        if (v !== 8'h9F) begin $display("FAIL rbv ier set=%h", v); $finish; end
        rbv_wr(5'h12, 8'hC0); // enable slot VBL bit 6
        while (!rbv_irq) @(posedge clk);
        rbv_wr(5'h02, 8'h00); // ack VBL
        @(posedge clk);
        if (rbv_irq !== 1'b0) begin $display("FAIL rbv vbl clear"); $finish; end
        // rIFR write-1-to-clear must ignore bit 7 (SCSI Manager writes 0x81/0x88)
        rbv_wr(5'h03, 8'h81);
        rbv_wr(5'h03, 8'h88);
        rbv_rd(5'h03, v);
        if (rbv_irq !== 1'b0 || v !== 8'h00) begin $display("FAIL rbv rIFR w1c irq=%b r=%h", rbv_irq, v); $finish; end
        // Disabling rSIER[6] via write 0x40 clears latched video VBL interrupt
        while (!rbv_irq) @(posedge clk);
        rbv_wr(5'h12, 8'h40);
        rbv_wr(5'h12, 8'hC0);
        @(posedge clk);
        if (rbv_irq !== 1'b0) begin $display("FAIL rbv sier[6] vbl clear"); $finish; end
        // 3b. Soft power-off via rBufB bit 2
        if (rbv_power_off !== 1'b0) begin $display("FAIL rbv_power_off initial=%b", rbv_power_off); $finish; end
        rbv_wr(5'h00, 8'hFB);
        @(posedge clk);
        if (rbv_power_off !== 1'b1) begin $display("FAIL rbv_power_off after bclr=%b", rbv_power_off); $finish; end

        // 4. SCC 0x4744 baud probe + LocalTalk .MPP / Z8530 behavior
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h7C) begin $display("FAIL scc rr0_b=%h", v); $finish; end
        stub_rd(24'hF0_4002, v);
        if (v !== 8'h7C) begin $display("FAIL scc rr0_a=%h", v); $finish; end

        // WR0 commands (C0, 38, 28, 10) must not advance register pointer past RR0
        stub_wr(24'hF0_4000, 8'hC0);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h7C) begin $display("FAIL scc wr0 C0 rr0=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h38);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h7C) begin $display("FAIL scc wr0 38 rr0=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h28);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h7C) begin $display("FAIL scc wr0 28 rr0=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h10);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h7C) begin $display("FAIL scc wr0 10 rr0=%h", v); $finish; end

        // RR1 / RR10 checks on Ch B
        stub_wr(24'hF0_4000, 8'h01);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h01) begin $display("FAIL scc rr1=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h0A);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h00) begin $display("FAIL scc rr10=%h", v); $finish; end

        // Baud probe 0x4744 on Ch B & Ch A
        stub_wr(24'hF0_4000, 8'h0D);
        stub_wr(24'hF0_4000, 8'h47);
        stub_wr(24'hF0_4000, 8'h0C);
        stub_wr(24'hF0_4000, 8'h44);
        stub_wr(24'hF0_4000, 8'h0D);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h47) begin $display("FAIL scc rr13=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h0C);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h44) begin $display("FAIL scc rr12=%h", v); $finish; end
        stub_wr(24'hF0_4002, 8'h0C);
        stub_wr(24'hF0_4002, 8'hAA);

        // Shared WR2 and masked WR15 readback
        stub_wr(24'hF0_4000, 8'h02);
        stub_wr(24'hF0_4000, 8'hA5);
        stub_wr(24'hF0_4002, 8'h02);
        stub_rd(24'hF0_4002, v);
        if (v !== 8'hA5) begin $display("FAIL scc rr2_a=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h02);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'hA5) begin $display("FAIL scc rr2_b=%h", v); $finish; end

        stub_wr(24'hF0_4000, 8'h0F);
        stub_wr(24'hF0_4000, 8'hFF);
        stub_wr(24'hF0_4000, 8'h0F);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'hFA) begin $display("FAIL scc rr15=%h", v); $finish; end

        // WR9 = 0x40 resets Ch B without disturbing Ch A
        stub_wr(24'hF0_4000, 8'h09);
        stub_wr(24'hF0_4000, 8'h40);
        stub_wr(24'hF0_4000, 8'h0C);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h00) begin $display("FAIL scc chB reset rr12=%h", v); $finish; end
        stub_wr(24'hF0_4000, 8'h0D);
        stub_rd(24'hF0_4000, v);
        if (v !== 8'h00) begin $display("FAIL scc chB reset rr13=%h", v); $finish; end
        stub_wr(24'hF0_4002, 8'h0C);
        stub_rd(24'hF0_4002, v);
        if (v !== 8'hAA) begin $display("FAIL scc chA disturbed=%h", v); $finish; end

        // 5. SWIM/IWM Q7H/Q7L mode register latch ($50F1_7E00 -> $50F1_7C00)
        stub_wr(24'hF1_7E00, 8'h17);
        stub_rd(24'hF1_7C00, v);
        if (v !== 8'h97) begin $display("FAIL iwm mode=%h", v); $finish; end

        // 6. VIA1 IFR simultaneous write/event race regression:
        //    Clear VBL (bit 1) in IFR on the exact posedge clk where SR finishes.
        via_wr(13'h1A00, 8'h7F); // Clear all IFR
        via_wr(13'h1C00, 8'h86); // Enable SR (bit 2) and VBL (bit 1) in IER
        via_wr(13'h1400, 8'hAA); // Start SR shift (sr_busy=1, sr_cnt=8)
        while (!(u_via1.sr_busy && (u_via1.sr_cnt == 4'd0) && (u_via1.e_div == 5'd30)))
            @(posedge clk);
        @(negedge clk);
        v_valid = 1'b1; v_write = 1'b1; v_addr = 13'h1A00;
        v_we_hi = 1'b1; v_we_lo = 1'b0; v_wdata = 16'h0202;
        @(posedge clk); while (!v_ack) @(posedge clk);
        @(negedge clk); v_valid = 1'b0;
        via_rd(13'h1A00, v);
        if ((v & 8'h04) !== 8'h04 || via1_irq !== 1'b1) begin
            $display("FAIL via1 ifr race ifr=%h irq=%b", v, via1_irq);
            $finish;
        end
        via_wr(13'h1A00, 8'h7F);
        via_wr(13'h1C00, 8'h7F);

        $display("PASS: tb_mac_via_rbv");
        $finish;
    end
endmodule
