// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 32 KB 2-Way Set-Associative Write-Through L1 Cache + 16-Byte Posted WCB
// 2 ways x 1024 sets x 16 bytes (18x RAMB16, LRU replacement, 2-cycle L1 hits).

`timescale 1ns / 1ps

module mac_l1_cache (
    input  wire        clk,
    input  wire        rst_n,

    // Control & Blitter Coherence Hooks
    input  wire        cache_en,
    input  wire        flush_req,
    output wire        flushing,
    input  wire        wcb_drain_req,
    output wire        wcb_busy,
    input  wire        snoop_inv_valid,
    input  wire [9:0]  snoop_inv_index,
    output wire        snoop_inv_busy,

    // CPU Side (big-endian 16-bit halfword transactions mapped to 25-bit LPDDR addr)
    input  wire        req_valid,
    input  wire        req_write,
    input  wire [24:0] req_addr,
    input  wire [3:0]  req_wstrb,
    input  wire [15:0] req_wdata,
    input  wire        req_is_wp,
    output wire        req_ack,
    output wire [15:0] req_rdata,

    // lpddr_ctrl Memory Interface (clk_25 domain)
    output reg         mem_req,
    output reg         mem_we,
    output reg         mem_burst,
    output reg  [24:2] mem_addr,
    output reg  [31:0] mem_wdata,
    output reg  [31:0] mem_wdata1,
    output reg  [31:0] mem_wdata2,
    output reg  [31:0] mem_wdata3,
    output reg  [3:0]  mem_wstrb,
    output reg  [3:0]  mem_wstrb1,
    output reg  [3:0]  mem_wstrb2,
    output reg  [3:0]  mem_wstrb3,
    input  wire [31:0] mem_rdata,
    input  wire        mem_rvalid,
    input  wire        mem_ready
);

    localparam [3:0]
        ST_FLUSH       = 4'd0,
        ST_IDLE        = 4'd1,
        ST_LOOKUP      = 4'd2,
        ST_MISS_REQ    = 4'd3,
        ST_MISS_FILL   = 4'd4,
        ST_WR_SEND     = 4'd5,
        ST_WR_SENT     = 4'd6,
        ST_WR_WAIT     = 4'd7,
        ST_BYPASS_REQ  = 4'd8,
        ST_BYPASS_WAIT = 4'd9,
        ST_ACK         = 4'd10,
        ST_FLUSH_DRAIN = 4'd11,
        ST_WB_WAIT     = 4'd12,
        ST_MISS_DRAIN  = 4'd13,
        ST_BYPASS_DRAIN= 4'd14;

    localparam [1:0]
        WR_IDLE = 2'd0,
        WR_REQ  = 2'd1,
        WR_HOLD = 2'd2,
        WR_WAIT = 2'd3;

    reg [3:0]  state         = ST_FLUSH;
    reg [9:0]  flush_idx     = 10'd0;
    reg        flush_pending = 1'b0;
    reg        inv_pend      = 1'b0;
    reg [9:0]  inv_idx       = 10'd0;

    // 16-Byte Posted Write-Combining Buffer (WCB) & Background Drain FSM
    reg [1:0]  wr_st        = WR_IDLE;
    reg        wb_valid     = 1'b0;
    reg [20:0] wb_line_addr = 21'd0;
    reg [31:0] wb_data0     = 32'd0;
    reg [31:0] wb_data1     = 32'd0;
    reg [31:0] wb_data2     = 32'd0;
    reg [31:0] wb_data3     = 32'd0;
    reg [3:0]  wb_strb0     = 4'd0;
    reg [3:0]  wb_strb1     = 4'd0;
    reg [3:0]  wb_strb2     = 4'd0;
    reg [3:0]  wb_strb3     = 4'd0;
    reg [3:0]  wb_idle_cnt  = 4'd0;
    wire       wb_full      = (&wb_strb0) && (&wb_strb1) && (&wb_strb2) && (&wb_strb3);

    // Way 0 & Way 1 data arrays (16x RAMB16: 4096 x 8-bit each, single-port sync BRAM)
    (* ram_style = "block" *) reg [7:0]  w0_b0 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w0_b1 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w0_b2 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w0_b3 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w1_b0 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w1_b1 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w1_b2 [0:4095];
    (* ram_style = "block" *) reg [7:0]  w1_b3 [0:4095];
    // Way 0 & Way 1 tag arrays (2x RAMB16: {valid, tag[10:0]})
    (* ram_style = "block" *) reg [11:0] tag0_ram [0:1023];
    (* ram_style = "block" *) reg [11:0] tag1_ram [0:1023];
    // Per-set LRU bit (distributed RAM: 0 = Way 0 LRU, 1 = Way 1 LRU)
    (* ram_style = "distributed" *) reg lru_ram [0:1023];

    reg [7:0]  w0_b0_q = 8'd0;
    reg [7:0]  w0_b1_q = 8'd0;
    reg [7:0]  w0_b2_q = 8'd0;
    reg [7:0]  w0_b3_q = 8'd0;
    reg [7:0]  w1_b0_q = 8'd0;
    reg [7:0]  w1_b1_q = 8'd0;
    reg [7:0]  w1_b2_q = 8'd0;
    reg [7:0]  w1_b3_q = 8'd0;
    reg [11:0] tag0_q  = 12'd0;
    reg [11:0] tag1_q  = 12'd0;
    reg        lru_q   = 1'b0;

    // Registered slow-path acknowledge & data outputs
    reg        req_ack_r   = 1'b0;
    reg [15:0] req_rdata_r = 16'd0;

    // Latched request fields
    reg        lat_write = 1'b0;
    reg        lat_half  = 1'b0;
    reg [10:0] lat_tag   = 11'd0;
    reg [9:0]  lat_index = 10'd0;
    reg [1:0]  lat_widx  = 2'd0;
    reg [3:0]  lat_wstrb = 4'd0;
    reg [31:0] lat_wdata = 32'd0;
    reg        lat_bypass_wr = 1'b0;
    reg        lat_fill_way  = 1'b0;
    reg [1:0]  fill_cnt      = 2'd0;
    reg [1:0]  fill_beats    = 2'd0;

    assign flushing       = (state == ST_FLUSH) || (state == ST_FLUSH_DRAIN) || flush_pending;
    assign wcb_busy       = wb_valid || (wr_st != WR_IDLE);
    assign snoop_inv_busy = inv_pend;

    // Single-port BRAM address & write-enable decoding
    wire [10:0] req_tag_w   = req_addr[24:14];
    wire [9:0]  req_index_w = req_addr[13:4];
    wire [1:0]  req_widx_w  = req_addr[3:2];
    wire        req_half_w  = req_addr[1];

    wire        hit0       = tag0_q[11] && (tag0_q[10:0] == lat_tag);
    wire        hit1       = tag1_q[11] && (tag1_q[10:0] == lat_tag);
    wire        cache_hit  = hit0 || hit1;
    wire        victim_way = !tag0_q[11] ? 1'b0 : (!tag1_q[11] ? 1'b1 : lru_q);

    wire        lookup_fast_rd_ack = (state == ST_LOOKUP) && !lat_write && cache_hit;
    wire        lookup_fast_wr_ack = (state == ST_LOOKUP) &&  lat_write &&
                                     (!wb_valid || (wb_line_addr == {lat_tag, lat_index}) || (wr_st == WR_IDLE));
    wire        lookup_fast_ack    = lookup_fast_rd_ack || lookup_fast_wr_ack;
    wire        miss_cwf_ack       = (state == ST_MISS_FILL) && mem_rvalid && (fill_beats == 2'd0);
    wire [15:0] miss_cwf_hw        = lat_half ? mem_rdata[15:0] : mem_rdata[31:16];
    wire [15:0] hit0_hw            = lat_half ? {w0_b1_q, w0_b0_q} : {w0_b3_q, w0_b2_q};
    wire [15:0] hit1_hw            = lat_half ? {w1_b1_q, w1_b0_q} : {w1_b3_q, w1_b2_q};

    assign req_ack   = req_ack_r || lookup_fast_ack || miss_cwf_ack;
    assign req_rdata = lookup_fast_rd_ack ? (hit0 ? hit0_hw : hit1_hw) :
                       miss_cwf_ack       ? miss_cwf_hw : req_rdata_r;

    wire [11:0] data_addr =
        (state == ST_IDLE)      ? {req_index_w, req_widx_w} :
        (state == ST_MISS_FILL) ? {lat_index, fill_cnt}     :
                                  {lat_index, lat_widx};

    wire        fill_beat_we = (state == ST_MISS_FILL) && mem_rvalid;
    wire        wr_hit_we    = (state == ST_LOOKUP) && lat_write;

    wire [3:0]  w0_we = (fill_beat_we && !lat_fill_way) ? 4'b1111 :
                        ((wr_hit_we && hit0)            ? lat_wstrb : 4'b0000);
    wire [3:0]  w1_we = (fill_beat_we &&  lat_fill_way) ? 4'b1111 :
                        ((wr_hit_we && hit1)            ? lat_wstrb : 4'b0000);

    wire [31:0] data_din = fill_beat_we ? mem_rdata : lat_wdata;

    wire        do_snoop_inv = (state == ST_IDLE) && !flush_pending && !flush_req && inv_pend;

    wire [9:0]  tag_addr = (state == ST_FLUSH) ? flush_idx :
                           do_snoop_inv        ? inv_idx   :
                           (state == ST_IDLE)  ? req_index_w :
                                                 lat_index;

    wire        fill_last_beat = (state == ST_MISS_FILL) && mem_rvalid && (fill_beats == 2'd3);
    wire        tag0_we = (state == ST_FLUSH) || do_snoop_inv || (fill_last_beat && !lat_fill_way);
    wire        tag1_we = (state == ST_FLUSH) || do_snoop_inv || (fill_last_beat &&  lat_fill_way);
    wire [11:0] tag_din = ((state == ST_FLUSH) || do_snoop_inv) ? 12'd0 : {1'b1, lat_tag};

    wire        lru_we  = (state == ST_FLUSH) || ((state == ST_LOOKUP) && cache_hit) || fill_last_beat;
    wire        lru_din = (state == ST_FLUSH) ? 1'b0 :
                          ((state == ST_LOOKUP) ? hit0 : ~lat_fill_way);

    // Single-port synchronous BRAM inference (XST / Verilator / Icarus clean)
    always @(posedge clk) begin
        if (w0_we[0]) w0_b0[data_addr] <= data_din[7:0];
        if (w0_we[1]) w0_b1[data_addr] <= data_din[15:8];
        if (w0_we[2]) w0_b2[data_addr] <= data_din[23:16];
        if (w0_we[3]) w0_b3[data_addr] <= data_din[31:24];
        w0_b0_q <= w0_b0[data_addr];
        w0_b1_q <= w0_b1[data_addr];
        w0_b2_q <= w0_b2[data_addr];
        w0_b3_q <= w0_b3[data_addr];

        if (w1_we[0]) w1_b0[data_addr] <= data_din[7:0];
        if (w1_we[1]) w1_b1[data_addr] <= data_din[15:8];
        if (w1_we[2]) w1_b2[data_addr] <= data_din[23:16];
        if (w1_we[3]) w1_b3[data_addr] <= data_din[31:24];
        w1_b0_q <= w1_b0[data_addr];
        w1_b1_q <= w1_b1[data_addr];
        w1_b2_q <= w1_b2[data_addr];
        w1_b3_q <= w1_b3[data_addr];

        if (tag0_we) tag0_ram[tag_addr] <= tag_din;
        if (tag1_we) tag1_ram[tag_addr] <= tag_din;
        tag0_q <= tag0_ram[tag_addr];
        tag1_q <= tag1_ram[tag_addr];

        if (lru_we) lru_ram[tag_addr] <= lru_din;
        lru_q <= lru_ram[tag_addr];
    end

    function [31:0] merge_word_bytes;
        input [31:0] cur_d;
        input [31:0] new_d;
        input [3:0]  strb;
        begin
            merge_word_bytes = {
                strb[3] ? new_d[31:24] : cur_d[31:24],
                strb[2] ? new_d[23:16] : cur_d[23:16],
                strb[1] ? new_d[15:8]  : cur_d[15:8],
                strb[0] ? new_d[7:0]   : cur_d[7:0]
            };
        end
    endfunction

    task launch_wb_to_mem;
        begin
            mem_req     <= 1'b1;
            mem_we      <= 1'b1;
            mem_burst   <= 1'b1;
            mem_addr    <= {wb_line_addr, 2'b00};
            mem_wdata   <= wb_data0;
            mem_wdata1  <= wb_data1;
            mem_wdata2  <= wb_data2;
            mem_wdata3  <= wb_data3;
            mem_wstrb   <= wb_strb0;
            mem_wstrb1  <= wb_strb1;
            mem_wstrb2  <= wb_strb2;
            mem_wstrb3  <= wb_strb3;
            wb_idle_cnt <= 4'd0;
            wr_st       <= WR_REQ;
        end
    endtask

    task load_wb_fresh;
        input [20:0] line;
        input [1:0]  widx;
        input [31:0] wdata;
        input [3:0]  wstrb;
        begin
            wb_valid     <= 1'b1;
            wb_line_addr <= line;
            wb_idle_cnt  <= 4'd0;
            wb_data0     <= (widx == 2'd0) ? wdata : 32'd0;
            wb_data1     <= (widx == 2'd1) ? wdata : 32'd0;
            wb_data2     <= (widx == 2'd2) ? wdata : 32'd0;
            wb_data3     <= (widx == 2'd3) ? wdata : 32'd0;
            wb_strb0     <= (widx == 2'd0) ? wstrb : 4'd0;
            wb_strb1     <= (widx == 2'd1) ? wstrb : 4'd0;
            wb_strb2     <= (widx == 2'd2) ? wstrb : 4'd0;
            wb_strb3     <= (widx == 2'd3) ? wstrb : 4'd0;
        end
    endtask

    task merge_wb_word;
        input [1:0]  widx;
        input [31:0] wdata;
        input [3:0]  wstrb;
        begin
            wb_idle_cnt <= 4'd0;
            case (widx)
                2'd0: begin
                    wb_data0 <= merge_word_bytes(wb_data0, wdata, wstrb);
                    wb_strb0 <= wb_strb0 | wstrb;
                end
                2'd1: begin
                    wb_data1 <= merge_word_bytes(wb_data1, wdata, wstrb);
                    wb_strb1 <= wb_strb1 | wstrb;
                end
                2'd2: begin
                    wb_data2 <= merge_word_bytes(wb_data2, wdata, wstrb);
                    wb_strb2 <= wb_strb2 | wstrb;
                end
                default: begin
                    wb_data3 <= merge_word_bytes(wb_data3, wdata, wstrb);
                    wb_strb3 <= wb_strb3 | wstrb;
                end
            endcase
        end
    endtask

    task start_bypass_op;
        begin
            mem_req    <= 1'b1;
            mem_we     <= lat_bypass_wr;
            mem_burst  <= 1'b0;
            mem_addr   <= {lat_tag, lat_index, lat_widx};
            mem_wdata  <= lat_wdata;
            mem_wdata1 <= 32'd0;
            mem_wdata2 <= 32'd0;
            mem_wdata3 <= 32'd0;
            mem_wstrb  <= lat_bypass_wr ? lat_wstrb : 4'd0;
            mem_wstrb1 <= 4'd0;
            mem_wstrb2 <= 4'd0;
            mem_wstrb3 <= 4'd0;
            state      <= lat_bypass_wr ? ST_WR_SEND : ST_BYPASS_REQ;
        end
    endtask

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state         <= ST_FLUSH;
            flush_idx     <= 10'd0;
            flush_pending <= 1'b0;
            inv_pend      <= 1'b0;
            inv_idx       <= 10'd0;
            req_ack_r     <= 1'b0;
            req_rdata_r   <= 16'd0;
            mem_req       <= 1'b0;
            mem_we        <= 1'b0;
            mem_burst     <= 1'b0;
            mem_addr      <= 23'd0;
            mem_wdata     <= 32'd0;
            mem_wdata1    <= 32'd0;
            mem_wdata2    <= 32'd0;
            mem_wdata3    <= 32'd0;
            mem_wstrb     <= 4'd0;
            mem_wstrb1    <= 4'd0;
            mem_wstrb2    <= 4'd0;
            mem_wstrb3    <= 4'd0;
            lat_write     <= 1'b0;
            lat_half      <= 1'b0;
            lat_tag       <= 11'd0;
            lat_index     <= 10'd0;
            lat_widx      <= 2'd0;
            lat_wstrb     <= 4'd0;
            lat_wdata     <= 32'd0;
            lat_bypass_wr <= 1'b0;
            lat_fill_way  <= 1'b0;
            fill_cnt      <= 2'd0;
            fill_beats    <= 2'd0;
            wr_st         <= WR_IDLE;
            wb_valid      <= 1'b0;
            wb_line_addr  <= 21'd0;
            wb_data0      <= 32'd0;
            wb_data1      <= 32'd0;
            wb_data2      <= 32'd0;
            wb_data3      <= 32'd0;
            wb_strb0      <= 4'd0;
            wb_strb1      <= 4'd0;
            wb_strb2      <= 4'd0;
            wb_strb3      <= 4'd0;
            wb_idle_cnt   <= 4'd0;
        end else begin
            req_ack_r <= 1'b0;

            if (flush_req && (state != ST_FLUSH) && (state != ST_FLUSH_DRAIN))
                flush_pending <= 1'b1;

            if (snoop_inv_valid && (state != ST_FLUSH)) begin
                inv_pend <= 1'b1;
                inv_idx  <= snoop_inv_index;
            end

            if (wb_valid && (wb_idle_cnt != 4'd7))
                wb_idle_cnt <= wb_idle_cnt + 4'd1;

            // Independent Posted Write Backend FSM
            case (wr_st)
                WR_REQ: begin
                    if (mem_ready) begin
                        mem_req <= 1'b0;
                        wr_st   <= WR_HOLD;
                    end
                end
                WR_HOLD: wr_st <= WR_WAIT;
                WR_WAIT: begin
                    if (mem_ready)
                        wr_st <= WR_IDLE;
                end
                default: ;
            endcase

            case (state)
                ST_FLUSH_DRAIN: begin
                    if (wb_valid && (wr_st == WR_IDLE)) begin
                        launch_wb_to_mem();
                        wb_valid <= 1'b0;
                    end else if (!wb_valid && (wr_st == WR_IDLE)) begin
                        flush_idx <= 10'd0;
                        state     <= ST_FLUSH;
                    end
                end

                ST_FLUSH: begin
                    flush_pending <= 1'b0;
                    inv_pend      <= 1'b0;
                    if (flush_idx == 10'd1023) begin
                        flush_idx <= 10'd0;
                        state     <= ST_IDLE;
                    end else begin
                        flush_idx <= flush_idx + 10'd1;
                    end
                end

                ST_IDLE: begin
                    if (flush_pending || flush_req) begin
                        flush_pending <= 1'b0;
                        if (wb_valid || (wr_st != WR_IDLE)) begin
                            state <= ST_FLUSH_DRAIN;
                        end else begin
                            flush_idx <= 10'd0;
                            state     <= ST_FLUSH;
                        end
                    end else if (inv_pend) begin
                        inv_pend <= 1'b0;
                    end else if (wcb_drain_req && wb_valid && (wr_st == WR_IDLE)) begin
                        launch_wb_to_mem();
                        wb_valid <= 1'b0;
                    end else if (req_valid) begin
                        lat_write     <= req_write;
                        lat_half      <= req_half_w;
                        lat_tag       <= req_tag_w;
                        lat_index     <= req_index_w;
                        lat_widx      <= req_widx_w;
                        lat_wstrb     <= req_wstrb;
                        lat_wdata     <= {req_wdata, req_wdata};
                        lat_bypass_wr <= req_write;

                        if (req_write && req_is_wp) begin
                            // ROM write protection: drop write silently and acknowledge
                            req_ack_r <= 1'b1;
                            state     <= ST_ACK;
                        end else if (cache_en) begin
                            state <= ST_LOOKUP;
                        end else if (wb_valid || (wr_st != WR_IDLE)) begin
                            state <= ST_BYPASS_DRAIN;
                        end else begin
                            mem_req    <= 1'b1;
                            mem_we     <= req_write;
                            mem_burst  <= 1'b0;
                            mem_addr   <= req_addr[24:2];
                            mem_wdata  <= {req_wdata, req_wdata};
                            mem_wdata1 <= 32'd0;
                            mem_wdata2 <= 32'd0;
                            mem_wdata3 <= 32'd0;
                            mem_wstrb  <= req_write ? req_wstrb : 4'd0;
                            mem_wstrb1 <= 4'd0;
                            mem_wstrb2 <= 4'd0;
                            mem_wstrb3 <= 4'd0;
                            state      <= req_write ? ST_WR_SEND : ST_BYPASS_REQ;
                        end
                    end else if (wb_valid && (wr_st == WR_IDLE) && (wb_full || (wb_idle_cnt == 4'd7))) begin
                        launch_wb_to_mem();
                        wb_valid <= 1'b0;
                    end
                end

                ST_LOOKUP: begin
                    if (lat_write) begin
                        // Posted Write-Combining Buffer (matching BRAM way already updated)
                        if (!wb_valid) begin
                            load_wb_fresh({lat_tag, lat_index}, lat_widx, lat_wdata, lat_wstrb);
                            if (flush_pending || flush_req) begin
                                flush_pending <= 1'b0;
                                state         <= ST_FLUSH_DRAIN;
                            end else begin
                                state <= ST_IDLE;
                            end
                        end else if (wb_line_addr == {lat_tag, lat_index}) begin
                            merge_wb_word(lat_widx, lat_wdata, lat_wstrb);
                            if (flush_pending || flush_req) begin
                                flush_pending <= 1'b0;
                                state         <= ST_FLUSH_DRAIN;
                            end else begin
                                state <= ST_IDLE;
                            end
                        end else if (wr_st == WR_IDLE) begin
                            launch_wb_to_mem();
                            load_wb_fresh({lat_tag, lat_index}, lat_widx, lat_wdata, lat_wstrb);
                            if (flush_pending || flush_req) begin
                                flush_pending <= 1'b0;
                                state         <= ST_FLUSH_DRAIN;
                            end else begin
                                state <= ST_IDLE;
                            end
                        end else begin
                            state <= ST_WB_WAIT;
                        end
                    end else if (cache_hit) begin
                        if (flush_pending || flush_req) begin
                            flush_pending <= 1'b0;
                            if (wb_valid && (wr_st == WR_IDLE)) begin
                                launch_wb_to_mem();
                                wb_valid <= 1'b0;
                                state    <= ST_FLUSH_DRAIN;
                            end else if (wb_valid || (wr_st != WR_IDLE)) begin
                                state <= ST_FLUSH_DRAIN;
                            end else begin
                                flush_idx <= 10'd0;
                                state     <= ST_FLUSH;
                            end
                        end else begin
                            if (wb_valid && (wr_st == WR_IDLE) && (wb_full || (wb_idle_cnt == 4'd7))) begin
                                launch_wb_to_mem();
                                wb_valid <= 1'b0;
                            end
                            state <= ST_IDLE;
                        end
                    end else begin
                        lat_fill_way <= victim_way;
                        if (wb_valid || (wr_st != WR_IDLE)) begin
                            state <= ST_MISS_DRAIN;
                        end else begin
                            fill_cnt   <= lat_widx;
                            fill_beats <= 2'd0;
                            mem_req    <= 1'b1;
                            mem_we     <= 1'b0;
                            mem_burst  <= 1'b1;
                            mem_addr   <= {lat_tag, lat_index, lat_widx};
                            mem_wstrb  <= 4'd0;
                            mem_wstrb1 <= 4'd0;
                            mem_wstrb2 <= 4'd0;
                            mem_wstrb3 <= 4'd0;
                            state      <= ST_MISS_REQ;
                        end
                    end
                end

                ST_WB_WAIT: begin
                    if (wr_st == WR_IDLE) begin
                        launch_wb_to_mem();
                        load_wb_fresh({lat_tag, lat_index}, lat_widx, lat_wdata, lat_wstrb);
                        req_ack_r <= 1'b1;
                        state     <= ST_ACK;
                    end
                end

                ST_MISS_DRAIN: begin
                    if (wb_valid && (wr_st == WR_IDLE)) begin
                        launch_wb_to_mem();
                        wb_valid <= 1'b0;
                    end else if (!wb_valid && (wr_st == WR_IDLE)) begin
                        fill_cnt   <= lat_widx;
                        fill_beats <= 2'd0;
                        mem_req    <= 1'b1;
                        mem_we     <= 1'b0;
                        mem_burst  <= 1'b1;
                        mem_addr   <= {lat_tag, lat_index, lat_widx};
                        mem_wstrb  <= 4'd0;
                        mem_wstrb1 <= 4'd0;
                        mem_wstrb2 <= 4'd0;
                        mem_wstrb3 <= 4'd0;
                        state      <= ST_MISS_REQ;
                    end
                end

                ST_BYPASS_DRAIN: begin
                    if (wb_valid && (wr_st == WR_IDLE)) begin
                        launch_wb_to_mem();
                        wb_valid <= 1'b0;
                    end else if (!wb_valid && (wr_st == WR_IDLE)) begin
                        start_bypass_op();
                    end
                end

                ST_MISS_REQ: begin
                    if (mem_ready) begin
                        mem_req <= 1'b0;
                        state   <= ST_MISS_FILL;
                    end
                end

                ST_MISS_FILL: begin
                    if (mem_rvalid) begin
                        if (fill_beats == 2'd3) begin
                            if (flush_pending || flush_req) begin
                                flush_pending <= 1'b0;
                                flush_idx     <= 10'd0;
                                state         <= ST_FLUSH;
                            end else begin
                                state <= ST_IDLE;
                            end
                        end else begin
                            fill_cnt   <= fill_cnt + 2'd1;
                            fill_beats <= fill_beats + 2'd1;
                        end
                    end
                end

                ST_WR_SEND: begin
                    if (mem_ready) begin
                        mem_req <= 1'b0;
                        state   <= ST_WR_SENT;
                    end
                end

                ST_WR_SENT: begin
                    // Allow lpddr_ctrl one clk_25 edge to assert busy_25
                    state <= ST_WR_WAIT;
                end

                ST_WR_WAIT: begin
                    if (mem_ready) begin
                        req_ack_r <= 1'b1;
                        state     <= ST_ACK;
                    end
                end

                ST_BYPASS_REQ: begin
                    if (mem_ready) begin
                        mem_req <= 1'b0;
                        state   <= ST_BYPASS_WAIT;
                    end
                end

                ST_BYPASS_WAIT: begin
                    if (mem_rvalid) begin
                        req_rdata_r <= lat_half ? mem_rdata[15:0] : mem_rdata[31:16];
                        req_ack_r   <= 1'b1;
                        state       <= ST_ACK;
                    end
                end

                ST_ACK: begin
                    // Clear req_ack so TG68K advances cleanly into next bus cycle in ST_IDLE
                    if (flush_pending || flush_req) begin
                        flush_pending <= 1'b0;
                        if (wb_valid || (wr_st != WR_IDLE)) begin
                            state <= ST_FLUSH_DRAIN;
                        end else begin
                            flush_idx <= 10'd0;
                            state     <= ST_FLUSH;
                        end
                    end else begin
                        if (wb_valid && (wr_st == WR_IDLE) && (wb_full || (wb_idle_cnt == 4'd7))) begin
                            launch_wb_to_mem();
                            wb_valid <= 1'b0;
                        end
                        state <= ST_IDLE;
                    end
                end

                default: state <= ST_FLUSH;
            endcase
        end
    end

endmodule
