// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_fpu_math (Slot $D Mantissa Math Unit)

`timescale 1ns / 1ps

module tb_mac_fpu_math;
    reg         clk = 1'b0;
    always #20 clk = ~clk;

    reg         rst_n     = 1'b0;
    reg         hsel      = 1'b0;
    reg  [1:0]  htrans    = 2'b00;
    reg         hwrite    = 1'b0;
    reg  [31:0] haddr     = 32'd0;
    reg  [31:0] hwdata    = 32'd0;
    wire [31:0] hrdata;
    wire        hreadyout;
    wire        hresp;

    mac_fpu_math dut (
        .clk       (clk),
        .rst_n     (rst_n),
        .hsel      (hsel),
        .htrans    (htrans),
        .hwrite    (hwrite),
        .haddr     (haddr),
        .hwdata    (hwdata),
        .hready_in (1'b1),
        .hrdata    (hrdata),
        .hreadyout (hreadyout),
        .hresp     (hresp)
    );

    task ahb_write;
        input [31:0] addr;
        input [31:0] data;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b1;
            haddr  = addr;
            hwdata = data;
            @(posedge clk);
            @(negedge clk);
            hsel   = 1'b0;
            htrans = 2'b00;
            hwrite = 1'b0;
            @(posedge clk);
        end
    endtask

    task ahb_read;
        input  [31:0] addr;
        output [31:0] data;
        begin
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b0;
            haddr  = addr;
            @(posedge clk);
            @(negedge clk);
            hsel   = 1'b0;
            htrans = 2'b00;
            #1;
            data   = hrdata;
            @(posedge clk);
        end
    endtask

    task wait_idle_cycs;
        output [31:0] stat;
        output integer busy_cycs;
        begin
            busy_cycs = 0;
            @(negedge clk);
            hsel   = 1'b1;
            htrans = 2'b10;
            hwrite = 1'b0;
            haddr  = 32'h04;
            @(posedge clk);
            @(negedge clk);
            hsel   = 1'b0;
            htrans = 2'b00;
            #1;
            stat = hrdata;
            while (stat[0]) begin
                busy_cycs = busy_cycs + 1;
                if (busy_cycs > 200) begin
                    $display("FAIL timeout waiting for idle stat=%x", stat);
                    $finish;
                end
                @(posedge clk);
                #1;
                stat = hrdata;
            end
            @(posedge clk);
        end
    endtask

    task test_mul;
        input [63:0] a;
        input [63:0] b;
        reg [127:0] exp_prod;
        reg [31:0]  stat, r3, r2, r1, r0;
        reg [127:0] got;
        integer cycs;
        begin
            ahb_write(32'h10, a[63:32]);
            ahb_write(32'h14, a[31:0]);
            ahb_write(32'h18, b[63:32]);
            ahb_write(32'h1C, b[31:0]);
            ahb_write(32'h08, 32'd1); // OP_MUL64
            wait_idle_cycs(stat, cycs);
            if (cycs > 4) begin
                $display("FAIL MUL cycle budget: cycs=%0d > 4", cycs);
                $finish;
            end
            ahb_read(32'h20, r3);
            ahb_read(32'h24, r2);
            ahb_read(32'h28, r1);
            ahb_read(32'h2C, r0);
            got = {r3, r2, r1, r0};
            exp_prod = a * b;
            if (got !== exp_prod) begin
                $display("FAIL MUL a=%h b=%h got=%h exp=%h", a, b, got, exp_prod);
                $finish;
            end
            if (stat[4] !== (exp_prod[63:0] != 64'd0)) begin
                $display("FAIL MUL res_lo_nz stat=%h", stat);
                $finish;
            end
        end
    endtask

    task test_div;
        input [63:0] a;
        input [63:0] b;
        reg [64:0]  rem;
        reg [63:0]  exp_q;
        reg         exp_shift, exp_g, exp_s;
        reg [31:0]  stat, r3, r2;
        integer     i, cycs;
        begin
            exp_shift = (a < b);
            rem = exp_shift ? {a, 1'b0} : {1'b0, a};
            exp_q = 64'd0;
            for (i = 63; i >= 0; i = i - 1) begin
                if (rem >= {1'b0, b}) begin
                    rem = rem - {1'b0, b};
                    exp_q[i] = 1'b1;
                end
                rem = {rem[63:0], 1'b0};
            end
            exp_g = (rem >= {1'b0, b});
            if (exp_g)
                rem = rem - {1'b0, b};
            exp_s = (rem != 65'd0);

            ahb_write(32'h10, a[63:32]);
            ahb_write(32'h14, a[31:0]);
            ahb_write(32'h18, b[63:32]);
            ahb_write(32'h1C, b[31:0]);
            ahb_write(32'h08, 32'd2); // OP_DIV64
            wait_idle_cycs(stat, cycs);
            if (cycs > 34) begin
                $display("FAIL DIV cycle budget: cycs=%0d > 34", cycs);
                $finish;
            end
            ahb_read(32'h20, r3);
            ahb_read(32'h24, r2);
            if ({r3, r2} !== exp_q || stat[3] !== exp_shift || stat[1] !== exp_g || stat[2] !== exp_s) begin
                $display("FAIL DIV a=%h b=%h got_q=%h exp_q=%h stat=%h exp=(s=%b,g=%b,sh=%b)",
                         a, b, {r3, r2}, exp_q, stat, exp_s, exp_g, exp_shift);
                $finish;
            end
        end
    endtask

    task test_sqrt;
        input [63:0] x_hi;
        reg [66:0] rem, rem_in, trial;
        reg [63:0] q, in_hi;
        reg        ge, exp_g, exp_s;
        reg [31:0] stat, r3, r2;
        integer    i, cycs;
        begin
            rem = 67'd0;
            q = 64'd0;
            in_hi = x_hi;
            for (i = 0; i < 65; i = i + 1) begin
                rem_in = {rem[64:0], in_hi[63:62]};
                in_hi  = {in_hi[61:0], 2'b00};
                trial  = {1'b0, q, 2'b01};
                ge     = (rem_in >= trial);
                if (i < 64) begin
                    q = {q[62:0], ge};
                    rem = ge ? (rem_in - trial) : rem_in;
                end else begin
                    exp_g = ge;
                    rem   = ge ? (rem_in - trial) : rem_in;
                    exp_s = (rem != 67'd0);
                end
            end

            ahb_write(32'h10, x_hi[63:32]);
            ahb_write(32'h14, x_hi[31:0]);
            ahb_write(32'h08, 32'd3); // OP_SQRT64
            wait_idle_cycs(stat, cycs);
            if (cycs > 34) begin
                $display("FAIL SQRT cycle budget: cycs=%0d > 34", cycs);
                $finish;
            end
            ahb_read(32'h20, r3);
            ahb_read(32'h24, r2);
            if ({r3, r2} !== q || stat[1] !== exp_g || stat[2] !== exp_s) begin
                $display("FAIL SQRT x=%h got_q=%h exp_q=%h stat=%h exp=(s=%b,g=%b)",
                         x_hi, {r3, r2}, q, stat, exp_s, exp_g);
                $finish;
            end
        end
    endtask

    reg [31:0] tmp;
    reg [63:0] rng;
    integer    k;

    initial begin
        repeat (4) @(posedge clk);
        rst_n = 1'b1;

        // 1. Check ID and CLZ64
        ahb_read(32'h00, tmp);
        if (tmp !== 32'h504D_4650) begin
            $display("FAIL ID=%h", tmp);
            $finish;
        end
        ahb_write(32'h10, 32'd0); ahb_write(32'h14, 32'd0); ahb_read(32'h30, tmp);
        if (tmp !== 32'd64) begin $display("FAIL CLZ(0)=%d", tmp); $finish; end
        ahb_write(32'h10, 32'd0); ahb_write(32'h14, 32'd1); ahb_read(32'h30, tmp);
        if (tmp !== 32'd63) begin $display("FAIL CLZ(1)=%d", tmp); $finish; end
        ahb_write(32'h10, 32'h80000000); ahb_write(32'h14, 32'd0); ahb_read(32'h30, tmp);
        if (tmp !== 32'd0) begin $display("FAIL CLZ(1<<63)=%d", tmp); $finish; end
        ahb_write(32'h10, 32'h00012345); ahb_write(32'h14, 32'h6789ABCD); ahb_read(32'h30, tmp);
        if (tmp !== 32'd15) begin $display("FAIL CLZ=%d", tmp); $finish; end

        // 2. MUL64 edge + randomized pairs
        test_mul(64'h80000000_00000000, 64'h80000000_00000000);
        test_mul(64'hFFFFFFFF_FFFFFFFF, 64'hFFFFFFFF_FFFFFFFF);
        test_mul(64'hC90FDAA2_2168C235, 64'hB504F333_F9DE6484);
        test_mul(64'h00000000_00000000, 64'h12345678_9ABCDEF0);
        test_mul(64'h00010000_00000001, 64'h00000001_80000000);
        rng = 64'hCAFEBABE_12345678;
        for (k = 0; k < 32; k = k + 1) begin
            rng = {rng[62:0], rng[63] ^ rng[62] ^ rng[60] ^ rng[59]};
            test_mul(rng | 64'h80000000_00000000, (rng ^ 64'hA5A55A5A_13572468) | 64'h80000000_00000000);
        end

        // 3. DIV64 tests (a < b, a >= b, exact power of 2, sticky/guard)
        test_div(64'h80000000_00000000, 64'h80000000_00000000);
        test_div(64'hC90FDAA2_2168C235, 64'hA0000000_00000000);
        test_div(64'h80000000_00000001, 64'hFFFFFFFF_FFFFFFFF);
        test_div(64'hA0000000_00000000, 64'hC90FDAA2_2168C235);
        for (k = 0; k < 16; k = k + 1) begin
            rng = {rng[62:0], rng[63] ^ rng[62] ^ rng[60] ^ rng[59]};
            test_div(rng | 64'h80000000_00000000, ((rng ^ 64'h55AA33CC_0F0F0F0F) | 64'h80000000_00000000));
        end

        // 4. SQRT64 tests (even/odd mantissas, perfect squares)
        test_sqrt(64'h80000000_00000000);
        test_sqrt(64'h40000000_00000000);
        test_sqrt(64'hFFFFFFFF_FFFFFFFF);
        test_sqrt(64'h64000000_00000000);
        for (k = 0; k < 16; k = k + 1) begin
            rng = {rng[62:0], rng[63] ^ rng[62] ^ rng[60] ^ rng[59]};
            test_sqrt((rng & 64'h7FFFFFFF_FFFFFFFF) | 64'h40000000_00000000);
        end

        // 5. Soft reset clears op_a / acc
        ahb_write(32'h04, 32'h80000000);
        ahb_read(32'h10, tmp);
        if (tmp !== 32'd0) begin $display("FAIL soft reset op_a=%h", tmp); $finish; end
        ahb_read(32'h20, tmp);
        if (tmp !== 32'd0) begin $display("FAIL soft reset acc=%h", tmp); $finish; end

        $display("PASS: tb_mac_fpu_math (MUL64 <= 4 cyc, DIV64/SQRT64 <= 34 cyc, CLZ64)");
        $finish;
    end
endmodule
