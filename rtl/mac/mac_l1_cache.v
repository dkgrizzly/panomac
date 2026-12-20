// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 16 KB Direct-Mapped Write-Through L1 Cache (9x RAMB16)
// 1024 lines x 16 bytes (4x 32-bit words matched to lpddr_ctrl BL=4 burst).

`timescale 1ns / 1ps

module mac_l1_cache (
    input  wire        clk,
    input  wire        rst_n,

    // Control
    input  wire        cache_en,
    input  wire        flush_req,
    output wire        flushing,

    // CPU Side (big-endian 16-bit halfword transactions mapped to 25-bit LPDDR addr)
    input  wire        req_valid,
    input  wire        req_write,
    input  wire [24:0] req_addr,
    input  wire [3:0]  req_wstrb,
    input  wire [15:0] req_wdata,
    input  wire        req_is_wp,
    output reg         req_ack,
    output reg  [15:0] req_rdata,

    // lpddr_ctrl Memory Interface (clk_25 domain)
    output reg         mem_req,
    output reg         mem_we,
    output reg         mem_burst,
    output reg  [24:2] mem_addr,
    output reg  [31:0] mem_wdata,
    output reg  [3:0]  mem_wstrb,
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
        ST_ACK         = 4'd10;

    reg [3:0]  state         = ST_FLUSH;
    reg [9:0]  flush_idx     = 10'd0;
    reg        flush_pending = 1'b0;

    // 8x RAMB16 data arrays (4096 x 8-bit each, single-port synchronous BRAM)
    (* ram_style = "block" *) reg [7:0]  data_b0 [0:4095];
    (* ram_style = "block" *) reg [7:0]  data_b1 [0:4095];
    (* ram_style = "block" *) reg [7:0]  data_b2 [0:4095];
    (* ram_style = "block" *) reg [7:0]  data_b3 [0:4095];
    // 1x RAMB16 tag array: {valid, tag[10:0]}
    (* ram_style = "block" *) reg [11:0] tag_ram [0:1023];

    reg [7:0]  b0_q = 8'd0;
    reg [7:0]  b1_q = 8'd0;
    reg [7:0]  b2_q = 8'd0;
    reg [7:0]  b3_q = 8'd0;
    reg [11:0] tag_q = 12'd0;

    // Latched request fields
    reg        lat_write = 1'b0;
    reg        lat_half  = 1'b0;
    reg [10:0] lat_tag   = 11'd0;
    reg [9:0]  lat_index = 10'd0;
    reg [1:0]  lat_widx  = 2'd0;
    reg [3:0]  lat_wstrb = 4'd0;
    reg [31:0] lat_wdata = 32'd0;
    reg [1:0]  fill_cnt  = 2'd0;

    assign flushing = (state == ST_FLUSH) || flush_pending;

    // Single-port BRAM address & write-enable decoding
    wire [10:0] req_tag_w   = req_addr[24:14];
    wire [9:0]  req_index_w = req_addr[13:4];
    wire [1:0]  req_widx_w  = req_addr[3:2];
    wire        req_half_w  = req_addr[1];

    wire        cache_hit = tag_q[11] && (tag_q[10:0] == lat_tag);

    wire [11:0] data_addr =
        (state == ST_IDLE)      ? {req_index_w, req_widx_w} :
        (state == ST_MISS_FILL) ? {lat_index, fill_cnt}     :
                                  {lat_index, lat_widx};

    wire        data_wr_fill = (state == ST_MISS_FILL) && mem_rvalid;
    wire        data_wr_hit  = (state == ST_LOOKUP) && lat_write && cache_hit;

    wire [3:0]  data_we =
        data_wr_fill ? 4'b1111 :
        data_wr_hit  ? lat_wstrb :
                       4'b0000;

    wire [31:0] data_din = data_wr_fill ? mem_rdata : lat_wdata;

    wire [9:0]  tag_addr = (state == ST_FLUSH) ? flush_idx :
                           (state == ST_IDLE)  ? req_index_w :
                                                 lat_index;

    wire        tag_we  = (state == ST_FLUSH) ||
                          ((state == ST_MISS_FILL) && mem_rvalid && (fill_cnt == 2'd3));
    wire [11:0] tag_din = (state == ST_FLUSH) ? 12'd0 : {1'b1, lat_tag};

    // Single-port synchronous BRAM inference (XST / Verilator / Icarus clean)
    always @(posedge clk) begin
        if (data_we[0]) data_b0[data_addr] <= data_din[7:0];
        if (data_we[1]) data_b1[data_addr] <= data_din[15:8];
        if (data_we[2]) data_b2[data_addr] <= data_din[23:16];
        if (data_we[3]) data_b3[data_addr] <= data_din[31:24];
        b0_q <= data_b0[data_addr];
        b1_q <= data_b1[data_addr];
        b2_q <= data_b2[data_addr];
        b3_q <= data_b3[data_addr];

        if (tag_we) tag_ram[tag_addr] <= tag_din;
        tag_q <= tag_ram[tag_addr];
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state         <= ST_FLUSH;
            flush_idx     <= 10'd0;
            flush_pending <= 1'b0;
            req_ack       <= 1'b0;
            req_rdata     <= 16'd0;
            mem_req       <= 1'b0;
            mem_we        <= 1'b0;
            mem_burst     <= 1'b0;
            mem_addr      <= 23'd0;
            mem_wdata     <= 32'd0;
            mem_wstrb     <= 4'd0;
            lat_write     <= 1'b0;
            lat_half      <= 1'b0;
            lat_tag       <= 11'd0;
            lat_index     <= 10'd0;
            lat_widx      <= 2'd0;
            lat_wstrb     <= 4'd0;
            lat_wdata     <= 32'd0;
            fill_cnt      <= 2'd0;
        end else begin
            req_ack <= 1'b0;

            if (flush_req && (state != ST_FLUSH))
                flush_pending <= 1'b1;

            case (state)
                ST_FLUSH: begin
                    flush_pending <= 1'b0;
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
                        flush_idx     <= 10'd0;
                        state         <= ST_FLUSH;
                    end else if (req_valid) begin
                        lat_write <= req_write;
                        lat_half  <= req_half_w;
                        lat_tag   <= req_tag_w;
                        lat_index <= req_index_w;
                        lat_widx  <= req_widx_w;
                        lat_wstrb <= req_wstrb;
                        lat_wdata <= {req_wdata, req_wdata};

                        if (req_write && req_is_wp) begin
                            // ROM write protection: drop write silently and acknowledge
                            req_ack <= 1'b1;
                            state   <= ST_ACK;
                        end else if (cache_en) begin
                            state <= ST_LOOKUP;
                        end else if (req_write) begin
                            mem_req   <= 1'b1;
                            mem_we    <= 1'b1;
                            mem_burst <= 1'b0;
                            mem_addr  <= req_addr[24:2];
                            mem_wdata <= {req_wdata, req_wdata};
                            mem_wstrb <= req_wstrb;
                            state     <= ST_WR_SEND;
                        end else begin
                            mem_req   <= 1'b1;
                            mem_we    <= 1'b0;
                            mem_burst <= 1'b0;
                            mem_addr  <= req_addr[24:2];
                            mem_wstrb <= 4'd0;
                            state     <= ST_BYPASS_REQ;
                        end
                    end
                end

                ST_LOOKUP: begin
                    if (lat_write) begin
                        // Write-through to LPDDR (data BRAM already updated on hit)
                        mem_req   <= 1'b1;
                        mem_we    <= 1'b1;
                        mem_burst <= 1'b0;
                        mem_addr  <= {lat_tag, lat_index, lat_widx};
                        mem_wdata <= lat_wdata;
                        mem_wstrb <= lat_wstrb;
                        state     <= ST_WR_SEND;
                    end else if (cache_hit) begin
                        req_rdata <= lat_half ? {b1_q, b0_q} : {b3_q, b2_q};
                        req_ack   <= 1'b1;
                        state     <= ST_ACK;
                    end else begin
                        fill_cnt  <= 2'd0;
                        mem_req   <= 1'b1;
                        mem_we    <= 1'b0;
                        mem_burst <= 1'b1;
                        mem_addr  <= {lat_tag, lat_index, 2'b00};
                        mem_wstrb <= 4'd0;
                        state     <= ST_MISS_REQ;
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
                        if (fill_cnt == lat_widx)
                            req_rdata <= lat_half ? mem_rdata[15:0] : mem_rdata[31:16];
                        if (fill_cnt == 2'd3) begin
                            req_ack <= 1'b1;
                            state   <= ST_ACK;
                        end else begin
                            fill_cnt <= fill_cnt + 2'd1;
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
                        req_ack <= 1'b1;
                        state   <= ST_ACK;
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
                        req_rdata <= lat_half ? mem_rdata[15:0] : mem_rdata[31:16];
                        req_ack   <= 1'b1;
                        state     <= ST_ACK;
                    end
                end

                ST_ACK: begin
                    // Clear req_ack so TG68K advances cleanly into next bus cycle in ST_IDLE
                    if (flush_pending || flush_req) begin
                        flush_pending <= 1'b0;
                        flush_idx     <= 10'd0;
                        state         <= ST_FLUSH;
                    end else begin
                        state <= ST_IDLE;
                    end
                end

                default: state <= ST_FLUSH;
            endcase
        end
    end

endmodule
