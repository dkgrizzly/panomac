// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Slot $D Hardware Mantissa Math Unit (.PanoFPU Accelerator)
// Accelerates 68881/68882 extended-precision mantissa cores:
//   - OP_MUL64  (1): 64x64 -> 128 unsigned multiply (pipelined 4x MULT18X18SIO)
//   - OP_DIV64  (2): 65-cycle restoring 64-bit mantissa divide + guard/sticky
//   - OP_SQRT64 (3): 65-cycle restoring 64-bit mantissa sqrt + guard/sticky
//   - CLZ64        : combinational 64-bit leading-zero count (FPU_CLZ)
// Uses 0 RAMB16 blocks and 4x MULT18X18SIO multipliers.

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

    // Single 32x32 -> 64 pipelined unsigned multiplier using 4x MULT18X18SIO
    wire [31:0] mul_x = iter[1] ? op_a[63:32] : op_a[31:0];
    wire [31:0] mul_y = iter[0] ? op_b[63:32] : op_b[31:0];

    wire signed [17:0] ax_lo = {2'b00, mul_x[15:0]};
    wire signed [17:0] ax_hi = {2'b00, mul_x[31:16]};
    wire signed [17:0] by_lo = {2'b00, mul_y[15:0]};
    wire signed [17:0] by_hi = {2'b00, mul_y[31:16]};

    reg signed [35:0] p_ll = 36'sd0;
    reg signed [35:0] p_lh = 36'sd0;
    reg signed [35:0] p_hl = 36'sd0;
    reg signed [35:0] p_hh = 36'sd0;

    wire [63:0] mul_prod64 = {32'd0, p_ll[31:0]} +
                             {16'd0, p_lh[31:0], 16'd0} +
                             {16'd0, p_hl[31:0], 16'd0} +
                             {p_hh[31:0], 32'd0};

    reg [127:0] mul_add_term;
    always @(*) begin
        case (iter[2:0])
            3'd1:    mul_add_term = {64'd0, mul_prod64};
            3'd2:    mul_add_term = {32'd0, mul_prod64, 32'd0};
            3'd3:    mul_add_term = {32'd0, mul_prod64, 32'd0};
            3'd4:    mul_add_term = {mul_prod64, 64'd0};
            default: mul_add_term = 128'd0;
        endcase
    end

    // Restoring 64-bit mantissa division step (matching fpu_emu.c fp_div)
    wire        div_ge  = (rem[64:0] >= {1'b0, op_b});
    wire [64:0] div_sub = div_ge ? (rem[64:0] - {1'b0, op_b}) : rem[64:0];

    // Restoring 64-bit mantissa square-root step (matching fpu_emu.c fp_sqrt)
    wire [66:0] sqrt_rem_in = {rem[64:0], acc[63:62]};
    wire [66:0] sqrt_trial  = {1'b0, acc[127:64], 2'b01};
    wire        sqrt_ge     = (sqrt_rem_in >= sqrt_trial);
    wire [66:0] sqrt_sub    = sqrt_ge ? (sqrt_rem_in - sqrt_trial) : sqrt_rem_in;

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
            p_ll           <= 36'sd0;
            p_lh           <= 36'sd0;
            p_hl           <= 36'sd0;
            p_hh           <= 36'sd0;
        end else begin
            if (hready_in) begin
                dph_act  <= hsel && htrans[1];
                dph_wr   <= hwrite;
                dph_addr <= haddr[7:2];
            end

            // Registered multiplier output stage for 4x MULT18X18SIO inference
            p_ll <= ax_lo * by_lo;
            p_lh <= ax_lo * by_hi;
            p_hl <= ax_hi * by_lo;
            p_hh <= ax_hi * by_hi;

            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                end

                ST_MUL: begin
                    if (iter != 7'd0)
                        acc <= acc + mul_add_term;
                    if (iter == 7'd4) begin
                        busy  <= 1'b0;
                        state <= ST_IDLE;
                    end else begin
                        iter <= iter + 7'd1;
                    end
                end

                ST_DIV: begin
                    if (iter < 7'd64) begin
                        acc[127:64] <= {acc[126:64], div_ge};
                        rem[64:0]   <= {div_sub[63:0], 1'b0};
                        iter        <= iter + 7'd1;
                    end else begin
                        flag_guard  <= div_ge;
                        flag_sticky <= (div_sub != 65'd0);
                        busy        <= 1'b0;
                        state       <= ST_IDLE;
                    end
                end

                ST_SQRT: begin
                    acc[63:0] <= {acc[61:0], 2'b00};
                    if (iter < 7'd64) begin
                        acc[127:64] <= {acc[126:64], sqrt_ge};
                        rem         <= sqrt_sub;
                        iter        <= iter + 7'd1;
                    end else begin
                        flag_guard  <= sqrt_ge;
                        flag_sticky <= (sqrt_sub != 67'd0);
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
