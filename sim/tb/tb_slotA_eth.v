// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac M8 Unit Testbench: m68k_ahb_bridge + eth_mac (Slot $A Ethernet)
// Verifies 16-bit big-endian -> 32-bit AHB bridging, soft reset, Clause-22
// MDIO write/readback, LE TX/RX buffer packing, MII loopback with FCS check,
// eth_irq assertion/clearing, and RX_POP handling.

`timescale 1ns / 1ps

module tb_slotA_eth;

    reg clk   = 1'b0;
    reg rst_n = 1'b0;
    always #20 clk = ~clk; // 25 MHz (40 ns)

    // 68020 16-bit bus side
    reg         req_valid = 1'b0;
    reg         req_write = 1'b0;
    reg  [31:0] req_addr  = 32'd0;
    reg  [15:0] req_wdata = 16'd0;
    wire        req_ack;
    wire [15:0] req_rdata;

    // AHB-Lite side
    wire        hsel;
    wire [1:0]  htrans;
    wire        hwrite;
    wire [31:0] haddr;
    wire [31:0] hwdata;
    wire        hready;
    wire [31:0] hrdata;
    wire        hreadyout;
    wire        hresp;

    // Ethernet MII + MDIO signals
    wire        eth_irq;
    tri         eth_mdio;
    pullup (eth_mdio);
    wire        eth_mdc;
    wire        eth_txen;
    wire [3:0]  eth_txd;
    wire        eth_txer;

    reg         phy_mdio_oe = 1'b0;
    reg         phy_mdio_o  = 1'b1;
    assign eth_mdio = phy_mdio_oe ? phy_mdio_o : 1'bz;

    m68k_ahb_bridge u_bridge (
        .clk       (clk),
        .rst_n     (rst_n),
        .req_valid (req_valid),
        .req_write (req_write),
        .req_addr  (req_addr),
        .req_wdata (req_wdata),
        .req_ack   (req_ack),
        .req_rdata (req_rdata),
        .hsel      (hsel),
        .htrans    (htrans),
        .hwrite    (hwrite),
        .haddr     (haddr),
        .hwdata    (hwdata),
        .hready    (hready),
        .hrdata    (hrdata),
        .hready_in (hreadyout)
    );

    eth_mac #(
        .CLK_MHZ      (25),
        .SUPPORT_GMII (0),
        .RX_RING_BITS (3),
        .TX_RING_BITS (2)
    ) u_eth (
        .clk             (clk),
        .rst_n           (rst_n),
        .hsel            (hsel),
        .htrans          (htrans),
        .hwrite          (hwrite),
        .haddr           (haddr),
        .hwdata          (hwdata),
        .hready_in       (hready),
        .hrdata          (hrdata),
        .hreadyout       (hreadyout),
        .hresp           (hresp),
        .eth_irq         (eth_irq),
        .eth_mdio        (eth_mdio),
        .eth_mdc         (eth_mdc),
        .eth_rxd         (eth_txd),
        .eth_rxd_hi      (4'd0),
        .eth_rxdv        (eth_txen),
        .eth_rxc         (clk),
        .eth_rxer        (1'b0),
        .eth_txer        (eth_txer),
        .eth_txc         (clk),
        .eth_txen        (eth_txen),
        .eth_txd         (eth_txd),
        .eth_txd_hi      (),
        .eth_gtx_clk_in  (1'b0),
        .eth_gtx_clk_out (),
        .eth_col         (1'b0),
        .eth_crs         (1'b0),
        .eth_int_n       (1'b1),
        .eth_link        (1'b1)
    );

    // Clause-22 MDIO PHY responder (PHY addr 1, reg 0 rw, reg 2 = 0x0022 KSZ8721BL OUI)
    reg [5:0]  mdio_pre_ones = 6'd0;
    reg        mdio_in_frame = 1'b0;
    reg [5:0]  mdio_bit_pos  = 6'd0;
    reg [1:0]  mdio_op       = 2'd0;
    reg [4:0]  mdio_phy      = 5'd0;
    reg [4:0]  mdio_reg      = 5'd0;
    reg [15:0] mdio_wdata    = 16'd0;
    reg [15:0] phy_reg0      = 16'h3100;
    reg [15:0] mdio_tx_word  = 16'd0;

    always @(posedge eth_mdc or negedge rst_n) begin
        if (!rst_n) begin
            mdio_pre_ones <= 6'd0;
            mdio_in_frame <= 1'b0;
            mdio_bit_pos  <= 6'd0;
            mdio_op       <= 2'd0;
            mdio_phy      <= 5'd0;
            mdio_reg      <= 5'd0;
            mdio_wdata    <= 16'd0;
            phy_reg0      <= 16'h3100;
            phy_mdio_oe   <= 1'b0;
            phy_mdio_o    <= 1'b1;
        end else if (!mdio_in_frame) begin
            phy_mdio_oe <= 1'b0;
            if (eth_mdio === 1'b1) begin
                if (mdio_pre_ones < 6'd32)
                    mdio_pre_ones <= mdio_pre_ones + 6'd1;
            end else begin
                if (mdio_pre_ones >= 6'd16) begin
                    mdio_in_frame <= 1'b1;
                    mdio_bit_pos  <= 6'd1; // captured ST[1]=0
                end
                mdio_pre_ones <= 6'd0;
            end
        end else begin
            case (mdio_bit_pos)
                6'd1: begin
                    if (eth_mdio !== 1'b1)
                        mdio_in_frame <= 1'b0;
                    else
                        mdio_bit_pos <= 6'd2;
                end
                6'd2, 6'd3: begin
                    mdio_op      <= {mdio_op[0], eth_mdio};
                    mdio_bit_pos <= mdio_bit_pos + 6'd1;
                end
                6'd4, 6'd5, 6'd6, 6'd7, 6'd8: begin
                    mdio_phy     <= {mdio_phy[3:0], eth_mdio};
                    mdio_bit_pos <= mdio_bit_pos + 6'd1;
                end
                6'd9, 6'd10, 6'd11, 6'd12, 6'd13: begin
                    mdio_reg     <= {mdio_reg[3:0], eth_mdio};
                    mdio_bit_pos <= mdio_bit_pos + 6'd1;
                end
                6'd14: begin
                    // TA[1]: prepare read response if targeted PHY=1
                    if (mdio_op == 2'b10 && mdio_phy == 5'd1) begin
                        phy_mdio_oe  <= 1'b1;
                        phy_mdio_o   <= 1'b0; // TA[0] = 0
                        case (mdio_reg)
                            5'd0: mdio_tx_word <= phy_reg0;
                            5'd2: mdio_tx_word <= 16'h0022;
                            5'd3: mdio_tx_word <= 16'h1619;
                            default: mdio_tx_word <= 16'hFFFF;
                        endcase
                    end
                    mdio_bit_pos <= 6'd15;
                end
                6'd15: begin
                    if (mdio_op == 2'b10 && mdio_phy == 5'd1) begin
                        phy_mdio_oe <= 1'b1;
                        phy_mdio_o  <= mdio_tx_word[15];
                    end
                    mdio_bit_pos <= 6'd16;
                end
                default: begin
                    if (mdio_op == 2'b10 && mdio_phy == 5'd1) begin
                        if (mdio_bit_pos < 6'd31) begin
                            phy_mdio_oe <= 1'b1;
                            phy_mdio_o  <= mdio_tx_word[30 - mdio_bit_pos];
                        end else begin
                            phy_mdio_oe <= 1'b0;
                            phy_mdio_o  <= 1'b1;
                        end
                    end else if (mdio_op == 2'b01) begin
                        mdio_wdata <= {mdio_wdata[14:0], eth_mdio};
                        if (mdio_bit_pos == 6'd31 && mdio_phy == 5'd1 && mdio_reg == 5'd0)
                            phy_reg0 <= {mdio_wdata[14:0], eth_mdio};
                    end
                    if (mdio_bit_pos == 6'd31) begin
                        mdio_in_frame <= 1'b0;
                        mdio_pre_ones <= 6'd0;
                        mdio_bit_pos  <= 6'd0;
                    end else begin
                        mdio_bit_pos <= mdio_bit_pos + 6'd1;
                    end
                end
            endcase
        end
    end

    localparam [31:0] BASE          = 32'hFA00_0000;
    localparam [31:0] ETH_CTRL      = 32'h0000_0000;
    localparam [31:0] ETH_STATUS    = 32'h0000_0004;
    localparam [31:0] ETH_RX_INFO   = 32'h0000_0008;
    localparam [31:0] ETH_RX_POP    = 32'h0000_000C;
    localparam [31:0] ETH_TX_PUSH   = 32'h0000_0010;
    localparam [31:0] ETH_MDIO_CMD  = 32'h0000_0014;
    localparam [31:0] ETH_MDIO_DATA = 32'h0000_0018;
    localparam [31:0] ETH_BUF       = 32'h0000_0800;

    task wr16;
        input [31:0] addr;
        input [15:0] val;
        begin
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b1;
            req_addr  = addr;
            req_wdata = val;
            @(posedge clk);
            while (!req_ack) @(posedge clk);
            @(negedge clk);
            req_valid = 1'b0;
            req_write = 1'b0;
        end
    endtask

    task rd16;
        input  [31:0] addr;
        output [15:0] val;
        begin
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b0;
            req_addr  = addr;
            @(posedge clk);
            while (!req_ack) @(posedge clk);
            val = req_rdata;
            @(negedge clk);
            req_valid = 1'b0;
        end
    endtask

    task wr32;
        input [31:0] addr;
        input [31:0] val;
        begin
            wr16(addr, val[31:16]);
            wr16(addr + 32'd2, val[15:0]);
        end
    endtask

    task rd32;
        input  [31:0] addr;
        output [31:0] val;
        reg [15:0] hi, lo;
        begin
            rd16(addr, hi);
            rd16(addr + 32'd2, lo);
            val = {hi, lo};
        end
    endtask

    task wait_mdio_idle;
        output [15:0] rdata_out;
        reg [31:0] md;
        integer poll;
        begin
            md = 32'h0001_0000;
            for (poll = 0; poll < 500 && md[16]; poll = poll + 1) begin
                repeat (10) @(posedge clk);
                rd32(BASE + ETH_MDIO_DATA, md);
            end
            if (md[16]) begin
                $display("FAIL: MDIO timeout");
                $fatal(1);
            end
            rdata_out = md[15:0];
        end
    endtask

    task check_loopback_frame;
        input [15:0] ethertype;
        input integer flen;
        reg [7:0] tx_bytes [0:127];
        reg [31:0] w;
        reg [31:0] st;
        reg [31:0] rx_info;
        integer i, words, poll;
        reg [10:0] rx_len;
        begin
            // Build deterministic Ethernet frame (DA=02:50:4D:00:00:01, SA=02:50:4D:00:00:02)
            tx_bytes[0] = 8'h02; tx_bytes[1] = 8'h50; tx_bytes[2] = 8'h4D;
            tx_bytes[3] = 8'h00; tx_bytes[4] = 8'h00; tx_bytes[5] = 8'h01;
            tx_bytes[6] = 8'h02; tx_bytes[7] = 8'h50; tx_bytes[8] = 8'h4D;
            tx_bytes[9] = 8'h00; tx_bytes[10] = 8'h00; tx_bytes[11] = 8'h02;
            tx_bytes[12] = ethertype[15:8];
            tx_bytes[13] = ethertype[7:0];
            for (i = 14; i < flen; i = i + 1)
                tx_bytes[i] = (i * 7 + ethertype[7:0]) & 8'hFF;

            rd32(BASE + ETH_STATUS, st);
            if (!st[1]) begin
                $display("FAIL: TX not ready before send, STATUS=0x%08x", st);
                $fatal(1);
            end

            words = (flen + 3) / 4;
            for (i = 0; i < words; i = i + 1) begin
                w = { (i*4+3 < flen) ? tx_bytes[i*4+3] : 8'h00,
                      (i*4+2 < flen) ? tx_bytes[i*4+2] : 8'h00,
                      (i*4+1 < flen) ? tx_bytes[i*4+1] : 8'h00,
                      tx_bytes[i*4] };
                wr32(BASE + ETH_BUF + (i * 4), w);
            end
            wr32(BASE + ETH_TX_PUSH, flen[31:0]);

            st = 32'd0;
            for (poll = 0; poll < 400 && !st[0]; poll = poll + 1) begin
                repeat (10) @(posedge clk);
                rd32(BASE + ETH_STATUS, st);
            end
            if (!st[0]) begin
                $display("FAIL: RX timeout waiting for loopback frame len=%0d", flen);
                $fatal(1);
            end
            if (!eth_irq) begin
                $display("FAIL: eth_irq did not assert when RX_AVAIL=1 and ctrl_irq_rx=1");
                $fatal(1);
            end

            rd32(BASE + ETH_RX_INFO, rx_info);
            rx_len = rx_info[10:0];
            if (rx_len !== flen[10:0]) begin
                $display("FAIL: RX length mismatch got=%0d exp=%0d", rx_len, flen);
                $fatal(1);
            end

            for (i = 0; i < words; i = i + 1) begin
                w = { (i*4+3 < flen) ? tx_bytes[i*4+3] : 8'h00,
                      (i*4+2 < flen) ? tx_bytes[i*4+2] : 8'h00,
                      (i*4+1 < flen) ? tx_bytes[i*4+1] : 8'h00,
                      tx_bytes[i*4] };
                rd32(BASE + ETH_BUF + (i * 4), st);
                if (st !== w) begin
                    $display("FAIL: RX word[%0d] mismatch got=0x%08x exp=0x%08x", i, st, w);
                    $fatal(1);
                end
            end

            wr32(BASE + ETH_RX_POP, 32'd1);
            repeat (2) @(posedge clk);
            rd32(BASE + ETH_STATUS, st);
            if (st[0] || eth_irq) begin
                $display("FAIL: RX_AVAIL or eth_irq remained set after RX_POP (st=0x%08x irq=%b)", st, eth_irq);
                $fatal(1);
            end
        end
    endtask

    task check_ring_8rx_4tx;
        reg [31:0] st;
        reg [31:0] rx_info;
        reg [31:0] w;
        integer idx, i, poll;
        begin
            // Queue 8 distinct 60-byte loopback frames without popping RX;
            // first 4 TX pushes must be accepted immediately into the 4-slot TX ring.
            for (idx = 0; idx < 8; idx = idx + 1) begin
                rd32(BASE + ETH_STATUS, st);
                if (idx < 4 && !st[1]) begin
                    $display("FAIL: 4-slot TX ring not ready on burst push idx=%0d STATUS=0x%08x", idx, st);
                    $fatal(1);
                end
                for (poll = 0; poll < 500 && !st[1]; poll = poll + 1) begin
                    repeat (10) @(posedge clk);
                    rd32(BASE + ETH_STATUS, st);
                end
                if (!st[1]) begin
                    $display("FAIL: TX ready timeout on burst push idx=%0d STATUS=0x%08x", idx, st);
                    $fatal(1);
                end

                wr32(BASE + ETH_BUF + 0,  32'h004D_5002);
                wr32(BASE + ETH_BUF + 4,  32'h5002_0100);
                wr32(BASE + ETH_BUF + 8,  32'h0200_004D);
                w = { idx[7:0], (8'hB0 + idx[7:0]), idx[7:0], 8'h88 };
                wr32(BASE + ETH_BUF + 12, w);
                for (i = 4; i < 15; i = i + 1)
                    wr32(BASE + ETH_BUF + (i * 4), { 4{idx[7:0] ^ i[7:0]} });
                wr32(BASE + ETH_TX_PUSH, 32'd60);
            end

            // Wait for all 8 frames to fill the 8-slot RX ring (rx_full=st[5])
            rd32(BASE + ETH_STATUS, st);
            for (poll = 0; poll < 4000 && !st[5]; poll = poll + 1) begin
                repeat (10) @(posedge clk);
                rd32(BASE + ETH_STATUS, st);
            end
            if (!st[5] || !st[0] || !eth_irq) begin
                $display("FAIL: 8-slot RX ring did not fill (STATUS=0x%08x irq=%b)", st, eth_irq);
                $fatal(1);
            end

            // Pop and verify all 8 frames in FIFO order
            for (idx = 0; idx < 8; idx = idx + 1) begin
                rd32(BASE + ETH_STATUS, st);
                if (!st[0]) begin
                    $display("FAIL: RX prematurely empty at idx=%0d STATUS=0x%08x", idx, st);
                    $fatal(1);
                end
                rd32(BASE + ETH_RX_INFO, rx_info);
                if (rx_info[10:0] !== 11'd60) begin
                    $display("FAIL: burst RX[%0d] len got=%0d exp=60", idx, rx_info[10:0]);
                    $fatal(1);
                end
                rd32(BASE + ETH_BUF + 12, st);
                w = { idx[7:0], (8'hB0 + idx[7:0]), idx[7:0], 8'h88 };
                if (st !== w) begin
                    $display("FAIL: burst RX[%0d] word3 mismatch got=0x%08x exp=0x%08x", idx, st, w);
                    $fatal(1);
                end
                wr32(BASE + ETH_RX_POP, 32'd1);
                repeat (2) @(posedge clk);
            end

            rd32(BASE + ETH_STATUS, st);
            if (st[0] || st[5] || eth_irq) begin
                $display("FAIL: RX ring not clean after 8 pops (STATUS=0x%08x irq=%b)", st, eth_irq);
                $fatal(1);
            end
        end
    endtask

    reg [31:0] r;
    reg [15:0] mdio_val;

    initial begin
        rst_n = 1'b0;
        repeat (5) @(posedge clk);
        rst_n = 1'b1;
        repeat (5) @(posedge clk);

        // Soft reset and enable RX + TX + RX IRQ
        wr32(BASE + ETH_CTRL, 32'h8000_0000);
        repeat (4) @(posedge clk);
        wr32(BASE + ETH_CTRL, 32'h0000_0007);
        repeat (6) @(posedge clk);

        rd32(BASE + ETH_STATUS, r);
        if (!r[1] || !r[3] || r[0]) begin
            $display("FAIL: unexpected initial ETH_STATUS=0x%08x", r);
            $fatal(1);
        end

        // MDIO read PHY 1, reg 2 (OUI 0x0022)
        wr32(BASE + ETH_MDIO_CMD, (32'd1 << 10) | (32'd1 << 5) | 32'd2);
        wait_mdio_idle(mdio_val);
        if (mdio_val !== 16'h0022) begin
            $display("FAIL: MDIO PHY1 reg2 got=0x%04x exp=0x0022", mdio_val);
            $fatal(1);
        end

        // MDIO write PHY 1, reg 0 = 0x1100 and read back
        wr32(BASE + ETH_MDIO_CMD, (32'h1100 << 16) | (32'd0 << 10) | (32'd1 << 5) | 32'd0);
        wait_mdio_idle(mdio_val);
        wr32(BASE + ETH_MDIO_CMD, (32'd1 << 10) | (32'd1 << 5) | 32'd0);
        wait_mdio_idle(mdio_val);
        if (mdio_val !== 16'h1100) begin
            $display("FAIL: MDIO write/readback PHY1 reg0 got=0x%04x exp=0x1100", mdio_val);
            $fatal(1);
        end

        // MII loopback test: 60-byte ARP (0x0806) & 64-byte EtherTalk/DDP (0x809B)
        check_loopback_frame(16'h0806, 60);
        check_loopback_frame(16'h809B, 64);
        check_ring_8rx_4tx();

        $display("PASS: tb_slotA_eth (16-bit BE->AHB, MDIO 0x0022/0x1100, ARP/DDP loopback, 8RX/4TX burst, eth_irq)");
        $finish;
    end

endmodule
