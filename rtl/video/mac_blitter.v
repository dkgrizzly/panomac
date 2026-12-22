// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Hardware 2D QuickDraw Blitter (NuBus Slot $C)
// - Supports 1/2/4/8-bpp OP_FILL (solid & 8x8 pattern), OP_BLIT (bit-shifted
//   arbitrary alignment, overlap-safe per-row BRAM buffer), and OP_EXPAND
//   (1-bpp bitmap/glyph expand with foreground/background color or transparency).
// - Uses a single synchronous 512x32 BRAM (1 RAMB16) for row staging.
// - Coherent with mac_l1_cache via WCB drain and per-burst tag snoop invalidation.

`timescale 1ns / 1ps

module mac_blitter (
    input  wire        clk,
    input  wire        rst_n,

    // 32-bit AHB-Lite Slave (Slot $C MMIO)
    input  wire        hsel,
    input  wire [1:0]  htrans,
    input  wire        hwrite,
    input  wire [31:0] haddr,
    input  wire [31:0] hwdata,
    input  wire        hready_in,
    output reg  [31:0] hrdata,
    output wire        hreadyout,
    output wire        hresp,

    // SoC Configuration Readback
    input  wire [4:0]  vram_32k,
    input  wire        mmu_active,
    input  wire        mmu_32bit,
    input  wire [1:0]  rbv_depth,

    // mac_l1_cache Coherence Hooks
    output wire        wcb_drain_req,
    input  wire        wcb_busy,
    output reg         inv_valid,
    output reg  [9:0]  inv_index,
    input  wire        inv_busy,

    // LPDDR BL=4 Burst DMA Master (clk_25)
    output reg         dma_req,
    output reg         dma_we,
    output wire        dma_burst,
    output reg  [24:2] dma_addr,
    output reg  [31:0] dma_wdata0,
    output reg  [31:0] dma_wdata1,
    output reg  [31:0] dma_wdata2,
    output reg  [31:0] dma_wdata3,
    output reg  [3:0]  dma_wstrb0,
    output reg  [3:0]  dma_wstrb1,
    output reg  [3:0]  dma_wstrb2,
    output reg  [3:0]  dma_wstrb3,
    input  wire [31:0] dma_rdata,
    input  wire        dma_rvalid,
    input  wire        dma_ready
);

    localparam [1:0]
        OP_FILL   = 2'd0,
        OP_BLIT   = 2'd1,
        OP_EXPAND = 2'd2;

    localparam [1:0]
        ROP_COPY = 2'd0,
        ROP_OR   = 2'd1,
        ROP_XOR  = 2'd2,
        ROP_BIC  = 2'd3;

    localparam [3:0]
        ST_IDLE        = 4'd0,
        ST_DRAIN_WCB   = 4'd1,
        ST_ROW_INIT    = 4'd2,
        ST_SRC_RD_REQ  = 4'd3,
        ST_SRC_RD_FILL = 4'd4,
        ST_WIN_INIT0   = 4'd5,
        ST_WIN_INIT1   = 4'd6,
        ST_WIN_INIT2   = 4'd7,
        ST_BURST_PREP  = 4'd8,
        ST_LANE_COMP   = 4'd9,
        ST_LANE_FETCH  = 4'd10,
        ST_BURST_DECIDE= 4'd11,
        ST_DST_RD_REQ  = 4'd12,
        ST_DST_RD_WAIT = 4'd13,
        ST_DST_WR_REQ  = 4'd14,
        ST_DST_WR_WAIT = 4'd15;

    // 1x RAMB16 single-port synchronous row staging buffer (up to 512 x 32-bit words)
    (* ram_style = "block" *) reg [31:0] src_buf [0:511];
    reg [31:0] src_buf_q = 32'd0;

    // Control / Command Registers
    reg [24:2] reg_dst_addr   = 23'd0;
    reg [24:2] reg_src_addr   = 23'd0;
    reg [15:2] reg_dst_stride = 14'd0;
    reg [15:2] reg_src_stride = 14'd0;
    reg [10:0] reg_rows       = 11'd0;
    reg [9:0]  reg_dst_words  = 10'd0;
    reg [9:0]  reg_src_words  = 10'd0;
    reg [4:0]  reg_sh_amt     = 5'd0;
    reg        reg_preload_2  = 1'b0;
    reg [4:0]  reg_dst_pix_off= 5'd0;
    reg [31:0] reg_first_mask = 32'hFFFF_FFFF;
    reg [31:0] reg_last_mask  = 32'hFFFF_FFFF;
    reg [31:0] reg_fg_color   = 32'hFFFF_FFFF;
    reg [31:0] reg_bg_color   = 32'h0000_0000;
    reg [31:0] reg_pat_lo     = 32'd0;
    reg [31:0] reg_pat_hi     = 32'd0;

    reg [1:0]  cmd_op         = 2'd0;
    reg [1:0]  cmd_rop        = 2'd0;
    reg        cmd_invert     = 1'b0;
    reg        cmd_dir_up     = 1'b0;
    reg [1:0]  cmd_depth      = 2'd0;
    reg        cmd_trans_bg   = 1'b0;
    reg        cmd_pat_solid  = 1'b0;
    reg [2:0]  cmd_pat_y0     = 3'd0;

    // AHB-Lite Slave Data Phase Tracking
    reg        dph_active = 1'b0;
    reg        dph_write  = 1'b0;
    reg [3:0]  dph_addr   = 4'd0;

    // Blitter FSM & Row/Burst Working State
    reg [3:0]  state          = ST_IDLE;
    reg [24:2] cur_dst_addr   = 23'd0;
    reg [24:2] cur_src_addr   = 23'd0;
    reg [24:4] cur_dst_line   = 21'd0;
    reg [24:4] src_line       = 21'd0;
    reg [10:0] rows_rem       = 11'd0;
    reg [2:0]  cur_pat_y      = 3'd0;
    reg [9:0]  dst_widx       = 10'd0;
    reg [9:0]  dst_w_rem      = 10'd0;
    reg [9:0]  src_widx       = 10'd0;
    reg [1:0]  src_skip_lanes = 2'd0;
    reg [9:0]  src_rd_idx     = 10'd0;
    reg        burst_first    = 1'b0;
    reg [1:0]  lane           = 2'd0;
    reg [1:0]  r_lane         = 2'd0;

    // Shifter & Expand State
    reg [31:0] win_hi         = 32'd0;
    reg [31:0] win_lo         = 32'd0;
    reg signed [6:0] exp_bpos = 7'sd0;
    reg [1:0]  init_step      = 2'd0;

    // Burst Assembly & RMW Buffers (4 x 32-bit words)
    reg [31:0] b_src  [0:3];
    reg [31:0] b_mask [0:3];
    reg [31:0] old_w  [0:3];
    reg        b_need_rmw     = 1'b0;
    reg        b_any_active   = 1'b0;

    wire busy = (state != ST_IDLE) || inv_valid || inv_busy;
    assign hreadyout     = 1'b1;
    assign hresp         = 1'b0;
    assign dma_burst     = 1'b1;
    assign wcb_drain_req = (state == ST_DRAIN_WCB);

    wire [31:0] status_word = {
        11'd0,
        rbv_depth,
        mmu_32bit,
        mmu_active,
        vram_32k,
        4'd0,
        4'd1,
        3'd0,
        busy
    };

    // Single-port BRAM address & write mux
    wire       src_buf_we    = (state == ST_SRC_RD_FILL) && dma_rvalid &&
                               (r_lane >= src_skip_lanes) && (src_widx < reg_src_words);
    wire [8:0] src_buf_raddr =
        (state == ST_WIN_INIT0)  ? 9'd0 :
        (state == ST_WIN_INIT1)  ? 9'd1 :
        (state == ST_WIN_INIT2)  ? src_rd_idx[8:0] :
                                   src_rd_idx[8:0];
    wire [8:0] src_buf_addr  = src_buf_we ? src_widx[8:0] : src_buf_raddr;

    always @(posedge clk) begin
        if (src_buf_we)
            src_buf[src_buf_addr] <= dma_rdata;
        src_buf_q <= src_buf[src_buf_addr];
    end

    // Pattern byte selection for OP_FILL
    reg [7:0] pat_byte_sel;
    always @(*) begin
        if (cmd_pat_solid) begin
            pat_byte_sel = 8'hFF;
        end else begin
            case (cur_pat_y)
                3'd0: pat_byte_sel = reg_pat_lo[31:24];
                3'd1: pat_byte_sel = reg_pat_lo[23:16];
                3'd2: pat_byte_sel = reg_pat_lo[15:8];
                3'd3: pat_byte_sel = reg_pat_lo[7:0];
                3'd4: pat_byte_sel = reg_pat_hi[31:24];
                3'd5: pat_byte_sel = reg_pat_hi[23:16];
                3'd6: pat_byte_sel = reg_pat_hi[15:8];
                default: pat_byte_sel = reg_pat_hi[7:0];
            endcase
        end
    end

    // Unified 64->32 Funnel Shifter
    wire [63:0] win64 = {win_hi, win_lo};
    reg  [4:0]  funnel_rsh;
    reg         funnel_pick_hi;
    always @(*) begin
        if (cmd_op == OP_BLIT) begin
            funnel_rsh     = reg_sh_amt;
            funnel_pick_hi = 1'b0;
        end else begin
            if (exp_bpos < 7'sd0) begin
                funnel_rsh     = -exp_bpos[4:0];
                funnel_pick_hi = 1'b0;
            end else if (exp_bpos == 7'sd0) begin
                funnel_rsh     = 5'd0;
                funnel_pick_hi = 1'b1;
            end else begin
                funnel_rsh     = 5'd0 - exp_bpos[4:0]; // 32 - exp_bpos mod 32
                funnel_pick_hi = 1'b0;
            end
        end
    end

    wire [63:0] win64_shifted = win64 >> funnel_rsh;
    wire [31:0] funnel_out = (funnel_rsh == 5'd0) ? (funnel_pick_hi ? win_hi : win_lo) : win64_shifted[31:0];

    // Bit-to-Pixel Expansion Helper (shares logic between OP_FILL and OP_EXPAND)
    function [31:0] expand_bits;
        input [31:0] bits32;
        input [1:0]  depth;
        integer j;
        begin
            expand_bits = 32'd0;
            case (depth)
                2'd0: expand_bits = bits32;
                2'd1: begin
                    for (j = 0; j < 16; j = j + 1)
                        expand_bits[j*2 +: 2] = {2{bits32[16 + j]}};
                end
                2'd2: begin
                    for (j = 0; j < 8; j = j + 1)
                        expand_bits[j*4 +: 4] = {4{bits32[24 + j]}};
                end
                default: begin
                    for (j = 0; j < 4; j = j + 1)
                        expand_bits[j*8 +: 8] = {8{bits32[28 + j]}};
                end
            endcase
        end
    endfunction

    function is_byte_clean;
        input [31:0] m;
        begin
            is_byte_clean =
                ((m[31:24] == 8'hFF) || (m[31:24] == 8'h00)) &&
                ((m[23:16] == 8'hFF) || (m[23:16] == 8'h00)) &&
                ((m[15:8]  == 8'hFF) || (m[15:8]  == 8'h00)) &&
                ((m[7:0]   == 8'hFF) || (m[7:0]   == 8'h00));
        end
    endfunction

    function [31:0] combine_rop;
        input [31:0] old_val;
        input [31:0] src_val;
        input [31:0] mask_val;
        input [1:0]  rop_sel;
        reg   [31:0] rop_out;
        begin
            case (rop_sel)
                ROP_COPY: rop_out = src_val;
                ROP_OR:   rop_out = old_val | src_val;
                ROP_XOR:  rop_out = old_val ^ src_val;
                default:  rop_out = old_val & ~src_val;
            endcase
            combine_rop = (old_val & ~mask_val) | (rop_out & mask_val);
        end
    endfunction

    // Lane Computation Combinational Signals
    wire [3:0]  pat_nib8        = lane[0] ? pat_byte_sel[3:0] : pat_byte_sel[7:4];
    wire [31:0] fill_pat_bits32 = (cmd_depth == 2'd0) ? {4{pat_byte_sel}} :
                                  (cmd_depth == 2'd1) ? {{2{pat_byte_sel}}, 16'd0} :
                                  (cmd_depth == 2'd2) ? {pat_byte_sel, 24'd0} :
                                  {pat_nib8, 28'd0};

    wire [31:0] cur_fg_mask   = (cmd_op == OP_FILL) ? expand_bits(fill_pat_bits32, cmd_depth) :
                                                      expand_bits(funnel_out, cmd_depth);
    wire [31:0] fg_eff_mask   = cmd_invert ? ~cur_fg_mask : cur_fg_mask;
    wire [31:0] edge_mask_w   = (dst_widx == 10'd0) ? reg_first_mask :
                                (dst_w_rem == 10'd1) ? reg_last_mask :
                                32'hFFFF_FFFF;
    wire        use_trans_fg  = (cmd_op != OP_BLIT) && cmd_trans_bg;
    wire [31:0] eff_mask_w    = use_trans_fg ? (edge_mask_w & fg_eff_mask) : edge_mask_w;
    wire [31:0] raw_src_w     = (cmd_op == OP_BLIT) ? (cmd_invert ? ~funnel_out : funnel_out) :
                                use_trans_fg        ? reg_fg_color :
                                ((reg_fg_color & fg_eff_mask) | (reg_bg_color & ~fg_eff_mask));
    wire        lane_active_w = (!burst_first || (lane >= cur_dst_addr[3:2])) && (dst_w_rem != 10'd0);
    wire        write_only_w  = (cmd_rop == ROP_COPY) || use_trans_fg;
    wire [1:0]  eff_rop_w     = use_trans_fg ? ROP_COPY : cmd_rop;
    wire        lane_rmw_w    = lane_active_w && (|eff_mask_w) && !(write_only_w && is_byte_clean(eff_mask_w));

    wire [5:0]  pix_per_word  = (cmd_depth == 2'd0) ? 6'd32 :
                                (cmd_depth == 2'd1) ? 6'd16 :
                                (cmd_depth == 2'd2) ? 6'd8  : 6'd4;
    wire signed [6:0] exp_bpos_next = exp_bpos + $signed({1'b0, pix_per_word});
    wire        need_win_shift = (cmd_op == OP_BLIT) ||
                                 ((cmd_op == OP_EXPAND) &&
                                  (((exp_bpos < 7'sd0) && (exp_bpos_next >= 7'sd0)) ||
                                   (exp_bpos_next >= 7'sd32)));

    // AHB Read Data Mux
    always @(*) begin
        case (haddr[5:2])
            4'd0: hrdata = 32'h504D_5144; // 'PMQD'
            4'd1: hrdata = status_word;
            4'd3: hrdata = {7'd0, reg_dst_addr, 2'd0};
            4'd4: hrdata = {7'd0, reg_src_addr, 2'd0};
            4'd5: hrdata = {reg_src_stride, 2'd0, reg_dst_stride, 2'd0};
            4'd6: hrdata = {5'd0, reg_rows, 6'd0, reg_dst_words};
            4'd7: hrdata = {11'd0, reg_dst_pix_off, reg_preload_2, reg_sh_amt, reg_src_words};
            4'd8: hrdata = reg_first_mask;
            4'd9: hrdata = reg_last_mask;
            4'd10: hrdata = reg_fg_color;
            4'd11: hrdata = reg_bg_color;
            4'd12: hrdata = reg_pat_lo;
            4'd13: hrdata = reg_pat_hi;
            default: hrdata = 32'd0;
        endcase
    end

    wire ahb_wr_cmd = dph_active && dph_write && (dph_addr == 4'd2) && !busy;
    wire ahb_soft_rst = dph_active && dph_write && (dph_addr == 4'd1) && hwdata[31];

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            dph_active      <= 1'b0;
            dph_write       <= 1'b0;
            dph_addr        <= 4'd0;
            reg_dst_addr    <= 23'd0;
            reg_src_addr    <= 23'd0;
            reg_dst_stride  <= 14'd0;
            reg_src_stride  <= 14'd0;
            reg_rows        <= 11'd0;
            reg_dst_words   <= 10'd0;
            reg_src_words   <= 10'd0;
            reg_sh_amt      <= 5'd0;
            reg_preload_2   <= 1'b0;
            reg_dst_pix_off <= 5'd0;
            reg_first_mask  <= 32'hFFFF_FFFF;
            reg_last_mask   <= 32'hFFFF_FFFF;
            reg_fg_color    <= 32'hFFFF_FFFF;
            reg_bg_color    <= 32'h0000_0000;
            reg_pat_lo      <= 32'd0;
            reg_pat_hi      <= 32'd0;
            cmd_op          <= 2'd0;
            cmd_rop         <= 2'd0;
            cmd_invert      <= 1'b0;
            cmd_dir_up      <= 1'b0;
            cmd_depth       <= 2'd0;
            cmd_trans_bg    <= 1'b0;
            cmd_pat_solid   <= 1'b0;
            cmd_pat_y0      <= 3'd0;
            state           <= ST_IDLE;
            cur_dst_addr    <= 23'd0;
            cur_src_addr    <= 23'd0;
            cur_dst_line    <= 21'd0;
            src_line        <= 21'd0;
            rows_rem        <= 11'd0;
            cur_pat_y       <= 3'd0;
            dst_widx        <= 10'd0;
            dst_w_rem       <= 10'd0;
            src_widx        <= 10'd0;
            src_skip_lanes  <= 2'd0;
            src_rd_idx      <= 10'd0;
            burst_first     <= 1'b0;
            lane            <= 2'd0;
            r_lane          <= 2'd0;
            win_hi          <= 32'd0;
            win_lo          <= 32'd0;
            exp_bpos        <= 7'sd0;
            init_step       <= 2'd0;
            b_need_rmw      <= 1'b0;
            b_any_active    <= 1'b0;
            inv_valid       <= 1'b0;
            inv_index       <= 10'd0;
            dma_req         <= 1'b0;
            dma_we          <= 1'b0;
            dma_addr        <= 23'd0;
            dma_wdata0      <= 32'd0;
            dma_wdata1      <= 32'd0;
            dma_wdata2      <= 32'd0;
            dma_wdata3      <= 32'd0;
            dma_wstrb0      <= 4'd0;
            dma_wstrb1      <= 4'd0;
            dma_wstrb2      <= 4'd0;
            dma_wstrb3      <= 4'd0;
        end else begin
            inv_valid <= 1'b0;

            if (hready_in) begin
                dph_active <= hsel && htrans[1];
                dph_write  <= hwrite;
                dph_addr   <= haddr[5:2];
            end

            // Register writes
            if (dph_active && dph_write && !busy) begin
                case (dph_addr)
                    4'd3:  reg_dst_addr    <= hwdata[24:2];
                    4'd4:  reg_src_addr    <= hwdata[24:2];
                    4'd5:  begin
                        reg_dst_stride <= hwdata[15:2];
                        reg_src_stride <= hwdata[31:18];
                    end
                    4'd6:  begin
                        reg_dst_words <= hwdata[9:0];
                        reg_rows      <= hwdata[26:16];
                    end
                    4'd7:  begin
                        reg_src_words   <= hwdata[9:0];
                        reg_sh_amt      <= hwdata[14:10];
                        reg_preload_2   <= hwdata[15];
                        reg_dst_pix_off <= hwdata[20:16];
                    end
                    4'd8:  reg_first_mask  <= hwdata;
                    4'd9:  reg_last_mask   <= hwdata;
                    4'd10: reg_fg_color    <= hwdata;
                    4'd11: reg_bg_color    <= hwdata;
                    4'd12: reg_pat_lo      <= hwdata;
                    4'd13: reg_pat_hi      <= hwdata;
                    default: ;
                endcase
            end

            if (ahb_soft_rst) begin
                state   <= ST_IDLE;
                dma_req <= 1'b0;
                dma_we  <= 1'b0;
            end else begin
                case (state)
                    ST_IDLE: begin
                        if (ahb_wr_cmd && (reg_dst_words != 10'd0) && (reg_rows != 11'd0) &&
                            (reg_dst_words <= 10'd512)) begin
                            cmd_op        <= hwdata[1:0];
                            cmd_rop       <= hwdata[3:2];
                            cmd_invert    <= hwdata[4];
                            cmd_dir_up    <= hwdata[5];
                            cmd_depth     <= hwdata[7:6];
                            cmd_trans_bg  <= hwdata[8];
                            cmd_pat_solid <= hwdata[9];
                            cmd_pat_y0    <= hwdata[12:10];
                            cur_dst_addr  <= reg_dst_addr;
                            cur_src_addr  <= reg_src_addr;
                            rows_rem      <= reg_rows;
                            cur_pat_y     <= hwdata[12:10];
                            state         <= ST_DRAIN_WCB;
                        end
                    end

                    ST_DRAIN_WCB: begin
                        if (!wcb_busy)
                            state <= ST_ROW_INIT;
                    end

                    ST_ROW_INIT: begin
                        cur_dst_line   <= cur_dst_addr[24:4];
                        src_line       <= cur_src_addr[24:4];
                        src_skip_lanes <= cur_src_addr[3:2];
                        dst_widx       <= 10'd0;
                        dst_w_rem      <= reg_dst_words;
                        src_widx       <= 10'd0;
                        r_lane         <= 2'd0;
                        burst_first    <= 1'b1;
                        exp_bpos       <= $signed({2'b00, reg_sh_amt}) - $signed({2'b00, reg_dst_pix_off});
                        if ((cmd_op == OP_FILL) || (reg_src_words == 10'd0)) begin
                            state <= ST_BURST_PREP;
                        end else begin
                            dma_req  <= 1'b1;
                            dma_we   <= 1'b0;
                            dma_addr <= {cur_src_addr[24:4], 2'b00};
                            state    <= ST_SRC_RD_REQ;
                        end
                    end

                    ST_SRC_RD_REQ: begin
                        if (dma_ready) begin
                            dma_req <= 1'b0;
                            r_lane  <= 2'd0;
                            state   <= ST_SRC_RD_FILL;
                        end
                    end

                    ST_SRC_RD_FILL: begin
                        if (dma_rvalid) begin
                            if ((r_lane >= src_skip_lanes) && (src_widx < reg_src_words))
                                src_widx <= src_widx + 10'd1;
                            if (r_lane == 2'd3) begin
                                src_skip_lanes <= 2'd0;
                                src_line       <= src_line + 21'd1;
                                if ((src_widx + ((r_lane >= src_skip_lanes) && (src_widx < reg_src_words) ? 10'd1 : 10'd0)) >= reg_src_words) begin
                                    init_step <= 2'd0;
                                    state     <= ST_WIN_INIT0;
                                end else begin
                                    dma_req  <= 1'b1;
                                    dma_we   <= 1'b0;
                                    dma_addr <= {src_line + 21'd1, 2'b00};
                                    state    <= ST_SRC_RD_REQ;
                                end
                            end else begin
                                r_lane <= r_lane + 2'd1;
                            end
                        end
                    end

                    ST_WIN_INIT0: begin
                        // Address 0 presented to single-port BRAM; next cycle src_buf_q = src_buf[0]
                        state <= ST_WIN_INIT1;
                    end

                    ST_WIN_INIT1: begin
                        // Address 1 presented to BRAM; src_buf_q = src_buf[0]
                        if ((cmd_op == OP_BLIT) ? reg_preload_2 : (exp_bpos >= 7'sd0)) begin
                            win_hi     <= src_buf_q;
                            src_rd_idx <= 10'd2;
                            init_step  <= 2'd1;
                        end else begin
                            win_hi     <= 32'd0;
                            win_lo     <= src_buf_q;
                            src_rd_idx <= 10'd1;
                            init_step  <= 2'd0;
                        end
                        state <= ST_WIN_INIT2;
                    end

                    ST_WIN_INIT2: begin
                        if (init_step == 2'd1) begin
                            // src_buf_q = src_buf[1]; address 2 presented this cycle
                            win_lo    <= (reg_src_words > 10'd1) ? src_buf_q : 32'd0;
                            init_step <= 2'd0;
                            state     <= ST_BURST_PREP;
                        end else begin
                            // Single-preload finished: src_buf_q = src_buf[1] is already sitting on q
                            state <= ST_BURST_PREP;
                        end
                    end

                    ST_BURST_PREP: begin
                        lane         <= 2'd0;
                        b_need_rmw   <= 1'b0;
                        b_any_active <= 1'b0;
                        b_mask[0]    <= 32'd0;
                        b_mask[1]    <= 32'd0;
                        b_mask[2]    <= 32'd0;
                        b_mask[3]    <= 32'd0;
                        state        <= ST_LANE_COMP;
                    end

                    ST_LANE_COMP: begin
                        if (!lane_active_w) begin
                            b_mask[lane] <= 32'd0;
                            b_src[lane]  <= 32'd0;
                            if (lane == 2'd3) begin
                                state <= ST_BURST_DECIDE;
                            end else begin
                                lane <= lane + 2'd1;
                            end
                        end else begin
                            b_mask[lane] <= eff_mask_w;
                            b_src[lane]  <= raw_src_w;
                            if (|eff_mask_w)
                                b_any_active <= 1'b1;
                            if (lane_rmw_w)
                                b_need_rmw <= 1'b1;
                            dst_widx  <= dst_widx + 10'd1;
                            dst_w_rem <= dst_w_rem - 10'd1;

                            if (cmd_op == OP_EXPAND)
                                exp_bpos <= (exp_bpos_next >= 7'sd32) ? (exp_bpos_next - 7'sd32) : exp_bpos_next;

                            if (need_win_shift) begin
                                win_hi     <= win_lo;
                                win_lo     <= (src_rd_idx < reg_src_words) ? src_buf_q : 32'd0;
                                src_rd_idx <= src_rd_idx + 10'd1;
                                state      <= ST_LANE_FETCH;
                            end else if (lane == 2'd3) begin
                                state <= ST_BURST_DECIDE;
                            end else begin
                                lane <= lane + 2'd1;
                            end
                        end
                    end

                    ST_LANE_FETCH: begin
                        // Allow 1 cycle for synchronous BRAM output src_buf_q to reflect new src_rd_idx
                        if (lane == 2'd3)
                            state <= ST_BURST_DECIDE;
                        else begin
                            lane  <= lane + 2'd1;
                            state <= ST_LANE_COMP;
                        end
                    end

                    ST_BURST_DECIDE: begin
                        if (!b_any_active) begin
                            // Skip burst with empty effective mask
                            if (dst_w_rem == 10'd0) begin
                                if (rows_rem == 11'd1) begin
                                    state <= ST_IDLE;
                                end else begin
                                    rows_rem     <= rows_rem - 11'd1;
                                    cur_dst_addr <= cmd_dir_up ? (cur_dst_addr - {9'd0, reg_dst_stride}) :
                                                                 (cur_dst_addr + {9'd0, reg_dst_stride});
                                    cur_src_addr <= cmd_dir_up ? (cur_src_addr - {9'd0, reg_src_stride}) :
                                                                 (cur_src_addr + {9'd0, reg_src_stride});
                                    cur_pat_y    <= cmd_dir_up ? (cur_pat_y - 3'd1) : (cur_pat_y + 3'd1);
                                    state        <= ST_ROW_INIT;
                                end
                            end else begin
                                cur_dst_line <= cur_dst_line + 21'd1;
                                burst_first  <= 1'b0;
                                state        <= ST_BURST_PREP;
                            end
                        end else if (b_need_rmw) begin
                            dma_req  <= 1'b1;
                            dma_we   <= 1'b0;
                            dma_addr <= {cur_dst_line, 2'b00};
                            r_lane   <= 2'd0;
                            state    <= ST_DST_RD_REQ;
                        end else begin
                            // Fast path: byte-clean write-only burst (no LPDDR destination read)
                            dma_req    <= 1'b1;
                            dma_we     <= 1'b1;
                            dma_addr   <= {cur_dst_line, 2'b00};
                            dma_wdata0 <= b_src[0];
                            dma_wdata1 <= b_src[1];
                            dma_wdata2 <= b_src[2];
                            dma_wdata3 <= b_src[3];
                            dma_wstrb0 <= {b_mask[0][31], b_mask[0][23], b_mask[0][15], b_mask[0][7]};
                            dma_wstrb1 <= {b_mask[1][31], b_mask[1][23], b_mask[1][15], b_mask[1][7]};
                            dma_wstrb2 <= {b_mask[2][31], b_mask[2][23], b_mask[2][15], b_mask[2][7]};
                            dma_wstrb3 <= {b_mask[3][31], b_mask[3][23], b_mask[3][15], b_mask[3][7]};
                            state      <= ST_DST_WR_REQ;
                        end
                    end

                    ST_DST_RD_REQ: begin
                        if (dma_ready) begin
                            dma_req <= 1'b0;
                            r_lane  <= 2'd0;
                            state   <= ST_DST_RD_WAIT;
                        end
                    end

                    ST_DST_RD_WAIT: begin
                        if (dma_rvalid) begin
                            old_w[r_lane] <= dma_rdata;
                            if (r_lane == 2'd3) begin
                                dma_req    <= 1'b1;
                                dma_we     <= 1'b1;
                                dma_addr   <= {cur_dst_line, 2'b00};
                                dma_wdata0 <= combine_rop(old_w[0], b_src[0], b_mask[0], eff_rop_w);
                                dma_wdata1 <= combine_rop(old_w[1], b_src[1], b_mask[1], eff_rop_w);
                                dma_wdata2 <= combine_rop(old_w[2], b_src[2], b_mask[2], eff_rop_w);
                                dma_wdata3 <= combine_rop(dma_rdata, b_src[3], b_mask[3], eff_rop_w);
                                dma_wstrb0 <= {4{|b_mask[0]}};
                                dma_wstrb1 <= {4{|b_mask[1]}};
                                dma_wstrb2 <= {4{|b_mask[2]}};
                                dma_wstrb3 <= {4{|b_mask[3]}};
                                state      <= ST_DST_WR_REQ;
                            end else begin
                                r_lane <= r_lane + 2'd1;
                            end
                        end
                    end

                    ST_DST_WR_REQ: begin
                        if (dma_ready) begin
                            dma_req   <= 1'b0;
                            inv_valid <= 1'b1;
                            inv_index <= cur_dst_line[13:4];
                            state     <= ST_DST_WR_WAIT;
                        end
                    end

                    ST_DST_WR_WAIT: begin
                        if (dma_ready && !inv_valid && !inv_busy) begin
                            if (dst_w_rem == 10'd0) begin
                                if (rows_rem == 11'd1) begin
                                    state <= ST_IDLE;
                                end else begin
                                    rows_rem     <= rows_rem - 11'd1;
                                    cur_dst_addr <= cmd_dir_up ? (cur_dst_addr - {9'd0, reg_dst_stride}) :
                                                                 (cur_dst_addr + {9'd0, reg_dst_stride});
                                    cur_src_addr <= cmd_dir_up ? (cur_src_addr - {9'd0, reg_src_stride}) :
                                                                 (cur_src_addr + {9'd0, reg_src_stride});
                                    cur_pat_y    <= cmd_dir_up ? (cur_pat_y - 3'd1) : (cur_pat_y + 3'd1);
                                    state        <= ST_ROW_INIT;
                                end
                            end else begin
                                cur_dst_line <= cur_dst_line + 21'd1;
                                burst_first  <= 1'b0;
                                state        <= ST_BURST_PREP;
                            end
                        end
                    end

                    default: state <= ST_IDLE;
                endcase
            end
        end
    end

endmodule
