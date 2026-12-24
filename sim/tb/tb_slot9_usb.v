// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for Slot $9 NuBus USB bridge (m68k_ahb_bridge + isp1760_bridge)

`timescale 1ns / 1ps

module tb_slot9_usb;
    reg clk = 1'b0;
    always #20 clk = ~clk;

    reg         rst_n = 1'b0;
    reg         req_valid = 1'b0;
    reg         req_write = 1'b0;
    reg  [31:0] req_addr  = 32'd0;
    reg  [15:0] req_wdata = 16'd0;
    wire        req_ack;
    wire [15:0] req_rdata;

    wire        m_hsel, m_hwrite, m_hready;
    wire [1:0]  m_htrans;
    wire [31:0] m_haddr, m_hwdata, usb_hrdata;
    wire        usb_hreadyout, usb_hresp, usb_irq_out;
    wire [2:0]  cache_page;

    wire        usb_cs_n, usb_rd_n, usb_wr_n;
    reg         usb_irq = 1'b1; // active-low by default
    wire [17:1] usb_a;
    wire [15:0] usb_d;
    reg         uhub_hs_ind = 1'b1;
    tri1        uhub_scl;
    tri1        uhub_sda;

    m68k_ahb_bridge u_bridge (
        .clk       (clk),
        .rst_n     (rst_n),
        .req_valid (req_valid),
        .req_write (req_write),
        .req_addr  (req_addr),
        .req_wdata (req_wdata),
        .req_ack   (req_ack),
        .req_rdata (req_rdata),
        .hsel      (m_hsel),
        .htrans    (m_htrans),
        .hwrite    (m_hwrite),
        .haddr     (m_haddr),
        .hwdata    (m_hwdata),
        .hready    (m_hready),
        .hrdata    (usb_hrdata),
        .hready_in (usb_hreadyout)
    );

    isp1760_bridge u_usb (
        .clk           (clk),
        .rst_n         (rst_n),
        .usb_dcm_locked(1'b1),
        .hsel          (m_hsel),
        .htrans        (m_htrans),
        .hwrite        (m_hwrite),
        .hsize         (3'b010),
        .haddr         (m_haddr),
        .hwdata        (m_hwdata),
        .hready_in     (m_hready),
        .hrdata        (usb_hrdata),
        .hreadyout     (usb_hreadyout),
        .hresp         (usb_hresp),
        .usb_irq_out   (usb_irq_out),
        .cache_page    (cache_page),
        .usb_cs_n      (usb_cs_n),
        .usb_rd_n      (usb_rd_n),
        .usb_wr_n      (usb_wr_n),
        .usb_irq       (usb_irq),
        .usb_a         (usb_a),
        .usb_d         (usb_d),
        .uhub_hs_ind   (uhub_hs_ind),
        .uhub_scl      (uhub_scl),
        .uhub_sda      (uhub_sda)
    );

    // Behavioral 16-bit ISP1760BE register + SRAM responder
    reg [31:0] hc_scratch = 32'd0;
    reg [31:0] hc_chip_id = 32'h0001_1761;
    reg [31:0] sram [0:63];
    reg [15:0] usb_d_drv = 16'd0;
    reg        usb_d_drv_en = 1'b0;

    assign usb_d = usb_d_drv_en ? usb_d_drv : 16'hZZZZ;

    always @(*) begin
        usb_d_drv_en = !usb_cs_n && !usb_rd_n;
        usb_d_drv = 16'h0000;
        if (usb_d_drv_en) begin
            if (usb_a[17:2] == 16'h00C3) // 0x030C >> 2
                usb_d_drv = usb_a[1] ? hc_scratch[31:16] : hc_scratch[15:0];
            else if (usb_a[17:2] == 16'h00C1) // 0x0304 >> 2
                usb_d_drv = usb_a[1] ? hc_chip_id[31:16] : hc_chip_id[15:0];
            else if (usb_a[17:8] == 10'h004) // 0x0400 - 0x04FF
                usb_d_drv = usb_a[1] ? sram[usb_a[7:2]][31:16] : sram[usb_a[7:2]][15:0];
        end
    end

    always @(posedge usb_wr_n) begin
        if (!usb_cs_n) begin
            if (usb_a[17:2] == 16'h00C3) begin
                if (usb_a[1]) hc_scratch[31:16] <= usb_d;
                else          hc_scratch[15:0]  <= usb_d;
            end else if (usb_a[17:8] == 10'h004) begin
                if (usb_a[1]) sram[usb_a[7:2]][31:16] <= usb_d;
                else          sram[usb_a[7:2]][15:0]  <= usb_d;
            end
        end
    end

    task wr32;
        input [31:0] addr;
        input [31:0] val;
        begin
            @(negedge clk);
            req_valid = 1'b1; req_write = 1'b1; req_addr = addr; req_wdata = val[31:16];
            @(posedge clk); while (!req_ack) @(posedge clk);
            @(negedge clk);
            req_addr = addr | 32'd2; req_wdata = val[15:0];
            @(posedge clk); while (!req_ack) @(posedge clk);
            @(negedge clk);
            req_valid = 1'b0;
        end
    endtask

    task rd32;
        input  [31:0] addr;
        output [31:0] val;
        begin
            @(negedge clk);
            req_valid = 1'b1; req_write = 1'b0; req_addr = addr;
            @(posedge clk); while (!req_ack) @(posedge clk);
            val[31:16] = req_rdata;
            @(negedge clk);
            req_addr = addr | 32'd2;
            @(posedge clk); while (!req_ack) @(posedge clk);
            val[15:0] = req_rdata;
            @(negedge clk);
            req_valid = 1'b0;
        end
    endtask

    integer idx;
    reg [31:0] v;

    initial begin
        for (idx = 0; idx < 64; idx = idx + 1)
            sram[idx] = 32'd0;
        repeat (5) @(posedge clk);
        rst_n = 1'b1;
        repeat (5) @(posedge clk);

        // 1. ISP1760 HC_CHIP_ID ($F900_0304) and HC_SCRATCH ($F900_030C)
        rd32(32'hF900_0304, v);
        if (v !== 32'h0001_1761) begin $display("FAIL chip_id=%h", v); $fatal(1); end
        wr32(32'hF900_030C, 32'h504D_3931);
        rd32(32'hF900_030C, v);
        if (v !== 32'h504D_3931) begin $display("FAIL hc_scratch=%h", v); $fatal(1); end

        // 2. ISP1760 SRAM write/readback ($F900_0400)
        wr32(32'hF900_0410, 32'hCAFE_BABE);
        rd32(32'hF900_0410, v);
        if (v !== 32'hCAFE_BABE) begin $display("FAIL sram=%h", v); $fatal(1); end

        // 3. Bridge local registers + USB2513 open-drain I2C + IRQ
        wr32(32'hF904_0008, 32'h0000_0000); // pull both SCL & SDA low
        repeat (3) @(posedge clk);
        if (uhub_scl !== 1'b0 || uhub_sda !== 1'b0) begin $display("FAIL i2c pull low"); $fatal(1); end
        wr32(32'hF904_0008, 32'h0000_0003); // release both -> pulled high
        repeat (3) @(posedge clk);
        if (uhub_scl !== 1'b1 || uhub_sda !== 1'b1) begin $display("FAIL i2c release"); $fatal(1); end

        // Enable active-low IRQ in USB_BRIDGE_CTRL (bit 13 = cfg_irq_en)
        wr32(32'hF904_0000, 32'h0000_22D2);
        usb_irq = 1'b0;
        repeat (4) @(posedge clk);
        if (usb_irq_out !== 1'b1) begin $display("FAIL usb_irq_out not asserted"); $fatal(1); end
        usb_irq = 1'b1;
        repeat (4) @(posedge clk);
        if (usb_irq_out !== 1'b0) begin $display("FAIL usb_irq_out did not clear"); $fatal(1); end

        // 4. Slot $9 floppy cache page register ($F904_000C)
        wr32(32'hF904_000C, 32'h0000_0005);
        rd32(32'hF904_000C, v);
        if (v !== 32'h0000_0005 || cache_page !== 3'd5) begin $display("FAIL cache_page=%h wire=%h", v, cache_page); $fatal(1); end

        // 5. Hardware byte-swap alias capability & SRAM access ($F905_0400)
        rd32(32'hF904_0004, v);
        if ((v & 32'h0000_0020) === 32'd0) begin $display("FAIL cap_swap missing status=%h", v); $fatal(1); end
        wr32(32'hF905_0400, 32'h1122_3344);
        rd32(32'hF900_0400, v);
        if (v !== 32'h4433_2211) begin $display("FAIL swap wr normal rd=%h", v); $fatal(1); end
        rd32(32'hF905_0400, v);
        if (v !== 32'h1122_3344) begin $display("FAIL swap rd=%h", v); $fatal(1); end

        $display("PASS: tb_slot9_usb");
        $finish;
    end
endmodule
