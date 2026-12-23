// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for lpddr_ctrl + lpddr_phy_s3e clk_50 pipelined video bursts
// Verifies clk_25 read/write, rd_tap calibration, clk_50 32-word pipelined video bursts
// at 0x01F0_0000, concurrent clk_25 access, and auto-refresh coexistence.

`timescale 1ns / 1ps

module tb_lpddr_vid_burst;
    reg clk_100 = 1'b0;
    reg clk_50  = 1'b0;
    reg clk_25  = 1'b0;
    always #5.000  clk_100 = ~clk_100; // 100 MHz
    always #10.000 clk_50  = ~clk_50;  // 50 MHz
    always #30.000 clk_25  = ~clk_25;  // 16.67 MHz

    reg        rst_n      = 1'b0;
    reg [2:0]  rd_tap     = 3'd4;
    wire       mem_init_done;

    reg        mem_req    = 1'b0;
    reg        mem_we     = 1'b0;
    reg        mem_burst  = 1'b0;
    reg [24:2] mem_addr   = 23'd0;
    reg [31:0] mem_wdata  = 32'd0;
    reg [31:0] mem_wdata1 = 32'd0;
    reg [31:0] mem_wdata2 = 32'd0;
    reg [31:0] mem_wdata3 = 32'd0;
    reg [3:0]  mem_wstrb  = 4'b1111;
    reg [3:0]  mem_wstrb1 = 4'b1111;
    reg [3:0]  mem_wstrb2 = 4'b1111;
    reg [3:0]  mem_wstrb3 = 4'b1111;
    wire [31:0] mem_rdata;
    wire        mem_rvalid;
    wire        mem_ready;

    reg         vid_req   = 1'b0;
    reg [24:2]  vid_addr  = 23'd0;
    reg [6:0]   vid_words = 7'd0;
    wire        vid_ready;
    wire        vid_rvalid;
    wire [31:0] vid_rdata;

    wire        lpddr_ck_p, lpddr_ck_n, lpddr_cke, lpddr_ras_n, lpddr_cas_n, lpddr_we_n;
    wire [1:0]  lpddr_ba;
    wire [11:0] lpddr_a;
    wire [3:0]  lpddr_dm;
    wire [31:0] lpddr_dq;
    wire [3:0]  lpddr_dqs;

    lpddr_ctrl #(
        .SIM_FAST_INIT (1)
    ) u_dut (
        .clk_25        (clk_25),
        .rst_n         (rst_n),
        .clk_100       (clk_100),
        .clk_50        (clk_50),
        .rd_tap        (rd_tap),
        .mem_init_done (mem_init_done),
        .mem_req       (mem_req),
        .mem_we        (mem_we),
        .mem_burst     (mem_burst),
        .mem_addr      (mem_addr),
        .mem_wdata     (mem_wdata),
        .mem_wdata1    (mem_wdata1),
        .mem_wdata2    (mem_wdata2),
        .mem_wdata3    (mem_wdata3),
        .mem_wstrb     (mem_wstrb),
        .mem_wstrb1    (mem_wstrb1),
        .mem_wstrb2    (mem_wstrb2),
        .mem_wstrb3    (mem_wstrb3),
        .mem_rdata     (mem_rdata),
        .mem_rvalid    (mem_rvalid),
        .mem_ready     (mem_ready),
        .vid_req       (vid_req),
        .vid_addr      (vid_addr),
        .vid_words     (vid_words),
        .vid_ready     (vid_ready),
        .vid_rvalid    (vid_rvalid),
        .vid_rdata     (vid_rdata),
        .lpddr_ck_p    (lpddr_ck_p),
        .lpddr_ck_n    (lpddr_ck_n),
        .lpddr_cke     (lpddr_cke),
        .lpddr_ras_n   (lpddr_ras_n),
        .lpddr_cas_n   (lpddr_cas_n),
        .lpddr_we_n    (lpddr_we_n),
        .lpddr_ba      (lpddr_ba),
        .lpddr_a       (lpddr_a),
        .lpddr_dm      (lpddr_dm),
        .lpddr_dq      (lpddr_dq),
        .lpddr_dqs     (lpddr_dqs)
    );

    // -------------------------------------------------------------------------
    // Behavioral Mobile LPDDR Model (MT46H8M32, CAS=3, BL=4, low 12 bits col/row/bank)
    // Backed by flat 4096-word scratch RAM mapped to test addresses
    // -------------------------------------------------------------------------
    reg [31:0] sdram [0:4095];
    integer i;
    initial begin
        for (i = 0; i < 4096; i = i + 1)
            sdram[i] = 32'hA500_0000 ^ i;
    end

    reg [11:0] open_row [0:3];
    reg [2:0]  wr_pipe = 3'd0;
    reg [11:0] wr_idx_q = 12'd0;
    reg [1:0]  wr_cnt = 2'd0;
    reg        wr_act = 1'b0;

    // Read CAS=3 DDR pipeline driven on both edges of lpddr_ck_p
    reg [5:0]  rd_pipe = 6'd0;
    reg [11:0] rd_idx_p0 = 12'd0, rd_idx_p1 = 12'd0, rd_idx_p2 = 12'd0;
    reg        rd_drv = 1'b0;
    reg [1:0]  rd_beat = 2'd0;
    reg [11:0] rd_idx_cur = 12'd0;
    reg [31:0] dq_drv_r = 32'd0;
    reg        dqs_drv_r = 1'b0;

    assign lpddr_dq  = rd_drv ? dq_drv_r : 32'hZZZZ_ZZZZ;
    assign lpddr_dqs = rd_drv ? {4{dqs_drv_r}} : 4'bZZZZ;

    function [11:0] map_sdram_idx;
        input [1:0]  bank;
        input [11:0] row;
        input [8:0]  col;
        begin
            // Combine bank, low row bit, and col into 12-bit sparse test array index
            map_sdram_idx = {bank, row[0], col};
        end
    endfunction

    // Sample LPDDR command/address on posedge lpddr_ck_p
    always @(posedge lpddr_ck_p) begin
        if (lpddr_cke) begin
            // Command decode
            if (!lpddr_ras_n && lpddr_cas_n && lpddr_we_n) begin
                open_row[lpddr_ba] <= lpddr_a;
            end
            // Read command
            if (lpddr_ras_n && !lpddr_cas_n && lpddr_we_n) begin
                rd_pipe[0] <= 1'b1;
                rd_idx_p0  <= map_sdram_idx(lpddr_ba, open_row[lpddr_ba], lpddr_a[8:0]);
            end else begin
                rd_pipe[0] <= 1'b0;
            end
            // Write command (DQS rising edge beat 0 arrives at +1 tCK per LPDDR WL=1)
            if (lpddr_ras_n && !lpddr_cas_n && !lpddr_we_n) begin
                wr_act   <= 1'b1;
                wr_cnt   <= 2'd0;
                wr_idx_q <= map_sdram_idx(lpddr_ba, open_row[lpddr_ba], lpddr_a[8:0]);
            end

            rd_pipe[5:1] <= rd_pipe[4:0];
            rd_idx_p1    <= rd_idx_p0;
            rd_idx_p2    <= rd_idx_p1;

            // CAS=3: launch BL=4 at edge N+2 posedge/negedge
            if (rd_pipe[1]) begin
                rd_drv     <= 1'b1;
                rd_beat    <= 2'd0;
                rd_idx_cur <= rd_idx_p1;
                dq_drv_r   <= sdram[rd_idx_p1];
                dqs_drv_r  <= 1'b1;
            end else if (rd_drv) begin
                if (rd_beat == 2'd1) begin
                    rd_beat    <= 2'd2;
                    dq_drv_r   <= sdram[(rd_idx_cur & 12'hFFC) | 12'd2];
                    dqs_drv_r  <= 1'b1;
                end else begin
                    rd_drv     <= 1'b0;
                    dqs_drv_r  <= 1'b0;
                end
            end
        end
    end

    always @(negedge lpddr_ck_p) begin
        if (rd_drv) begin
            if (rd_beat == 2'd0) begin
                rd_beat   <= 2'd1;
                dq_drv_r  <= sdram[(rd_idx_cur & 12'hFFC) | 12'd1];
                dqs_drv_r <= 1'b0;
            end else if (rd_beat == 2'd2) begin
                rd_beat   <= 2'd3;
                dq_drv_r  <= sdram[(rd_idx_cur & 12'hFFC) | 12'd3];
                dqs_drv_r <= 1'b0;
            end
        end
    end

    // Write DQ capture on posedge/negedge lpddr_dqs (center-aligned in lpddr_phy_s3e)
    always @(posedge lpddr_dqs[0]) begin
        if (wr_act) begin
            if (!lpddr_dm[0]) sdram[wr_idx_q][7:0]   <= lpddr_dq[7:0];
            if (!lpddr_dm[1]) sdram[wr_idx_q][15:8]  <= lpddr_dq[15:8];
            if (!lpddr_dm[2]) sdram[wr_idx_q][23:16] <= lpddr_dq[23:16];
            if (!lpddr_dm[3]) sdram[wr_idx_q][31:24] <= lpddr_dq[31:24];
            wr_idx_q <= wr_idx_q + 12'd1;
            wr_cnt   <= wr_cnt + 2'd1;
        end
    end
    always @(negedge lpddr_dqs[0]) begin
        if (wr_act) begin
            if (!lpddr_dm[0]) sdram[wr_idx_q][7:0]   <= lpddr_dq[7:0];
            if (!lpddr_dm[1]) sdram[wr_idx_q][15:8]  <= lpddr_dq[15:8];
            if (!lpddr_dm[2]) sdram[wr_idx_q][23:16] <= lpddr_dq[23:16];
            if (!lpddr_dm[3]) sdram[wr_idx_q][31:24] <= lpddr_dq[31:24];
            wr_idx_q <= wr_idx_q + 12'd1;
            wr_cnt   <= wr_cnt + 2'd1;
            if (wr_cnt == 2'd3)
                wr_act <= 1'b0;
        end
    end

    // -------------------------------------------------------------------------
    // clk_25 & clk_50 Test Drivers
    // -------------------------------------------------------------------------
    task cpu_write_burst4;
        input [24:2] addr;
        input [31:0] w0, w1, w2, w3;
        begin
            @(negedge clk_25);
            while (!mem_ready) @(negedge clk_25);
            mem_req    = 1'b1;
            mem_we     = 1'b1;
            mem_burst  = 1'b1;
            mem_addr   = addr;
            mem_wdata  = w0;
            mem_wdata1 = w1;
            mem_wdata2 = w2;
            mem_wdata3 = w3;
            mem_wstrb  = 4'hF;
            mem_wstrb1 = 4'hF;
            mem_wstrb2 = 4'hF;
            mem_wstrb3 = 4'hF;
            @(posedge clk_25);
            @(negedge clk_25);
            mem_req    = 1'b0;
            mem_we     = 1'b0;
            mem_burst  = 1'b0;
            while (!mem_ready) @(posedge clk_25);
        end
    endtask

    task cpu_read_single;
        input  [24:2] addr;
        output [31:0] val;
        begin
            @(negedge clk_25);
            while (!mem_ready) @(negedge clk_25);
            mem_req   = 1'b1;
            mem_we    = 1'b0;
            mem_burst = 1'b0;
            mem_addr  = addr;
            @(posedge clk_25);
            @(negedge clk_25);
            mem_req   = 1'b0;
            while (!mem_rvalid) @(posedge clk_25);
            val = mem_rdata;
            while (!mem_ready) @(posedge clk_25);
        end
    endtask

    task vid_read_burst;
        input [24:2] addr;
        input [6:0]  nwords;
        output integer got;
        reg [31:0] exp_val;
        integer idx;
        begin
            idx = 0;
            @(negedge clk_50);
            vid_addr  = addr;
            vid_words = nwords;
            vid_req   = 1'b1;
            @(posedge clk_50);
            while (!vid_ready) @(posedge clk_50);
            @(negedge clk_50);
            vid_req   = 1'b0;
            while (idx < nwords) begin
                @(posedge clk_50);
                if (vid_rvalid) begin
                    exp_val = 32'hCAFE_0000 + {23'd0, addr[10:2]} + idx;
                    if (vid_rdata !== exp_val) begin
                        $display("FAIL vid_burst addr=%h idx=%0d got=%h exp=%h",
                                 addr, idx, vid_rdata, exp_val);
                        $fatal(1);
                    end
                    idx = idx + 1;
                end
            end
            got = idx;
        end
    endtask

    integer tap_try, found_tap, k, vgot;
    reg [31:0] rtmp;

    initial begin
        repeat (5) @(posedge clk_50);
        rst_n = 1'b1;
        while (!mem_init_done) @(posedge clk_25);

        // Calibrate rd_tap just like boot_main.c
        found_tap = -1;
        for (tap_try = 0; tap_try < 8; tap_try = tap_try + 1) begin
            rd_tap = tap_try[2:0];
            cpu_write_burst4(23'h7C_0000, 32'h11223344, 32'h55667788, 32'h99AABBCC, 32'hDDEEFF00);
            cpu_read_single(23'h7C_0001, rtmp);
            if (rtmp === 32'h55667788) begin
                $display("INFO: calibrated tap %0d matched", tap_try);
                if (found_tap < 0) found_tap = tap_try;
            end
        end
        if (found_tap < 0) begin
            $display("FAIL: could not find working rd_tap");
            $fatal(1);
        end
        rd_tap = found_tap[2:0];

        // Fill 64 words @ 0x01F0_0000 (word addr 0x7C_0000, bank 3 row 0 col 0..63)
        for (k = 0; k < 64; k = k + 4) begin
            cpu_write_burst4(23'h7C_0000 + k,
                             32'hCAFE_0000 + k,
                             32'hCAFE_0001 + k,
                             32'hCAFE_0002 + k,
                             32'hCAFE_0003 + k);
        end

        // Stream 32-word video burst + 16-word video burst back-to-back on clk_50
        vid_read_burst(23'h7C_0000, 7'd32, vgot);
        vid_read_burst(23'h7C_0020, 7'd16, vgot);

        // Run a concurrent 32-word video burst AND clk_25 CPU write+read across a 7.2us refresh window
        fork
            begin
                vid_read_burst(23'h7C_0000, 7'd32, vgot);
                vid_read_burst(23'h7C_0020, 7'd32, vgot);
            end
            begin
                cpu_write_burst4(23'h40_0000, 32'h12345678, 32'h9ABCDEF0, 32'h0F0E0D0C, 32'hAA55AA55);
                cpu_read_single(23'h40_0002, rtmp);
                if (rtmp !== 32'h0F0E0D0C) begin
                    $display("FAIL concurrent cpu read=%h", rtmp);
                    $fatal(1);
                end
            end
        join

        // Wait past a full tREFI interval (400 clk_50 = 8us) then read again to ensure refresh ran cleanly
        repeat (420) @(posedge clk_50);
        vid_read_burst(23'h7C_0010, 7'd32, vgot);

        $display("PASS: tb_lpddr_vid_burst (tap=%0d, 32w clk_50 video + concurrent clk_25 + refresh)", found_tap);
        $finish;
    end
endmodule
