// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac 68030 PMMU Stub Counter
// Counts 68030 PMMU instructions (0xF000 - 0xF03F) retired by TG68K.C
// via the pmmu_op single-cycle strobe when pmmu_stub_en is asserted.

`timescale 1ns / 1ps

module mac_pmmu_stub (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        pmmu_stub_en,
    input  wire        pmmu_op,
    output reg  [31:0] pmmu_cnt
);

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            pmmu_cnt <= 32'd0;
        end else if (pmmu_stub_en && pmmu_op) begin
            pmmu_cnt <= pmmu_cnt + 32'd1;
        end
    end

endmodule
