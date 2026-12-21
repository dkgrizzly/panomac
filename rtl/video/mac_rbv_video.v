// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Native RBV Slot $0 Video + Ariel 256x24 CLUT + Single-BRAM Scanline Buffer
// Supports 640x480@60Hz (25.175 MHz) and 512x384 doubled to 1024x768@60Hz (65.000 MHz)
// across 1-bit, 2-bit, 4-bit, and 8-bit Apple RBV/Ariel color & grayscale modes with zero
// LPDDR reads on odd doubled scanlines. Uses 2x RAMB16 total (1 scanline + 1 CLUT).

`timescale 1ns / 1ps

module mac_rbv_video (
    input  wire        clk_25,
    input  wire        rst_n,
    input  wire        pix_clk,

    // Ariel CLUT CPU Interface (clk_25, $50F2_4000 - $50F2_5FFF)
    input  wire        ariel_valid,
    input  wire        ariel_write,
    input  wire [3:0]  ariel_addr,
    input  wire        ariel_we_hi,
    input  wire        ariel_we_lo,
    input  wire [15:0] ariel_wdata,
    output reg         ariel_ack,
    output reg  [15:0] ariel_rdata,

    // Video Mode & RBV Control (clk_25)
    input  wire        vid_en,
    input  wire [2:0]  mon_sense,      // 3'b010 = 512x384 doubled; otherwise 640x480
    input  wire [1:0]  rbv_depth,      // 0=1bpp, 1=2bpp, 2=4bpp, 3=8bpp
    input  wire        rbv_vid_blank,  // RBV rMonP[6] software video blank/disable
    output wire        vid_vblank_25,
    output wire        dbg_vid_odd_line,

    // LPDDR Read-Only BL=4 DMA Master (clk_25, physical Bank A VRAM @ 0x0000_0000)
    output reg         dma_req,
    output wire        dma_we,
    output wire        dma_burst,
    output reg  [24:2] dma_addr,
    input  wire [31:0] dma_rdata,
    input  wire        dma_rvalid,
    input  wire        dma_ready,

    // TI THS8135 / VESA Pixel Outputs (pix_clk domain)
    output reg  [7:0]  vga_r,
    output reg  [7:0]  vga_g,
    output reg  [7:0]  vga_b,
    output reg         vga_hsync,
    output reg         vga_vsync,
    output reg         vga_blank_n
);

    assign dma_we    = 1'b0;
    assign dma_burst = 1'b1;

    // -------------------------------------------------------------------------
    // 1. Ariel 256x24 CLUT Register Interface & BRAM Port A (clk_25 domain)
    // -------------------------------------------------------------------------
    reg [7:0] clut_idx_reg = 8'h00;
    reg [1:0] clut_comp    = 2'd0;
    reg [7:0] clut_r_hold  = 8'h00;
    reg [7:0] clut_g_hold  = 8'h00;
    reg [7:0] ariel_ctrl   = 8'h00;

    wire [7:0] ariel_wbyte = ariel_we_hi ? ariel_wdata[15:8] : ariel_wdata[7:0];
    wire       ariel_we    = ariel_valid && !ariel_ack && ariel_write && (ariel_we_hi || ariel_we_lo);
    wire       ariel_wr_lut = ariel_we && (ariel_addr[3:2] == 2'd1) && (clut_comp == 2'd2);

    reg  [7:0] ariel_rd_byte;
    always @(*) begin
        case (ariel_addr[3:2])
            2'd0:    ariel_rd_byte = clut_idx_reg;
            2'd1:    ariel_rd_byte = 8'h00;
            2'd2:    ariel_rd_byte = ariel_ctrl;
            default: ariel_rd_byte = 8'h00;
        endcase
    end

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            ariel_ack    <= 1'b0;
            ariel_rdata  <= 16'd0;
            clut_idx_reg <= 8'h00;
            clut_comp    <= 2'd0;
            clut_r_hold  <= 8'h00;
            clut_g_hold  <= 8'h00;
            ariel_ctrl   <= 8'h00;
        end else begin
            ariel_ack <= 1'b0;
            if (ariel_valid && !ariel_ack) begin
                ariel_ack   <= 1'b1;
                ariel_rdata <= {ariel_rd_byte, ariel_rd_byte};
                if (ariel_write && (ariel_we_hi || ariel_we_lo)) begin
                    case (ariel_addr[3:2])
                        2'd0: begin
                            clut_idx_reg <= ariel_wbyte;
                            clut_comp    <= 2'd0;
                        end
                        2'd1: begin
                            case (clut_comp)
                                2'd0: begin
                                    clut_r_hold <= ariel_wbyte;
                                    clut_comp   <= 2'd1;
                                end
                                2'd1: begin
                                    clut_g_hold <= ariel_wbyte;
                                    clut_comp   <= 2'd2;
                                end
                                default: begin
                                    clut_comp    <= 2'd0;
                                    clut_idx_reg <= clut_idx_reg + 8'd1;
                                end
                            endcase
                        end
                        2'd2: ariel_ctrl <= ariel_wbyte;
                        default: ;
                    endcase
                end
            end
        end
    end

    wire [31:0] clut_douta_unused;
    wire [31:0] clut_dout_pix;
    wire [7:0]  clut_rd_idx_pix;

    dp_bram_512x32 u_clut_bram (
        .clka  (clk_25),
        .ena   (1'b1),
        .wea   (ariel_wr_lut),
        .addra ({1'b0, clut_idx_reg}),
        .dina  ({8'd0, clut_r_hold, clut_g_hold, ariel_wbyte}),
        .douta (clut_douta_unused),
        .clkb  (pix_clk),
        .enb   (1'b1),
        .addrb ({1'b0, clut_rd_idx_pix}),
        .doutb (clut_dout_pix)
    );

    // -------------------------------------------------------------------------
    // 2. Single-BRAM Ping-Pong Scanline Buffer (1x RAMB16 = 512 x 32-bit)
    //    Half 0 = words 0..255, Half 1 = words 256..511
    // -------------------------------------------------------------------------
    reg         dma_half = 1'b0;
    reg  [7:0]  dma_widx = 8'd0;
    wire        dma_bram_we = dma_rvalid;
    wire [31:0] line_douta_unused;
    wire [31:0] line_dout_pix;
    wire        line_rd_half_pix;
    wire [7:0]  line_rd_word_pix;

    dp_bram_512x32 u_line_bram (
        .clka  (clk_25),
        .ena   (1'b1),
        .wea   (dma_bram_we),
        .addra ({dma_half, dma_widx}),
        .dina  (dma_rdata),
        .douta (line_douta_unused),
        .clkb  (pix_clk),
        .enb   (1'b1),
        .addrb ({line_rd_half_pix, line_rd_word_pix}),
        .doutb (line_dout_pix)
    );

    // -------------------------------------------------------------------------
    // 3. Control CDC Synchronizers: clk_25 -> pix_clk
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg rst_pix_s0 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg rst_pix_s1 = 1'b0;
    always @(posedge pix_clk or negedge rst_n) begin
        if (!rst_n) begin
            rst_pix_s0 <= 1'b0;
            rst_pix_s1 <= 1'b0;
        end else begin
            rst_pix_s0 <= 1'b1;
            rst_pix_s1 <= rst_pix_s0;
        end
    end
    wire rst_pix_n = rst_pix_s1;

    wire mode_512_25 = (mon_sense == 3'b010);

    (* ASYNC_REG = "TRUE" *) reg vid_en_s0 = 1'b0, vid_en_pix = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg mode_512_s0 = 1'b0, mode_512_s1 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] depth_s0 = 2'd0, depth_s1 = 2'd0;
    (* ASYNC_REG = "TRUE" *) reg blank_s0 = 1'b0, blank_pix = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            vid_en_s0   <= 1'b0; vid_en_pix  <= 1'b0;
            mode_512_s0 <= 1'b0; mode_512_s1 <= 1'b0;
            depth_s0    <= 2'd0; depth_s1    <= 2'd0;
            blank_s0    <= 1'b0; blank_pix   <= 1'b0;
        end else begin
            vid_en_s0   <= vid_en;
            vid_en_pix  <= vid_en_s0;
            mode_512_s0 <= mode_512_25;
            mode_512_s1 <= mode_512_s0;
            depth_s0    <= rbv_depth;
            depth_s1    <= depth_s0;
            blank_s0    <= rbv_vid_blank;
            blank_pix   <= blank_s0;
        end
    end

    // -------------------------------------------------------------------------
    // 4. pix_clk VESA Timing Generator + 3-Stage Pipelined Pixel/CLUT Path
    //    640x480@60Hz:  H 640+16+96+48=800,   V 480+10+2+33=525
    //    1024x768@60Hz: H 1024+24+136+160=1344, V 768+3+6+29=806
    // -------------------------------------------------------------------------
    reg [10:0] hx = 11'd0;
    reg [9:0]  vy = 10'd0;
    reg        mode_512_lat = 1'b0;
    reg [1:0]  depth_lat    = 2'd0;

    wire [10:0] h_act    = mode_512_lat ? 11'd1024 : 11'd640;
    wire [10:0] h_sync_s = mode_512_lat ? 11'd1048 : 11'd656;
    wire [10:0] h_sync_e = mode_512_lat ? 11'd1184 : 11'd752;
    wire [10:0] h_tot    = mode_512_lat ? 11'd1344 : 11'd800;

    wire [9:0]  v_act    = mode_512_lat ? 10'd768  : 10'd480;
    wire [9:0]  v_sync_s = mode_512_lat ? 10'd771  : 10'd490;
    wire [9:0]  v_sync_e = mode_512_lat ? 10'd777  : 10'd492;
    wire [9:0]  v_tot    = mode_512_lat ? 10'd806  : 10'd525;

    // Prefetch handshake signals (pix_clk -> clk_25)
    reg [8:0] fetch_mac_y_pix = 9'd0;
    reg       fetch_half_pix  = 1'b0;
    reg       fetch_pend_pix  = 1'b0;
    reg       fetch_tog_pix   = 1'b0;
    reg       vblank_pix      = 1'b1;
    reg       odd_line_pix    = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            hx              <= 11'd0;
            vy              <= 10'd0;
            mode_512_lat    <= 1'b0;
            depth_lat       <= 2'd0;
            fetch_mac_y_pix <= 9'd0;
            fetch_half_pix  <= 1'b0;
            fetch_pend_pix  <= 1'b0;
            fetch_tog_pix   <= 1'b0;
            vblank_pix      <= 1'b1;
            odd_line_pix    <= 1'b0;
        end else begin
            vblank_pix   <= (vy >= v_act);
            odd_line_pix <= mode_512_lat && (vy < v_act) && vy[0];

            if (!vid_en_pix) begin
                hx              <= 11'd0;
                vy              <= mode_512_s1 ? 10'd771 : 10'd490;
                mode_512_lat    <= mode_512_s1;
                depth_lat       <= depth_s1;
                fetch_pend_pix  <= 1'b0;
            end else begin
                // Capture depth cleanly at VSYNC start
                if ((hx == 11'd0) && (vy == v_sync_s)) begin
                    depth_lat <= depth_s1;
                    if (mode_512_s1 != mode_512_lat) begin
                        mode_512_lat <= mode_512_s1;
                        vy           <= mode_512_s1 ? 10'd771 : 10'd490;
                    end
                end

                // Compute next Mac scanline prefetch on hx==0; odd lines in 512x384 skip DMA!
                if (hx == 11'd0) begin
                    if (vy == (v_tot - 10'd1)) begin
                        fetch_mac_y_pix <= 9'd0;
                        fetch_half_pix  <= 1'b0;
                        fetch_pend_pix  <= 1'b1;
                    end else if (!mode_512_lat && (vy < 10'd479)) begin
                        fetch_mac_y_pix <= vy[8:0] + 9'd1;
                        fetch_half_pix  <= ~vy[0];
                        fetch_pend_pix  <= 1'b1;
                    end else if (mode_512_lat && (vy < 10'd766) && (vy[0] == 1'b0)) begin
                        fetch_mac_y_pix <= vy[9:1] + 9'd1;
                        fetch_half_pix  <= ~vy[1];
                        fetch_pend_pix  <= 1'b1;
                    end else begin
                        fetch_pend_pix  <= 1'b0;
                    end
                end

                if ((hx == 11'd8) && fetch_pend_pix)
                    fetch_tog_pix <= ~fetch_tog_pix;

                if (hx + 11'd1 >= h_tot) begin
                    hx <= 11'd0;
                    if (vy + 10'd1 >= v_tot)
                        vy <= 10'd0;
                    else
                        vy <= vy + 10'd1;
                end else begin
                    hx <= hx + 11'd1;
                end
            end
        end
    end

    // Stage 0 combinational coordinate & line BRAM address decode
    wire [9:0] mac_x = mode_512_lat ? {1'b0, hx[9:1]} : hx[9:0];
    wire [8:0] mac_y = mode_512_lat ? vy[9:1] : vy[8:0];

    reg [7:0] s0_word_idx;
    reg [4:0] s0_sub_px;
    always @(*) begin
        case (depth_lat)
            2'd0: begin // 1 bpp: 32 px/word
                s0_word_idx = {3'd0, mac_x[9:5]};
                s0_sub_px   = mac_x[4:0];
            end
            2'd1: begin // 2 bpp: 16 px/word
                s0_word_idx = {2'd0, mac_x[9:4]};
                s0_sub_px   = {1'b0, mac_x[3:0]};
            end
            2'd2: begin // 4 bpp: 8 px/word
                s0_word_idx = {1'd0, mac_x[9:3]};
                s0_sub_px   = {2'd0, mac_x[2:0]};
            end
            default: begin // 8 bpp: 4 px/word
                s0_word_idx = mac_x[9:2];
                s0_sub_px   = {3'd0, mac_x[1:0]};
            end
        endcase
    end

    assign line_rd_half_pix = mac_y[0];
    assign line_rd_word_pix = s0_word_idx;

    wire s0_active = (hx < h_act) && (vy < v_act);
    wire s0_hsync  = !((hx >= h_sync_s) && (hx < h_sync_e));
    wire s0_vsync  = !((vy >= v_sync_s) && (vy < v_sync_e));

    // Stage 1: line_dout_pix valid
    reg       s1_active = 1'b0;
    reg       s1_hsync  = 1'b1;
    reg       s1_vsync  = 1'b1;
    reg       s1_blank  = 1'b0;
    reg       s1_vid_en = 1'b0;
    reg [1:0] s1_depth  = 2'd0;
    reg [4:0] s1_sub_px = 5'd0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s1_active <= 1'b0;
            s1_hsync  <= 1'b1;
            s1_vsync  <= 1'b1;
            s1_blank  <= 1'b0;
            s1_vid_en <= 1'b0;
            s1_depth  <= 2'd0;
            s1_sub_px <= 5'd0;
        end else begin
            s1_active <= s0_active;
            s1_hsync  <= s0_hsync;
            s1_vsync  <= s0_vsync;
            s1_blank  <= blank_pix;
            s1_vid_en <= vid_en_pix;
            s1_depth  <= depth_lat;
            s1_sub_px <= s0_sub_px;
        end
    end

    // Big-endian MSB-first byte and pixel extraction into Ariel CLUT index
    reg [1:0] s1_byte_sel;
    always @(*) begin
        case (s1_depth)
            2'd0:    s1_byte_sel = s1_sub_px[4:3];
            2'd1:    s1_byte_sel = s1_sub_px[3:2];
            2'd2:    s1_byte_sel = s1_sub_px[2:1];
            default: s1_byte_sel = s1_sub_px[1:0];
        endcase
    end

    reg [7:0] s1_byte;
    always @(*) begin
        case (s1_byte_sel)
            2'd0: s1_byte = line_dout_pix[31:24];
            2'd1: s1_byte = line_dout_pix[23:16];
            2'd2: s1_byte = line_dout_pix[15:8];
            2'd3: s1_byte = line_dout_pix[7:0];
        endcase
    end

    wire [2:0] s1_bit_idx  = ~s1_sub_px[2:0];
    wire [1:0] s1_pair_idx = ~s1_sub_px[1:0];
    reg  [1:0] s1_pair_val;
    always @(*) begin
        case (s1_pair_idx)
            2'd0: s1_pair_val = s1_byte[1:0];
            2'd1: s1_pair_val = s1_byte[3:2];
            2'd2: s1_pair_val = s1_byte[5:4];
            2'd3: s1_pair_val = s1_byte[7:6];
        endcase
    end

    wire [3:0] s1_nib_val = s1_sub_px[0] ? s1_byte[3:0] : s1_byte[7:4];

    reg [7:0] s1_clut_idx_comb;
    always @(*) begin
        case (s1_depth)
            2'd0:    s1_clut_idx_comb = {7'b1111111, s1_byte[s1_bit_idx]};
            2'd1:    s1_clut_idx_comb = {6'b111111, s1_pair_val};
            2'd2:    s1_clut_idx_comb = {4'b1111, s1_nib_val};
            default: s1_clut_idx_comb = s1_byte;
        endcase
    end

    // Stage 2: direct registered index into Ariel CLUT BRAM Port B
    reg [7:0] s2_clut_idx = 8'h00;
    reg       s2_active   = 1'b0;
    reg       s2_hsync    = 1'b1;
    reg       s2_vsync    = 1'b1;
    reg       s2_blank    = 1'b0;
    reg       s2_vid_en   = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s2_clut_idx <= 8'h00;
            s2_active   <= 1'b0;
            s2_hsync    <= 1'b1;
            s2_vsync    <= 1'b1;
            s2_blank    <= 1'b0;
            s2_vid_en   <= 1'b0;
        end else begin
            s2_clut_idx <= s1_clut_idx_comb;
            s2_active   <= s1_active;
            s2_hsync    <= s1_hsync;
            s2_vsync    <= s1_vsync;
            s2_blank    <= s1_blank;
            s2_vid_en   <= s1_vid_en;
        end
    end

    assign clut_rd_idx_pix = s2_clut_idx;

    // Stage 3: clut_dout_pix valid; Stage 4: registered IOB VGA outputs
    reg s3_active = 1'b0;
    reg s3_hsync  = 1'b1;
    reg s3_vsync  = 1'b1;
    reg s3_blank  = 1'b0;
    reg s3_vid_en = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s3_active   <= 1'b0;
            s3_hsync    <= 1'b1;
            s3_vsync    <= 1'b1;
            s3_blank    <= 1'b0;
            s3_vid_en   <= 1'b0;
            vga_r       <= 8'd0;
            vga_g       <= 8'd0;
            vga_b       <= 8'd0;
            vga_hsync   <= 1'b1;
            vga_vsync   <= 1'b1;
            vga_blank_n <= 1'b0;
        end else begin
            s3_active   <= s2_active;
            s3_hsync    <= s2_hsync;
            s3_vsync    <= s2_vsync;
            s3_blank    <= s2_blank;
            s3_vid_en   <= s2_vid_en;

            vga_hsync   <= s3_vid_en ? s3_hsync  : 1'b0;
            vga_vsync   <= s3_vid_en ? s3_vsync  : 1'b0;
            vga_blank_n <= s3_active && s3_vid_en;
            if (s3_active && s3_vid_en && !s3_blank) begin
                vga_r <= clut_dout_pix[23:16];
                vga_g <= clut_dout_pix[15:8];
                vga_b <= clut_dout_pix[7:0];
            end else begin
                vga_r <= 8'd0;
                vga_g <= 8'd0;
                vga_b <= 8'd0;
            end
        end
    end

    // -------------------------------------------------------------------------
    // 5. Status CDC Synchronizers (pix_clk -> clk_25) & Scanline DMA FSM (clk_25)
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg vblank_s0 = 1'b1, vblank_s1 = 1'b1;
    (* ASYNC_REG = "TRUE" *) reg odd_s0 = 1'b0, odd_s1 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg fetch_tog_s0 = 1'b0, fetch_tog_s1 = 1'b0;
    reg fetch_tog_s2 = 1'b0;

    assign vid_vblank_25    = vblank_s1;
    assign dbg_vid_odd_line = odd_s1;

    wire fetch_fire = fetch_tog_s1 ^ fetch_tog_s2;

    localparam [1:0]
        DMA_IDLE = 2'd0,
        DMA_REQ  = 2'd1,
        DMA_WAIT = 2'd2;

    reg [1:0]  dma_st          = DMA_IDLE;
    reg [8:0]  dma_total_words = 9'd0;
    reg [16:0] dma_cur_word    = 17'd0;
    reg [1:0]  dma_burst_cnt   = 2'd0;

    wire [13:0] base_1bpp_words = mode_512_25
        ? {1'b0, fetch_mac_y_pix, 4'd0}
        : ({1'b0, fetch_mac_y_pix, 4'd0} + {3'd0, fetch_mac_y_pix, 2'd0});
    wire [16:0] next_dma_start_word = {3'd0, base_1bpp_words} << rbv_depth;
    wire [8:0]  next_dma_word_cnt   = (mode_512_25 ? 9'd16 : 9'd20) << rbv_depth;

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            vblank_s0       <= 1'b1;
            vblank_s1       <= 1'b1;
            odd_s0          <= 1'b0;
            odd_s1          <= 1'b0;
            fetch_tog_s0    <= 1'b0;
            fetch_tog_s1    <= 1'b0;
            fetch_tog_s2    <= 1'b0;
            dma_st          <= DMA_IDLE;
            dma_req         <= 1'b0;
            dma_addr        <= 23'd0;
            dma_half        <= 1'b0;
            dma_widx        <= 8'd0;
            dma_total_words <= 9'd0;
            dma_cur_word    <= 17'd0;
            dma_burst_cnt   <= 2'd0;
        end else begin
            vblank_s0    <= vblank_pix;
            vblank_s1    <= vblank_s0;
            odd_s0       <= odd_line_pix;
            odd_s1       <= odd_s0;
            fetch_tog_s0 <= fetch_tog_pix;
            fetch_tog_s1 <= fetch_tog_s0;
            fetch_tog_s2 <= fetch_tog_s1;

            case (dma_st)
                DMA_IDLE: begin
                    dma_req <= 1'b0;
                    if (vid_en && fetch_fire) begin
                        dma_half        <= fetch_half_pix;
                        dma_widx        <= 8'd0;
                        dma_total_words <= next_dma_word_cnt;
                        dma_cur_word    <= next_dma_start_word;
                        dma_addr        <= {6'd0, next_dma_start_word};
                        dma_req         <= 1'b1;
                        dma_st          <= DMA_REQ;
                    end
                end

                DMA_REQ: begin
                    if (!vid_en) begin
                        dma_req <= 1'b0;
                        dma_st  <= DMA_IDLE;
                    end else if (dma_ready) begin
                        dma_req       <= 1'b0;
                        dma_burst_cnt <= 2'd0;
                        dma_st        <= DMA_WAIT;
                    end
                end

                DMA_WAIT: begin
                    if (dma_rvalid) begin
                        dma_widx <= dma_widx + 8'd1;
                        if (dma_burst_cnt == 2'd3) begin
                            if (!vid_en || ({1'b0, dma_widx} + 9'd1 >= dma_total_words)) begin
                                dma_st <= DMA_IDLE;
                            end else begin
                                dma_cur_word <= dma_cur_word + 17'd4;
                                dma_addr     <= {6'd0, dma_cur_word + 17'd4};
                                dma_req      <= 1'b1;
                                dma_st       <= DMA_REQ;
                            end
                        end else begin
                            dma_burst_cnt <= dma_burst_cnt + 2'd1;
                        end
                    end
                end

                default: dma_st <= DMA_IDLE;
            endcase
        end
    end

endmodule
