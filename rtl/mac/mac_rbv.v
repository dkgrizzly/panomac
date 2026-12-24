// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Macintosh IIci RBV / VIA2 ($50F2_6000 - $50F2_7FFF)
// Implements RBV registers: 0x00 rBufB, 0x02 rSIFR, 0x03 rIFR,
// 0x10 rMonP, 0x12 rSIER, 0x13 rIER (masked 0x9F probe behavior),
// plus slot VBL interrupt generation and Level 2 IRQ aggregation.

`timescale 1ns / 1ps

module mac_rbv #(
    parameter integer SIM_FAST_TICK = 0,
    parameter integer CPU_CLK_MHZ   = 25
) (
    input  wire        clk,
    input  wire        rst_n,

    input  wire        req_valid,
    input  wire        req_write,
    input  wire [4:0]  addr,
    input  wire        we_hi,
    input  wire        we_lo,
    input  wire [15:0] wdata,
    output reg         req_ack,
    output reg  [15:0] rdata,

    input  wire [2:0]  mon_sense,
    input  wire [5:0]  slot_irqs,
    input  wire        asc_irq,
    input  wire        vid_en,
    input  wire        vid_vblank,

    output wire [1:0]  rbv_depth,
    output wire        rbv_vid_blank,
    output wire        rbv_power_off,
    output wire        rbv_irq
);

    // 60.15 Hz slot VBL tick at clk_25 (~415,627 cycles)
    localparam [18:0] VBL_CYCS = (SIM_FAST_TICK != 0) ? 19'd16000 :
                                 (CPU_CLK_MHZ <= 18)  ? 19'd277085 :
                                 (CPU_CLK_MHZ <= 22)  ? 19'd332502 :
                                                        19'd415627;

    reg [7:0]  buf_b = 8'hFF;
    reg [7:0]  mon_p = 8'h30;      // [5:3] = mon_sense (13" 640x480 = 3'b110), [2:0] depth
    reg [6:0]  sier  = 7'h00;      // bits 6:0 (bit 6 = video VBL, bits 5:0 = slots E..9)
    reg        vbl_irq_raw = 1'b0; // active-high internal latch for RBV VBL (rSIFR[6] active-low)
    reg [4:0]  ier   = 5'h00;      // bits [4:0], bits 6:5 always read 0, bit 7 reads 1
    reg [4:0]  ifr   = 5'h00;      // [4]=ASC, [3]=SCSI IRQ, [1]=any slot/VBL IRQ, [0]=SCSI DRQ
    reg [18:0] vbl_cnt = 19'd0;
    reg        vid_vblank_d = 1'b0;

    assign rbv_depth     = mon_p[1:0];
    assign rbv_vid_blank = mon_p[6];
    assign rbv_power_off = ~buf_b[2];

    // Active-low rSIFR: bit 6 = video VBL (!vbl_irq_raw), bits [5:0] = !slot_irqs
    wire [6:0] sifr_lo = {~vbl_irq_raw, ~slot_irqs};
    wire       any_slot_pend = (~sifr_lo & sier) != 7'd0;

    wire [4:0] live_ifr = {
        (ifr[4] | asc_irq),
        ifr[3],
        ifr[2],
        any_slot_pend,
        ifr[0]
    };

    wire ifr7 = |(live_ifr & ier);
    assign rbv_irq = ifr7;

    wire [7:0] mon_p_val = {mon_p[7:6], mon_sense, mon_p[2:0]};

    function [7:0] rbv_read_byte;
        input [4:0] a;
        begin
            case (a)
                5'h00:   rbv_read_byte = buf_b;
                5'h01:   rbv_read_byte = 8'h00;
                5'h02:   rbv_read_byte = {1'b1, sifr_lo};
                5'h03:   rbv_read_byte = {ifr7, 2'b00, live_ifr};
                5'h10:   rbv_read_byte = mon_p_val;
                5'h11:   rbv_read_byte = 8'h00;
                5'h12:   rbv_read_byte = {1'b1, sier};
                5'h13:   rbv_read_byte = {1'b1, 2'b00, ier};
                default: rbv_read_byte = 8'h00;
            endcase
        end
    endfunction

    task apply_write;
        input [4:0] a;
        input [7:0] val;
        begin
            case (a)
                5'h00: buf_b <= val;
                5'h02: begin
                    // Writing 0 to bit 6 acknowledges/clears RBV video VBL interrupt
                    if (!val[6])
                        vbl_irq_raw <= 1'b0;
                end
                5'h03: begin
                    // 6522/RBV rIFR is write-1-to-clear on bits [4:0] (bit 7 is ignored)
                    ifr <= ifr & ~val[4:0];
                    if (val[1])
                        vbl_irq_raw <= 1'b0;
                end
                5'h10: mon_p <= val;
                5'h12: begin
                    if (val[7])
                        sier <= sier | val[6:0];
                    else begin
                        sier <= sier & ~val[6:0];
                        if (val[6])
                            vbl_irq_raw <= 1'b0;
                    end
                end
                5'h13: begin
                    if (val[7])
                        ier <= ier | val[4:0];
                    else
                        ier <= ier & ~val[4:0];
                end
                default: ;
            endcase
        end
    endtask

    wire [4:0] even_a = {addr[4:1], 1'b0};
    wire [4:0] odd_a  = {addr[4:1], 1'b1};

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            buf_b       <= 8'hFF;
            mon_p       <= 8'h30;
            sier        <= 7'h00;
            vbl_irq_raw <= 1'b0;
            ier         <= 5'h00;
            ifr         <= 5'h00;
            vbl_cnt     <= 19'd0;
            vid_vblank_d<= 1'b0;
            req_ack     <= 1'b0;
            rdata       <= 16'd0;
        end else begin
            req_ack      <= 1'b0;
            vid_vblank_d <= vid_vblank;

            if (vid_en) begin
                if (vid_vblank && !vid_vblank_d)
                    vbl_irq_raw <= 1'b1;
                else if (!vid_vblank && vid_vblank_d)
                    vbl_irq_raw <= 1'b0;
            end else begin
                if (vbl_cnt + 19'd1 >= VBL_CYCS) begin
                    vbl_cnt     <= 19'd0;
                    vbl_irq_raw <= 1'b1;
                end else begin
                    vbl_cnt <= vbl_cnt + 19'd1;
                end
            end

            if (req_valid && !req_ack) begin
                req_ack <= 1'b1;
                rdata   <= {rbv_read_byte(even_a), rbv_read_byte(odd_a)};
                if (req_write) begin
                    if (we_hi) apply_write(even_a, wdata[15:8]);
                    if (we_lo) apply_write(odd_a,  wdata[7:0]);
                end
            end
        end
    end

endmodule
