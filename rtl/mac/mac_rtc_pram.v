// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 256-Byte PRAM & Real-Time Clock (Serial Shift Protocol on VIA1 Port B)
// Uses single-write-port distributed RAM (0 BRAMs, ~64 LUTs) with async read
// ports for MMIO seed/readback and VIA1 RTC/PRAM serial transactions.

`timescale 1ns / 1ps

module mac_rtc_pram (
    input  wire       clk,
    input  wire       rst_n,

    // 1 Hz pulse for RTC seconds counter
    input  wire       tick_1hz,

    // VIA1 Port B serial lines (enb_n = Port B[2], clk = Port B[1], data = Port B[0])
    input  wire       rtc_enb_n,
    input  wire       rtc_clk,
    input  wire       rtc_data_in,
    output reg        rtc_data_out,

    // MMIO seed/readback interface (for boot stub SPI flash persistence)
    input  wire [7:0] mmio_addr,
    input  wire [7:0] mmio_wdata,
    input  wire       mmio_we,
    input  wire       mmio_clear_dirty,
    output wire [7:0] mmio_rdata,
    output reg        pram_dirty
);

    localparam [2:0]
        ST_CMD1  = 3'd0,
        ST_CMD2  = 3'd1,
        ST_WRITE = 3'd2,
        ST_READ  = 3'd3,
        ST_DONE  = 3'd4;

    (* ram_style = "distributed" *) reg [7:0] pram [0:255];
    reg [31:0] rtc_sec = 32'hA800_0000;
    reg [7:0]  wp_reg  = 8'h80;
    reg [7:0]  tst_reg = 8'h00;

    reg [2:0]  state      = ST_CMD1;
    reg        prev_enb_n = 1'b1;
    reg        prev_clk   = 1'b0;
    reg [2:0]  bit_cnt    = 3'd0;
    reg [7:0]  shift_in   = 8'd0;
    reg [7:0]  shift_out  = 8'd0;
    reg [7:0]  cmd1       = 8'd0;
    reg [7:0]  cmd2       = 8'd0;
    reg        is_ext     = 1'b0;

    integer idx;
    initial begin
        for (idx = 0; idx < 256; idx = idx + 1)
            pram[idx] = 8'h00;
    end

    // Muxed serial read address so distributed RAM needs only one serial read port
    wire [7:0] next_byte = {shift_in[6:0], rtc_data_in};
    wire [7:0] ser_rd_addr =
        ((state == ST_CMD1) && next_byte[6])                   ? {4'h0, next_byte[5:2]} :
        ((state == ST_CMD1) && (next_byte[6:4] == 3'b010))     ? {4'h1, 2'b00, next_byte[3:2]} :
        {cmd1[2:0], next_byte[6:2]};
    wire [7:0] ser_pram_byte = pram[ser_rd_addr];

    // Single write port into pram distributed RAM
    wire serial_write_done = !rtc_enb_n && (!prev_clk && rtc_clk) &&
                             (state == ST_WRITE) && (bit_cnt == 3'd7) && !wp_reg[7];
    wire serial_pram_hit   = is_ext || cmd1[6] || (cmd1[6:4] == 3'b010);
    wire serial_pram_we    = serial_write_done &&
                             ((cmd1 & 8'h7F) != 8'h35) && ((cmd1 & 8'h7F) != 8'h31) &&
                             serial_pram_hit;
    wire [7:0] ser_wr_addr = is_ext                ? {cmd1[2:0], cmd2[6:2]} :
                             cmd1[6]               ? {4'h0, cmd1[5:2]}      :
                                                     {4'h1, 2'b00, cmd1[3:2]};

    wire       pram_wr_en   = mmio_we || serial_pram_we;
    wire [7:0] pram_wr_addr = mmio_we ? mmio_addr : ser_wr_addr;
    wire [7:0] pram_wr_data = mmio_we ? mmio_wdata : next_byte;

    always @(posedge clk) begin
        if (pram_wr_en)
            pram[pram_wr_addr] <= pram_wr_data;
    end

    assign mmio_rdata = pram[mmio_addr];

    function [7:0] select_non_pram_read;
        input [7:0] c1;
        begin
            if ((c1 & 8'h7F) == 8'h35) begin
                select_non_pram_read = wp_reg;
            end else if ((c1 & 8'h7F) == 8'h31) begin
                select_non_pram_read = tst_reg;
            end else if ((c1 & 8'h70) == 8'h00) begin
                case (c1[3:2])
                    2'd0: select_non_pram_read = rtc_sec[7:0];
                    2'd1: select_non_pram_read = rtc_sec[15:8];
                    2'd2: select_non_pram_read = rtc_sec[23:16];
                    default: select_non_pram_read = rtc_sec[31:24];
                endcase
            end else begin
                select_non_pram_read = 8'h00;
            end
        end
    endfunction

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state        <= ST_CMD1;
            prev_enb_n   <= 1'b1;
            prev_clk     <= 1'b0;
            bit_cnt      <= 3'd0;
            shift_in     <= 8'd0;
            shift_out    <= 8'd0;
            cmd1         <= 8'd0;
            cmd2         <= 8'd0;
            is_ext       <= 1'b0;
            rtc_data_out <= 1'b1;
            rtc_sec      <= 32'hA800_0000;
            wp_reg       <= 8'h80;
            tst_reg      <= 8'h00;
            pram_dirty   <= 1'b0;
        end else begin
            if (tick_1hz)
                rtc_sec <= rtc_sec + 32'd1;

            if (mmio_clear_dirty)
                pram_dirty <= 1'b0;
            if (serial_pram_we)
                pram_dirty <= 1'b1;

            prev_enb_n <= rtc_enb_n;
            prev_clk   <= rtc_clk;

            if (rtc_enb_n) begin
                state        <= ST_CMD1;
                bit_cnt      <= 3'd0;
                shift_in     <= 8'd0;
                is_ext       <= 1'b0;
                rtc_data_out <= 1'b1;
            end else begin
                if (prev_enb_n && !rtc_enb_n) begin
                    state        <= ST_CMD1;
                    bit_cnt      <= 3'd0;
                    shift_in     <= 8'd0;
                    is_ext       <= 1'b0;
                    rtc_data_out <= 1'b1;
                end

                // Rising edge of rtc_clk samples MOSI bit MSB-first
                if (!prev_clk && rtc_clk) begin
                    if (state == ST_CMD1) begin
                        if (bit_cnt == 3'd7) begin
                            cmd1    <= next_byte;
                            bit_cnt <= 3'd0;
                            if ((next_byte & 8'h78) == 8'h38) begin
                                is_ext <= 1'b1;
                                state  <= ST_CMD2;
                            end else begin
                                is_ext <= 1'b0;
                                if (next_byte[7]) begin
                                    if (next_byte[6] || (next_byte[6:4] == 3'b010))
                                        shift_out <= ser_pram_byte;
                                    else
                                        shift_out <= select_non_pram_read(next_byte);
                                    state <= ST_READ;
                                end else begin
                                    state <= ST_WRITE;
                                end
                            end
                        end else begin
                            shift_in <= next_byte;
                            bit_cnt  <= bit_cnt + 3'd1;
                        end
                    end else if (state == ST_CMD2) begin
                        if (bit_cnt == 3'd7) begin
                            cmd2    <= next_byte;
                            bit_cnt <= 3'd0;
                            if (cmd1[7]) begin
                                shift_out <= ser_pram_byte;
                                state     <= ST_READ;
                            end else begin
                                state     <= ST_WRITE;
                            end
                        end else begin
                            shift_in <= next_byte;
                            bit_cnt  <= bit_cnt + 3'd1;
                        end
                    end else if (state == ST_WRITE) begin
                        if (bit_cnt == 3'd7) begin
                            bit_cnt <= 3'd0;
                            state   <= ST_DONE;
                            if ((cmd1 & 8'h7F) == 8'h35) begin
                                wp_reg <= next_byte;
                            end else if ((cmd1 & 8'h7F) == 8'h31) begin
                                tst_reg <= next_byte;
                            end else if (!wp_reg[7] && !serial_pram_hit && ((cmd1 & 8'h70) == 8'h00)) begin
                                case (cmd1[3:2])
                                    2'd0: rtc_sec[7:0]   <= next_byte;
                                    2'd1: rtc_sec[15:8]  <= next_byte;
                                    2'd2: rtc_sec[23:16] <= next_byte;
                                    default: rtc_sec[31:24] <= next_byte;
                                endcase
                            end
                        end else begin
                            shift_in <= next_byte;
                            bit_cnt  <= bit_cnt + 3'd1;
                        end
                    end
                end else if (prev_clk && !rtc_clk) begin
                    if (state == ST_READ) begin
                        rtc_data_out <= shift_out[7];
                        shift_out    <= {shift_out[6:0], 1'b1};
                        if (bit_cnt == 3'd7) begin
                            bit_cnt <= 3'd0;
                            state   <= ST_DONE;
                        end else begin
                            bit_cnt <= bit_cnt + 3'd1;
                        end
                    end
                end
            end
        end
    end

endmodule
