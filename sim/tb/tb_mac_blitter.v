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
        input [5:0]  off;
        input [31:0] val;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b1;
            haddr  = {26'd0, off};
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
        input  [5:0]  off;
        output [31:0] val;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b0;
            haddr  = {26'd0, off};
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

    reg [31:0] tmp;
    integer x, y, i, dr_before;

    initial begin
        for (i = 0; i < 16384; i = i + 1) begin
            ram[i]    = 32'h1122_3344 ^ (i * 32'h0101_0101);
            golden[i] = ram[i];
        end

        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        // 0. Check ID and STATUS
        ahb_read(6'h00, tmp);
        if (tmp !== 32'h504D_5144) begin $display("FAIL ID: %08x", tmp); $finish; end
        ahb_read(6'h04, tmp);
        if (tmp[16:12] !== 5'd10 || tmp[18] !== 1'b1 || tmp[0] !== 1'b0) begin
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

        if (inv_pulses == 0) begin
            $display("FAIL no cache invalidate pulses emitted"); $finish;
        end

        $display("PASS: tb_mac_blitter (all 6 blitter modes, 1/4/8bpp, zero-read fast path, RMW, overlaps, %0d inv pulses)", inv_pulses);
        $finish;
    end
endmodule
