// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Single-BRAM True Dual-Clock 512x32 Block RAM Wrapper (1x RAMB16_S36_S36)

`timescale 1ns / 1ps

module dp_bram_512x32 (
    input  wire        clka,
    input  wire        ena,
    input  wire        wea,
    input  wire [8:0]  addra,
    input  wire [31:0] dina,
    output reg  [31:0] douta,

    input  wire        clkb,
    input  wire        enb,
    input  wire [8:0]  addrb,
    output reg  [31:0] doutb
);

`ifdef SIMULATION
    (* ram_style = "block" *) reg [31:0] mem [0:511];
    integer i;
    initial begin
        for (i = 0; i < 512; i = i + 1)
            mem[i] = 32'd0;
        douta = 32'd0;
        doutb = 32'd0;
    end

    always @(posedge clka) begin
        if (ena) begin
            if (wea) begin
                mem[addra] <= dina;
                douta      <= dina;
            end else begin
                douta      <= mem[addra];
            end
        end
    end

    always @(posedge clkb) begin
        if (enb)
            doutb <= mem[addrb];
    end
`else
    wire [31:0] doa_w;
    wire [31:0] dob_w;
    wire [3:0]  dopa_unused;
    wire [3:0]  dopb_unused;

    always @(*) begin
        douta = doa_w;
        doutb = dob_w;
    end

    RAMB16_S36_S36 #(
        .WRITE_MODE_A ("WRITE_FIRST"),
        .WRITE_MODE_B ("READ_FIRST"),
        .INIT_A       (36'h000000000),
        .INIT_B       (36'h000000000),
        .SRVAL_A      (36'h000000000),
        .SRVAL_B      (36'h000000000)
    ) u_ramb16 (
        .DOA   (doa_w),
        .DOB   (dob_w),
        .DOPA  (dopa_unused),
        .DOPB  (dopb_unused),
        .ADDRA (addra),
        .ADDRB (addrb),
        .CLKA  (clka),
        .CLKB  (clkb),
        .DIA   (dina),
        .DIB   (32'd0),
        .DIPA  (4'b0000),
        .DIPB  (4'b0000),
        .ENA   (ena),
        .ENB   (enb),
        .SSRA  (1'b0),
        .SSRB  (1'b0),
        .WEA   (wea),
        .WEB   (1'b0)
    );
`endif

endmodule
