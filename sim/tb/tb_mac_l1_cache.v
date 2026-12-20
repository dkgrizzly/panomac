// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_l1_cache

`timescale 1ns / 1ps

module tb_mac_l1_cache;
    reg clk = 1'b0;
    always #20 clk = ~clk;

    reg         rst_n = 1'b0;
    reg         cache_en = 1'b1;
    reg         flush_req = 1'b0;
    wire        flushing;

    reg         req_valid = 1'b0;
    reg         req_write = 1'b0;
    reg  [24:0] req_addr  = 25'd0;
    reg  [3:0]  req_wstrb = 4'd0;
    reg  [15:0] req_wdata = 16'd0;
    reg         req_is_wp = 1'b0;
    wire        req_ack;
    wire [15:0] req_rdata;

    wire        mem_req;
    wire        mem_we;
    wire        mem_burst;
    wire [24:2] mem_addr;
    wire [31:0] mem_wdata;
    wire [3:0]  mem_wstrb;
    reg  [31:0] mem_rdata = 32'd0;
    reg         mem_rvalid = 1'b0;
    reg         mem_ready = 1'b1;

    mac_l1_cache dut (
        .clk       (clk),
        .rst_n     (rst_n),
        .cache_en  (cache_en),
        .flush_req (flush_req),
        .flushing  (flushing),
        .req_valid (req_valid),
        .req_write (req_write),
        .req_addr  (req_addr),
        .req_wstrb (req_wstrb),
        .req_wdata (req_wdata),
        .req_is_wp (req_is_wp),
        .req_ack   (req_ack),
        .req_rdata (req_rdata),
        .mem_req   (mem_req),
        .mem_we    (mem_we),
        .mem_burst (mem_burst),
        .mem_addr  (mem_addr),
        .mem_wdata (mem_wdata),
        .mem_wstrb (mem_wstrb),
        .mem_rdata (mem_rdata),
        .mem_rvalid(mem_rvalid),
        .mem_ready (mem_ready)
    );

    // Behavioral LPDDR word array (8K words covering test addresses + 16 KB alias)
    reg [31:0] backing [0:16383];
    integer i;
    integer mem_reads = 0;
    integer mem_writes = 0;

    reg        m_busy = 1'b0;
    reg        m_we = 1'b0;
    reg        m_burst = 1'b0;
    reg [24:2] m_addr = 23'd0;
    reg [31:0] m_wdata = 32'd0;
    reg [3:0]  m_wstrb = 4'd0;
    reg [3:0]  m_cnt = 4'd0;
    reg [1:0]  m_bidx = 2'd0;

    always @(posedge clk) begin
        mem_rvalid <= 1'b0;
        if (!m_busy) begin
            mem_ready <= 1'b1;
            if (mem_req && mem_ready) begin
                m_busy  <= 1'b1;
                m_we    <= mem_we;
                m_burst <= mem_burst;
                m_addr  <= mem_addr;
                m_wdata <= mem_wdata;
                m_wstrb <= mem_wstrb;
                m_cnt   <= 4'd3;
                m_bidx  <= 2'd0;
                mem_ready <= 1'b0;
                if (mem_we) mem_writes <= mem_writes + 1;
                else        mem_reads  <= mem_reads + 1;
            end
        end else if (m_cnt != 4'd0) begin
            m_cnt <= m_cnt - 4'd1;
        end else if (m_we) begin
            if (m_wstrb[0]) backing[m_addr[15:2]][7:0]   <= m_wdata[7:0];
            if (m_wstrb[1]) backing[m_addr[15:2]][15:8]  <= m_wdata[15:8];
            if (m_wstrb[2]) backing[m_addr[15:2]][23:16] <= m_wdata[23:16];
            if (m_wstrb[3]) backing[m_addr[15:2]][31:24] <= m_wdata[31:24];
            m_busy    <= 1'b0;
            mem_ready <= 1'b1;
        end else begin
            mem_rvalid <= 1'b1;
            mem_rdata  <= backing[{m_addr[15:4], m_bidx} | (m_burst ? 14'd0 : {12'd0, m_addr[3:2]})];
            if (!m_burst || m_bidx == 2'd3) begin
                m_busy    <= 1'b0;
                mem_ready <= 1'b1;
            end else begin
                m_bidx <= m_bidx + 2'd1;
            end
        end
    end

    task do_read;
        input  [24:0] addr;
        output [15:0] val;
        begin
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b0;
            req_addr  = addr;
            req_wstrb = 4'd0;
            req_wdata = 16'd0;
            req_is_wp = 1'b0;
            @(posedge clk);
            while (!req_ack) @(posedge clk);
            val = req_rdata;
            @(negedge clk);
            req_valid = 1'b0;
        end
    endtask

    task do_write;
        input [24:0] addr;
        input [3:0]  wstrb;
        input [15:0] wdata;
        input        wp;
        begin
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b1;
            req_addr  = addr;
            req_wstrb = wstrb;
            req_wdata = wdata;
            req_is_wp = wp;
            @(posedge clk);
            while (!req_ack) @(posedge clk);
            @(negedge clk);
            req_valid = 1'b0;
            req_is_wp = 1'b0;
        end
    endtask

    reg [15:0] rval;
    integer mr_before, mw_before;

    initial begin
        for (i = 0; i < 16384; i = i + 1)
            backing[i] = 32'hA000_0000 | i;

        repeat (4) @(posedge clk);
        rst_n = 1'b1;
        while (flushing) @(posedge clk);

        // 1. Cold read miss fills entire 4-word line
        mr_before = mem_reads;
        do_read(25'h0001000, rval);
        if (rval !== 16'hA000) begin $display("FAIL cold hi: %h", rval); $finish; end
        if (mem_reads !== mr_before + 1) begin $display("FAIL cold miss count"); $finish; end

        // 2. Hit in same line should cause 0 extra LPDDR reads
        mr_before = mem_reads;
        do_read(25'h0001002, rval);
        if (rval !== 16'h0400) begin $display("FAIL hit lo: %h", rval); $finish; end
        do_read(25'h000100C, rval);
        if (rval !== 16'hA000) begin $display("FAIL hit word3 hi: %h", rval); $finish; end
        do_read(25'h000100E, rval);
        if (rval !== 16'h0403) begin $display("FAIL hit word3 lo: %h", rval); $finish; end
        if (mem_reads !== mr_before) begin $display("FAIL unexpected read on hit"); $finish; end

        // 3. Conflict miss (+16 KB = 25'h0004000) replaces line cleanly
        do_read(25'h0005002, rval);
        if (rval !== 16'h1400) begin $display("FAIL conflict: %h", rval); $finish; end
        do_read(25'h0001002, rval);
        if (rval !== 16'h0400) begin $display("FAIL refill: %h", rval); $finish; end

        // 4. Write hit (byte write-through) + bypass verification
        mw_before = mem_writes;
        do_write(25'h0001000, 4'b1000, 16'h5A00, 1'b0);
        if (mem_writes !== mw_before + 1) begin $display("FAIL write-through count"); $finish; end
        do_read(25'h0001000, rval);
        if (rval !== 16'h5A00) begin $display("FAIL cached byte write: %h", rval); $finish; end

        // Bypass read should see write-through value directly from LPDDR
        @(negedge clk); cache_en = 1'b0;
        mr_before = mem_reads;
        do_read(25'h0001000, rval);
        if (rval !== 16'h5A00 || mem_reads !== mr_before + 1) begin
            $display("FAIL bypass read: %h", rval); $finish;
        end
        @(negedge clk); cache_en = 1'b1;

        // 5. Write miss (no-write-allocate)
        do_write(25'h0002002, 4'b0011, 16'hBEEF, 1'b0);
        do_read(25'h0002002, rval);
        if (rval !== 16'hBEEF) begin $display("FAIL write miss readback: %h", rval); $finish; end

        // 6. Write protection drops write silently
        mw_before = mem_writes;
        do_write(25'h0001002, 4'b0011, 16'hDEAD, 1'b1);
        if (mem_writes !== mw_before) begin $display("FAIL wp wrote lpddr"); $finish; end
        do_read(25'h0001002, rval);
        if (rval !== 16'h0400) begin $display("FAIL wp modified cache: %h", rval); $finish; end

        // 7. Cache flush invalidates lines and forces reload
        @(negedge clk); flush_req = 1'b1;
        @(posedge clk);
        @(negedge clk); flush_req = 1'b0;
        while (flushing) @(posedge clk);
        mr_before = mem_reads;
        do_read(25'h0001002, rval);
        if (mem_reads !== mr_before + 1 || rval !== 16'h0400) begin
            $display("FAIL flush reload"); $finish;
        end

        $display("PASS: tb_mac_l1_cache");
        $finish;
    end
endmodule
