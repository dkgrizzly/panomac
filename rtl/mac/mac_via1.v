// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 6522 VIA1 ($50F0_0000 - $50F0_1FFF)
// Implements 6522 registers at 512-byte stride (addr[12:9]), 781.25 kHz
// E-clock Timer 1 & Timer 2, shift register ADB idle stub, 60.15 Hz VBL,
// 1 Hz RTC tick, Port A machine ID strap (0xC7 -> 0x46 masked IIci), and Port B RTC/PRAM pins.

`timescale 1ns / 1ps

module mac_via1 #(
    parameter integer SIM_FAST_TICK = 0,
    parameter integer CPU_CLK_MHZ   = 25
) (
    input  wire        clk,
    input  wire        rst_n,

    // 16-bit big-endian 68k bus access
    input  wire        req_valid,
    input  wire        req_write,
    input  wire [12:0] addr,
    input  wire        we_hi,
    input  wire        we_lo,
    input  wire [15:0] wdata,
    output reg         req_ack,
    output reg  [15:0] rdata,

    // External Port B RTC/PRAM wires & Port A strap
    output wire        rtc_enb_n,
    output wire        rtc_clk,
    output wire        rtc_data_out,
    input  wire        rtc_data_in,
    output wire        tick_1hz,
    input  wire [7:0]  porta_strap,
    input  wire        adb_pwr_trig,

    output wire        via1_irq
);

    // 781.25 kHz E-clock (clk_25 / 32), 60.15 Hz VBL (~13000 E-clocks), 1 Hz (~781250 E-clocks)
    localparam [19:0] VBL_PERIOD = (SIM_FAST_TICK != 0) ? 20'd500 :
                                   (CPU_CLK_MHZ <= 18)  ? 20'd8667 :
                                   (CPU_CLK_MHZ <= 22)  ? 20'd10391 :
                                                          20'd13000;
    localparam [19:0] HZ_PERIOD  = (SIM_FAST_TICK != 0) ? 20'd2000 :
                                   (CPU_CLK_MHZ <= 18)  ? 20'd520833 :
                                   (CPU_CLK_MHZ <= 22)  ? 20'd625000 :
                                                          20'd781250;

    reg [7:0]  out_b = 8'hFF;
    reg [7:0]  out_a = 8'hFF;
    reg [7:0]  dir_b = 8'h00;
    reg [7:0]  dir_a = 8'h00;

    reg [15:0] t1c = 16'hFFFF;
    reg [15:0] t1l = 16'hFFFF;
    reg        t1_active = 1'b0;
    reg [15:0] t2c = 16'hFFFF;
    reg [7:0]  t2l = 8'hFF;
    reg        t2_active = 1'b0;

    reg [7:0]  sr      = 8'h00;
    reg        sr_busy = 1'b0;
    reg [3:0]  sr_cnt  = 4'd0;
    reg [7:0]  acr     = 8'h00;
    reg [7:0]  pcr     = 8'h00;
    reg [6:0]  ifr     = 7'd0;
    reg [6:0]  ier     = 7'd0;

    reg [4:0]  e_div   = 5'd0;
    reg [19:0] vbl_cnt = 20'd0;
    reg [19:0] hz_cnt  = 20'd0;
    reg        hz_pulse = 1'b0;

    // Minimal Virtual ADB Keyboard (default addr 2, Handler ID 1) for Power-Key (0x7F 0x7F)
    reg [3:0]  adb_addr           = 4'h2;
    reg [1:0]  adb_resp_len       = 2'd0;
    reg [1:0]  adb_byte_idx       = 2'd0;
    reg [7:0]  adb_resp0          = 8'h00;
    reg [7:0]  adb_resp1          = 8'h00;
    reg        adb_last_byte_ok   = 1'b0;
    reg [1:0]  adb_listen_len     = 2'd0;
    reg [1:0]  adb_listen_idx     = 2'd0;
    reg [7:0]  adb_listen_b0      = 8'h00;
    reg        adb_pwr_press_pend = 1'b0;
    reg        adb_pwr_rel_pend   = 1'b0;

    wire       adb_pend     = adb_pwr_press_pend || adb_pwr_rel_pend;
    wire       adb_st_idle  = (dir_b[5:4] == 2'b11) && (out_b[5:4] == 2'b11);
    wire       adb_st_cmd   = (dir_b[5:4] == 2'b11) && (out_b[5:4] == 2'b00);
    wire       adb_st_data  = (dir_b[5:4] == 2'b11) && (out_b[5:4] == 2'b01 || out_b[5:4] == 2'b10);
    // vFDBInt (Port B[3]):
    //   - ST=1/2 data phase: 1 when valid byte returned, 0 on timeout/end-of-packet
    //   - ST=0/3 cmd/idle:   0 when SRQ pending (power key queued), 1 when idle
    wire       adb_vfdbint  = adb_st_data ? adb_last_byte_ok :
                              (adb_st_cmd || adb_st_idle) ? ~adb_pend : 1'b1;

    wire [7:0] pin_a = (out_a & dir_a) | (porta_strap & ~dir_a);
    wire [7:0] pin_b = {
        (dir_b[7] ? out_b[7] : 1'b1),
        (dir_b[6] ? out_b[6] : 1'b1),
        (dir_b[5] ? out_b[5] : 1'b1),
        (dir_b[4] ? out_b[4] : 1'b1),
        (dir_b[3] ? out_b[3] : adb_vfdbint), // vFDBInt
        (dir_b[2] ? out_b[2] : 1'b1), // rtc_enb_n
        (dir_b[1] ? out_b[1] : 1'b0), // rtc_clk
        (dir_b[0] ? out_b[0] : rtc_data_in)
    };

    assign rtc_enb_n    = pin_b[2];
    assign rtc_clk      = pin_b[1];
    assign rtc_data_out = pin_b[0];
    assign tick_1hz     = hz_pulse;

    wire ifr7 = |(ifr & ier);
    assign via1_irq = ifr7;

    wire [3:0] reg_sel = addr[12:9];
    wire       any_we  = req_write && (we_hi || we_lo);
    wire [7:0] wbyte   = we_hi ? wdata[15:8] : wdata[7:0];

    wire       e_tick  = (e_div == 5'd31);
    wire       cpu_acc = req_valid && !req_ack;
    wire       cpu_wr  = cpu_acc && any_we;
    wire       cpu_rd  = cpu_acc && !any_we;

    wire [6:0] ifr_clr =
        (cpu_wr  && reg_sel == 4'hD)                                                       ? wbyte[6:0] :
        (cpu_acc && reg_sel == 4'h1)                                                       ? 7'b0000011 :
        ((cpu_rd && reg_sel == 4'h4) || (cpu_wr && (reg_sel == 4'h5 || reg_sel == 4'h7))) ? 7'b1000000 :
        ((cpu_rd && reg_sel == 4'h8) || (cpu_wr && reg_sel == 4'h9))                       ? 7'b0100000 :
        (cpu_acc && reg_sel == 4'hA)                                                       ? 7'b0000100 :
        7'b0000000;

    wire [6:0] ifr_set = {
        e_tick && (t1c == 16'd0) && t1_active && !(cpu_wr && reg_sel == 4'h5),
        e_tick && !acr[5] && (t2c == 16'd0) && t2_active && !(cpu_wr && reg_sel == 4'h9),
        1'b0,
        1'b0,
        e_tick && sr_busy && (sr_cnt == 4'd0) && !(cpu_wr && reg_sel == 4'hA),
        e_tick && (vbl_cnt + 20'd1 >= VBL_PERIOD),
        e_tick && (hz_cnt  + 20'd1 >= HZ_PERIOD)
    };

    reg [7:0] reg_rd;
    always @(*) begin
        case (reg_sel)
            4'h0: reg_rd = pin_b;
            4'h1: reg_rd = pin_a;
            4'h2: reg_rd = dir_b;
            4'h3: reg_rd = dir_a;
            4'h4: reg_rd = t1c[7:0];
            4'h5: reg_rd = t1c[15:8];
            4'h6: reg_rd = t1l[7:0];
            4'h7: reg_rd = t1l[15:8];
            4'h8: reg_rd = t2c[7:0];
            4'h9: reg_rd = t2c[15:8];
            4'hA: reg_rd = sr;
            4'hB: reg_rd = acr;
            4'hC: reg_rd = pcr;
            4'hD: reg_rd = {ifr7, ifr};
            4'hE: reg_rd = {1'b1, ier};
            default: reg_rd = pin_a;
        endcase
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            out_b     <= 8'hFF;
            out_a     <= 8'hFF;
            dir_b     <= 8'h00;
            dir_a     <= 8'h00;
            t1c       <= 16'hFFFF;
            t1l       <= 16'hFFFF;
            t1_active <= 1'b0;
            t2c       <= 16'hFFFF;
            t2l       <= 8'hFF;
            t2_active <= 1'b0;
            sr        <= 8'h00;
            sr_busy   <= 1'b0;
            sr_cnt    <= 4'd0;
            acr       <= 8'h00;
            pcr       <= 8'h00;
            ifr       <= 7'd0;
            ier       <= 7'd0;
            e_div     <= 5'd0;
            vbl_cnt   <= 20'd0;
            hz_cnt    <= 20'd0;
            hz_pulse  <= 1'b0;
            adb_addr           <= 4'h2;
            adb_resp_len       <= 2'd0;
            adb_byte_idx       <= 2'd0;
            adb_resp0          <= 8'h00;
            adb_resp1          <= 8'h00;
            adb_last_byte_ok   <= 1'b0;
            adb_listen_len     <= 2'd0;
            adb_listen_idx     <= 2'd0;
            adb_listen_b0      <= 8'h00;
            adb_pwr_press_pend <= 1'b0;
            adb_pwr_rel_pend   <= 1'b0;
            req_ack   <= 1'b0;
            rdata     <= 16'd0;
        end else begin
            req_ack  <= 1'b0;
            hz_pulse <= 1'b0;
            ifr      <= (ifr & ~ifr_clr) | ifr_set;

            if (adb_pwr_trig) begin
                adb_pwr_press_pend <= 1'b1;
                adb_pwr_rel_pend   <= 1'b1;
            end

            // E-clock divider (781.25 kHz @ 25 MHz)
            e_div <= e_div + 5'd1;
            if (e_div == 5'd31) begin
                // Timer 1
                if (t1c == 16'd0) begin
                    t1c <= t1l;
                    if (t1_active) begin
                        if (!acr[6])
                            t1_active <= 1'b0;
                    end
                end else begin
                    t1c <= t1c - 16'd1;
                end

                // Timer 2 (one-shot when !acr[5])
                if (!acr[5]) begin
                    if (t2c == 16'd0) begin
                        t2c <= 16'hFFFF;
                        if (t2_active) begin
                            t2_active <= 1'b0;
                        end
                    end else begin
                        t2c <= t2c - 16'd1;
                    end
                end

                // Shift register + Virtual ADB Keyboard completion (ADB uses CB2/SR)
                if (sr_busy) begin
                    if (sr_cnt == 4'd0) begin
                        sr_busy <= 1'b0;
                        if (adb_st_cmd && acr[4]) begin
                            adb_byte_idx     <= 2'd0;
                            adb_listen_idx   <= 2'd0;
                            adb_last_byte_ok <= 1'b0;
                            adb_listen_len   <= 2'd0;
                            if (sr[3:0] == 4'h0) begin
                                adb_addr           <= 4'h2;
                                adb_pwr_press_pend <= 1'b0;
                                adb_pwr_rel_pend   <= 1'b0;
                                adb_resp_len       <= 2'd0;
                            end else if (sr[7:4] == adb_addr && sr[3:0] == 4'hF) begin
                                adb_resp_len <= 2'd2;
                                adb_resp0    <= {4'b0110, adb_addr};
                                adb_resp1    <= 8'h01;
                            end else if (sr[7:4] == adb_addr && sr[3:0] == 4'hC) begin
                                if (adb_pwr_press_pend) begin
                                    adb_resp_len       <= 2'd2;
                                    adb_resp0          <= 8'h7F;
                                    adb_resp1          <= 8'h7F;
                                    adb_pwr_press_pend <= 1'b0;
                                end else if (adb_pwr_rel_pend) begin
                                    adb_resp_len       <= 2'd2;
                                    adb_resp0          <= 8'hFF;
                                    adb_resp1          <= 8'hFF;
                                    adb_pwr_rel_pend   <= 1'b0;
                                end else begin
                                    adb_resp_len <= 2'd0;
                                end
                            end else if (sr[7:4] == adb_addr && sr[3:0] == 4'hB) begin
                                adb_resp_len   <= 2'd0;
                                adb_listen_len <= 2'd2;
                            end else begin
                                adb_resp_len <= 2'd0;
                            end
                        end else if (adb_st_data && !acr[4]) begin
                            if (adb_byte_idx < adb_resp_len) begin
                                sr               <= (adb_byte_idx == 2'd0) ? adb_resp0 : adb_resp1;
                                adb_byte_idx     <= adb_byte_idx + 2'd1;
                                adb_last_byte_ok <= 1'b1;
                            end else begin
                                sr               <= 8'hFF;
                                adb_last_byte_ok <= 1'b0;
                            end
                        end else if (adb_st_data && acr[4]) begin
                            adb_last_byte_ok <= 1'b0;
                            if (adb_listen_idx < adb_listen_len) begin
                                if (adb_listen_idx == 2'd0)
                                    adb_listen_b0 <= sr;
                                else if (adb_listen_idx == 2'd1 && sr == 8'hFE)
                                    adb_addr <= adb_listen_b0[3:0];
                                adb_listen_idx <= adb_listen_idx + 2'd1;
                            end
                        end else if (!acr[4]) begin
                            sr               <= 8'hFF; // No ADB device response / timeout byte
                            adb_last_byte_ok <= 1'b0;
                        end
                    end else begin
                        sr_cnt <= sr_cnt - 4'd1;
                    end
                end

                // VBL CA1 tick (IFR[1])
                if (vbl_cnt + 20'd1 >= VBL_PERIOD) begin
                    vbl_cnt <= 20'd0;
                end else begin
                    vbl_cnt <= vbl_cnt + 20'd1;
                end

                // 1 Hz CA2 tick (IFR[0])
                if (hz_cnt + 20'd1 >= HZ_PERIOD) begin
                    hz_cnt   <= 20'd0;
                    hz_pulse <= 1'b1;
                end else begin
                    hz_cnt <= hz_cnt + 20'd1;
                end
            end

            // CPU register read/write (1 wait state registered ack)
            if (req_valid && !req_ack) begin
                req_ack <= 1'b1;
                rdata   <= {reg_rd, reg_rd};

                if (any_we) begin
                    case (reg_sel)
                        4'h0: begin
                            out_b <= wbyte;
                            if (dir_b[5:4] == 2'b11 && acr[3:2] == 2'b11 && wbyte[5:4] != out_b[5:4]) begin
                                if (wbyte[5:4] == 2'b11) begin
                                    sr_busy <= 1'b0;
                                end else begin
                                    sr_busy <= 1'b1;
                                    sr_cnt  <= 4'd8;
                                end
                            end
                        end
                        4'h1: out_a <= wbyte;
                        4'h2: dir_b <= wbyte;
                        4'h3: dir_a <= wbyte;
                        4'h4: t1l[7:0]  <= wbyte;
                        4'h5: begin
                            t1l[15:8] <= wbyte;
                            t1c       <= {wbyte, t1l[7:0]};
                            t1_active <= 1'b1;
                        end
                        4'h6: t1l[7:0]  <= wbyte;
                        4'h7: t1l[15:8] <= wbyte;
                        4'h8: t2l       <= wbyte;
                        4'h9: begin
                            t2c       <= {wbyte, t2l};
                            t2_active <= 1'b1;
                        end
                        4'hA: begin
                            sr      <= wbyte;
                            sr_busy <= 1'b1;
                            sr_cnt  <= 4'd8;
                        end
                        4'hB: acr <= wbyte;
                        4'hC: pcr <= wbyte;
                        4'hD: ; /* IFR cleared atomically via ifr_clr */
                        4'hE: begin
                            if (wbyte[7])
                                ier <= ier | wbyte[6:0];
                            else
                                ier <= ier & ~wbyte[6:0];
                        end
                        default: out_a <= wbyte;
                    endcase
                end
            end
        end
    end

endmodule
