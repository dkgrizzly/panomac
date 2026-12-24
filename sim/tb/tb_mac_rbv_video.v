// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_rbv_video (Ariel 256x24 CLUT + Single-BRAM scanline buffer)
// Verifies 640x480@60Hz and 512x384 doubled to 1024x768@60Hz across 1bpp, 4bpp, and 8bpp
// color and grayscale modes, plus zero LPDDR reads on odd scanlines in doubled 512x384 mode.

`timescale 1ns / 1ps

module tb_mac_rbv_video;
    reg clk_25   = 1'b0;
    reg clk_25m  = 1'b0;
    reg clk_65m  = 1'b0;
    reg use_65m  = 1'b0;

    always #20.000 clk_25  = ~clk_25;
    always #19.861 clk_25m = ~clk_25m; // ~25.175 MHz
    always #7.692  clk_65m = ~clk_65m; // ~65.000 MHz
    wire pix_clk = use_65m ? clk_65m : clk_25m;

    reg        rst_n = 1'b0;
    reg        ariel_valid = 1'b0;
    reg        ariel_write = 1'b0;
    reg  [3:0] ariel_addr  = 4'd0;
    reg        ariel_we_hi = 1'b0;
    reg        ariel_we_lo = 1'b0;
    reg [15:0] ariel_wdata = 16'd0;
    wire       ariel_ack;
    wire [15:0] ariel_rdata;

    reg        vid_en        = 1'b0;
    reg  [2:0] mon_sense     = 3'b110;
    reg  [1:0] rbv_depth     = 2'd0;
    reg        rbv_vid_blank = 1'b0;
    reg        sc_vid_en     = 1'b0;
    reg        sc_mode_800   = 1'b0;
    reg        sc_mode_512   = 1'b0;
    wire [2:0] sc_depth_out;
    wire       sc_vbl_irq;
    wire       vid_vblank_25;
    wire       dbg_vid_odd_line;

    reg        sc_hsel       = 1'b0;
    reg  [1:0] sc_htrans     = 2'd0;
    reg        sc_hwrite     = 1'b0;
    reg  [7:2] sc_haddr      = 6'd0;
    reg [31:0] sc_hwdata     = 32'd0;
    wire [31:0] sc_hrdata;
    wire        sc_hreadyout;
    wire        sc_hresp;

    reg clk_40m = 1'b0;
    always #12.500 clk_40m = ~clk_40m; // 40.000 MHz
    reg use_40m = 1'b0;
    wire pix_clk_mux = use_40m ? clk_40m : (use_65m ? clk_65m : clk_25m);

    wire        dma_req;
    wire        dma_we;
    wire        dma_burst;
    wire [24:2] dma_addr;
    wire [6:0]  dma_words;
    reg  [31:0] dma_rdata  = 32'd0;
    reg         dma_rvalid = 1'b0;
    wire        dma_ready;

    wire [7:0] vga_r, vga_g, vga_b;
    wire       vga_hsync, vga_vsync, vga_blank_n;

    mac_rbv_video u_dut (
        .clk_25          (clk_25),
        .dma_clk         (clk_25),
        .rst_n           (rst_n),
        .pix_clk         (pix_clk_mux),
        .ariel_valid     (ariel_valid),
        .ariel_write     (ariel_write),
        .ariel_addr      (ariel_addr),
        .ariel_we_hi     (ariel_we_hi),
        .ariel_we_lo     (ariel_we_lo),
        .ariel_wdata     (ariel_wdata),
        .ariel_ack       (ariel_ack),
        .ariel_rdata     (ariel_rdata),
        .sc_hsel         (sc_hsel),
        .sc_htrans       (sc_htrans),
        .sc_hwrite       (sc_hwrite),
        .sc_haddr        (sc_haddr),
        .sc_hwdata       (sc_hwdata),
        .sc_hready_in    (1'b1),
        .sc_hrdata       (sc_hrdata),
        .sc_hreadyout    (sc_hreadyout),
        .sc_hresp        (sc_hresp),
        .vid_en          (vid_en),
        .mon_sense       (mon_sense),
        .rbv_depth       (rbv_depth),
        .rbv_vid_blank   (rbv_vid_blank),
        .sc_vid_en       (sc_vid_en),
        .sc_mode_800     (sc_mode_800),
        .sc_mode_512     (sc_mode_512),
        .sc_depth_out    (sc_depth_out),
        .sc_vbl_irq      (sc_vbl_irq),
        .vid_vblank_25   (vid_vblank_25),
        .dbg_vid_odd_line(dbg_vid_odd_line),
        .dma_req         (dma_req),
        .dma_we          (dma_we),
        .dma_burst       (dma_burst),
        .dma_addr        (dma_addr),
        .dma_words       (dma_words),
        .dma_rdata       (dma_rdata),
        .dma_rvalid      (dma_rvalid),
        .dma_ready       (dma_ready),
        .vga_r           (vga_r),
        .vga_g           (vga_g),
        .vga_b           (vga_b),
        .vga_hsync       (vga_hsync),
        .vga_vsync       (vga_vsync),
        .vga_blank_n     (vga_blank_n)
    );

    // Behavioral Dual-Region VRAM Responder:
    //   0x000000..0x04FFFF -> rbv_vram (words 0..81919)
    //   0x7C0000..0x7FFFFF -> sc_vram  (words 0..262143)
    reg [31:0] vram [0:81919];
    reg [31:0] sc_vram [0:262143];
    integer i;
    initial begin
        for (i = 0; i < 81920; i = i + 1)
            vram[i] = 32'd0;
        for (i = 0; i < 262144; i = i + 1)
            sc_vram[i] = 32'd0;
    end

    reg        mem_busy  = 1'b0;
    reg [24:2] mem_base  = 23'd0;
    reg [1:0]  mem_wait  = 2'd0;
    reg [1:0]  mem_bidx  = 2'd0;
    reg        mem_send  = 1'b0;
    integer    dma_bursts_total = 0;
    integer    odd_dma_violations = 0;
    integer    frame_dma_bursts = 0;

    assign dma_ready = !mem_busy;

    always @(posedge clk_25) begin
        if (!rst_n) begin
            mem_busy   <= 1'b0;
            dma_rvalid <= 1'b0;
            dma_rdata  <= 32'd0;
        end else begin
            dma_rvalid <= 1'b0;
            if (!mem_busy) begin
                if (dma_req) begin
                    mem_busy <= 1'b1;
                    mem_base <= dma_addr;
                    mem_wait <= 2'd1;
                    mem_send <= 1'b0;
                    mem_bidx <= 2'd0;
                    dma_bursts_total = dma_bursts_total + 1;
                    if (dbg_vid_odd_line)
                        odd_dma_violations = odd_dma_violations + 1;
                end
            end else if (!mem_send) begin
                if (mem_wait == 2'd0)
                    mem_send <= 1'b1;
                else
                    mem_wait <= mem_wait - 2'd1;
            end else begin
                dma_rvalid <= 1'b1;
                if (mem_base >= 23'h7C_0000)
                    dma_rdata <= sc_vram[((mem_base & 23'h03_FFFC) | {21'd0, mem_bidx})];
                else
                    dma_rdata <= vram[(mem_base & 23'h7FFFFC) | {21'd0, mem_bidx}];
                if (mem_bidx == 2'd3) begin
                    mem_busy <= 1'b0;
                    mem_send <= 1'b0;
                end else begin
                    mem_bidx <= mem_bidx + 2'd1;
                end
            end
        end
    end

    task ariel_wr;
        input [3:0] a;
        input [7:0] val;
        begin
            @(negedge clk_25);
            ariel_valid = 1'b1;
            ariel_write = 1'b1;
            ariel_addr  = a;
            ariel_we_hi = 1'b1;
            ariel_we_lo = 1'b0;
            ariel_wdata = {val, val};
            @(posedge clk_25);
            while (!ariel_ack) @(posedge clk_25);
            @(negedge clk_25);
            ariel_valid = 1'b0;
        end
    endtask

    task ariel_set_entry;
        input [7:0] idx;
        input [7:0] r;
        input [7:0] g;
        input [7:0] b;
        begin
            ariel_wr(4'h0, idx);
            ariel_wr(4'h4, r);
            ariel_wr(4'h4, g);
            ariel_wr(4'h4, b);
        end
    endtask

    task sc_ahb_wr;
        input [7:2] addr;
        input [31:0] data;
        begin
            @(negedge clk_25);
            sc_hsel   = 1'b1;
            sc_htrans = 2'b10;
            sc_hwrite = 1'b1;
            sc_haddr  = addr;
            @(posedge clk_25);
            @(negedge clk_25);
            sc_hsel   = 1'b0;
            sc_htrans = 2'b00;
            sc_hwdata = data;
            @(posedge clk_25);
        end
    endtask

    task sc_set_entry;
        input [7:0] idx;
        input [7:0] r, g, b;
        begin
            sc_ahb_wr(6'h02, {24'd0, idx});
            sc_ahb_wr(6'h03, {8'd0, r, g, b});
        end
    endtask

    // Capture full frame pixel counts and verify selected (x,y) coordinates
    task capture_frame;
        input integer exp_w;
        input integer exp_h;
        input integer qx0;
        input integer qy0;
        output [23:0] rgb0;
        input integer qx1;
        input integer qy1;
        output [23:0] rgb1;
        input integer qx2;
        input integer qy2;
        output [23:0] rgb2;
        input integer mode512_chk;
        integer line_y, px_x, tot_lines, tot_px, vblank_seen;
        reg prev_vs, prev_bn;
        reg [23:0] even_line_px [0:1023];
        reg [23:0] prev_px;
        integer doublings_err;
        begin
            @(negedge pix_clk_mux);
            wait (vga_vsync === ((use_40m) ? 1'b0 : 1'b1));
            wait (vga_vsync === ((use_40m) ? 1'b1 : 1'b0));
            wait (vga_vsync === ((use_40m) ? 1'b0 : 1'b1));
            dma_start = dma_bursts_total;
            odd_dma_violations = 0;

            line_y = 0;
            px_x = 0;
            tot_lines = 0;
            tot_px = 0;
            vblank_seen = 0;
            doublings_err = 0;
            prev_vs = vga_vsync;
            prev_bn = 1'b0;

            while (1) begin
                @(posedge pix_clk_mux);
                #1;
                if (vid_vblank_25) vblank_seen = 1;
                if (vga_blank_n) begin
                    if (px_x == qx0 && line_y == qy0) rgb0 = {vga_r, vga_g, vga_b};
                    if (px_x == qx1 && line_y == qy1) rgb1 = {vga_r, vga_g, vga_b};
                    if (px_x == qx2 && line_y == qy2) rgb2 = {vga_r, vga_g, vga_b};

                    if (mode512_chk != 0 && px_x < 1024) begin
                        if ((line_y & 1) == 0) begin
                            even_line_px[px_x] = {vga_r, vga_g, vga_b};
                        end else begin
                            if (even_line_px[px_x] !== {vga_r, vga_g, vga_b})
                                doublings_err = doublings_err + 1;
                        end
                        if ((px_x & 1) == 0)
                            prev_px = {vga_r, vga_g, vga_b};
                        else if (prev_px !== {vga_r, vga_g, vga_b})
                            doublings_err = doublings_err + 1;
                    end

                    px_x = px_x + 1;
                    tot_px = tot_px + 1;
                end else if (prev_bn) begin
                    if (px_x !== exp_w) begin
                        $display("FAIL line_w=%0d expected=%0d at y=%0d", px_x, exp_w, line_y);
                        $fatal(1);
                    end
                    px_x = 0;
                    line_y = line_y + 1;
                    tot_lines = tot_lines + 1;
                end
                prev_bn = vga_blank_n;

                if ((!use_40m && prev_vs && !vga_vsync) || (use_40m && !prev_vs && vga_vsync)) begin
                    if (tot_lines > 0) begin
                        // Reached next VSYNC
                        if (tot_lines !== exp_h || tot_px !== (exp_w * exp_h) || !vblank_seen) begin
                            $display("FAIL frame lines=%0d/%0d px=%0d vbl=%0d",
                                     tot_lines, exp_h, tot_px, vblank_seen);
                            $fatal(1);
                        end
                        if (mode512_chk != 0 && doublings_err != 0) begin
                            $display("FAIL 512x384 doubling mismatches=%0d", doublings_err);
                            $fatal(1);
                        end
                        frame_dma_bursts = dma_bursts_total - dma_start;
                        disable capture_frame;
                    end
                end
                prev_vs = vga_vsync;
            end
        end
    endtask

    reg [23:0] p0, p1, p2;
    integer dma_start, dma_count;

    initial begin
        repeat (5) @(posedge clk_25);
        rst_n = 1'b1;
        repeat (5) @(posedge clk_25);

        // Program Ariel CLUT entries for 1bpp (0xFE..0xFF), 4bpp (0xF0..0xFF), 8bpp (0x00..0xFF)
        ariel_set_entry(8'hFE, 8'hFF, 8'hFF, 8'hFF); // 1bpp 0 = White
        ariel_set_entry(8'hFF, 8'h00, 8'h00, 8'h00); // 1bpp 1 = Black
        ariel_set_entry(8'hF1, 8'hE0, 8'h20, 8'h10); // 4bpp color #1 (Red-ish)
        ariel_set_entry(8'hF2, 8'h80, 8'h80, 8'h80); // 4bpp gray #2 (Mid-gray)
        ariel_set_entry(8'hF3, 8'h10, 8'h40, 8'hE0); // 4bpp color #3 (Blue-ish)
        ariel_set_entry(8'h15, 8'hAA, 8'hBB, 8'hCC); // 8bpp color 0x15
        ariel_set_entry(8'h80, 8'h80, 8'h80, 8'h80); // 8bpp grayscale 0x80

        // ---------------------------------------------------------------------
        // Test 1: 640x480 1bpp (mon_sense=6, depth=0)
        // ---------------------------------------------------------------------
        vram[0]                = 32'h8000_0000; // y=0, x=0 -> bit0=1 (0xFF=Black), x=1.. -> 0 (0xFE=White)
        vram[10 * 20 + 2]      = 32'h0001_0000; // y=10, x=79 -> bit15=1 (0xFF=Black)
        mon_sense = 3'b110; rbv_depth = 2'd0; use_65m = 1'b0; vid_en = 1'b1;
        capture_frame(640, 480, 0, 0, p0, 1, 0, p1, 79, 10, p2, 0);
        if (p0 !== 24'h000000 || p1 !== 24'hFFFFFF || p2 !== 24'h000000) begin
            $display("FAIL 640 1bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        $display("PASS Test 1: 640x480 1bpp");

        // ---------------------------------------------------------------------
        // Test 2: 640x480 4bpp color+gray (depth=2, stride=80 words)
        // ---------------------------------------------------------------------
        vid_en = 1'b0; repeat (10) @(posedge clk_25);
        vram[0]           = 32'h1230_0000; // y=0, x=0 -> 1, x=1 -> 2, x=2 -> 3
        vram[5 * 80 + 1]  = 32'h0000_0023; // y=5, x=14 -> 2, x=15 -> 3
        rbv_depth = 2'd2; vid_en = 1'b1;
        capture_frame(640, 480, 0, 0, p0, 1, 0, p1, 15, 5, p2, 0);
        if (p0 !== 24'hE02010 || p1 !== 24'h808080 || p2 !== 24'h1040E0) begin
            $display("FAIL 640 4bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        $display("PASS Test 2: 640x480 4bpp");

        // ---------------------------------------------------------------------
        // Test 3: 640x480 8bpp color+gray (depth=3, stride=160 words)
        // ---------------------------------------------------------------------
        vid_en = 1'b0; repeat (10) @(posedge clk_25);
        vram[0]             = 32'h1580_FEFF; // y=0: x=0->0x15, x=1->0x80, x=2->0xFE, x=3->0xFF
        vram[479 * 160 + 0] = 32'h8015_0000; // y=479: x=0->0x80, x=1->0x15
        rbv_depth = 2'd3; vid_en = 1'b1;
        capture_frame(640, 480, 0, 0, p0, 1, 0, p1, 1, 479, p2, 0);
        if (p0 !== 24'hAABBCC || p1 !== 24'h808080 || p2 !== 24'hAABBCC) begin
            $display("FAIL 640 8bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        $display("PASS Test 3: 640x480 8bpp");

        // ---------------------------------------------------------------------
        // Test 4: 512x384 doubled to 1024x768@60Hz (mon_sense=2, 65 MHz, 8bpp)
        // Verifies 2x2 doubling and ZERO odd-scanline LPDDR DMA reads!
        // ---------------------------------------------------------------------
        vid_en = 1'b0; repeat (10) @(posedge clk_25);
        vram[0]             = 32'h1580_FEFF; // Mac y=0: x=0->0x15 (hx=0,1), x=1->0x80 (hx=2,3)
        vram[128]           = 32'hF1F3_0000; // Mac y=1: x=0->0xF1 (hy=2,3 hx=0,1), x=1->0xF3 (hy=2,3 hx=2,3)
        vram[383 * 128 + 0] = 32'h8015_0000; // Mac y=383: x=0->0x80 (hx=0,1), x=1->0x15 (hx=2,3)
        mon_sense = 3'b010; rbv_depth = 2'd3; use_65m = 1'b1; vid_en = 1'b1;
        capture_frame(1024, 768, 0, 0, p0, 1, 3, p1, 1, 767, p2, 1);
        dma_count = frame_dma_bursts;
        // Expect 384 Mac scanlines * (128 words / 4 words_per_burst) = 384 * 32 = 12288 bursts (NOT 24576!)
        if (p0 !== 24'hAABBCC || p1 !== 24'hE02010 || p2 !== 24'h808080) begin
            $display("FAIL 512x384 8bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        if (dma_count !== 12288 || odd_dma_violations !== 0) begin
            $display("FAIL 512x384 DMA count=%0d (exp 12288) odd_viol=%0d",
                     dma_count, odd_dma_violations);
            $fatal(1);
        end
        $display("PASS Test 4: 512x384 8bpp");

        // ---------------------------------------------------------------------
        // Test 5: 512x384 doubled 4bpp (mon_sense=2, 65 MHz, 4bpp, stride=64)
        // ---------------------------------------------------------------------
        vid_en = 1'b0; repeat (10) @(posedge clk_25);
        vram[0]            = 32'h1230_0000;
        vram[10 * 64 + 1]  = 32'h3200_0000; // Mac y=10 (hy=20,21), x=8..9 (hx=16..19)
        rbv_depth = 2'd2; vid_en = 1'b1;
        capture_frame(1024, 768, 0, 0, p0, 2, 1, p1, 16, 21, p2, 1);
        dma_count = frame_dma_bursts;
        if (p0 !== 24'hE02010 || p1 !== 24'h808080 || p2 !== 24'h1040E0) begin
            $display("FAIL 512x384 4bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        if (dma_count !== 6144 || odd_dma_violations !== 0) begin
            $display("FAIL 512x384 4bpp DMA count=%0d odd_viol=%0d", dma_count, odd_dma_violations);
            $fatal(1);
        end
        $display("PASS Test 5: 512x384 4bpp");

        // ---------------------------------------------------------------------
        // Test 6: 512x384 doubled 1bpp (mon_sense=2, 65 MHz, 1bpp, stride=16)
        // ---------------------------------------------------------------------
        vid_en = 1'b0; repeat (10) @(posedge clk_25);
        vram[0]            = 32'h8000_0000;
        vram[383 * 16 + 0] = 32'h4000_0000; // Mac y=383 (hy=766,767), x=1 (hx=2,3) -> 1 (0xFF)
        rbv_depth = 2'd0; vid_en = 1'b1;
        capture_frame(1024, 768, 0, 0, p0, 2, 0, p1, 3, 767, p2, 1);
        dma_count = frame_dma_bursts;
        if (p0 !== 24'h000000 || p1 !== 24'hFFFFFF || p2 !== 24'h000000) begin
            $display("FAIL 512x384 1bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        if (dma_count !== 1536 || odd_dma_violations !== 0) begin
            $display("FAIL 512x384 1bpp DMA count=%0d odd_viol=%0d", dma_count, odd_dma_violations);
            $fatal(1);
        end
        $display("PASS Test 6: 512x384 1bpp");

        // ---------------------------------------------------------------------
        // Test 7: Slot $C 640x480 16bpp RGB555 + HW 16x16 Cursor Overlay + VBL IRQ
        // ---------------------------------------------------------------------
        vid_en = 1'b0; use_65m = 1'b0; use_40m = 1'b0; mon_sense = 3'b111;
        sc_vid_en = 1'b1; sc_mode_800 = 1'b0;
        repeat (10) @(posedge clk_25);
        sc_ahb_wr(6'h00, 32'h0000_0014); // sc_depth=4 (16bpp RGB555), sc_irq_en=1
        // Row 0 of Slot $C VRAM: px0 = 5'h1F,5'h00,5'h00 (0x7C00 -> FF0000), px1 = 5'h00,5'h1F,5'h00 (0x03E0 -> 00FF00)
        sc_vram[0]            = 32'h7C00_03E0;
        sc_vram[10 * 320 + 2] = 32'h001F_7FFF; // y=10, x=4 -> 0x001F (0000FF), x=5 -> 0x7FFF (FFFFFF)
        // Enable 16x16 HW cursor at (-4, 10) covering x=0..3 with mask/data combinations
        // Row 0 of cursor (dx=0..15): col 4 (x=0)=m1,d1(Black), col 5 (x=1)=m1,d0(White), col 6 (x=2)=m0,d1(XOR), col 7 (x=3)=m0,d0(Transp)
        sc_ahb_wr(6'h08, {16'h0A00, 16'h0000}); // data row0: bits 11=1,10=0,9=1,8=0
        sc_ahb_wr(6'h10, {16'h0C00, 16'h0000}); // mask row0: bits 11=1,10=1,9=0,8=0
        sc_ahb_wr(6'h05, (32'd10 << 16) | (32'h7FC)); // cur_x=-4 (0x7FC in 11b), cur_y=10
        sc_ahb_wr(6'h04, 32'h0000_0001); // cur_en=1
        // Place solid blue-ish base under (2,10) so XOR flips it
        sc_vram[10 * 320 + 1] = 32'h7C00_03E0; // y=10: x=2->FF0000, x=3->00FF00
        sc_vram[10 * 320 + 0] = 32'h7FFF_0000;
        vid_en = 1'b1;
        capture_frame(640, 480, 0, 0, p0, 1, 0, p1, 4, 10, p2, 0);
        if (p0 !== 24'hFF0000 || p1 !== 24'h00FF00 || p2 !== 24'h0000FF) begin
            $display("FAIL SlotC 640 16bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        if (!sc_vbl_irq) begin
            $display("FAIL SlotC VBL IRQ did not assert");
            $fatal(1);
        end
        sc_ahb_wr(6'h01, 32'h0000_0001); // W1C clear VBL IRQ
        repeat (3) @(posedge clk_25);
        if (sc_vbl_irq) begin
            $display("FAIL SlotC VBL IRQ did not clear on W1C");
            $fatal(1);
        end
        // Verify HW cursor pixels at y=10, x=0..3
        capture_frame(640, 480, 0, 10, p0, 1, 10, p1, 2, 10, p2, 0);
        if (p0 !== 24'h000000 || p1 !== 24'hFFFFFF || p2 !== 24'h00FFFF) begin
            $display("FAIL HW cursor y=10 p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        $display("PASS Test 7: SlotC 640x480 16bpp + HW cursor + VBL IRQ");

        // ---------------------------------------------------------------------
        // Test 8: Slot $C 800x600@60Hz (40 MHz) 8bpp (0-based CLUT)
        // ---------------------------------------------------------------------
        vid_en = 1'b0; sc_ahb_wr(6'h04, 32'd0); // cur_en=0
        sc_set_entry(8'h01, 8'h12, 8'h34, 8'h56);
        sc_set_entry(8'h7E, 8'h9A, 8'hBC, 8'hDE);
        sc_mode_800 = 1'b1; use_40m = 1'b1;
        sc_ahb_wr(6'h00, 32'h0000_0003); // sc_depth=3 (8bpp), stride=200 words
        sc_vram[0]            = 32'h017E_0000;
        sc_vram[599 * 200 + 199] = 32'h0000_0001; // y=599, x=799
        repeat (10) @(posedge clk_25);
        vid_en = 1'b1;
        capture_frame(800, 600, 0, 0, p0, 1, 0, p1, 799, 599, p2, 0);
        if (p0 !== 24'h123456 || p1 !== 24'h9ABCDE || p2 !== 24'h123456) begin
            $display("FAIL SlotC 800x600 8bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        $display("PASS Test 8: SlotC 800x600 8bpp");

        // ---------------------------------------------------------------------
        // Test 9: Slot $C 512x384 doubled to 1024x768@60Hz (65 MHz) 16bpp RGB555
        // ---------------------------------------------------------------------
        vid_en = 1'b0;
        sc_mode_800 = 1'b0; sc_mode_512 = 1'b1;
        use_40m = 1'b0; use_65m = 1'b1;
        sc_ahb_wr(6'h00, 32'h0000_0004); // sc_depth=4 (16bpp RGB555), stride=256 words
        sc_vram[0]                = 32'h7C00_03E0; // y=0: x=0 Red, x=1 Green
        sc_vram[383 * 256 + 255]  = 32'h0000_001F; // y=383, x=511 Blue
        repeat (10) @(posedge clk_25);
        vid_en = 1'b1;
        capture_frame(1024, 768, 0, 0, p0, 2, 0, p1, 1022, 766, p2, 1);
        if (p0 !== 24'hFF0000 || p1 !== 24'h00FF00 || p2 !== 24'h0000FF) begin
            $display("FAIL SlotC 512x384 16bpp p0=%h p1=%h p2=%h", p0, p1, p2);
            $fatal(1);
        end
        dma_count = frame_dma_bursts;
        if (dma_count !== (384 * (256 / 4)) || odd_dma_violations !== 0) begin
            $display("FAIL SlotC 512x384 16bpp DMA count=%0d (exp %0d) odd_viol=%0d",
                     dma_count, 384 * (256 / 4), odd_dma_violations);
            $fatal(1);
        end
        $display("PASS Test 9: SlotC 512x384@1024x768 16bpp");

        // DPMS Off verification when vid_en=0
        vid_en = 1'b0; sc_vid_en = 1'b0; sc_mode_800 = 1'b0; sc_mode_512 = 1'b0; use_40m = 1'b0; use_65m = 1'b0;
        repeat (20) @(posedge pix_clk_mux);
        #1;
        if (vga_hsync !== 1'b0 || vga_vsync !== 1'b0 || vga_blank_n !== 1'b0 ||
            vga_r !== 8'd0 || vga_g !== 8'd0 || vga_b !== 8'd0) begin
            $display("FAIL dpms off h=%b v=%b bn=%b rgb=%h%h%h",
                     vga_hsync, vga_vsync, vga_blank_n, vga_r, vga_g, vga_b);
            $fatal(1);
        end

        $display("PASS: tb_mac_rbv_video (640x480, 512x384@1024x768, 800x600 8/16bpp, HW cursor, VBL IRQ)");
        $finish;
    end
endmodule
