// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Milestone 0 Smoke Testbench for Panologic G1 smoke_top

`timescale 1ns / 1ps

module tb_smoke;

    reg  osc_clk = 1'b0;
    reg  button  = 1'b0;
    wire led_green;
    wire led_blue;
    wire led_red;

    always #5 osc_clk = ~osc_clk; // 100 MHz

    smoke_top #(
        .BLINK_BIT (4)
    ) dut (
        .osc_clk   (osc_clk),
        .button    (button),
        .led_green (led_green),
        .led_blue  (led_blue),
        .led_red   (led_red)
    );

    integer cyc;
    reg saw_green_low = 1'b0;

    initial begin
        for (cyc = 0; cyc < 500; cyc = cyc + 1) begin
            @(posedge osc_clk);
            if (led_green === 1'b0)
                saw_green_low = 1'b1;
            if (led_red === 1'b0) begin
                $display("FAIL: led_red asserted active-low at cyc=%0d", cyc);
                $fatal(1);
            end
        end

        if (!saw_green_low) begin
            $display("FAIL: green heartbeat LED never toggled active-low");
            $fatal(1);
        end

        if (led_blue !== 1'b1) begin
            $display("FAIL: led_blue expected inactive (1) when button=0, got %b", led_blue);
            $fatal(1);
        end

        button = 1'b1;
        repeat (20) @(posedge osc_clk);
        if (led_blue !== 1'b0) begin
            $display("FAIL: led_blue expected active-low (0) when button=1, got %b", led_blue);
            $fatal(1);
        end

        $display("PASS: tb_smoke verified DCM/POR, BRAM+MULT self-test, heartbeat LED, and button.");
        $finish;
    end

endmodule
