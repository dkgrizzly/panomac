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

    reg  [4:0]  vram_32k   = 5'd4;
    reg         mmu_active = 1'b1;
    reg         mmu_32bit  = 1'b1;
    wire        wcb_drain_req;
    reg         wcb_busy   = 1'b0;
    wire        inv_req;
    wire [9:0]  inv_index;
    reg         inv_ack    = 1'b0;
    reg         inv_busy   = 1'b0;
    wire        dma_req;
    wire        dma_we;
    wire        dma_burst;
    wire [24:2] dma_addr;
    wire [31:0] dma_wdata0;
    wire [31:0] dma_wdata1;
    wire [31:0] dma_wdata2;
    wire [31:0] dma_wdata3;
    reg  [31:0] dma_rdata  = 32'd0;
    reg         dma_rvalid = 1'b0;
    reg         dma_ack    = 1'b0;
    reg         dma_done   = 1'b0;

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
        .vram_32k      (vram_32k),
        .mmu_active    (mmu_active),
        .mmu_32bit     (mmu_32bit),
        .wcb_drain_req (wcb_drain_req),
        .wcb_busy      (wcb_busy),
        .inv_req       (inv_req),
        .inv_index     (inv_index),
        .inv_ack       (inv_ack),
        .inv_busy      (inv_busy),
        .dma_req       (dma_req),
        .dma_we        (dma_we),
        .dma_burst     (dma_burst),
        .dma_addr      (dma_addr),
        .dma_wdata0    (dma_wdata0),
        .dma_wdata1    (dma_wdata1),
        .dma_wdata2    (dma_wdata2),
        .dma_wdata3    (dma_wdata3),
        .dma_rdata     (dma_rdata),
        .dma_rvalid    (dma_rvalid),
        .dma_ack       (dma_ack),
        .dma_done      (dma_done),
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

    // Behavioral LPDDR burst responder & coherence tracker for DMA tests
    reg [31:0] lpddr_mem [0:63];
    reg [2:0]  lp_st = 3'd0;
    reg [1:0]  lp_beat = 2'd0;
    reg [24:2] lp_addr = 23'd0;
    reg        lp_we = 1'b0;
    reg [31:0] lp_wd0 = 32'd0, lp_wd1 = 32'd0, lp_wd2 = 32'd0, lp_wd3 = 32'd0;
    integer    inv_count = 0;
    reg [9:0]  last_inv_idx = 10'd0;
    reg [1:0]  wcb_hold_cnt = 2'd0;
    reg        saw_wcb_wait = 1'b0;

    always @(posedge clk) begin
        if (!rst_n) begin
            lp_st <= 3'd0;
            dma_ack <= 1'b0;
            dma_done <= 1'b0;
            dma_rvalid <= 1'b0;
            dma_rdata <= 32'd0;
            inv_ack <= 1'b0;
            inv_count <= 0;
            last_inv_idx <= 10'd0;
            wcb_hold_cnt <= 2'd0;
            saw_wcb_wait <= 1'b0;
        end else begin
            dma_ack    <= 1'b0;
            dma_done   <= 1'b0;
            dma_rvalid <= 1'b0;
            inv_ack    <= 1'b0;

            if (wcb_drain_req && wcb_busy) begin
                saw_wcb_wait <= 1'b1;
                if (wcb_hold_cnt != 2'd0)
                    wcb_hold_cnt <= wcb_hold_cnt - 2'd1;
                else
                    wcb_busy <= 1'b0;
            end

            if (inv_req && !inv_ack) begin
                inv_ack      <= 1'b1;
                inv_count    <= inv_count + 1;
                last_inv_idx <= inv_index;
            end

            case (lp_st)
                3'd0: begin
                    if (dma_req && dma_burst) begin
                        dma_ack <= 1'b1;
                        lp_addr <= dma_addr;
                        lp_we   <= dma_we;
                        lp_wd0  <= dma_wdata0;
                        lp_wd1  <= dma_wdata1;
                        lp_wd2  <= dma_wdata2;
                        lp_wd3  <= dma_wdata3;
                        lp_beat <= 2'd0;
                        lp_st   <= 3'd1;
                    end
                end
                3'd1: begin
                    lp_st <= 3'd2;
                end
                3'd2: begin
                    if (lp_we) begin
                        lpddr_mem[lp_addr[7:2] + 6'd0] <= lp_wd0;
                        lpddr_mem[lp_addr[7:2] + 6'd1] <= lp_wd1;
                        lpddr_mem[lp_addr[7:2] + 6'd2] <= lp_wd2;
                        lpddr_mem[lp_addr[7:2] + 6'd3] <= lp_wd3;
                        dma_done <= 1'b1;
                        lp_st    <= 3'd0;
                    end else begin
                        dma_rvalid <= 1'b1;
                        dma_rdata  <= lpddr_mem[lp_addr[7:2] + {4'd0, lp_beat}];
                        if (lp_beat == 2'd3) begin
                            dma_done <= 1'b1;
                            lp_st    <= 3'd0;
                        end else begin
                            lp_beat <= lp_beat + 2'd1;
                        end
                    end
                end
                default: lp_st <= 3'd0;
            endcase
        end
    end

    integer idx;
    reg [31:0] v;

    initial begin
        for (idx = 0; idx < 64; idx = idx + 1) begin
            sram[idx] = 32'd0;
            lpddr_mem[idx] = 32'd0;
        end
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
        if ((v & 32'h0000_0060) !== 32'h0000_0060) begin $display("FAIL cap_swap/dma status=%h", v); $fatal(1); end
        wr32(32'hF905_0400, 32'h1122_3344);
        rd32(32'hF900_0400, v);
        if (v !== 32'h4433_2211) begin $display("FAIL swap wr normal rd=%h", v); $fatal(1); end
        rd32(32'hF905_0400, v);
        if (v !== 32'h1122_3344) begin $display("FAIL swap rd=%h", v); $fatal(1); end

        // 6. Burst DMA RX (ISP1760 SRAM -> LPDDR) + L1 snoop invalidation + 0-WS status poll
        for (idx = 0; idx < 8; idx = idx + 1)
            sram[idx] = 32'h4433_2211 + idx;
        inv_count = 0;
        wr32(32'hF904_0010, 32'h0000_0040); // USB_DMA_ADDR = 0x40 (line index 4)
        wr32(32'hF904_0014, 32'h0000_0400); // USB_DMA_ISP  = 0x0400
        wr32(32'hF904_0018, 32'h0002_0002); // RX, swap=1, 2 bursts (32 bytes)
        rd32(32'hF904_0018, v);
        if (v[18:12] !== 7'b11_00100) begin $display("FAIL dma_cmd mmu_info=%h", v); $fatal(1); end
        while (v[0]) rd32(32'hF904_0018, v);
        for (idx = 0; idx < 8; idx = idx + 1) begin
            reg [31:0] exp_w;
            exp_w = 32'h4433_2211 + idx;
            exp_w = {exp_w[7:0], exp_w[15:8], exp_w[23:16], exp_w[31:24]};
            if (lpddr_mem[16 + idx] !== exp_w) begin
                $display("FAIL dma rx word %0d got=%h exp=%h", idx, lpddr_mem[16 + idx], exp_w);
                $fatal(1);
            end
        end
        if (inv_count !== 2 || last_inv_idx !== 10'd5) begin
            $display("FAIL dma rx inv count=%0d last=%0d", inv_count, last_inv_idx);
            $fatal(1);
        end

        // 7. Burst DMA TX (LPDDR -> ISP1760 SRAM) + WCB drain synchronization
        for (idx = 0; idx < 8; idx = idx + 1)
            lpddr_mem[32 + idx] = 32'hA0B0_C0D0 + idx;
        wcb_busy     = 1'b1;
        wcb_hold_cnt = 2'd2;
        saw_wcb_wait = 1'b0;
        wr32(32'hF904_0010, 32'h0000_0080); // USB_DMA_ADDR = 0x80
        wr32(32'hF904_0014, 32'h0000_0440); // USB_DMA_ISP  = 0x0440 (sram[16..23])
        wr32(32'hF904_0018, 32'h0003_0002); // TX, swap=1, 2 bursts (32 bytes)
        rd32(32'hF904_0018, v);
        while (v[0]) rd32(32'hF904_0018, v);
        if (!saw_wcb_wait) begin $display("FAIL dma tx did not wait on wcb_busy"); $fatal(1); end
        for (idx = 0; idx < 8; idx = idx + 1) begin
            reg [31:0] exp_s;
            exp_s = 32'hA0B0_C0D0 + idx;
            exp_s = {exp_s[7:0], exp_s[15:8], exp_s[23:16], exp_s[31:24]};
            if (sram[16 + idx] !== exp_s) begin
                $display("FAIL dma tx sram[%0d]=%h exp=%h", 16 + idx, sram[16 + idx], exp_s);
                $fatal(1);
            end
        end

        $display("PASS: tb_slot9_usb");
        $finish;
    end
endmodule
