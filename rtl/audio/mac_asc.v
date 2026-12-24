// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Apple Sound Chip (ASC 344S0063, $50F1_4000) -> Philips I2S TX
// Uses a single 2048x8 dual-port BRAM (1x RAMB16) for dual 1 KB FIFOs / 4x512 B
// wavetables, 4-voice 9.15 phase-accumulator synth, FIFO half/empty IRQs,
// shift-and-add volume scaling, and clk_24 Philips I2S TX for Wolfson WM8750BL.

`timescale 1ns / 1ps

module mac_asc #(
    parameter integer CPU_CLK_MHZ   = 25,
    parameter integer SIM_FAST_TICK = 0
) (
    input  wire        clk_25,
    input  wire        rst_n_25,
    input  wire        clk_24,
    input  wire        rst_n_24,

    // CPU Bus Interface (clk_25, $50F1_4000 - $50F1_5FFF)
    input  wire        req_valid,
    input  wire        req_write,
    input  wire [11:0] addr,
    input  wire        we_hi,
    input  wire        we_lo,
    input  wire [15:0] wdata,
    output reg         req_ack,
    output reg  [15:0] rdata,

    output wire        asc_irq,

    // Philips I2S Master Output (clk_24 -> WM8750BL slave @ 44.118 kHz)
    output reg         audio_bclk,
    output reg         audio_daclrc,
    output reg         audio_dacdat,
    output wire        audio_adclrc,

    // Debug / Testbench Observability (clk_25)
    output reg signed [15:0] dbg_pcm_l,
    output reg signed [15:0] dbg_pcm_r,
    output wire              dbg_sample_tick
);

    assign audio_adclrc = audio_daclrc;

    // -------------------------------------------------------------------------
    // Single 2048 x 8 Dual-Port BRAM (1x RAMB16, clk_25 both ports)
    // -------------------------------------------------------------------------
    (* ram_style = "block" *) reg [7:0] asc_ram [0:2047];
    integer init_i;
    initial begin
        for (init_i = 0; init_i < 2048; init_i = init_i + 1)
            asc_ram[init_i] = 8'h80;
    end

    reg [10:0] bram_addr_a;
    reg        bram_we_a;
    reg [7:0]  bram_wdata_a;
    reg [7:0]  bram_rdata_a = 8'h00;

    reg [10:0] bram_addr_b;
    reg [7:0]  bram_rdata_b = 8'h80;

    always @(posedge clk_25) begin
        if (bram_we_a)
            asc_ram[bram_addr_a] <= bram_wdata_a;
        bram_rdata_a <= asc_ram[bram_addr_a];
    end

    always @(posedge clk_25) begin
        bram_rdata_b <= asc_ram[bram_addr_b];
    end

    // -------------------------------------------------------------------------
    // ASC Control & Wavetable Registers (clk_25)
    // -------------------------------------------------------------------------
    reg [1:0]  asc_mode      = 2'd0; // 0=Off, 1=FIFO, 2=Wavetable
    reg [6:0]  asc_ctrl      = 7'd0; // [1]=stereo(1)/mono(0), [0]=analog/pwm
    reg [7:0]  asc_fifo_mode = 8'd0; // [7]=clear strobe (readback retains value)
    reg [3:0]  fifo_stat_reg = 4'd0; // R/W fallback in asc_mode==0 for ROM TestASC
    reg [7:0]  asc_wavectrl  = 8'd0;
    reg [7:0]  asc_vol       = 8'd0;
    reg [1:0]  asc_clkrate   = 2'd0; // 0/1=22254.5 Hz, 2=22050 Hz, 3=44100 Hz
    reg [7:0]  asc_test      = 8'd0;

    reg [31:0] wt_phase [0:3];
    reg [31:0] wt_incr  [0:3];
    wire [8:0] wt_idx0 = wt_phase[0][23:15];
    wire [8:0] wt_idx1 = wt_phase[1][23:15];
    wire [8:0] wt_idx2 = wt_phase[2][23:15];
    wire [8:0] wt_idx3 = wt_phase[3][23:15];

    reg [9:0]  wr_ptr_a = 10'd0;
    reg [9:0]  rd_ptr_a = 10'd0;
    reg [10:0] cnt_a    = 11'd0;
    reg [9:0]  wr_ptr_b = 10'd0;
    reg [9:0]  rd_ptr_b = 10'd0;
    reg [10:0] cnt_b    = 11'd0;
    reg [3:0]  fifo_stat_lat = 4'b0000; // [3]=B_FE, [2]=B_HALF, [1]=A_FE, [0]=A_HALF
    reg        irq_pend = 1'b0;

    wire [7:0] fifo_status_byte = (asc_mode == 2'd0)
        ? {4'b0000, fifo_stat_reg}
        : {4'b0000, fifo_stat_lat};

    assign asc_irq = irq_pend && (asc_mode == 2'd1);

    // -------------------------------------------------------------------------
    // Sample Rate Phase Accumulator (24-bit, clk_25)
    // -------------------------------------------------------------------------
    localparam [23:0] INC_FAST   = 24'd262144; // 64 cycles @ SIM_FAST_TICK
    localparam [23:0] INC_22K25_17 = 24'd22403;
    localparam [23:0] INC_22K05_17 = 24'd22197;
    localparam [23:0] INC_44K10_17 = 24'd44394;
    localparam [23:0] INC_22K25_20 = 24'd18668;
    localparam [23:0] INC_22K05_20 = 24'd18497;
    localparam [23:0] INC_44K10_20 = 24'd36994;
    localparam [23:0] INC_22K25_25 = 24'd14935;
    localparam [23:0] INC_22K05_25 = 24'd14798;
    localparam [23:0] INC_44K10_25 = 24'd29595;

    wire [23:0] rate_inc =
        (SIM_FAST_TICK != 0) ? INC_FAST :
        (CPU_CLK_MHZ <= 18)  ? (
            (asc_clkrate == 2'd3) ? INC_44K10_17 :
            (asc_clkrate == 2'd2) ? INC_22K05_17 : INC_22K25_17
        ) : (CPU_CLK_MHZ <= 22) ? (
            (asc_clkrate == 2'd3) ? INC_44K10_20 :
            (asc_clkrate == 2'd2) ? INC_22K05_20 : INC_22K25_20
        ) : (
            (asc_clkrate == 2'd3) ? INC_44K10_25 :
            (asc_clkrate == 2'd2) ? INC_22K05_25 : INC_22K25_25
        );

    reg  [23:0] sample_acc = 24'd0;
    wire [24:0] sample_sum = {1'b0, sample_acc} + {1'b0, rate_inc};
    wire        sample_tick = sample_sum[24];
    assign dbg_sample_tick = sample_tick;

    always @(posedge clk_25 or negedge rst_n_25) begin
        if (!rst_n_25)
            sample_acc <= 24'd0;
        else
            sample_acc <= sample_sum[23:0];
    end

    // -------------------------------------------------------------------------
    // Register Read/Write Helpers
    // -------------------------------------------------------------------------
    function [7:0] read_reg;
        input [7:0] lo;
        reg [1:0] vc;
        begin
            vc = lo[4:3];
            if (lo >= 8'h10 && lo <= 8'h2F) begin
                case (lo[2:0])
                    3'd0: read_reg = lo[2] ? wt_incr[vc][31:24] : wt_phase[vc][31:24];
                    3'd1: read_reg = wt_phase[vc][23:16];
                    3'd2: read_reg = wt_phase[vc][15:8];
                    3'd3: read_reg = wt_phase[vc][7:0];
                    3'd4: read_reg = wt_incr[vc][31:24];
                    3'd5: read_reg = wt_incr[vc][23:16];
                    3'd6: read_reg = wt_incr[vc][15:8];
                    3'd7: read_reg = wt_incr[vc][7:0];
                endcase
            end else begin
                case (lo)
                    8'h00:   read_reg = 8'h00; // ASC version 0
                    8'h01:   read_reg = {6'd0, asc_mode};
                    8'h02:   read_reg = {1'b0, asc_ctrl};
                    8'h03:   read_reg = asc_fifo_mode;
                    8'h04:   read_reg = fifo_status_byte;
                    8'h05:   read_reg = asc_wavectrl;
                    8'h06:   read_reg = asc_vol;
                    8'h07:   read_reg = {6'd0, asc_clkrate};
                    8'h0F:   read_reg = asc_test;
                    default: read_reg = 8'h00;
                endcase
            end
        end
    endfunction

    // -------------------------------------------------------------------------
    // Volume Scaling Helper (shift-and-add, 0 multipliers)
    // -------------------------------------------------------------------------
    function signed [15:0] scale_pcm;
        input signed [15:0] s;
        input        [7:0]  vol;
        reg [2:0]  vol3;
        reg [3:0]  mult;
        reg signed [19:0] sx;
        reg signed [19:0] acc;
        begin
            vol3 = (vol[7:5] != 3'd0) ? vol[7:5] : vol[4:2];
            mult = (vol == 8'h00) ? 4'd0 : ({1'b0, vol3} + 4'd1);
            sx   = {{4{s[15]}}, s};
            acc  = (mult[3] ? (sx <<< 3) : 20'sd0) +
                   (mult[2] ? (sx <<< 2) : 20'sd0) +
                   (mult[1] ? (sx <<< 1) : 20'sd0) +
                   (mult[0] ? sx         : 20'sd0);
            scale_pcm = acc[18:3];
        end
    endfunction

    // -------------------------------------------------------------------------
    // CPU Bus FSM & Playback/Synth FSM (clk_25)
    // -------------------------------------------------------------------------
    localparam [2:0]
        CPU_IDLE     = 3'd0,
        CPU_RAM_RD1  = 3'd1,
        CPU_RAM_RD2  = 3'd2,
        CPU_RAM_WR2  = 3'd3,
        CPU_FIFO_WR2 = 3'd4;

    localparam [2:0]
        PB_IDLE    = 3'd0,
        PB_FIFO_A  = 3'd1,
        PB_FIFO_B  = 3'd2,
        PB_WT1     = 3'd3,
        PB_WT2     = 3'd4,
        PB_WT3     = 3'd5,
        PB_WT_DONE = 3'd6;

    reg [2:0]  cpu_st      = CPU_IDLE;
    reg [7:0]  cpu_hi_byte = 8'd0;
    reg [10:0] cpu_lat_addr = 11'd0;
    reg [7:0]  cpu_lat_lo  = 8'd0;

    reg [2:0]  pb_st       = PB_IDLE;
    reg        pb_had_a    = 1'b0;
    reg        pb_had_b    = 1'b0;
    reg [7:0]  pb_ch_a     = 8'h80;
    reg [9:0]  wt_acc      = 10'd0;

    reg signed [15:0] cdc_pcm_l = 16'sd0;
    reg signed [15:0] cdc_pcm_r = 16'sd0;
    reg               cdc_tgl_25 = 1'b0;

    wire [11:0] even_lo     = {addr[11:1], 1'b0};
    wire [11:0] odd_lo      = {addr[11:1], 1'b1};
    wire        cpu_reg_go  = req_valid && !req_ack && (cpu_st == CPU_IDLE) && addr[11];
    wire        fifo_clr_wr = cpu_reg_go && req_write &&
                              ((we_hi && even_lo[7:0] == 8'h03 && wdata[15]) ||
                               (we_lo && odd_lo[7:0]  == 8'h03 && wdata[7]));
    wire        stat_rd_clr = cpu_reg_go && !req_write && (addr[11:0] == 12'h804);
    wire        stat_wr_clr = cpu_reg_go &&  req_write && we_hi && (even_lo[7:0] == 8'h04);
    wire        mode_wr_hi  = cpu_reg_go &&  req_write && we_hi && (even_lo[7:0] == 8'h01);
    wire        mode_wr_lo  = cpu_reg_go &&  req_write && we_lo && (odd_lo[7:0]  == 8'h01);
    wire [1:0]  new_mode    = mode_wr_hi ? wdata[9:8] : wdata[1:0];
    wire        mode_change = (mode_wr_hi || mode_wr_lo) && (new_mode != asc_mode);

    // Port A combinational BRAM control
    wire cpu_mem_start = req_valid && !req_ack && (cpu_st == CPU_IDLE) && !addr[11];
    wire wr_a_attempt = (asc_mode == 2'd1) &&
                        ((cpu_mem_start && req_write && !addr[10] && (we_hi || we_lo)) ||
                         ((cpu_st == CPU_FIFO_WR2) && !cpu_lat_addr[10]));
    wire wr_b_attempt = (asc_mode == 2'd1) &&
                        ((cpu_mem_start && req_write &&  addr[10] && (we_hi || we_lo)) ||
                         ((cpu_st == CPU_FIFO_WR2) &&  cpu_lat_addr[10]));
    wire push_a = wr_a_attempt && (cnt_a < 11'd1024);
    wire push_b = wr_b_attempt && (cnt_b < 11'd1024);
    wire pop_a  = (pb_st == PB_IDLE) && sample_tick && (asc_mode == 2'd1) && !fifo_clr_wr && (cnt_a != 11'd0);
    wire pop_b  = (pb_st == PB_FIFO_A) && !fifo_clr_wr && (cnt_b != 11'd0);

    always @(*) begin
        bram_addr_a  = {addr[10:1], 1'b0};
        bram_we_a    = 1'b0;
        bram_wdata_a = wdata[15:8];

        if (cpu_st == CPU_IDLE) begin
            if (cpu_mem_start) begin
                if (asc_mode == 2'd1) begin
                    bram_addr_a  = addr[10] ? {1'b1, wr_ptr_b} : {1'b0, wr_ptr_a};
                    bram_wdata_a = we_hi ? wdata[15:8] : wdata[7:0];
                    if (req_write && (we_hi || we_lo))
                        bram_we_a = addr[10] ? (cnt_b < 11'd1024) : (cnt_a < 11'd1024);
                end else begin
                    if (!req_write) begin
                        bram_addr_a = {addr[10:1], 1'b0};
                    end else if (we_hi) begin
                        bram_addr_a  = {addr[10:1], 1'b0};
                        bram_wdata_a = wdata[15:8];
                        bram_we_a    = 1'b1;
                    end else if (we_lo) begin
                        bram_addr_a  = {addr[10:1], 1'b1};
                        bram_wdata_a = wdata[7:0];
                        bram_we_a    = 1'b1;
                    end
                end
            end
        end else if (cpu_st == CPU_RAM_RD1) begin
            bram_addr_a = {cpu_lat_addr[10:1], 1'b1};
        end else if (cpu_st == CPU_RAM_WR2) begin
            bram_addr_a  = {cpu_lat_addr[10:1], 1'b1};
            bram_wdata_a = cpu_lat_lo;
            bram_we_a    = 1'b1;
        end else if (cpu_st == CPU_FIFO_WR2) begin
            bram_addr_a  = cpu_lat_addr[10] ? {1'b1, wr_ptr_b} : {1'b0, wr_ptr_a};
            bram_wdata_a = cpu_lat_lo;
            bram_we_a    = cpu_lat_addr[10] ? (cnt_b < 11'd1024) : (cnt_a < 11'd1024);
        end
    end

    // Port B combinational BRAM control
    always @(*) begin
        case (pb_st)
            PB_IDLE:  bram_addr_b = (asc_mode == 2'd1) ? {1'b0, rd_ptr_a} : {2'd0, wt_idx0};
            PB_FIFO_A:bram_addr_b = {1'b1, rd_ptr_b};
            PB_WT1:   bram_addr_b = {2'd1, wt_idx1};
            PB_WT2:   bram_addr_b = {2'd2, wt_idx2};
            PB_WT3:   bram_addr_b = {2'd3, wt_idx3};
            default:  bram_addr_b = {2'd0, wt_idx0};
        endcase
    end

    task write_reg;
        input [7:0] lo;
        input [7:0] val;
        reg [1:0] vc;
        begin
            vc = lo[4:3];
            if (lo >= 8'h10 && lo <= 8'h2F) begin
                case (lo[2:0])
                    3'd0: wt_phase[vc][31:24] <= val;
                    3'd1: wt_phase[vc][23:16] <= val;
                    3'd2: wt_phase[vc][15:8]  <= val;
                    3'd3: wt_phase[vc][7:0]   <= val;
                    3'd4: wt_incr[vc][31:24]  <= val;
                    3'd5: wt_incr[vc][23:16]  <= val;
                    3'd6: wt_incr[vc][15:8]   <= val;
                    3'd7: wt_incr[vc][7:0]    <= val;
                endcase
            end else begin
                case (lo)
                    8'h01: asc_mode      <= val[1:0];
                    8'h02: asc_ctrl      <= val[6:0];
                    8'h03: asc_fifo_mode <= val;
                    8'h04: fifo_stat_reg <= val[3:0];
                    8'h05: asc_wavectrl  <= val;
                    8'h06: asc_vol       <= val;
                    8'h07: asc_clkrate   <= val[1:0];
                    8'h0F: asc_test      <= val;
                    default: ;
                endcase
            end
        end
    endtask

    integer vi;
    always @(posedge clk_25 or negedge rst_n_25) begin
        if (!rst_n_25) begin
            req_ack       <= 1'b0;
            rdata         <= 16'd0;
            cpu_st        <= CPU_IDLE;
            cpu_hi_byte   <= 8'd0;
            cpu_lat_addr  <= 11'd0;
            cpu_lat_lo    <= 8'd0;

            asc_mode      <= 2'd0;
            asc_ctrl      <= 7'd0;
            asc_fifo_mode <= 8'd0;
            fifo_stat_reg <= 4'd0;
            asc_wavectrl  <= 8'd0;
            asc_vol       <= 8'd0;
            asc_clkrate   <= 2'd0;
            asc_test      <= 8'd0;
            for (vi = 0; vi < 4; vi = vi + 1) begin
                wt_phase[vi] <= 32'd0;
                wt_incr[vi]  <= 32'd0;
            end

            wr_ptr_a      <= 10'd0;
            rd_ptr_a      <= 10'd0;
            cnt_a         <= 11'd0;
            wr_ptr_b      <= 10'd0;
            rd_ptr_b      <= 10'd0;
            cnt_b         <= 11'd0;
            fifo_stat_lat <= 4'b0000;
            irq_pend      <= 1'b0;

            pb_st      <= PB_IDLE;
            pb_had_a   <= 1'b0;
            pb_had_b   <= 1'b0;
            pb_ch_a    <= 8'h80;
            wt_acc     <= 10'd0;
            cdc_pcm_l  <= 16'sd0;
            cdc_pcm_r  <= 16'sd0;
            cdc_tgl_25 <= 1'b0;
            dbg_pcm_l  <= 16'sd0;
            dbg_pcm_r  <= 16'sd0;
        end else begin
            req_ack <= 1'b0;

            if (stat_rd_clr || stat_wr_clr) begin
                fifo_stat_lat <= 4'b0000;
                irq_pend      <= 1'b0;
            end
            if (mode_change) begin
                irq_pend <= 1'b0;
                if (new_mode == 2'd0)
                    fifo_stat_lat <= 4'b0000;
            end

            // --- FIFO pointer / counter & latched status updates ---
            if (fifo_clr_wr) begin
                wr_ptr_a      <= 10'd0;
                rd_ptr_a      <= 10'd0;
                cnt_a         <= 11'd0;
                wr_ptr_b      <= 10'd0;
                rd_ptr_b      <= 10'd0;
                cnt_b         <= 11'd0;
                fifo_stat_lat <= 4'b1111;
                irq_pend      <= 1'b0;
            end else begin
                if (push_a) wr_ptr_a <= wr_ptr_a + 10'd1;
                if (pop_a)  rd_ptr_a <= rd_ptr_a + 10'd1;
                case ({push_a, pop_a})
                    2'b10: begin
                        cnt_a <= cnt_a + 11'd1;
                        if (cnt_a == 11'd1023)
                            fifo_stat_lat[1:0] <= 2'b10;
                        else if (cnt_a >= 11'd512)
                            fifo_stat_lat[1:0] <= 2'b00;
                        else
                            fifo_stat_lat[1] <= 1'b0;
                    end
                    2'b01: begin
                        cnt_a <= cnt_a - 11'd1;
                        if (cnt_a == 11'd513) begin
                            fifo_stat_lat[1:0] <= 2'b01;
                            irq_pend           <= 1'b1;
                        end else if (cnt_a == 11'd1) begin
                            fifo_stat_lat[1:0] <= 2'b11;
                            irq_pend           <= 1'b1;
                        end else if (cnt_a == 11'd1024) begin
                            fifo_stat_lat[1]   <= 1'b0;
                        end
                    end
                    default: begin
                        if (wr_a_attempt && !pop_a && (cnt_a == 11'd1024))
                            fifo_stat_lat[1:0] <= 2'b10;
                    end
                endcase

                if (push_b) wr_ptr_b <= wr_ptr_b + 10'd1;
                if (pop_b)  rd_ptr_b <= rd_ptr_b + 10'd1;
                case ({push_b, pop_b})
                    2'b10: begin
                        cnt_b <= cnt_b + 11'd1;
                        if (cnt_b == 11'd1023)
                            fifo_stat_lat[3:2] <= 2'b10;
                        else if (cnt_b >= 11'd512)
                            fifo_stat_lat[3:2] <= 2'b00;
                        else
                            fifo_stat_lat[3] <= 1'b0;
                    end
                    2'b01: begin
                        cnt_b <= cnt_b - 11'd1;
                        if (cnt_b == 11'd513) begin
                            fifo_stat_lat[3:2] <= 2'b01;
                            irq_pend           <= 1'b1;
                        end else if (cnt_b == 11'd1) begin
                            fifo_stat_lat[3:2] <= 2'b11;
                            irq_pend           <= 1'b1;
                        end else if (cnt_b == 11'd1024) begin
                            fifo_stat_lat[3]   <= 1'b0;
                        end
                    end
                    default: begin
                        if (wr_b_attempt && !pop_b && (cnt_b == 11'd1024))
                            fifo_stat_lat[3:2] <= 2'b10;
                    end
                endcase
            end

            // --- Playback & Wavetable Synth FSM ---
            case (pb_st)
                PB_IDLE: begin
                    if (sample_tick) begin
                        if (asc_mode == 2'd0) begin
                            cdc_pcm_l  <= 16'sd0;
                            cdc_pcm_r  <= 16'sd0;
                            dbg_pcm_l  <= 16'sd0;
                            dbg_pcm_r  <= 16'sd0;
                            cdc_tgl_25 <= ~cdc_tgl_25;
                        end else if (asc_mode == 2'd1) begin
                            pb_had_a <= !fifo_clr_wr && (cnt_a != 11'd0);
                            pb_st    <= PB_FIFO_A;
                        end else begin
                            wt_phase[0][23:0] <= wt_phase[0][23:0] + wt_incr[0][23:0];
                            pb_st             <= PB_WT1;
                        end
                    end
                end

                PB_FIFO_A: begin
                    pb_ch_a  <= pb_had_a ? bram_rdata_b : 8'h80;
                    pb_had_b <= !fifo_clr_wr && (cnt_b != 11'd0);
                    pb_st    <= PB_FIFO_B;
                end

                PB_FIFO_B: begin
                    begin : fifo_emit
                        reg [7:0] u_l, u_r;
                        reg signed [15:0] s_l, s_r;
                        u_l = pb_ch_a;
                        u_r = asc_ctrl[1] ? (pb_had_b ? bram_rdata_b : 8'h80) : pb_ch_a;
                        s_l = scale_pcm({~u_l[7], u_l[6:0], 8'h00}, asc_vol);
                        s_r = scale_pcm({~u_r[7], u_r[6:0], 8'h00}, asc_vol);
                        cdc_pcm_l  <= s_l;
                        cdc_pcm_r  <= s_r;
                        dbg_pcm_l  <= s_l;
                        dbg_pcm_r  <= s_r;
                        cdc_tgl_25 <= ~cdc_tgl_25;
                        pb_st      <= PB_IDLE;
                    end
                end

                PB_WT1: begin
                    wt_acc            <= {2'd0, bram_rdata_b};
                    wt_phase[1][23:0] <= wt_phase[1][23:0] + wt_incr[1][23:0];
                    pb_st             <= PB_WT2;
                end

                PB_WT2: begin
                    wt_acc            <= wt_acc + {2'd0, bram_rdata_b};
                    wt_phase[2][23:0] <= wt_phase[2][23:0] + wt_incr[2][23:0];
                    pb_st             <= PB_WT3;
                end

                PB_WT3: begin
                    wt_acc            <= wt_acc + {2'd0, bram_rdata_b};
                    wt_phase[3][23:0] <= wt_phase[3][23:0] + wt_incr[3][23:0];
                    pb_st             <= PB_WT_DONE;
                end

                PB_WT_DONE: begin
                    begin : wt_emit
                        reg [9:0] sum_u10;
                        reg [7:0] u8;
                        reg signed [15:0] s16;
                        sum_u10    = wt_acc + {2'd0, bram_rdata_b};
                        u8         = (sum_u10[9:8] != 2'd0) ? 8'hFF : sum_u10[7:0];
                        s16        = scale_pcm({~u8[7], u8[6:0], 8'h00}, asc_vol);
                        cdc_pcm_l  <= s16;
                        cdc_pcm_r  <= s16;
                        dbg_pcm_l  <= s16;
                        dbg_pcm_r  <= s16;
                        cdc_tgl_25 <= ~cdc_tgl_25;
                        pb_st      <= PB_IDLE;
                    end
                end

                default: pb_st <= PB_IDLE;
            endcase

            // --- CPU Bus FSM ---
            case (cpu_st)
                CPU_IDLE: begin
                    if (req_valid && !req_ack) begin
                        if (addr[11]) begin
                            req_ack <= 1'b1;
                            rdata   <= {read_reg(even_lo[7:0]), read_reg(odd_lo[7:0])};
                            if (req_write) begin
                                if (we_hi) write_reg(even_lo[7:0], wdata[15:8]);
                                if (we_lo) write_reg(odd_lo[7:0],  wdata[7:0]);
                            end
                        end else if (asc_mode == 2'd1) begin
                            if (!req_write) begin
                                rdata   <= 16'h0000;
                                req_ack <= 1'b1;
                            end else if (we_hi && we_lo) begin
                                cpu_lat_addr <= addr[10:0];
                                cpu_lat_lo   <= wdata[7:0];
                                cpu_st       <= CPU_FIFO_WR2;
                            end else begin
                                req_ack <= 1'b1;
                            end
                        end else begin
                            if (!req_write) begin
                                cpu_lat_addr <= addr[10:0];
                                cpu_st       <= CPU_RAM_RD1;
                            end else if (we_hi && we_lo) begin
                                cpu_lat_addr <= addr[10:0];
                                cpu_lat_lo   <= wdata[7:0];
                                cpu_st       <= CPU_RAM_WR2;
                            end else begin
                                req_ack <= 1'b1;
                            end
                        end
                    end
                end

                CPU_RAM_RD1: begin
                    cpu_hi_byte <= bram_rdata_a;
                    cpu_st      <= CPU_RAM_RD2;
                end

                CPU_RAM_RD2: begin
                    rdata   <= {cpu_hi_byte, bram_rdata_a};
                    req_ack <= 1'b1;
                    cpu_st  <= CPU_IDLE;
                end

                CPU_RAM_WR2,
                CPU_FIFO_WR2: begin
                    req_ack <= 1'b1;
                    cpu_st  <= CPU_IDLE;
                end

                default: cpu_st <= CPU_IDLE;
            endcase
        end
    end

    // -------------------------------------------------------------------------
    // clk_25 -> clk_24 Toggle CDC + Philips I2S Transmitter (44.118 kHz)
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg cdc_tgl_s0 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg cdc_tgl_s1 = 1'b0;
    reg cdc_tgl_s2 = 1'b0;

    reg [15:0] hold_l = 16'd0;
    reg [15:0] hold_r = 16'd0;
    reg [15:0] shift_l = 16'd0;
    reg [15:0] shift_r = 16'd0;

    reg [1:0]  bclk_div   = 2'd0;
    reg [6:0]  frame_bclk = 7'd0; // 0..67 (68 BCLKs/frame -> 24MHz/8/68 = 44117.65 Hz)

    always @(posedge clk_24 or negedge rst_n_24) begin
        if (!rst_n_24) begin
            cdc_tgl_s0   <= 1'b0;
            cdc_tgl_s1   <= 1'b0;
            cdc_tgl_s2   <= 1'b0;
            hold_l       <= 16'd0;
            hold_r       <= 16'd0;
            shift_l      <= 16'd0;
            shift_r      <= 16'd0;
            bclk_div     <= 2'd0;
            frame_bclk   <= 7'd0;
            audio_bclk   <= 1'b0;
            audio_daclrc <= 1'b0;
            audio_dacdat <= 1'b0;
        end else begin
            cdc_tgl_s0 <= cdc_tgl_25;
            cdc_tgl_s1 <= cdc_tgl_s0;
            cdc_tgl_s2 <= cdc_tgl_s1;
            if (cdc_tgl_s1 != cdc_tgl_s2) begin
                hold_l <= cdc_pcm_l;
                hold_r <= cdc_pcm_r;
            end

            if (bclk_div == 2'd3) begin
                bclk_div <= 2'd0;
                if (!audio_bclk) begin
                    audio_bclk <= 1'b1;
                end else begin
                    audio_bclk <= 1'b0;
                    if (frame_bclk == 7'd67) begin
                        frame_bclk   <= 7'd0;
                        shift_l      <= hold_l;
                        shift_r      <= hold_r;
                        audio_daclrc <= 1'b0;
                        audio_dacdat <= 1'b0;
                    end else begin
                        frame_bclk <= frame_bclk + 7'd1;
                        if (frame_bclk == 7'd33) begin
                            audio_daclrc <= 1'b1;
                            audio_dacdat <= 1'b0;
                        end else if (frame_bclk < 7'd16) begin
                            audio_dacdat <= shift_l[15 - frame_bclk[3:0]];
                        end else if (frame_bclk >= 7'd34 && frame_bclk < 7'd50) begin
                            audio_dacdat <= shift_r[15 - (frame_bclk - 7'd34)];
                        end else begin
                            audio_dacdat <= 1'b0;
                        end
                    end
                end
            end else begin
                bclk_div <= bclk_div + 2'd1;
            end
        end
    end

endmodule
