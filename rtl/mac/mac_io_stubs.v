// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Motherboard I/O Probe Stubs ($50F0_4000 - $50F2_3FFF)
// Handles Z8530 SCC (0x4744 baud probe + TX ready), NCR 53C80 SCSI
// (bus-free), and SWIM/IWM so unpatched Mac IIci ROM boots cleanly.

`timescale 1ns / 1ps

module mac_io_stubs (
    input  wire        clk,
    input  wire        rst_n,

    input  wire        req_valid,
    input  wire        req_write,
    input  wire [23:0] addr,
    input  wire        we_hi,
    input  wire        we_lo,
    input  wire [15:0] wdata,
    output reg         req_ack,
    output reg  [15:0] rdata
);

    // Z8530 SCC Channel A & Channel B minimal state
    reg [3:0] scc_ptr_a = 4'd0;
    reg [3:0] scc_ptr_b = 4'd0;
    reg [7:0] scc_wr2   = 8'd0;
    reg [7:0] scc_wr12_a = 8'd0, scc_wr13_a = 8'd0;
    reg [7:0] scc_wr12_b = 8'd0, scc_wr13_b = 8'd0;
    reg [7:0] scc_wr14_a = 8'd0, scc_wr14_b = 8'd0;
    reg [7:0] scc_wr15_a = 8'hF8, scc_wr15_b = 8'hF8;

    // SWIM/IWM mode register stub
    reg [4:0] iwm_mode = 5'd0;

    wire is_scc   = (addr[17:12] == 6'h04); // +0x04xxx (e.g. $50F0_4xxx)
    wire is_scsi  = (addr[17:12] == 6'h10) || (addr[17:12] == 6'h12) || (addr[17:12] == 6'h06);
    wire is_swim  = (addr[17:13] == 5'h0B); // +0x16000 - +0x17FFF ($50F1_6000 - $50F1_7FFF)

    function [7:0] read_byte;
        input [11:0] lo;
        reg          ch_a;
        reg          is_data;
        begin
            if (is_scc) begin
                // Standard Mac IIci SCC address decode: A1=chan (1=A, 0=B), A2=data/ctrl (1=data, 0=ctrl)
                ch_a    = lo[1];
                is_data = lo[2];
                if (is_data) begin
                    read_byte = 8'h00;
                end else if (ch_a) begin
                    case (scc_ptr_a)
                        // RR0: TxUnderrun/EOM=1, CTS=1, Sync/Hunt=1 (idle), DCD=1, TxBufEmpty=1
                        4'd0:    read_byte = 8'h7C;
                        4'd1:    read_byte = 8'h01; // All sent
                        4'd2:    read_byte = scc_wr2;
                        4'd3:    read_byte = 8'h00; // No pending interrupts
                        4'd10:   read_byte = 8'h00; // No clocks missing / carrier clear
                        4'd12:   read_byte = scc_wr12_a;
                        4'd13:   read_byte = scc_wr13_a;
                        4'd14:   read_byte = scc_wr14_a;
                        4'd15:   read_byte = scc_wr15_a;
                        default: read_byte = 8'h00;
                    endcase
                end else begin
                    case (scc_ptr_b)
                        // RR0: TxUnderrun/EOM=1, CTS=1, Sync/Hunt=1 (idle), DCD=1, TxBufEmpty=1
                        4'd0:    read_byte = 8'h7C;
                        4'd1:    read_byte = 8'h01; // All sent
                        4'd2:    read_byte = scc_wr2;
                        4'd3:    read_byte = 8'h00; // No pending interrupts
                        4'd10:   read_byte = 8'h00; // No clocks missing / carrier clear
                        4'd12:   read_byte = scc_wr12_b;
                        4'd13:   read_byte = scc_wr13_b;
                        4'd14:   read_byte = scc_wr14_b;
                        4'd15:   read_byte = scc_wr15_b;
                        default: read_byte = 8'h00;
                    endcase
                end
            end else if (is_scsi) begin
                read_byte = 8'h00; // Bus free, no initiator/target asserted
            end else if (is_swim) begin
                // Bit 7 is active-low SENSE (1 = no internal floppy drive / no disk in place)
                read_byte = (addr[12:9] == 4'hE) ? {1'b1, 2'b00, iwm_mode} : 8'h80;
            end else begin
                read_byte = 8'h00;
            end
        end
    endfunction

    task write_byte;
        input [11:0] lo;
        input [7:0]  val;
        reg          ch_a;
        reg          is_data;
        reg [3:0]    cur_ptr;
        begin
            if (is_scc) begin
                ch_a    = lo[1];
                is_data = lo[2];
                if (!is_data) begin
                    cur_ptr = ch_a ? scc_ptr_a : scc_ptr_b;
                    if (cur_ptr == 4'd0) begin
                        // Z8530 Point High: WR0 bits[5:3]==3'b001 selects RR/WR 8..15
                        if (ch_a) scc_ptr_a <= {(val[5:3] == 3'b001), val[2:0]};
                        else      scc_ptr_b <= {(val[5:3] == 3'b001), val[2:0]};
                    end else begin
                        if (ch_a) scc_ptr_a <= 4'd0;
                        else      scc_ptr_b <= 4'd0;
                        case (cur_ptr)
                            4'd2: scc_wr2 <= val;
                            4'd9: begin
                                if (val[7:6] == 2'b11) begin
                                    scc_ptr_a  <= 4'd0;
                                    scc_ptr_b  <= 4'd0;
                                    scc_wr2    <= 8'd0;
                                    scc_wr12_a <= 8'd0;
                                    scc_wr13_a <= 8'd0;
                                    scc_wr14_a <= 8'd0;
                                    scc_wr15_a <= 8'hF8;
                                    scc_wr12_b <= 8'd0;
                                    scc_wr13_b <= 8'd0;
                                    scc_wr14_b <= 8'd0;
                                    scc_wr15_b <= 8'hF8;
                                end else if (val[7:6] == 2'b10) begin
                                    scc_ptr_a  <= 4'd0;
                                    scc_wr12_a <= 8'd0;
                                    scc_wr13_a <= 8'd0;
                                    scc_wr14_a <= 8'd0;
                                    scc_wr15_a <= 8'hF8;
                                end else if (val[7:6] == 2'b01) begin
                                    scc_ptr_b  <= 4'd0;
                                    scc_wr12_b <= 8'd0;
                                    scc_wr13_b <= 8'd0;
                                    scc_wr14_b <= 8'd0;
                                    scc_wr15_b <= 8'hF8;
                                end
                            end
                            4'd12: if (ch_a) scc_wr12_a <= val; else scc_wr12_b <= val;
                            4'd13: if (ch_a) scc_wr13_a <= val; else scc_wr13_b <= val;
                            4'd14: if (ch_a) scc_wr14_a <= val; else scc_wr14_b <= val;
                            4'd15: if (ch_a) scc_wr15_a <= val & 8'hFA; else scc_wr15_b <= val & 8'hFA;
                            default: ;
                        endcase
                    end
                end
            end else if (is_swim) begin
                if (addr[12:9] == 4'hF)
                    iwm_mode <= val[4:0];
            end
        end
    endtask

    wire [11:0] even_lo = {addr[11:1], 1'b0};
    wire [11:0] odd_lo  = {addr[11:1], 1'b1};

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            scc_ptr_a     <= 4'd0;
            scc_ptr_b     <= 4'd0;
            scc_wr2       <= 8'd0;
            scc_wr12_a    <= 8'd0;
            scc_wr13_a    <= 8'd0;
            scc_wr12_b    <= 8'd0;
            scc_wr13_b    <= 8'd0;
            scc_wr14_a    <= 8'd0;
            scc_wr14_b    <= 8'd0;
            scc_wr15_a    <= 8'hF8;
            scc_wr15_b    <= 8'hF8;
            iwm_mode      <= 5'd0;
            req_ack       <= 1'b0;
            rdata         <= 16'd0;
        end else begin
            req_ack <= 1'b0;
            if (req_valid && !req_ack) begin
                req_ack <= 1'b1;
                rdata   <= {read_byte(even_lo), read_byte(odd_lo)};
                if (req_write) begin
                    if (we_hi) write_byte(even_lo, wdata[15:8]);
                    if (we_lo) write_byte(odd_lo,  wdata[7:0]);
                end else if (is_scc) begin
                    // Reading RRn != 0 resets SCC register pointer on active channel
                    if (!addr[2]) begin
                        if (addr[1]) scc_ptr_a <= 4'd0;
                        else         scc_ptr_b <= 4'd0;
                    end
                end
            end
        end
    end

endmodule
