// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 16-bit Big-Endian 68k to 32-bit AHB-Lite Bridge
// Pairs big-endian upper/lower 16-bit 68k halfword accesses into single
// 32-bit AHB-Lite reads (latching lower halfword on addr[1]==0) and writes
// (latching upper halfword on addr[1]==0 and committing on addr[1]==1).

`timescale 1ns / 1ps

module m68k_ahb_bridge (
    input  wire        clk,
    input  wire        rst_n,

    // 68k Bus Side
    input  wire        req_valid,
    input  wire        req_write,
    input  wire [31:0] req_addr,
    input  wire [15:0] req_wdata,
    output reg         req_ack,
    output reg  [15:0] req_rdata,

    // 32-bit AHB-Lite Master Side
    output reg         hsel,
    output reg  [1:0]  htrans,
    output reg         hwrite,
    output reg  [31:0] haddr,
    output reg  [31:0] hwdata,
    output wire        hready,
    input  wire [31:0] hrdata,
    input  wire        hready_in
);

    localparam [1:0]
        ST_IDLE     = 2'd0,
        ST_AHB_ADDR = 2'd1,
        ST_AHB_DATA = 2'd2,
        ST_ACK      = 2'd3;

    reg [1:0]  state    = ST_IDLE;
    reg [15:0] wdata_hi = 16'd0;
    reg [15:0] rdata_lo = 16'd0;
    reg        ahb_wr   = 1'b0;

    assign hready = hready_in;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state     <= ST_IDLE;
            wdata_hi  <= 16'd0;
            rdata_lo  <= 16'd0;
            ahb_wr    <= 1'b0;
            req_ack   <= 1'b0;
            req_rdata <= 16'd0;
            hsel      <= 1'b0;
            htrans    <= 2'b00;
            hwrite    <= 1'b0;
            haddr     <= 32'd0;
            hwdata    <= 32'd0;
        end else begin
            req_ack <= 1'b0;

            case (state)
                ST_IDLE: begin
                    if (req_valid) begin
                        if (req_write) begin
                            if (!req_addr[1]) begin
                                wdata_hi <= req_wdata;
                                req_ack  <= 1'b1;
                                state    <= ST_ACK;
                            end else begin
                                hsel   <= 1'b1;
                                htrans <= 2'b10;
                                hwrite <= 1'b1;
                                ahb_wr <= 1'b1;
                                haddr  <= {req_addr[31:2], 2'b00};
                                hwdata <= {wdata_hi, req_wdata};
                                state  <= ST_AHB_ADDR;
                            end
                        end else begin
                            if (!req_addr[1]) begin
                                hsel   <= 1'b1;
                                htrans <= 2'b10;
                                hwrite <= 1'b0;
                                ahb_wr <= 1'b0;
                                haddr  <= {req_addr[31:2], 2'b00};
                                state  <= ST_AHB_ADDR;
                            end else begin
                                req_rdata <= rdata_lo;
                                req_ack   <= 1'b1;
                                state     <= ST_ACK;
                            end
                        end
                    end
                end

                ST_AHB_ADDR: begin
                    if (hready_in) begin
                        hsel   <= 1'b0;
                        htrans <= 2'b00;
                        state  <= ST_AHB_DATA;
                    end
                end

                ST_AHB_DATA: begin
                    if (hready_in) begin
                        if (!ahb_wr) begin
                            rdata_lo  <= hrdata[15:0];
                            req_rdata <= hrdata[31:16];
                        end
                        req_ack <= 1'b1;
                        state   <= ST_ACK;
                    end
                end

                ST_ACK: begin
                    state <= ST_IDLE;
                end

                default: state <= ST_IDLE;
            endcase
        end
    end

endmodule
