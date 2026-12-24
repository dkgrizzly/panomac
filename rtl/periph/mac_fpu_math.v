// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Slot $D Hardware Mantissa Math Unit (.PanoFPU Accelerator)
// Accelerates 68881/68882 extended-precision mantissa cores:
//   - OP_MUL64  (1): 64x64 -> 128 unsigned multiply (pipelined 8x MULT18X18SIO, 3 cycles)
//   - OP_DIV64  (2): 33-cycle radix-4 restoring 64-bit mantissa divide + guard/sticky
//   - OP_SQRT64 (3): 33-cycle radix-4 restoring 64-bit mantissa sqrt + guard/sticky
//   - CLZ64        : combinational 64-bit leading-zero count (FPU_CLZ)
// Uses 0 RAMB16 blocks and 8x MULT18X18SIO multipliers.

`timescale 1ns / 1ps

module mac_fpu_math (
    input  wire        clk,
    input  wire        rst_n,

    // AHB-Lite Slave Interface (Slot $D MMIO: $FD00_0000 / $00D0_0000)
    input  wire        hsel,
    input  wire [1:0]  htrans,
    input  wire        hwrite,
    input  wire [31:0] haddr,
    input  wire [31:0] hwdata,
    input  wire        hready_in,
    output reg  [31:0] hrdata,
    output wire        hreadyout,
    output wire        hresp
);

    assign hreadyout = 1'b1;
    assign hresp     = 1'b0;

    localparam [2:0]
        ST_IDLE = 3'd0,
        ST_MUL  = 3'd1,
        ST_DIV  = 3'd2,
        ST_SQRT = 3'd3;

    reg [2:0]   state          = ST_IDLE;
    reg [6:0]   iter           = 7'd0;
    reg         busy           = 1'b0;
    reg         flag_guard     = 1'b0;
    reg         flag_sticky    = 1'b0;
    reg         flag_div_shift = 1'b0;

    reg [63:0]  op_a           = 64'd0;
    reg [63:0]  op_b           = 64'd0;
    reg [127:0] acc            = 128'd0;
    reg [66:0]  rem            = 67'd0;

    // AHB-Lite data phase tracking
    reg         dph_act        = 1'b0;
    reg         dph_wr         = 1'b0;
    reg [5:0]   dph_addr       = 6'd0;

    // Combinational 64-bit count leading zeros for op_a
    function [6:0] calc_clz64;
        input [63:0] x;
        integer k;
        begin
            calc_clz64 = 7'd64;
            for (k = 0; k < 64; k = k + 1) begin
                if (x[k])
                    calc_clz64 = 7'd63 - k[6:0];
            end
        end
    endfunction
    wire [6:0] clz_val = calc_clz64(op_a);

    // Dual 32x32 -> 64 pipelined unsigned multipliers using 8x MULT18X18SIO
    wire [31:0] mul_x = iter[0] ? op_a[63:32] : op_a[31:0];

    wire signed [17:0] ax_lo = {2'b00, mul_x[15:0]};
    wire signed [17:0] ax_hi = {2'b00, mul_x[31:16]};
    wire signed [17:0] blo_lo = {2'b00, op_b[15:0]};
    wire signed [17:0] blo_hi = {2'b00, op_b[31:16]};
    wire signed [17:0] bhi_lo = {2'b00, op_b[47:32]};
    wire signed [17:0] bhi_hi = {2'b00, op_b[63:48]};

    reg signed [35:0] pA_ll = 36'sd0;
    reg signed [35:0] pA_lh = 36'sd0;
    reg signed [35:0] pA_hl = 36'sd0;
    reg signed [35:0] pA_hh = 36'sd0;
    reg signed [35:0] pB_ll = 36'sd0;
    reg signed [35:0] pB_lh = 36'sd0;
    reg signed [35:0] pB_hl = 36'sd0;
    reg signed [35:0] pB_hh = 36'sd0;

    wire [63:0] mul_prodA = {32'd0, pA_ll[31:0]} +
                            {16'd0, pA_lh[31:0], 16'd0} +
                            {16'd0, pA_hl[31:0], 16'd0} +
                            {pA_hh[31:0], 32'd0};

    wire [63:0] mul_prodB = {32'd0, pB_ll[31:0]} +
                            {16'd0, pB_lh[31:0], 16'd0} +
                            {16'd0, pB_hl[31:0], 16'd0} +
                            {pB_hh[31:0], 32'd0};

    wire [95:0] mul_row_sum = {mul_prodB, 32'd0} + {32'd0, mul_prodA};

    // Radix-4 (2-bit/cycle) restoring 64-bit mantissa division step
    wire        div_ge1  = (rem[64:0] >= {1'b0, op_b});
    wire [64:0] div_sub1 = div_ge1 ? (rem[64:0] - {1'b0, op_b}) : rem[64:0];
    wire [64:0] div_rem1 = {div_sub1[63:0], 1'b0};
    wire        div_ge2  = (div_rem1 >= {1'b0, op_b});
    wire [64:0] div_sub2 = div_ge2 ? (div_rem1 - {1'b0, op_b}) : div_rem1;

    // Radix-4 (2-bit/cycle) restoring 64-bit mantissa square-root step
    wire [66:0] sqrt_rem_in1 = {rem[64:0], acc[63:62]};
    wire [66:0] sqrt_trial1  = {1'b0, acc[127:64], 2'b01};
    wire        sqrt_ge1     = (sqrt_rem_in1 >= sqrt_trial1);
    wire [66:0] sqrt_sub1    = sqrt_ge1 ? (sqrt_rem_in1 - sqrt_trial1) : sqrt_rem_in1;
    wire [63:0] sqrt_q1      = {acc[126:64], sqrt_ge1};

    wire [66:0] sqrt_rem_in2 = {sqrt_sub1[64:0], acc[61:60]};
    wire [66:0] sqrt_trial2  = {1'b0, sqrt_q1, 2'b01};
    wire        sqrt_ge2     = (sqrt_rem_in2 >= sqrt_trial2);
    wire [66:0] sqrt_sub2    = sqrt_ge2 ? (sqrt_rem_in2 - sqrt_trial2) : sqrt_rem_in2;

    wire res_lo_nz = (acc[63:0] != 64'd0);

    always @(*) begin
        case (dph_addr)
            6'h00:   hrdata = 32'h504D_4650; // 'PMFP'
            6'h01:   hrdata = {16'h0001, 11'd0, res_lo_nz, flag_div_shift, flag_sticky, flag_guard, busy};
            6'h04:   hrdata = op_a[63:32];
            6'h05:   hrdata = op_a[31:0];
            6'h06:   hrdata = op_b[63:32];
            6'h07:   hrdata = op_b[31:0];
            6'h08:   hrdata = acc[127:96];
            6'h09:   hrdata = acc[95:64];
            6'h0A:   hrdata = acc[63:32];
            6'h0B:   hrdata = acc[31:0];
            6'h0C:   hrdata = {25'd0, clz_val};
            default: hrdata = 32'd0;
        endcase
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state          <= ST_IDLE;
            iter           <= 7'd0;
            busy           <= 1'b0;
            flag_guard     <= 1'b0;
            flag_sticky    <= 1'b0;
            flag_div_shift <= 1'b0;
            op_a           <= 64'd0;
            op_b           <= 64'd0;
            acc            <= 128'd0;
            rem            <= 67'd0;
            dph_act        <= 1'b0;
            dph_wr         <= 1'b0;
            dph_addr       <= 6'd0;
            pA_ll          <= 36'sd0;
            pA_lh          <= 36'sd0;
            pA_hl          <= 36'sd0;
            pA_hh          <= 36'sd0;
            pB_ll          <= 36'sd0;
            pB_lh          <= 36'sd0;
            pB_hl          <= 36'sd0;
            pB_hh          <= 36'sd0;
        end else begin
            if (hready_in) begin
                dph_act  <= hsel && htrans[1];
                dph_wr   <= hwrite;
                dph_addr <= haddr[7:2];
            end

            // Registered multiplier output stage for 8x MULT18X18SIO inference
            pA_ll <= ax_lo * blo_lo;
            pA_lh <= ax_lo * blo_hi;
            pA_hl <= ax_hi * blo_lo;
            pA_hh <= ax_hi * blo_hi;
            pB_ll <= ax_lo * bhi_lo;
            pB_lh <= ax_lo * bhi_hi;
            pB_hl <= ax_hi * bhi_lo;
            pB_hh <= ax_hi * bhi_hi;

            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                end

                ST_MUL: begin
                    if (iter == 7'd1) begin
                        acc <= {32'd0, mul_row_sum};
                    end else if (iter == 7'd2) begin
                        acc[127:32] <= acc[127:32] + mul_row_sum;
                        busy        <= 1'b0;
                        state       <= ST_IDLE;
                    end
                    if (iter != 7'd2)
                        iter <= iter + 7'd1;
                end

                ST_DIV: begin
                    if (iter < 7'd32) begin
                        acc[127:64] <= {acc[125:64], div_ge1, div_ge2};
                        rem[64:0]   <= {div_sub2[63:0], 1'b0};
                        iter        <= iter + 7'd1;
                    end else begin
                        flag_guard  <= div_ge1;
                        flag_sticky <= (div_sub1 != 65'd0);
                        busy        <= 1'b0;
                        state       <= ST_IDLE;
                    end
                end

                ST_SQRT: begin
                    if (iter < 7'd32) begin
                        acc[127:64] <= {acc[125:64], sqrt_ge1, sqrt_ge2};
                        acc[63:0]   <= {acc[59:0], 4'b0000};
                        rem         <= sqrt_sub2;
                        iter        <= iter + 7'd1;
                    end else begin
                        acc[63:0]   <= {acc[61:0], 2'b00};
                        flag_guard  <= sqrt_ge1;
                        flag_sticky <= (sqrt_sub1 != 67'd0);
                        busy        <= 1'b0;
                        state       <= ST_IDLE;
                    end
                end

                default: state <= ST_IDLE;
            endcase

            // CPU register writes
            if (dph_act && dph_wr) begin
                case (dph_addr)
                    6'h01: begin // FPU_STATUS soft reset
                        if (hwdata[31]) begin
                            state          <= ST_IDLE;
                            iter           <= 7'd0;
                            busy           <= 1'b0;
                            flag_guard     <= 1'b0;
                            flag_sticky    <= 1'b0;
                            flag_div_shift <= 1'b0;
                            op_a           <= 64'd0;
                            op_b           <= 64'd0;
                            acc            <= 128'd0;
                            rem            <= 67'd0;
                        end
                    end

                    6'h02: begin // FPU_CMD trigger
                        if (state == ST_IDLE) begin
                            case (hwdata[2:0])
                                3'd1: begin // OP_MUL64
                                    acc            <= 128'd0;
                                    flag_guard     <= 1'b0;
                                    flag_sticky    <= 1'b0;
                                    flag_div_shift <= 1'b0;
                                    iter           <= 7'd0;
                                    busy           <= 1'b1;
                                    state          <= ST_MUL;
                                end
                                3'd2: begin // OP_DIV64
                                    acc            <= 128'd0;
                                    flag_guard     <= 1'b0;
                                    flag_sticky    <= 1'b0;
                                    flag_div_shift <= (op_a < op_b);
                                    rem            <= (op_a < op_b) ? {2'b00, op_a, 1'b0} : {3'b000, op_a};
                                    iter           <= 7'd0;
                                    busy           <= 1'b1;
                                    state          <= ST_DIV;
                                end
                                3'd3: begin // OP_SQRT64
                                    acc            <= {64'd0, op_a};
                                    rem            <= 67'd0;
                                    flag_guard     <= 1'b0;
                                    flag_sticky    <= 1'b0;
                                    flag_div_shift <= 1'b0;
                                    iter           <= 7'd0;
                                    busy           <= 1'b1;
                                    state          <= ST_SQRT;
                                end
                                default: ;
                            endcase
                        end
                    end

                    6'h04: op_a[63:32] <= hwdata;
                    6'h05: op_a[31:0]  <= hwdata;
                    6'h06: op_b[63:32] <= hwdata;
                    6'h07: op_b[31:0]  <= hwdata;
                    default: ;
                endcase
            end
        end
    end

endmodule
