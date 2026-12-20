// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Motherboard I/O Probe Stubs ($50F0_4000 - $50F2_5FFF)
// Handles Z8530 SCC (0x4744 baud probe + TX ready), NCR 53C80 SCSI
// (bus-free), Apple Sound Chip (version 0x00, empty FIFO), SWIM/IWM,
// and Ariel CLUT VDAC registers so unpatched Mac IIci ROM boots cleanly.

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
    reg [7:0] scc_wr12_a = 8'd0, scc_wr13_a = 8'd0;
    reg [7:0] scc_wr12_b = 8'd0, scc_wr13_b = 8'd0;
    reg [7:0] scc_wr14_a = 8'd0, scc_wr14_b = 8'd0;

    // ASC stub registers
    reg [7:0] asc_mode = 8'h00;
    reg [7:0] asc_ctrl = 8'h00;

    // Ariel CLUT VDAC stub
    reg [7:0] ariel_addr = 8'h00;
    reg [7:0] ariel_ctrl = 8'h00;
    reg [7:0] ariel_lut_idx = 8'h00;

    // SWIM/IWM mode register stub
    reg [4:0] iwm_mode = 5'd0;

    wire is_scc   = (addr[17:12] == 6'h04); // +0x04xxx (e.g. $50F0_4xxx)
    wire is_scsi  = (addr[17:12] == 6'h10) || (addr[17:12] == 6'h12) || (addr[17:12] == 6'h06);
    wire is_asc   = (addr[17:12] == 6'h14); // +0x14xxx (e.g. $50F1_4xxx)
    wire is_swim  = (addr[17:13] == 5'h0B); // +0x16000 - +0x17FFF ($50F1_6000 - $50F1_7FFF)
    wire is_ariel = (addr[17:12] == 6'h24); // +0x24xxx (e.g. $50F2_4xxx)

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
                        4'd0:    read_byte = 8'h2C; // Tx empty, DCD, CTS
                        4'd1:    read_byte = 8'h01; // All sent
                        4'd12:   read_byte = scc_wr12_a;
                        4'd13:   read_byte = scc_wr13_a;
                        4'd14:   read_byte = scc_wr14_a;
                        default: read_byte = 8'h00;
                    endcase
                end else begin
                    case (scc_ptr_b)
                        4'd0:    read_byte = 8'h2C;
                        4'd1:    read_byte = 8'h01;
                        4'd12:   read_byte = scc_wr12_b;
                        4'd13:   read_byte = scc_wr13_b;
                        4'd14:   read_byte = scc_wr14_b;
                        default: read_byte = 8'h00;
                    endcase
                end
            end else if (is_scsi) begin
                read_byte = 8'h00; // Bus free, no initiator/target asserted
            end else if (is_asc) begin
                case (lo[11:0])
                    12'h800: read_byte = 8'h00; // ASC version 0
                    12'h801: read_byte = asc_mode;
                    12'h802: read_byte = asc_ctrl;
                    12'h804: read_byte = 8'h05; // FIFO half/empty flags
                    default: read_byte = 8'h00;
                endcase
            end else if (is_swim) begin
                read_byte = (addr[12:9] == 4'hE) ? {3'b000, iwm_mode} : 8'h00;
            end else if (is_ariel) begin
                case (lo[3:0])
                    4'h0:    read_byte = ariel_addr;
                    4'h8:    read_byte = ariel_ctrl;
                    default: read_byte = 8'h00;
                endcase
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
        begin
            if (is_scc) begin
                ch_a    = lo[1];
                is_data = lo[2];
                if (!is_data) begin
                    if (ch_a) begin
                        if (scc_ptr_a == 4'd0) begin
                            scc_ptr_a <= val[3:0];
                        end else begin
                            case (scc_ptr_a)
                                4'd12: scc_wr12_a <= val;
                                4'd13: scc_wr13_a <= val;
                                4'd14: scc_wr14_a <= val;
                                default: ;
                            endcase
                            scc_ptr_a <= 4'd0;
                        end
                    end else begin
                        if (scc_ptr_b == 4'd0) begin
                            scc_ptr_b <= val[3:0];
                        end else begin
                            case (scc_ptr_b)
                                4'd12: scc_wr12_b <= val;
                                4'd13: scc_wr13_b <= val;
                                4'd14: scc_wr14_b <= val;
                                default: ;
                            endcase
                            scc_ptr_b <= 4'd0;
                        end
                    end
                end
            end else if (is_asc) begin
                case (lo[11:0])
                    12'h801: asc_mode <= val;
                    12'h802: asc_ctrl <= val;
                    default: ;
                endcase
            end else if (is_swim) begin
                if (addr[12:9] == 4'hF)
                    iwm_mode <= val[4:0];
            end else if (is_ariel) begin
                case (lo[3:0])
                    4'h0: begin
                        ariel_addr    <= val;
                        ariel_lut_idx <= 8'd0;
                    end
                    4'h4: begin
                        if (ariel_lut_idx == 8'd2) begin
                            ariel_lut_idx <= 8'd0;
                            ariel_addr    <= ariel_addr + 8'd1;
                        end else begin
                            ariel_lut_idx <= ariel_lut_idx + 8'd1;
                        end
                    end
                    4'h8: ariel_ctrl <= val;
                    default: ;
                endcase
            end
        end
    endtask

    wire [11:0] even_lo = {addr[11:1], 1'b0};
    wire [11:0] odd_lo  = {addr[11:1], 1'b1};

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            scc_ptr_a     <= 4'd0;
            scc_ptr_b     <= 4'd0;
            scc_wr12_a    <= 8'd0;
            scc_wr13_a    <= 8'd0;
            scc_wr12_b    <= 8'd0;
            scc_wr13_b    <= 8'd0;
            scc_wr14_a    <= 8'd0;
            scc_wr14_b    <= 8'd0;
            asc_mode      <= 8'h00;
            asc_ctrl      <= 8'h00;
            ariel_addr    <= 8'h00;
            ariel_ctrl    <= 8'h00;
            ariel_lut_idx <= 8'h00;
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
