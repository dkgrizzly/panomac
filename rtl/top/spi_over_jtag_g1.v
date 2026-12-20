// SPDX-License-Identifier: GPL-3.0-or-later
// SPI-over-JTAG bridge for Panologic G1 (XC3S1600E-5FGG320C) compatible with openFPGALoader

`timescale 1ns / 1ps

module spi_over_jtag_g1 (
    output wire spi_cs_n,
    output wire spi_clk,
    output wire spi_mosi,
    input  wire spi_miso,
    output wire led_blue
);

    wire capture;
    wire drck1;
    wire drck2;
    wire reset;
    wire sel1;
    wire sel2;
    wire shift;
    wire tdi;
    wire update;

    reg [7:0] ver_sr = 8'h00;
    always @(posedge drck2) begin
        if (capture)
            ver_sr <= 8'h00;
        else if (sel2 && shift)
            ver_sr <= {tdi, ver_sr[7:1]};
    end

    assign spi_cs_n = !(sel1 && shift);
    assign spi_clk  = drck1;
    assign spi_mosi = tdi;
    assign led_blue = !sel1;

    BSCAN_SPARTAN3 u_bscan (
        .CAPTURE (capture),
        .DRCK1   (drck1),
        .DRCK2   (drck2),
        .RESET   (reset),
        .SEL1    (sel1),
        .SEL2    (sel2),
        .SHIFT   (shift),
        .TDI     (tdi),
        .UPDATE  (update),
        .TDO1    (spi_miso),
        .TDO2    (ver_sr[0])
    );

endmodule
