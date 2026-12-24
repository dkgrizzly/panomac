// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac RBV Slot $0 + Slot $C NuBus Video + Shared 256x24 CLUT + 2-BRAM Scanline Buffer
// Supports 640x480@60Hz (25.175 MHz), 512x384 doubled to 1024x768@60Hz (65.000 MHz),
// and 800x600@60Hz (40.000 MHz) in 1/2/4/8bpp CLUT and 16bpp RGB555 direct color,
// plus a 16x16 hardware cursor overlay and optional clk_50 pipelined DMA.
// Uses 3x RAMB16 total (2 scanline ping-pong halves + 1 shared CLUT).

`timescale 1ns / 1ps

module mac_rbv_video #(
    parameter integer VID_FAST_DMA = 0
) (
    input  wire        clk_25,
    input  wire        dma_clk,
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

    // Slot $C Video & Hardware Cursor AHB-Lite Interface (clk_25, offsets 0x0100..0x01FF)
    input  wire        sc_hsel,
    input  wire [1:0]  sc_htrans,
    input  wire        sc_hwrite,
    input  wire [7:2]  sc_haddr,
    input  wire [31:0] sc_hwdata,
    input  wire        sc_hready_in,
    output reg  [31:0] sc_hrdata,
    output wire        sc_hreadyout,
    output wire        sc_hresp,

    // Video Mode, RBV & Slot $C Control (clk_25)
    input  wire        vid_en,
    input  wire [2:0]  mon_sense,      // 3'b010 = 512x384 doubled; otherwise 640x480
    input  wire [1:0]  rbv_depth,      // 0=1bpp, 1=2bpp, 2=4bpp, 3=8bpp
    input  wire        rbv_vid_blank,  // RBV rMonP[6] software video blank/disable
    input  wire        sc_vid_en,      // 1 = Slot $C primary display (VRAM @ $01F0_0000)
    input  wire        sc_mode_800,    // 1 = 800x600@60Hz (when sc_vid_en=1), 0 = 640x480@60Hz
    input  wire        sc_mode_512,    // 1 = 512x384 doubled to 1024x768@60Hz (when sc_vid_en=1)
    output wire [2:0]  sc_depth_out,
    output wire        sc_vbl_irq,
    output wire        vid_vblank_25,
    output wire        dbg_vid_odd_line,

    // LPDDR Read-Only DMA Master (dma_clk domain: clk_50 if VID_FAST_DMA=1 else clk_25)
    output reg         dma_req,
    output wire        dma_we,
    output wire        dma_burst,
    output reg  [24:2] dma_addr,
    output reg  [6:0]  dma_words,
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

    localparam [1:0]
        VMODE_640 = 2'd0,
        VMODE_512 = 2'd1,
        VMODE_800 = 2'd2;

    assign dma_we       = 1'b0;
    assign dma_burst    = 1'b1;
    assign sc_hreadyout = 1'b1;
    assign sc_hresp     = 1'b0;

    // -------------------------------------------------------------------------
    // 1. Ariel 256x24 CLUT + Slot $C Video/Cursor AHB Registers (clk_25 domain)
    // -------------------------------------------------------------------------
    reg [7:0] clut_idx_reg = 8'h00;
    reg [1:0] clut_comp    = 2'd0;
    reg [7:0] clut_r_hold  = 8'h00;
    reg [7:0] clut_g_hold  = 8'h00;
    reg [7:0] ariel_ctrl   = 8'h00;

    wire [7:0] ariel_wbyte  = ariel_we_hi ? ariel_wdata[15:8] : ariel_wdata[7:0];
    wire       ariel_we     = ariel_valid && !ariel_ack && ariel_write && (ariel_we_hi || ariel_we_lo);
    wire       ariel_wr_lut = ariel_we && !sc_vid_en && (ariel_addr[3:2] == 2'd1) && (clut_comp == 2'd2);

    reg  [7:0] ariel_rd_byte;
    always @(*) begin
        case (ariel_addr[3:2])
            2'd0:    ariel_rd_byte = clut_idx_reg;
            2'd1:    ariel_rd_byte = 8'h00;
            2'd2:    ariel_rd_byte = ariel_ctrl;
            default: ariel_rd_byte = 8'h00;
        endcase
    end

    // Slot $C Video & Hardware Cursor Registers (clk_25)
    reg        sc_dph_act    = 1'b0;
    reg        sc_dph_wr     = 1'b0;
    reg [5:0]  sc_dph_addr   = 6'd0;

    reg [2:0]  sc_depth      = 3'd0;
    reg        sc_blank      = 1'b0;
    reg        sc_irq_en     = 1'b0;
    reg        sc_vbl_pend   = 1'b0;
    reg [7:0]  sc_clut_idx   = 8'd0;

    reg        cur_en        = 1'b0;
    reg signed [10:0] cur_x  = 11'sd0;
    reg signed [10:0] cur_y  = 11'sd0;
    reg [15:0] cur_data [0:15];
    reg [15:0] cur_mask [0:15];
    integer    ci;
    initial begin
        for (ci = 0; ci < 16; ci = ci + 1) begin
            cur_data[ci] = 16'd0;
            cur_mask[ci] = 16'd0;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg vblank_s0 = 1'b1, vblank_s1 = 1'b1;
    reg vblank_pix = 1'b1;
    reg vblank_s2  = 1'b1;
    (* ASYNC_REG = "TRUE" *) reg odd_s0 = 1'b0, odd_s1 = 1'b0;
    reg odd_line_pix = 1'b0;

    assign vid_vblank_25    = vblank_s1;
    assign dbg_vid_odd_line = odd_s1;
    assign sc_depth_out     = sc_depth;
    assign sc_vbl_irq       = sc_vid_en && sc_irq_en && sc_vbl_pend;

    wire sc_clut_wr = sc_dph_act && sc_dph_wr && sc_vid_en && (sc_dph_addr == 6'h03);

    always @(*) begin
        case (sc_haddr[7:2])
            6'h00:   sc_hrdata = {21'd0, sc_mode_512, sc_mode_800, sc_vid_en, 3'd0, sc_irq_en, sc_blank, sc_depth};
            6'h01:   sc_hrdata = {30'd0, vblank_s1, sc_vbl_pend};
            6'h02:   sc_hrdata = {24'd0, sc_clut_idx};
            6'h04:   sc_hrdata = {31'd0, cur_en};
            6'h05:   sc_hrdata = {5'd0, cur_y, 5'd0, cur_x};
            default: sc_hrdata = 32'd0;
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

            vblank_s0    <= 1'b1;
            vblank_s1    <= 1'b1;
            vblank_s2    <= 1'b1;
            odd_s0       <= 1'b0;
            odd_s1       <= 1'b0;

            sc_dph_act   <= 1'b0;
            sc_dph_wr    <= 1'b0;
            sc_dph_addr  <= 6'd0;
            sc_depth     <= 3'd0;
            sc_blank     <= 1'b0;
            sc_irq_en    <= 1'b0;
            sc_vbl_pend  <= 1'b0;
            sc_clut_idx  <= 8'd0;
            cur_en       <= 1'b0;
            cur_x        <= 11'sd0;
            cur_y        <= 11'sd0;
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

            vblank_s0 <= vblank_pix;
            vblank_s1 <= vblank_s0;
            vblank_s2 <= vblank_s1;
            odd_s0    <= odd_line_pix;
            odd_s1    <= odd_s0;

            if (sc_hready_in) begin
                sc_dph_act  <= sc_hsel && sc_htrans[1];
                sc_dph_wr   <= sc_hwrite;
                sc_dph_addr <= sc_haddr[7:2];
            end

            if (sc_dph_act && sc_dph_wr) begin
                case (sc_dph_addr)
                    6'h00: begin
                        sc_depth  <= (sc_hwdata[2:0] <= 3'd4) ? sc_hwdata[2:0] : 3'd4;
                        sc_blank  <= sc_hwdata[3];
                        sc_irq_en <= sc_hwdata[4];
                        if (!sc_hwdata[4])
                            sc_vbl_pend <= 1'b0;
                    end
                    6'h01: begin
                        if (sc_hwdata[0])
                            sc_vbl_pend <= 1'b0;
                    end
                    6'h02: sc_clut_idx <= sc_hwdata[7:0];
                    6'h03: begin
                        if (sc_vid_en)
                            sc_clut_idx <= sc_clut_idx + 8'd1;
                    end
                    6'h04: cur_en <= sc_hwdata[0];
                    6'h05: begin
                        cur_x <= sc_hwdata[10:0];
                        cur_y <= sc_hwdata[26:16];
                    end
                    default: begin
                        if (sc_dph_addr[5:3] == 3'b001) begin
                            cur_data[{sc_dph_addr[2:0], 1'b0}] <= sc_hwdata[31:16];
                            cur_data[{sc_dph_addr[2:0], 1'b1}] <= sc_hwdata[15:0];
                        end else if (sc_dph_addr[5:3] == 3'b010) begin
                            cur_mask[{sc_dph_addr[2:0], 1'b0}] <= sc_hwdata[31:16];
                            cur_mask[{sc_dph_addr[2:0], 1'b1}] <= sc_hwdata[15:0];
                        end
                    end
                endcase
            end

            if (vblank_s1 && !vblank_s2 && sc_vid_en && sc_irq_en &&
                !(sc_dph_act && sc_dph_wr && (sc_dph_addr == 6'h00) && !sc_hwdata[4]))
                sc_vbl_pend <= 1'b1;
        end
    end

    wire [31:0] clut_douta_unused;
    wire [31:0] clut_dout_pix;
    wire [7:0]  clut_rd_idx_pix;

    wire        clut_wea   = sc_vid_en ? sc_clut_wr : ariel_wr_lut;
    wire [7:0]  clut_addra = sc_vid_en ? sc_clut_idx : clut_idx_reg;
    wire [31:0] clut_dina  = sc_vid_en ? {8'd0, sc_hwdata[23:0]}
                                       : {8'd0, clut_r_hold, clut_g_hold, ariel_wbyte};

    dp_bram_512x32 u_clut_bram (
        .clka  (clk_25),
        .ena   (1'b1),
        .wea   (clut_wea),
        .addra ({1'b0, clut_addra}),
        .dina  (clut_dina),
        .douta (clut_douta_unused),
        .clkb  (pix_clk),
        .enb   (1'b1),
        .addrb ({1'b0, clut_rd_idx_pix}),
        .doutb (clut_dout_pix)
    );

    // -------------------------------------------------------------------------
    // 2. 2-BRAM Ping-Pong Scanline Buffer (2x RAMB16 = 2x 512 x 32-bit)
    //    Half 0 = u_line_bram0 (up to 512 words), Half 1 = u_line_bram1
    // -------------------------------------------------------------------------
    reg         dma_half = 1'b0;
    reg  [8:0]  dma_widx = 9'd0;
    wire [31:0] line_dout0_unused, line_dout1_unused;
    wire [31:0] line_dout0_pix, line_dout1_pix;
    wire        line_rd_half_pix;
    wire [8:0]  line_rd_word_pix;

    dp_bram_512x32 u_line_bram0 (
        .clka  (dma_clk),
        .ena   (1'b1),
        .wea   (dma_rvalid && !dma_half),
        .addra (dma_widx),
        .dina  (dma_rdata),
        .douta (line_dout0_unused),
        .clkb  (pix_clk),
        .enb   (1'b1),
        .addrb (line_rd_word_pix),
        .doutb (line_dout0_pix)
    );

    dp_bram_512x32 u_line_bram1 (
        .clka  (dma_clk),
        .ena   (1'b1),
        .wea   (dma_rvalid && dma_half),
        .addra (dma_widx),
        .dina  (dma_rdata),
        .douta (line_dout1_unused),
        .clkb  (pix_clk),
        .enb   (1'b1),
        .addrb (line_rd_word_pix),
        .doutb (line_dout1_pix)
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

    wire [1:0] vmode_25     = sc_vid_en ? (sc_mode_512 ? VMODE_512 : (sc_mode_800 ? VMODE_800 : VMODE_640))
                                        : ((mon_sense == 3'b010) ? VMODE_512 : VMODE_640);
    wire [2:0] eff_depth_25 = sc_vid_en ? sc_depth : {1'b0, rbv_depth};
    wire       eff_blank_25 = sc_vid_en ? sc_blank : rbv_vid_blank;

    (* ASYNC_REG = "TRUE" *) reg vid_en_s0 = 1'b0, vid_en_pix = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] vmode_s0 = 2'd0, vmode_s1 = 2'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] depth_s0 = 3'd0, depth_s1 = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg blank_s0 = 1'b0, blank_pix = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg sc_en_pix_s0 = 1'b0, sc_en_pix_s1 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg cur_en_s0 = 1'b0, cur_en_pix = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg signed [10:0] cur_x_s0 = 11'sd0, cur_x_pix = 11'sd0;
    (* ASYNC_REG = "TRUE" *) reg signed [10:0] cur_y_s0 = 11'sd0, cur_y_pix = 11'sd0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            vid_en_s0    <= 1'b0; vid_en_pix   <= 1'b0;
            vmode_s0     <= 2'd0; vmode_s1     <= 2'd0;
            depth_s0     <= 3'd0; depth_s1     <= 3'd0;
            blank_s0     <= 1'b0; blank_pix    <= 1'b0;
            sc_en_pix_s0 <= 1'b0; sc_en_pix_s1 <= 1'b0;
            cur_en_s0    <= 1'b0; cur_en_pix   <= 1'b0;
            cur_x_s0     <= 11'sd0; cur_x_pix  <= 11'sd0;
            cur_y_s0     <= 11'sd0; cur_y_pix  <= 11'sd0;
        end else begin
            vid_en_s0    <= vid_en;
            vid_en_pix   <= vid_en_s0;
            vmode_s0     <= vmode_25;
            vmode_s1     <= vmode_s0;
            depth_s0     <= eff_depth_25;
            depth_s1     <= depth_s0;
            blank_s0     <= eff_blank_25;
            blank_pix    <= blank_s0;
            sc_en_pix_s0 <= sc_vid_en;
            sc_en_pix_s1 <= sc_en_pix_s0;
            cur_en_s0    <= cur_en;
            cur_en_pix   <= cur_en_s0;
            cur_x_s0     <= cur_x;
            cur_x_pix    <= cur_x_s0;
            cur_y_s0     <= cur_y;
            cur_y_pix    <= cur_y_s0;
        end
    end

    // -------------------------------------------------------------------------
    // 4. pix_clk VESA Timing Generator + 4-Stage Pipelined Pixel/CLUT/Cursor Path
    //    VMODE_640 (640x480@60Hz):  H 640+16+96+48=800,    V 480+17+2+26=525 (-/-)
    //    VMODE_512 (1024x768@60Hz): H 1024+24+136+160=1344, V 768+3+6+29=806  (-/-)
    //    VMODE_800 (800x600@60Hz):  H 800+40+128+88=1056,   V 600+1+4+23=628  (+/+)
    // -------------------------------------------------------------------------
    reg [10:0] hx = 11'd0;
    reg [9:0]  vy = 10'd0;
    reg [1:0]  vmode_lat = VMODE_640;
    reg [2:0]  depth_lat = 3'd0;
    reg        sc_en_lat = 1'b0;

    wire [10:0] h_act    = (vmode_lat == VMODE_512) ? 11'd1024 :
                           (vmode_lat == VMODE_800) ? 11'd800  : 11'd640;
    wire [10:0] h_sync_s = (vmode_lat == VMODE_512) ? 11'd1048 :
                           (vmode_lat == VMODE_800) ? 11'd840  : 11'd656;
    wire [10:0] h_sync_e = (vmode_lat == VMODE_512) ? 11'd1184 :
                           (vmode_lat == VMODE_800) ? 11'd968  : 11'd752;
    wire [10:0] h_tot    = (vmode_lat == VMODE_512) ? 11'd1344 :
                           (vmode_lat == VMODE_800) ? 11'd1056 : 11'd800;

    wire [9:0]  v_act    = (vmode_lat == VMODE_512) ? 10'd768  :
                           (vmode_lat == VMODE_800) ? 10'd600  : 10'd480;
    wire [9:0]  v_sync_s = (vmode_lat == VMODE_512) ? 10'd771  :
                           (vmode_lat == VMODE_800) ? 10'd601  : 10'd497;
    wire [9:0]  v_sync_e = (vmode_lat == VMODE_512) ? 10'd777  :
                           (vmode_lat == VMODE_800) ? 10'd605  : 10'd499;
    wire [9:0]  v_tot    = (vmode_lat == VMODE_512) ? 10'd806  :
                           (vmode_lat == VMODE_800) ? 10'd628  : 10'd525;

    // Prefetch handshake signals (pix_clk -> dma_clk)
    reg [9:0] fetch_mac_y_pix = 10'd0;
    reg       fetch_half_pix  = 1'b0;
    reg       fetch_pend_pix  = 1'b0;
    reg       fetch_tog_pix   = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            hx              <= 11'd0;
            vy              <= 10'd0;
            vmode_lat       <= VMODE_640;
            depth_lat       <= 3'd0;
            sc_en_lat       <= 1'b0;
            fetch_mac_y_pix <= 10'd0;
            fetch_half_pix  <= 1'b0;
            fetch_pend_pix  <= 1'b0;
            fetch_tog_pix   <= 1'b0;
            vblank_pix      <= 1'b1;
            odd_line_pix    <= 1'b0;
        end else begin
            vblank_pix   <= (vy >= v_act);
            odd_line_pix <= (vmode_lat == VMODE_512) && (vy < v_act) && vy[0];

            if (!vid_en_pix) begin
                hx              <= 11'd0;
                vy              <= (vmode_s1 == VMODE_512) ? 10'd771 :
                                   (vmode_s1 == VMODE_800) ? 10'd601 : 10'd497;
                vmode_lat       <= vmode_s1;
                depth_lat       <= depth_s1;
                sc_en_lat       <= sc_en_pix_s1;
                fetch_pend_pix  <= 1'b0;
            end else begin
                // Capture depth & mode cleanly at VSYNC start
                if ((hx == 11'd0) && (vy == v_sync_s)) begin
                    depth_lat <= depth_s1;
                    sc_en_lat <= sc_en_pix_s1;
                    if (vmode_s1 != vmode_lat) begin
                        vmode_lat <= vmode_s1;
                        vy        <= (vmode_s1 == VMODE_512) ? 10'd771 :
                                     (vmode_s1 == VMODE_800) ? 10'd601 : 10'd497;
                    end
                end

                // Compute next Mac scanline prefetch on hx==0; odd lines in 512x384 skip DMA!
                if (hx == 11'd0) begin
                    if (vy + 10'd1 == v_tot) begin
                        fetch_mac_y_pix <= 10'd0;
                        fetch_half_pix  <= 1'b0;
                        fetch_pend_pix  <= 1'b1;
                    end else if ((vmode_lat != VMODE_512) && ((vy + 10'd1) < v_act)) begin
                        fetch_mac_y_pix <= vy + 10'd1;
                        fetch_half_pix  <= ~vy[0];
                        fetch_pend_pix  <= 1'b1;
                    end else if ((vmode_lat == VMODE_512) && (vy < 10'd766) && (vy[0] == 1'b0)) begin
                        fetch_mac_y_pix <= {1'b0, vy[9:1] + 9'd1};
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
    wire [9:0] mac_x = (vmode_lat == VMODE_512) ? {1'b0, hx[9:1]} : hx[9:0];
    wire [9:0] mac_y = (vmode_lat == VMODE_512) ? {1'b0, vy[9:1]} : vy[9:0];

    reg [8:0] s0_word_idx;
    reg [4:0] s0_sub_px;
    always @(*) begin
        case (depth_lat)
            3'd0: begin // 1 bpp: 32 px/word
                s0_word_idx = {4'd0, mac_x[9:5]};
                s0_sub_px   = mac_x[4:0];
            end
            3'd1: begin // 2 bpp: 16 px/word
                s0_word_idx = {3'd0, mac_x[9:4]};
                s0_sub_px   = {1'b0, mac_x[3:0]};
            end
            3'd2: begin // 4 bpp: 8 px/word
                s0_word_idx = {2'd0, mac_x[9:3]};
                s0_sub_px   = {2'd0, mac_x[2:0]};
            end
            3'd3: begin // 8 bpp: 4 px/word
                s0_word_idx = {1'b0, mac_x[9:2]};
                s0_sub_px   = {3'd0, mac_x[1:0]};
            end
            default: begin // 16 bpp RGB555: 2 px/word
                s0_word_idx = mac_x[9:1];
                s0_sub_px   = {4'd0, mac_x[0]};
            end
        endcase
    end

    assign line_rd_half_pix = mac_y[0];
    assign line_rd_word_pix = s0_word_idx;

    wire sync_pos  = (vmode_lat == VMODE_800);
    wire in_hs     = (hx >= h_sync_s) && (hx < h_sync_e);
    wire in_vs     = (vy >= v_sync_s) && (vy < v_sync_e);
    wire s0_active = (hx < h_act) && (vy < v_act);
    wire s0_hsync  = sync_pos ? in_hs : !in_hs;
    wire s0_vsync  = sync_pos ? in_vs : !in_vs;

    // Stage 1: line_dout_pix valid
    reg       s1_active  = 1'b0;
    reg       s1_hsync   = 1'b1;
    reg       s1_vsync   = 1'b1;
    reg       s1_blank   = 1'b0;
    reg       s1_vid_en  = 1'b0;
    reg       s1_sc_en   = 1'b0;
    reg       s1_rd_half = 1'b0;
    reg [2:0] s1_depth   = 3'd0;
    reg [4:0] s1_sub_px  = 5'd0;
    reg [9:0] s1_mac_x   = 10'd0;
    reg [9:0] s1_mac_y   = 10'd0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s1_active  <= 1'b0;
            s1_hsync   <= 1'b1;
            s1_vsync   <= 1'b1;
            s1_blank   <= 1'b0;
            s1_vid_en  <= 1'b0;
            s1_sc_en   <= 1'b0;
            s1_rd_half <= 1'b0;
            s1_depth   <= 3'd0;
            s1_sub_px  <= 5'd0;
            s1_mac_x   <= 10'd0;
            s1_mac_y   <= 10'd0;
        end else begin
            s1_active  <= s0_active;
            s1_hsync   <= s0_hsync;
            s1_vsync   <= s0_vsync;
            s1_blank   <= blank_pix;
            s1_vid_en  <= vid_en_pix;
            s1_sc_en   <= sc_en_lat;
            s1_rd_half <= line_rd_half_pix;
            s1_depth   <= depth_lat;
            s1_sub_px  <= s0_sub_px;
            s1_mac_x   <= mac_x;
            s1_mac_y   <= mac_y;
        end
    end

    wire [31:0] line_dout_pix = s1_rd_half ? line_dout1_pix : line_dout0_pix;

    // Big-endian MSB-first byte and pixel extraction into CLUT index or RGB555
    reg [1:0] s1_byte_sel;
    always @(*) begin
        case (s1_depth[1:0])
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

    // RBV/Ariel top-aligns 1/2/4bpp entries at 254..255 / 252..255 / 240..255;
    // Slot $C NuBus card uses standard 0-based indices 0..1 / 0..3 / 0..15.
    reg [7:0] s1_clut_idx_comb;
    always @(*) begin
        case (s1_depth)
            3'd0:    s1_clut_idx_comb = {(s1_sc_en ? 7'b0000000 : 7'b1111111), s1_byte[s1_bit_idx]};
            3'd1:    s1_clut_idx_comb = {(s1_sc_en ? 6'b000000  : 6'b111111),  s1_pair_val};
            3'd2:    s1_clut_idx_comb = {(s1_sc_en ? 4'b0000    : 4'b1111),    s1_nib_val};
            default: s1_clut_idx_comb = s1_byte;
        endcase
    end

    wire [15:0] s1_px16 = s1_sub_px[0] ? line_dout_pix[15:0] : line_dout_pix[31:16];
    wire [23:0] s1_rgb555_comb = {
        s1_px16[14:10], s1_px16[14:12],
        s1_px16[9:5],   s1_px16[9:7],
        s1_px16[4:0],   s1_px16[4:2]
    };

    // Hardware 16x16 Cursor Overlay Match (Stage 1 -> Stage 2)
    wire signed [11:0] s1_dx = $signed({2'b00, s1_mac_x}) - $signed({cur_x_pix[10], cur_x_pix});
    wire signed [11:0] s1_dy = $signed({2'b00, s1_mac_y}) - $signed({cur_y_pix[10], cur_y_pix});
    wire        s1_cur_hit_comb = cur_en_pix &&
                                  (s1_dx >= 12'sd0) && (s1_dx < 12'sd16) &&
                                  (s1_dy >= 12'sd0) && (s1_dy < 12'sd16);
    wire [3:0]  s1_cur_col_inv  = ~s1_dx[3:0];
    wire [15:0] s1_cur_d_row    = cur_data[s1_dy[3:0]];
    wire [15:0] s1_cur_m_row    = cur_mask[s1_dy[3:0]];
    wire        s1_cur_d_comb   = s1_cur_d_row[s1_cur_col_inv];
    wire        s1_cur_m_comb   = s1_cur_m_row[s1_cur_col_inv];

    // Stage 2: direct registered index into CLUT BRAM Port B + RGB555 & Cursor pipe
    reg [7:0]  s2_clut_idx = 8'h00;
    reg [23:0] s2_rgb555   = 24'd0;
    reg        s2_is16     = 1'b0;
    reg        s2_cur_hit  = 1'b0;
    reg        s2_cur_d    = 1'b0;
    reg        s2_cur_m    = 1'b0;
    reg        s2_active   = 1'b0;
    reg        s2_hsync    = 1'b1;
    reg        s2_vsync    = 1'b1;
    reg        s2_blank    = 1'b0;
    reg        s2_vid_en   = 1'b0;

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s2_clut_idx <= 8'h00;
            s2_rgb555   <= 24'd0;
            s2_is16     <= 1'b0;
            s2_cur_hit  <= 1'b0;
            s2_cur_d    <= 1'b0;
            s2_cur_m    <= 1'b0;
            s2_active   <= 1'b0;
            s2_hsync    <= 1'b1;
            s2_vsync    <= 1'b1;
            s2_blank    <= 1'b0;
            s2_vid_en   <= 1'b0;
        end else begin
            s2_clut_idx <= s1_clut_idx_comb;
            s2_rgb555   <= s1_rgb555_comb;
            s2_is16     <= (s1_depth == 3'd4);
            s2_cur_hit  <= s1_cur_hit_comb;
            s2_cur_d    <= s1_cur_d_comb;
            s2_cur_m    <= s1_cur_m_comb;
            s2_active   <= s1_active;
            s2_hsync    <= s1_hsync;
            s2_vsync    <= s1_vsync;
            s2_blank    <= s1_blank;
            s2_vid_en   <= s1_vid_en;
        end
    end

    assign clut_rd_idx_pix = s2_clut_idx;

    // Stage 3: clut_dout_pix valid; Stage 4: registered IOB VGA outputs
    reg [23:0] s3_rgb555  = 24'd0;
    reg        s3_is16    = 1'b0;
    reg        s3_cur_hit = 1'b0;
    reg        s3_cur_d   = 1'b0;
    reg        s3_cur_m   = 1'b0;
    reg        s3_active  = 1'b0;
    reg        s3_hsync   = 1'b1;
    reg        s3_vsync   = 1'b1;
    reg        s3_blank   = 1'b0;
    reg        s3_vid_en  = 1'b0;

    wire [23:0] s3_base_rgb = s3_is16 ? s3_rgb555 : clut_dout_pix[23:0];
    wire [23:0] s3_final_rgb = !s3_cur_hit ? s3_base_rgb :
                               (s3_cur_m ? (s3_cur_d ? 24'h000000 : 24'hFFFFFF) :
                                           (s3_cur_d ? ~s3_base_rgb : s3_base_rgb));

    always @(posedge pix_clk or negedge rst_pix_n) begin
        if (!rst_pix_n) begin
            s3_rgb555   <= 24'd0;
            s3_is16     <= 1'b0;
            s3_cur_hit  <= 1'b0;
            s3_cur_d    <= 1'b0;
            s3_cur_m    <= 1'b0;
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
            s3_rgb555   <= s2_rgb555;
            s3_is16     <= s2_is16;
            s3_cur_hit  <= s2_cur_hit;
            s3_cur_d    <= s2_cur_d;
            s3_cur_m    <= s2_cur_m;
            s3_active   <= s2_active;
            s3_hsync    <= s2_hsync;
            s3_vsync    <= s2_vsync;
            s3_blank    <= s2_blank;
            s3_vid_en   <= s2_vid_en;

            vga_hsync   <= s3_vid_en ? s3_hsync  : 1'b0;
            vga_vsync   <= s3_vid_en ? s3_vsync  : 1'b0;
            vga_blank_n <= s3_active && s3_vid_en;
            if (s3_active && s3_vid_en && !s3_blank) begin
                vga_r <= s3_final_rgb[23:16];
                vga_g <= s3_final_rgb[15:8];
                vga_b <= s3_final_rgb[7:0];
            end else begin
                vga_r <= 8'd0;
                vga_g <= 8'd0;
                vga_b <= 8'd0;
            end
        end
    end

    // -------------------------------------------------------------------------
    // 5. Scanline DMA FSM (dma_clk domain: clk_50 if VID_FAST_DMA=1 else clk_25)
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg rst_dma_s0 = 1'b0, rst_dma_s1 = 1'b0;
    always @(posedge dma_clk or negedge rst_n) begin
        if (!rst_n) begin
            rst_dma_s0 <= 1'b0;
            rst_dma_s1 <= 1'b0;
        end else begin
            rst_dma_s0 <= 1'b1;
            rst_dma_s1 <= rst_dma_s0;
        end
    end
    wire rst_dma_n = (VID_FAST_DMA != 0) ? rst_dma_s1 : rst_n;

    (* ASYNC_REG = "TRUE" *) reg vid_en_d0 = 1'b0, vid_en_dma = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg [1:0] vmode_d0 = 2'd0, vmode_dma = 2'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] depth_d0 = 3'd0, depth_dma = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg sc_en_d0 = 1'b0, sc_en_dma = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg fetch_tog_d0 = 1'b0, fetch_tog_d1 = 1'b0;
    reg fetch_tog_d2 = 1'b0;

    wire fetch_fire = fetch_tog_d1 ^ fetch_tog_d2;

    localparam [1:0]
        DMA_IDLE = 2'd0,
        DMA_REQ  = 2'd1,
        DMA_WAIT = 2'd2;

    reg [1:0]  dma_st            = DMA_IDLE;
    reg [22:0] dma_row_base_word = 23'd0;
    reg [22:0] dma_cur_word      = 23'd0;
    reg [8:0]  dma_rem_words     = 9'd0;
    reg [6:0]  dma_chunk_rem     = 7'd0;

    wire [8:0] stride_words =
        (vmode_dma == VMODE_512) ? (
            (depth_dma == 3'd0) ? 9'd16 :
            (depth_dma == 3'd1) ? 9'd32 :
            (depth_dma == 3'd2) ? 9'd64 :
            (depth_dma == 3'd3) ? 9'd128 : 9'd256
        ) : (vmode_dma == VMODE_800) ? (
            (depth_dma == 3'd0) ? 9'd28 :
            (depth_dma == 3'd1) ? 9'd52 :
            (depth_dma == 3'd2) ? 9'd100 :
            (depth_dma == 3'd3) ? 9'd200 : 9'd400
        ) : (
            (depth_dma == 3'd0) ? 9'd20 :
            (depth_dma == 3'd1) ? 9'd40 :
            (depth_dma == 3'd2) ? 9'd80 :
            (depth_dma == 3'd3) ? 9'd160 : 9'd320
        );

    wire [22:0] fb_base_word = sc_en_dma ? 23'h7C_0000 : 23'd0;
    wire [22:0] next_line_base = (fetch_mac_y_pix == 10'd0)
        ? fb_base_word
        : (dma_row_base_word + {14'd0, stride_words});

    function [6:0] calc_burst_words;
        input [8:0] cur_col;
        input [8:0] rem_w;
        reg   [9:0] row_room;
        reg   [8:0] max_blk;
        begin
            if (VID_FAST_DMA == 0) begin
                calc_burst_words = 7'd4;
            end else begin
                row_room = 10'd512 - {1'b0, cur_col};
                max_blk  = (row_room >= 10'd32) ? 9'd32 : row_room[8:0];
                calc_burst_words = (rem_w < max_blk) ? rem_w[6:0] : max_blk[6:0];
            end
        end
    endfunction

    wire [6:0] init_chunk_words = calc_burst_words(next_line_base[8:0], stride_words);
    wire [22:0] next_cur_word   = dma_cur_word + {16'd0, dma_words};
    wire [8:0]  next_rem_words  = dma_rem_words - {2'd0, dma_words};
    wire [6:0]  cont_chunk_words = calc_burst_words(next_cur_word[8:0], next_rem_words);

    always @(posedge dma_clk or negedge rst_dma_n) begin
        if (!rst_dma_n) begin
            vid_en_d0         <= 1'b0; vid_en_dma <= 1'b0;
            vmode_d0          <= 2'd0; vmode_dma  <= 2'd0;
            depth_d0          <= 3'd0; depth_dma  <= 3'd0;
            sc_en_d0          <= 1'b0; sc_en_dma  <= 1'b0;
            fetch_tog_d0      <= 1'b0;
            fetch_tog_d1      <= 1'b0;
            fetch_tog_d2      <= 1'b0;
            dma_st            <= DMA_IDLE;
            dma_req           <= 1'b0;
            dma_addr          <= 23'd0;
            dma_words         <= 7'd4;
            dma_half          <= 1'b0;
            dma_widx          <= 9'd0;
            dma_row_base_word <= 23'd0;
            dma_cur_word      <= 23'd0;
            dma_rem_words     <= 9'd0;
            dma_chunk_rem     <= 7'd0;
        end else begin
            vid_en_d0    <= vid_en;
            vid_en_dma   <= vid_en_d0;
            vmode_d0     <= vmode_25;
            vmode_dma    <= vmode_d0;
            depth_d0     <= eff_depth_25;
            depth_dma    <= depth_d0;
            sc_en_d0     <= sc_vid_en;
            sc_en_dma    <= sc_en_d0;
            fetch_tog_d0 <= fetch_tog_pix;
            fetch_tog_d1 <= fetch_tog_d0;
            fetch_tog_d2 <= fetch_tog_d1;

            case (dma_st)
                DMA_IDLE: begin
                    dma_req <= 1'b0;
                    if (vid_en_dma && fetch_fire) begin
                        dma_half          <= fetch_half_pix;
                        dma_widx          <= 9'd0;
                        dma_row_base_word <= next_line_base;
                        dma_cur_word      <= next_line_base;
                        dma_rem_words     <= stride_words;
                        dma_addr          <= next_line_base;
                        dma_words         <= init_chunk_words;
                        dma_req           <= 1'b1;
                        dma_st            <= DMA_REQ;
                    end
                end

                DMA_REQ: begin
                    if (!vid_en_dma) begin
                        dma_req <= 1'b0;
                        dma_st  <= DMA_IDLE;
                    end else if (dma_ready) begin
                        dma_req       <= 1'b0;
                        dma_chunk_rem <= dma_words;
                        dma_st        <= DMA_WAIT;
                    end
                end

                DMA_WAIT: begin
                    if (dma_rvalid) begin
                        dma_widx      <= dma_widx + 9'd1;
                        dma_chunk_rem <= dma_chunk_rem - 7'd1;
                        if (dma_chunk_rem == 7'd1) begin
                            if (!vid_en_dma || (dma_rem_words <= {2'd0, dma_words})) begin
                                dma_st <= DMA_IDLE;
                            end else begin
                                dma_cur_word  <= next_cur_word;
                                dma_rem_words <= next_rem_words;
                                dma_addr      <= next_cur_word;
                                dma_words     <= cont_chunk_words;
                                dma_req       <= 1'b1;
                                dma_st        <= DMA_REQ;
                            end
                        end
                    end
                end

                default: dma_st <= DMA_IDLE;
            endcase
        end
    end

endmodule
