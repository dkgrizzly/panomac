// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_blitter (all depths, fills, RMW ROPs,
// bit-shifted OP_BLIT, 1bpp->color OP_EXPAND, and cache coherence hooks)

`timescale 1ns / 1ps

module tb_mac_blitter;
    reg clk = 1'b0;
    always #20 clk = ~clk;

    reg         rst_n = 1'b0;
    reg         hsel = 1'b0;
    reg  [1:0]  htrans = 2'b00;
    reg         hwrite = 1'b0;
    reg  [31:0] haddr = 32'd0;
    reg  [31:0] hwdata = 32'd0;
    wire [31:0] hrdata;
    wire        hreadyout;
    wire        hresp;

    wire        wcb_drain_req;
    reg         wcb_busy = 1'b0;
    wire        inv_valid;
    wire [9:0]  inv_index;
    reg         inv_busy = 1'b0;

    wire        dma_req;
    wire        dma_we;
    wire        dma_burst;
    wire [24:2] dma_addr;
    wire [31:0] dma_wdata0, dma_wdata1, dma_wdata2, dma_wdata3;
    wire [3:0]  dma_wstrb0, dma_wstrb1, dma_wstrb2, dma_wstrb3;
    reg  [31:0] dma_rdata = 32'd0;
    reg         dma_rvalid = 1'b0;
    reg         dma_ready = 1'b1;

    mac_blitter dut (
        .clk          (clk),
        .rst_n        (rst_n),
        .hsel         (hsel),
        .htrans       (htrans),
        .hwrite       (hwrite),
        .haddr        (haddr),
        .hwdata       (hwdata),
        .hready_in    (1'b1),
        .hrdata       (hrdata),
        .hreadyout    (hreadyout),
        .hresp        (hresp),
        .vram_32k     (5'd10),
        .mmu_active   (1'b1),
        .mmu_32bit    (1'b1),
        .rbv_depth    (2'd3),
        .wcb_drain_req(wcb_drain_req),
        .wcb_busy     (wcb_busy),
        .inv_valid    (inv_valid),
        .inv_index    (inv_index),
        .inv_busy     (inv_busy),
        .dma_req      (dma_req),
        .dma_we       (dma_we),
        .dma_burst    (dma_burst),
        .dma_addr     (dma_addr),
        .dma_wdata0   (dma_wdata0),
        .dma_wdata1   (dma_wdata1),
        .dma_wdata2   (dma_wdata2),
        .dma_wdata3   (dma_wdata3),
        .dma_wstrb0   (dma_wstrb0),
        .dma_wstrb1   (dma_wstrb1),
        .dma_wstrb2   (dma_wstrb2),
        .dma_wstrb3   (dma_wstrb3),
        .dma_rdata    (dma_rdata),
        .dma_rvalid   (dma_rvalid),
        .dma_ready    (dma_ready)
    );

    // 64 KB simulated LPDDR (16384 x 32-bit words) + golden shadow
    reg [31:0] ram    [0:16383];
    reg [31:0] golden [0:16383];
    integer    dma_reads = 0;
    integer    dma_writes = 0;
    integer    inv_pulses = 0;
    reg [1:0]  wcb_cnt = 2'd0;
    reg        m_busy = 1'b0;
    reg        m_we = 1'b0;
    reg [24:2] m_addr = 23'd0;
    reg [31:0] m_w0, m_w1, m_w2, m_w3;
    reg [3:0]  m_s0, m_s1, m_s2, m_s3;
    reg [2:0]  m_wait = 3'd0;
    reg [1:0]  m_beat = 2'd0;

    task wr_word;
        input [13:0] idx;
        input [31:0] dat;
        input [3:0]  strb;
        begin
            if (strb[0]) ram[idx][7:0]   <= dat[7:0];
            if (strb[1]) ram[idx][15:8]  <= dat[15:8];
            if (strb[2]) ram[idx][23:16] <= dat[23:16];
            if (strb[3]) ram[idx][31:24] <= dat[31:24];
        end
    endtask

    always @(posedge clk) begin
        dma_rvalid <= 1'b0;
        if (wcb_drain_req && wcb_busy) begin
            if (wcb_cnt == 2'd2) wcb_busy <= 1'b0;
            else wcb_cnt <= wcb_cnt + 2'd1;
        end
        if (inv_valid) begin
            inv_pulses <= inv_pulses + 1;
            inv_busy   <= 1'b1;
        end else begin
            inv_busy   <= 1'b0;
        end

        if (!m_busy) begin
            dma_ready <= 1'b1;
            if (dma_req && dma_ready) begin
                m_busy    <= 1'b1;
                m_we      <= dma_we;
                m_addr    <= dma_addr;
                m_w0      <= dma_wdata0;
                m_w1      <= dma_wdata1;
                m_w2      <= dma_wdata2;
                m_w3      <= dma_wdata3;
                m_s0      <= dma_wstrb0;
                m_s1      <= dma_wstrb1;
                m_s2      <= dma_wstrb2;
                m_s3      <= dma_wstrb3;
                m_wait    <= 3'd2;
                m_beat    <= 2'd0;
                dma_ready <= 1'b0;
                if (dma_we) dma_writes <= dma_writes + 1;
                else        dma_reads  <= dma_reads + 1;
            end
        end else if (m_wait != 3'd0) begin
            m_wait <= m_wait - 3'd1;
        end else if (m_we) begin
            wr_word({m_addr[15:4], 2'd0}, m_w0, m_s0);
            wr_word({m_addr[15:4], 2'd1}, m_w1, m_s1);
            wr_word({m_addr[15:4], 2'd2}, m_w2, m_s2);
            wr_word({m_addr[15:4], 2'd3}, m_w3, m_s3);
            m_busy    <= 1'b0;
            dma_ready <= 1'b1;
        end else begin
            dma_rvalid <= 1'b1;
            dma_rdata  <= ram[{m_addr[15:4], m_beat}];
            if (m_beat == 2'd3) begin
                m_busy    <= 1'b0;
                dma_ready <= 1'b1;
            end else begin
                m_beat <= m_beat + 2'd1;
            end
        end
    end

    task ahb_write;
        input [6:0]  off;
        input [31:0] val;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b1;
            haddr  = {25'd0, off};
            hwdata = val;
            @(posedge clk);
            @(negedge clk);
            hsel   = 1'b0;
            htrans = 2'b00;
            hwrite = 1'b0;
            @(posedge clk);
        end
    endtask

    task ahb_read;
        input  [6:0]  off;
        output [31:0] val;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b0;
            haddr  = {25'd0, off};
            @(posedge clk);
            val = hrdata;
            @(negedge clk);
            hsel   = 1'b0;
            htrans = 2'b00;
        end
    endtask

    task wait_idle;
        reg [31:0] st;
        begin
            ahb_read(6'h04, st);
            while (st[0]) begin
                @(posedge clk);
                ahb_read(6'h04, st);
            end
        end
    endtask

    // Reference 16-word stride helpers
    function [0:0] get_bit_ram;
        input integer byte_base;
        input integer stride;
        input integer x_bit;
        input integer y;
        integer baddr;
        reg [31:0] w;
        begin
            baddr = byte_base + y * stride + (x_bit >> 5) * 4;
            w = golden[baddr >> 2];
            get_bit_ram = w[31 - (x_bit & 31)];
        end
    endfunction

    task set_bit_golden;
        input integer byte_base;
        input integer stride;
        input integer x_bit;
        input integer y;
        input reg val;
        integer baddr;
        begin
            baddr = byte_base + y * stride + (x_bit >> 5) * 4;
            golden[baddr >> 2][31 - (x_bit & 31)] = val;
        end
    endtask

    task verify_region;
        input [255:0] label;
        input integer start_w;
        input integer count_w;
        integer k;
        begin
            for (k = 0; k < count_w; k = k + 1) begin
                if (ram[start_w + k] !== golden[start_w + k]) begin
                    $display("FAIL %s at word 0x%04x: got=%08x exp=%08x",
                             label, (start_w + k) * 4, ram[start_w + k], golden[start_w + k]);
                    $finish;
                end
            end
        end
    endtask

    function [15:0] ref_arith16;
        input [15:0] s_px;
        input [15:0] d_px;
        input [15:0] op_px;
        input [1:0]  amode;
        integer c;
        reg [4:0] s5, d5, o5, res5;
        reg [5:0] add_s, weff;
        integer s_i, d_i, o_i, sub_d, prod, acc;
        begin
            ref_arith16 = 16'd0;
            for (c = 0; c < 3; c = c + 1) begin
                s5 = s_px[c*5 +: 5];
                d5 = d_px[c*5 +: 5];
                o5 = op_px[c*5 +: 5];
                s_i = s5; d_i = d5; o_i = o5;
                if (amode == 2'd1) begin
                    add_s = {1'b0, d5} + {1'b0, s5};
                    res5 = (add_s > {1'b0, o5}) ? o5 : add_s[4:0];
                end else if (amode == 2'd2) begin
                    sub_d = d_i - s_i;
                    res5 = (sub_d < o_i) ? o5 : sub_d[4:0];
                end else begin
                    weff = {1'b0, o5} + {5'd0, o5[4]};
                    prod = (s_i - d_i) * weff;
                    acc  = (d_i * 32) + prod + 16;
                    res5 = acc >> 5;
                end
                ref_arith16[c*5 +: 5] = res5;
            end
        end
    endfunction

    function [15:0] ref_yuv_to_rgb555;
        input [7:0] yy;
        input [7:0] uu;
        input [7:0] vv;
        integer cc, dd, ee, rr, gg, bb;
        reg [4:0] r5, g5, b5;
        begin
            cc = (yy > 8'd16) ? (yy - 16) : 0;
            dd = uu - 128;
            ee = vv - 128;
            rr = (298 * cc + 409 * ee + 128) >>> 8;
            gg = (298 * cc - 100 * dd - 208 * ee + 128) >>> 8;
            bb = (298 * cc + 516 * dd + 128) >>> 8;
            r5 = (rr < 0) ? 5'd0 : ((rr > 255) ? 5'd31 : rr[7:3]);
            g5 = (gg < 0) ? 5'd0 : ((gg > 255) ? 5'd31 : gg[7:3]);
            b5 = (bb < 0) ? 5'd0 : ((bb > 255) ? 5'd31 : bb[7:3]);
            ref_yuv_to_rgb555 = {1'b0, r5, g5, b5};
        end
    endfunction

    reg [31:0] tmp;
    integer x, y, i, dr_before;
    integer sx, sy, w_i;
    reg [15:0] px0, px1;
    reg [31:0] sc_src_w, yuv_w;

    initial begin
        for (i = 0; i < 16384; i = i + 1) begin
            ram[i]    = 32'h1122_3344 ^ (i * 32'h0101_0101);
            golden[i] = ram[i];
        end

        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        // 0. Check ID and STATUS (version 2)
        ahb_read(6'h00, tmp);
        if (tmp !== 32'h504D_5144) begin $display("FAIL ID: %08x", tmp); $finish; end
        ahb_read(6'h04, tmp);
        if (tmp[16:12] !== 5'd10 || tmp[18] !== 1'b1 || tmp[11:8] !== 4'd2 || tmp[0] !== 1'b0) begin
            $display("FAIL STATUS: %08x", tmp); $finish;
        end

        // 1. 8bpp Solid Fill (write-only byte-clean, 0 DMA reads!)
        // dst=0x0104 (lane 1), stride=64, 5 rows x 6 words (first_mask=0x00FF_FFFF, last_mask=0xFFFF_0000)
        wcb_busy = 1'b1; wcb_cnt = 2'd0;
        dr_before = dma_reads;
        for (y = 0; y < 5; y = y + 1) begin
            golden[(32'h0104 + y*64) >> 2][23:0] = 24'hA5A5A5;
            for (x = 1; x < 5; x = x + 1)
                golden[((32'h0104 + y*64) >> 2) + x] = 32'hA5A5_A5A5;
            golden[((32'h0104 + y*64) >> 2) + 5][31:16] = 16'hA5A5;
        end
        ahb_write(6'h0C, 32'h0000_0104);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd5, 16'd6});
        ahb_write(6'h20, 32'h00FF_FFFF);
        ahb_write(6'h24, 32'hFFFF_0000);
        ahb_write(6'h28, 32'hA5A5_A5A5);
        ahb_write(6'h08, (1 << 9) | (3 << 6) | (0 << 2) | 0); // OP_FILL, pat_solid, 8bpp, COPY
        wait_idle;
        if (dma_reads !== dr_before) begin
            $display("FAIL solid 8bpp fill did %0d DMA reads (expected 0)", dma_reads - dr_before); $finish;
        end
        verify_region("8bpp solid fill", 16'h0040, 128);

        // 2. 1bpp 8x8 Pattern Fill (dst_words=1, patCopy, non-byte-clean mask -> RMW)
        for (y = 0; y < 4; y = y + 1) begin
            reg [7:0] pbyte;
            pbyte = ((y + 2) & 1) ? 8'h55 : 8'hAA;
            for (x = 0; x < 32; x = x + 1) begin
                if (x >= 5 && x < 29)
                    set_bit_golden(32'h0400, 64, x, y, pbyte[7 - (x & 7)] ? 1'b1 : 1'b0);
            end
        end
        ahb_write(6'h0C, 32'h0000_0400);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd4, 16'd1});
        ahb_write(6'h20, 32'h07FF_FFF8);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h28, 32'hFFFF_FFFF);
        ahb_write(6'h2C, 32'h0000_0000);
        ahb_write(6'h30, 32'hAA55_AA55);
        ahb_write(6'h34, 32'hAA55_AA55);
        ahb_write(6'h08, (2 << 10) | (0 << 6) | (0 << 2) | 0); // pat_y0=2, 1bpp, COPY
        wait_idle;
        verify_region("1bpp pattern fill", 16'h0100, 64);

        // 3. 4bpp Fill Invert (patXor solid 0xFFFFFFFF across lane-unaligned edges)
        for (y = 0; y < 3; y = y + 1) begin
            golden[(32'h0808 + y*64) >> 2] = golden[(32'h0808 + y*64) >> 2] ^ 32'h0FFF_FFFF;
            golden[((32'h0808 + y*64) >> 2) + 1] = golden[((32'h0808 + y*64) >> 2) + 1] ^ 32'hFFFF_FFF0;
        end
        ahb_write(6'h0C, 32'h0000_0808);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd3, 16'd2});
        ahb_write(6'h20, 32'h0FFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFF0);
        ahb_write(6'h28, 32'hFFFF_FFFF);
        ahb_write(6'h08, (1 << 9) | (2 << 6) | (2 << 2) | 0); // pat_solid, 4bpp, ROP_XOR
        wait_idle;
        verify_region("4bpp XOR invert", 16'h0200, 64);

        // 4. OP_BLIT Bit-Shifted Self-Overlap (both dst_bit_off > src_bit_off AND dst_bit_off < src_bit_off + dir_up)
        // First copy 3 rows from 0x1004 (src_bit=5, 42 bits wide) to 0x2008 (dst_bit=13 -> sh=8, preload=0)
        for (y = 0; y < 3; y = y + 1) begin
            for (x = 0; x < 42; x = x + 1) begin
                set_bit_golden(32'h2008, 64, 13 + x, y, get_bit_ram(32'h1004, 64, 5 + x, y));
            end
        end
        ahb_write(6'h0C, 32'h0000_2008);
        ahb_write(6'h10, 32'h0000_1004);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd3, 16'd2}); // 13+42=55 -> 2 dst words; 5+42=47 -> 2 src words
        ahb_write(6'h1C, {11'd0, 5'd0, 1'b0, 5'd8, 10'd2});
        ahb_write(6'h20, 32'h0007_FFFF); // bits [18:0] (skip top 13 bits -> 19 bits)
        ahb_write(6'h24, 32'hFFFF_FE00); // top 23 bits -> total 19+23 = 42 bits!
        ahb_write(6'h08, (0 << 6) | (0 << 2) | 1); // OP_BLIT, ROP_COPY
        wait_idle;
        verify_region("OP_BLIT rsh=8", 16'h0800, 64);

        // Now copy overlapping UP-right (src=0x3000 bit 19, dst=0x3040 bit 3 -> preload=1, sh=16, dir_up=1)
        // Start from bottom row (row 2 at +0x80): 3 rows overlapping!
        for (y = 2; y >= 0; y = y - 1) begin
            for (x = 0; x < 36; x = x + 1)
                set_bit_golden(32'h3040, 64, 3 + x, y, get_bit_ram(32'h3000, 64, 19 + x, y));
        end
        ahb_write(6'h0C, 32'h0000_3040 + 2*64);
        ahb_write(6'h10, 32'h0000_3000 + 2*64);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd3, 16'd2}); // 3+36=39 -> 2 dst words; 19+36=55 -> 2 src words
        ahb_write(6'h1C, {11'd0, 5'd0, 1'b1, 5'd16, 10'd2});
        ahb_write(6'h20, 32'h1FFF_FFFF); // skip top 3 bits -> 29 bits
        ahb_write(6'h24, 32'hFE00_0000); // top 7 bits -> 29+7 = 36 bits!
        ahb_write(6'h08, (1 << 5) | (0 << 6) | (0 << 2) | 1); // dir_up=1, OP_BLIT, ROP_COPY
        wait_idle;
        verify_region("OP_BLIT preload=1 dir_up=1", 16'h0C00, 96);

        // 5. OP_EXPAND 1bpp -> 8bpp transparent srcOr (write-only byte-clean, 0 DMA reads!)
        // Source 1bpp bitmap at 0x4004, src_bit_off=6, width=6 pixels (pixels mapped to 8bpp at 0x5004 + byte 1 => dst_pix_off=1, dst_words=2)
        for (y = 0; y < 3; y = y + 1) begin
            for (x = 0; x < 6; x = x + 1) begin
                if (get_bit_ram(32'h4004, 16, 6 + x, y)) begin
                    integer byte_pos, w_idx, b_in_w;
                    byte_pos = 32'h5004 + y*64 + 1 + x;
                    w_idx    = byte_pos >> 2;
                    b_in_w   = 3 - (byte_pos & 3);
                    golden[w_idx][b_in_w*8 +: 8] = 8'hE3;
                end
            end
        end
        dr_before = dma_reads;
        ahb_write(6'h0C, 32'h0000_5004);
        ahb_write(6'h10, 32'h0000_4004);
        ahb_write(6'h14, {16'd16, 16'd64});
        ahb_write(6'h18, {16'd3, 16'd2});
        // src_words=1, sh_amt=6 (src_bit_off), dst_pix_off=1
        ahb_write(6'h1C, {11'd0, 5'd1, 1'b0, 5'd6, 10'd1});
        ahb_write(6'h20, 32'h00FF_FFFF); // skip byte 0, bytes 1..3
        ahb_write(6'h24, 32'hFFFF_FF00); // bytes 0..2 of word 1 -> total 3+3 = 6 pixels
        ahb_write(6'h28, 32'hE3E3_E3E3);
        ahb_write(6'h08, (1 << 8) | (3 << 6) | (0 << 2) | 2); // trans_bg=1, 8bpp, COPY, OP_EXPAND
        wait_idle;
        // Note: OP_EXPAND reads 1 source burst per row (3 reads), 0 dest reads!
        if (dma_reads !== dr_before + 3) begin
            $display("FAIL OP_EXPAND 8bpp trans read count=%0d (expected 3 src-only)", dma_reads - dr_before); $finish;
        end
        verify_region("OP_EXPAND 8bpp trans", 16'h1400, 96);

        // 6. OP_EXPAND 1bpp -> 4bpp opaque srcCopy across source word boundary (src_bit_off=29, width=10 px -> crosses bit 31!)
        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 10; x = x + 1) begin
                integer nib_pos, w_idx, n_in_w;
                nib_pos = 1 + x; // dst_pix_off=1
                w_idx   = ((32'h6000 + y*64) >> 2) + (nib_pos >> 3);
                n_in_w  = 7 - (nib_pos & 7);
                golden[w_idx][n_in_w*4 +: 4] = get_bit_ram(32'h4100, 16, 29 + x, y) ? 4'h9 : 4'h2;
            end
        end
        ahb_write(6'h0C, 32'h0000_6000);
        ahb_write(6'h10, 32'h0000_4100);
        ahb_write(6'h14, {16'd16, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd2}); // 1+10=11 nibbles -> 2 dst words
        ahb_write(6'h1C, {11'd0, 5'd1, 1'b0, 5'd29, 10'd2}); // 29+10=39 bits -> 2 src words
        ahb_write(6'h20, 32'h0FFF_FFFF); // nibbles 1..7 (7 px)
        ahb_write(6'h24, 32'hFFF0_0000); // nibbles 0..2 (3 px -> total 10 px)
        ahb_write(6'h28, 32'h9999_9999);
        ahb_write(6'h2C, 32'h2222_2222);
        ahb_write(6'h08, (2 << 6) | (0 << 2) | 2); // trans_bg=0, 4bpp, COPY, OP_EXPAND
        wait_idle;
        verify_region("OP_EXPAND 4bpp opaque cross-word", 16'h1800, 64);

        // 7. OP_EXPAND 1bpp -> 8bpp with negative initial exp_bpos (src_bit_off=0, dst_pix_off=2, 10 pixels) + notSrcOr
        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 10; x = x + 1) begin
                if (!get_bit_ram(32'h4200, 16, x, y)) begin
                    integer byte_pos, w_idx, b_in_w;
                    byte_pos = 32'h7000 + y*64 + 2 + x;
                    w_idx    = byte_pos >> 2;
                    b_in_w   = 3 - (byte_pos & 3);
                    golden[w_idx][b_in_w*8 +: 8] = 8'h7A;
                end
            end
        end
        ahb_write(6'h0C, 32'h0000_7000);
        ahb_write(6'h10, 32'h0000_4200);
        ahb_write(6'h14, {16'd16, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd3}); // 2+10=12 bytes -> 3 dst words
        ahb_write(6'h1C, {11'd0, 5'd2, 1'b0, 5'd0, 10'd1}); // src_words=1, src_bit=0, dst_pix=2 -> exp_bpos=-2
        ahb_write(6'h20, 32'h0000_FFFF); // bytes 2..3 (2 px)
        ahb_write(6'h24, 32'hFFFF_FFFF); // wait: 2+4+4=10 px across 3 words!
        ahb_write(6'h28, 32'h7A7A_7A7A);
        ahb_write(6'h08, (1 << 8) | (3 << 6) | (1 << 4) | 2); // trans_bg=1, 8bpp, invert_src=1, OP_EXPAND
        wait_idle;
        verify_region("OP_EXPAND neg exp_bpos notSrcOr", 16'h1C00, 64);

        // 8. OP_FILL 8bpp 8x8 pattern (verifies even/odd word pat_nib8 across burst lanes)
        for (y = 0; y < 2; y = y + 1) begin
            reg [7:0] pbyte;
            pbyte = (y == 0) ? 8'hD2 : 8'h39;
            for (x = 0; x < 16; x = x + 1) begin
                integer byte_pos, w_idx, b_in_w;
                byte_pos = 32'h8000 + y*64 + x;
                w_idx    = byte_pos >> 2;
                b_in_w   = 3 - (byte_pos & 3);
                golden[w_idx][b_in_w*8 +: 8] = pbyte[7 - (x & 7)] ? 8'hF1 : 8'h0E;
            end
        end
        ahb_write(6'h0C, 32'h0000_8000);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd2, 16'd4});
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h28, 32'hF1F1_F1F1);
        ahb_write(6'h2C, 32'h0E0E_0E0E);
        ahb_write(6'h30, 32'hD239_0000);
        ahb_write(6'h34, 32'h0000_0000);
        ahb_write(6'h08, (3 << 6) | 0); // 8bpp patCopy
        wait_idle;
        verify_region("OP_FILL 8bpp 8x8 pattern", 16'h2000, 64);

        // 9. 16bpp OP_FILL (solid zero-read fast path + 8x8 pattern across 4-word burst)
        dr_before = dma_reads;
        for (y = 0; y < 3; y = y + 1) begin
            golden[(32'h9004 + y*64) >> 2][15:0] = 16'h7C1F;
            golden[((32'h9004 + y*64) >> 2) + 1] = 32'h7C1F_7C1F;
            golden[((32'h9004 + y*64) >> 2) + 2][31:16] = 16'h7C1F;
        end
        ahb_write(6'h0C, 32'h0000_9004);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd3, 16'd3});
        ahb_write(6'h20, 32'h0000_FFFF);
        ahb_write(6'h24, 32'hFFFF_0000);
        ahb_write(6'h28, 32'h7C1F_7C1F);
        ahb_write(6'h08, (1 << 16) | (1 << 9) | (0 << 6) | 0); // depth=4 (16bpp), pat_solid, OP_FILL
        wait_idle;
        if (dma_reads !== dr_before) begin
            $display("FAIL solid 16bpp fill did %0d DMA reads", dma_reads - dr_before); $finish;
        end
        verify_region("16bpp solid fill", 16'h2400, 64);

        for (y = 0; y < 2; y = y + 1) begin
            reg [7:0] pbyte;
            pbyte = (y == 0) ? 8'hA5 : 8'h3C;
            for (x = 0; x < 8; x = x + 1) begin
                w_i = ((32'h9400 + y*64) >> 2) + (x >> 1);
                px0 = pbyte[7 - (x & 7)] ? 16'h5A5A : 16'h1234;
                if ((x & 1) == 0) golden[w_i][31:16] = px0;
                else              golden[w_i][15:0]  = px0;
            end
        end
        ahb_write(6'h0C, 32'h0000_9400);
        ahb_write(6'h14, 32'h0000_0040);
        ahb_write(6'h18, {16'd2, 16'd4});
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h28, 32'h5A5A_5A5A);
        ahb_write(6'h2C, 32'h1234_1234);
        ahb_write(6'h30, 32'hA53C_0000);
        ahb_write(6'h34, 32'h0000_0000);
        ahb_write(6'h08, (1 << 16) | 0); // depth=4 (16bpp) patCopy
        wait_idle;
        verify_region("16bpp 8x8 pattern fill", 16'h2500, 48);

        // 10. 16bpp OP_BLIT (sh_amt=16, preload=1) & 1bpp -> 16bpp OP_EXPAND (transparent)
        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 3; x = x + 1) begin
                // src at 0x9800 starting at halfword 1 -> shifted to 0x9A00 starting at halfword 0
                w_i = ((32'h9800 + y*64) >> 2) + ((1 + x) >> 1);
                px0 = ((1 + x) & 1) ? golden[w_i][15:0] : golden[w_i][31:16];
                w_i = ((32'h9A00 + y*64) >> 2) + (x >> 1);
                if ((x & 1) == 0) golden[w_i][31:16] = px0;
                else              golden[w_i][15:0]  = px0;
            end
        end
        ahb_write(6'h0C, 32'h0000_9A00);
        ahb_write(6'h10, 32'h0000_9800);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd2});
        ahb_write(6'h1C, {11'd0, 5'd0, 1'b1, 5'd16, 10'd2}); // preload=1, sh=16
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_0000);
        ahb_write(6'h08, (1 << 16) | 1); // 16bpp OP_BLIT COPY
        wait_idle;
        verify_region("16bpp OP_BLIT sh=16", 16'h2680, 48);

        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 5; x = x + 1) begin
                if (get_bit_ram(32'h4004, 16, 3 + x, y)) begin
                    w_i = ((32'h9C00 + y*64) >> 2) + ((1 + x) >> 1);
                    if ((1 + x) & 1) golden[w_i][15:0]  = 16'h639C;
                    else             golden[w_i][31:16] = 16'h639C;
                end
            end
        end
        ahb_write(6'h0C, 32'h0000_9C00);
        ahb_write(6'h10, 32'h0000_4004);
        ahb_write(6'h14, {16'd16, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd3}); // 1+5=6 halfwords -> 3 dst words
        ahb_write(6'h1C, {11'd0, 5'd1, 1'b0, 5'd3, 10'd1}); // dst_pix_off=1, src_bit=3
        ahb_write(6'h20, 32'h0000_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h28, 32'h639C_639C);
        ahb_write(6'h08, (1 << 16) | (1 << 8) | 2); // 16bpp trans OP_EXPAND
        wait_idle;
        verify_region("1bpp->16bpp OP_EXPAND trans", 16'h2700, 48);

        // 11. 16bpp Arithmetic Modes (addPin, subPin, blend) using MULT18X18SIO
        // Seed dst=0xA000 and src=0xA200 (2 rows x 4 words = 8 px/row)
        for (y = 0; y < 2; y = y + 1) begin
            for (i = 0; i < 4; i = i + 1) begin
                ram[((32'hA000 + y*64) >> 2) + i]    = 32'h7C00_03E0 ^ (y * 32'h1042_0821) ^ (i * 32'h0421_0842);
                golden[((32'hA000 + y*64) >> 2) + i] = ram[((32'hA000 + y*64) >> 2) + i];
                ram[((32'hA200 + y*64) >> 2) + i]    = 32'h294A_5294 ^ (y * 32'h0821_1042) ^ (i * 32'h0842_0421);
                golden[((32'hA200 + y*64) >> 2) + i] = ram[((32'hA200 + y*64) >> 2) + i];
            end
        end
        // 11a. blend (opColor = R:16, G:31, B:0 -> 0x43E0) with masked edges
        for (y = 0; y < 2; y = y + 1) begin
            for (x = 1; x < 7; x = x + 1) begin
                w_i = ((32'hA000 + y*64) >> 2) + (x >> 1);
                px0 = (x & 1) ? golden[((32'hA200 + y*64) >> 2) + (x >> 1)][15:0]
                              : golden[((32'hA200 + y*64) >> 2) + (x >> 1)][31:16];
                px1 = (x & 1) ? golden[w_i][15:0] : golden[w_i][31:16];
                px1 = ref_arith16(px0, px1, 16'h43E0, 2'd3);
                if (x & 1) golden[w_i][15:0]  = px1;
                else       golden[w_i][31:16] = px1;
            end
        end
        ahb_write(6'h0C, 32'h0000_A000);
        ahb_write(6'h10, 32'h0000_A200);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd4});
        ahb_write(6'h1C, 32'd4);
        ahb_write(6'h20, 32'h0000_FFFF);
        ahb_write(6'h24, 32'hFFFF_0000);
        ahb_write(6'h38, 32'h0000_43E0);
        ahb_write(6'h08, (1 << 16) | (3 << 13) | 1); // 16bpp, ARITH_BLEND, OP_BLIT
        wait_idle;
        verify_region("16bpp ARITH_BLEND", 16'h2800, 48);

        // 11b. addPin (opColor = 0x5294 -> max R:20, G:20, B:20) & subPin (opColor = 0x14A5)
        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 4; x = x + 1) begin
                w_i = ((32'hA000 + y*64) >> 2) + x;
                golden[w_i][31:16] = ref_arith16(golden[((32'hA200 + y*64) >> 2) + x][31:16], golden[w_i][31:16], 16'h5294, 2'd1);
                golden[w_i][15:0]  = ref_arith16(golden[((32'hA200 + y*64) >> 2) + x][15:0],  golden[w_i][15:0],  16'h5294, 2'd1);
            end
        end
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h38, 32'h0000_5294);
        ahb_write(6'h08, (1 << 16) | (1 << 13) | 1); // ARITH_ADDPIN
        wait_idle;
        verify_region("16bpp ARITH_ADDPIN", 16'h2800, 48);

        for (y = 0; y < 2; y = y + 1) begin
            for (x = 0; x < 4; x = x + 1) begin
                w_i = ((32'hA000 + y*64) >> 2) + x;
                golden[w_i][31:16] = ref_arith16(golden[((32'hA200 + y*64) >> 2) + x][31:16], golden[w_i][31:16], 16'h14A5, 2'd2);
                golden[w_i][15:0]  = ref_arith16(golden[((32'hA200 + y*64) >> 2) + x][15:0],  golden[w_i][15:0],  16'h14A5, 2'd2);
            end
        end
        ahb_write(6'h38, 32'h0000_14A5);
        ahb_write(6'h08, (1 << 16) | (2 << 13) | 1); // ARITH_SUBPIN
        wait_idle;
        verify_region("16bpp ARITH_SUBPIN", 16'h2800, 48);

        // 12. OP_SCALE (8bpp 2x upscale asserting cached row reuse + 16bpp downscale w/ blend)
        for (y = 0; y < 3; y = y + 1) begin
            ram[(32'hB000 + y*64) >> 2]       = 32'h1020_3040 ^ (y * 32'h0101_0101);
            golden[(32'hB000 + y*64) >> 2]    = ram[(32'hB000 + y*64) >> 2];
            ram[((32'hB000 + y*64) >> 2) + 1] = 32'h5060_7080 ^ (y * 32'h0202_0202);
            golden[((32'hB000 + y*64) >> 2) + 1] = ram[((32'hB000 + y*64) >> 2) + 1];
        end
        // 2x upscale from src x0=1.0 (pixels 1..4 -> 8 output px into bytes 1..8 of dst=0xB200)
        for (y = 0; y < 6; y = y + 1) begin
            sy = (y * 32'h8000) >> 16;
            for (x = 0; x < 8; x = x + 1) begin
                sx = 1 + ((x * 32'h8000) >> 16);
                sc_src_w = golden[((32'hB000 + sy*64) >> 2) + (sx >> 2)];
                w_i = ((32'hB200 + y*64) >> 2) + ((1 + x) >> 2);
                golden[w_i][(3 - ((1 + x) & 3))*8 +: 8] = sc_src_w[(3 - (sx & 3))*8 +: 8];
            end
        end
        dr_before = dma_reads;
        ahb_write(6'h0C, 32'h0000_B200);
        ahb_write(6'h10, 32'h0000_B000);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd6, 16'd3}); // 1+8=9 bytes -> 3 dst words
        ahb_write(6'h1C, 32'd2);          // 2 src words
        ahb_write(6'h20, 32'h00FF_FFFF);  // skip byte 0
        ahb_write(6'h24, 32'hFF00_0000);  // byte 8 (word 2 top byte)
        ahb_write(7'h3C, 32'h0000_8000);  // dx = 0.5
        ahb_write(7'h40, 32'h0000_8000);  // dy = 0.5
        ahb_write(7'h44, 32'h0001_0000);  // x0 = 1.0
        ahb_write(7'h48, 32'h0000_0000);  // y0 = 0.0
        ahb_write(6'h08, (3 << 6) | 3);   // 8bpp OP_SCALE COPY
        wait_idle;
        // Cached row reuse must read 3 src rows instead of 6, and byte-clean masks need 0 dst reads
        if ((dma_reads - dr_before) !== 3) begin
            $display("FAIL OP_SCALE row cache read count=%0d (expected 3)", dma_reads - dr_before); $finish;
        end
        verify_region("OP_SCALE 8bpp 2x upscale cached", 16'h2C80, 96);

        // 12b. OP_SCALE 16bpp downscale + ARITH_BLEND (6x4 -> 4x2, dx=1.5, dy=2.0)
        for (y = 0; y < 4; y = y + 1) begin
            for (x = 0; x < 3; x = x + 1) begin
                ram[((32'hC000 + y*64) >> 2) + x]    = 32'h7C00_03E0 ^ (y * 32'h0421_0842) ^ (x * 32'h1042_001F);
                golden[((32'hC000 + y*64) >> 2) + x] = ram[((32'hC000 + y*64) >> 2) + x];
            end
        end
        for (y = 0; y < 2; y = y + 1) begin
            sy = (y * 32'h20000) >> 16;
            for (x = 0; x < 4; x = x + 1) begin
                sx = (x * 32'h18000) >> 16;
                sc_src_w = golden[((32'hC000 + sy*64) >> 2) + (sx >> 1)];
                px0 = (sx & 1) ? sc_src_w[15:0] : sc_src_w[31:16];
                w_i = ((32'hC400 + y*64) >> 2) + (x >> 1);
                px1 = (x & 1) ? golden[w_i][15:0] : golden[w_i][31:16];
                px1 = ref_arith16(px0, px1, 16'h3DEF, 2'd3);
                if (x & 1) golden[w_i][15:0]  = px1;
                else       golden[w_i][31:16] = px1;
            end
        end
        ahb_write(6'h0C, 32'h0000_C400);
        ahb_write(6'h10, 32'h0000_C000);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd2});
        ahb_write(6'h1C, 32'd3);
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(7'h38, 32'h0000_3DEF);
        ahb_write(7'h3C, 32'h0001_8000);
        ahb_write(7'h40, 32'h0002_0000);
        ahb_write(7'h44, 32'h0000_0000);
        ahb_write(7'h48, 32'h0000_0000);
        ahb_write(6'h08, (1 << 16) | (3 << 13) | 3); // 16bpp, ARITH_BLEND, OP_SCALE
        wait_idle;
        verify_region("OP_SCALE 16bpp blend", 16'h3100, 32);

        // 13. OP_YUV2RGB (BT.601 YUYV 4:2:2 -> RGB555 via 4x MULT18X18SIO, zero dest reads!)
        // Word 0: black+white (16,128,235,128); Word 1: red+red (81,90,81,240);
        // Word 2: green+green (145,54,145,34); Word 3: blue+clamp (41,240,0,110 -> wait row1 test clamp!)
        ram[(32'hD000 + 0) >> 2] = 32'h1080_EB80; // black(0x0000) + white(0x7FFF)
        ram[(32'hD000 + 4) >> 2] = 32'h515A_51F0; // red(0x7C00) + red(0x7C00)
        ram[(32'hD000 + 64) >> 2] = 32'h9136_9122; // green(0x03E0) + green(0x03E0)
        ram[(32'hD000 + 68) >> 2] = 32'h29F0_006E; // blue(0x001F) + low-clamp(Y=0)
        golden[(32'hD400 + 0) >> 2]  = {16'h0000, 16'h7FFF};
        golden[(32'hD400 + 4) >> 2]  = {16'h7C00, 16'h7C00};
        golden[(32'hD400 + 64) >> 2] = {16'h03E0, 16'h03E0};
        golden[(32'hD400 + 68) >> 2] = {ref_yuv_to_rgb555(8'd41, 8'd240, 8'd110),
                                        ref_yuv_to_rgb555(8'd0,  8'd240, 8'd110)};
        dr_before = dma_reads;
        ahb_write(6'h0C, 32'h0000_D400);
        ahb_write(6'h10, 32'h0000_D000);
        ahb_write(6'h14, {16'd64, 16'd64});
        ahb_write(6'h18, {16'd2, 16'd2});
        ahb_write(6'h1C, 32'd2);
        ahb_write(6'h20, 32'hFFFF_FFFF);
        ahb_write(6'h24, 32'hFFFF_FFFF);
        ahb_write(6'h08, (1 << 16) | (1 << 15) | 0); // 16bpp, OP_YUV2RGB (cmd_op=4)
        wait_idle;
        if ((dma_reads - dr_before) !== 2) begin
            $display("FAIL OP_YUV2RGB read count=%0d (expected 2 src-only bursts)", dma_reads - dr_before); $finish;
        end
        verify_region("OP_YUV2RGB BT.601", 16'h3500, 32);

        if (inv_pulses == 0) begin
            $display("FAIL no cache invalidate pulses emitted"); $finish;
        end

        $display("PASS: tb_mac_blitter (all 13 tests: 1/2/4/8/16bpp, arith addPin/subPin/blend, cached scale, YUV2RGB, %0d inv pulses)", inv_pulses);
        $finish;
    end
endmodule
