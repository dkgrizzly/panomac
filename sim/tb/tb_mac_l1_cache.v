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
    reg         wcb_drain_req = 1'b0;
    wire        wcb_busy;
    reg         snoop_inv_valid = 1'b0;
    reg  [9:0]  snoop_inv_index = 10'd0;
    wire        snoop_inv_busy;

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
    wire [31:0] mem_wdata1;
    wire [31:0] mem_wdata2;
    wire [31:0] mem_wdata3;
    wire [3:0]  mem_wstrb;
    wire [3:0]  mem_wstrb1;
    wire [3:0]  mem_wstrb2;
    wire [3:0]  mem_wstrb3;
    reg  [31:0] mem_rdata = 32'd0;
    reg         mem_rvalid = 1'b0;
    reg         mem_ready = 1'b1;

    mac_l1_cache dut (
        .clk            (clk),
        .rst_n          (rst_n),
        .cache_en       (cache_en),
        .flush_req      (flush_req),
        .flushing       (flushing),
        .wcb_drain_req  (wcb_drain_req),
        .wcb_busy       (wcb_busy),
        .snoop_inv_valid(snoop_inv_valid),
        .snoop_inv_index(snoop_inv_index),
        .snoop_inv_busy (snoop_inv_busy),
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
        .mem_wdata1(mem_wdata1),
        .mem_wdata2(mem_wdata2),
        .mem_wdata3(mem_wdata3),
        .mem_wstrb (mem_wstrb),
        .mem_wstrb1(mem_wstrb1),
        .mem_wstrb2(mem_wstrb2),
        .mem_wstrb3(mem_wstrb3),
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
    reg [31:0] m_wdata0 = 32'd0;
    reg [31:0] m_wdata1 = 32'd0;
    reg [31:0] m_wdata2 = 32'd0;
    reg [31:0] m_wdata3 = 32'd0;
    reg [3:0]  m_wstrb0 = 4'd0;
    reg [3:0]  m_wstrb1 = 4'd0;
    reg [3:0]  m_wstrb2 = 4'd0;
    reg [3:0]  m_wstrb3 = 4'd0;
    reg [3:0]  m_cnt = 4'd0;
    reg [1:0]  m_bidx = 2'd0;

    task apply_word_wr;
        input [13:0] waddr;
        input [31:0] wdat;
        input [3:0]  wstr;
        begin
            if (wstr[0]) backing[waddr][7:0]   <= wdat[7:0];
            if (wstr[1]) backing[waddr][15:8]  <= wdat[15:8];
            if (wstr[2]) backing[waddr][23:16] <= wdat[23:16];
            if (wstr[3]) backing[waddr][31:24] <= wdat[31:24];
        end
    endtask

    always @(posedge clk) begin
        mem_rvalid <= 1'b0;
        if (!m_busy) begin
            mem_ready <= 1'b1;
            if (mem_req && mem_ready) begin
                m_busy   <= 1'b1;
                m_we     <= mem_we;
                m_burst  <= mem_burst;
                m_addr   <= mem_addr;
                m_wdata0 <= mem_wdata;
                m_wdata1 <= mem_wdata1;
                m_wdata2 <= mem_wdata2;
                m_wdata3 <= mem_wdata3;
                m_wstrb0 <= mem_wstrb;
                m_wstrb1 <= mem_wstrb1;
                m_wstrb2 <= mem_wstrb2;
                m_wstrb3 <= mem_wstrb3;
                m_cnt    <= 4'd3;
                m_bidx   <= 2'd0;
                mem_ready <= 1'b0;
                if (mem_we) mem_writes <= mem_writes + 1;
                else        mem_reads  <= mem_reads + 1;
            end
        end else if (m_cnt != 4'd0) begin
            m_cnt <= m_cnt - 4'd1;
        end else if (m_we) begin
            if (m_burst) begin
                apply_word_wr({m_addr[15:4], 2'd0}, m_wdata0, m_wstrb0);
                apply_word_wr({m_addr[15:4], 2'd1}, m_wdata1, m_wstrb1);
                apply_word_wr({m_addr[15:4], 2'd2}, m_wdata2, m_wstrb2);
                apply_word_wr({m_addr[15:4], 2'd3}, m_wdata3, m_wstrb3);
            end else begin
                apply_word_wr(m_addr[15:2], m_wdata0, m_wstrb0);
            end
            m_busy    <= 1'b0;
            mem_ready <= 1'b1;
        end else begin
            mem_rvalid <= 1'b1;
            mem_rdata  <= backing[{m_addr[15:4], m_addr[3:2] + m_bidx}];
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
    integer last_ack_cyc;

    task do_read_timed;
        input  [24:0] addr;
        output [15:0] val;
        output integer cycs;
        begin
            cycs = 1;
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b0;
            req_addr  = addr;
            req_wstrb = 4'd0;
            req_wdata = 16'd0;
            req_is_wp = 1'b0;
            @(posedge clk);
            while (!req_ack) begin
                cycs = cycs + 1;
                @(posedge clk);
            end
            val = req_rdata;
            @(negedge clk);
            req_valid = 1'b0;
        end
    endtask

    task do_write_timed;
        input [24:0] addr;
        input [3:0]  wstrb;
        input [15:0] wdata;
        input        wp;
        output integer cycs;
        begin
            cycs = 1;
            @(negedge clk);
            req_valid = 1'b1;
            req_write = 1'b1;
            req_addr  = addr;
            req_wstrb = wstrb;
            req_wdata = wdata;
            req_is_wp = wp;
            @(posedge clk);
            while (!req_ack) begin
                cycs = cycs + 1;
                @(posedge clk);
            end
            @(negedge clk);
            req_valid = 1'b0;
            req_is_wp = 1'b0;
        end
    endtask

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

        // 2. Hit in same line should cause 0 extra LPDDR reads and <= 2 cycles
        repeat (3) @(posedge clk); // Let CWF beats 1..3 finish before timing pure hit latency
        mr_before = mem_reads;
        do_read_timed(25'h0001002, rval, last_ack_cyc);
        if (rval !== 16'h0400) begin $display("FAIL hit lo: %h", rval); $finish; end
        if (last_ack_cyc > 2) begin $display("FAIL hit latency %0d > 2", last_ack_cyc); $finish; end
        do_read(25'h000100C, rval);
        if (rval !== 16'hA000) begin $display("FAIL hit word3 hi: %h", rval); $finish; end
        do_read(25'h000100E, rval);
        if (rval !== 16'h0403) begin $display("FAIL hit word3 lo: %h", rval); $finish; end
        if (mem_reads !== mr_before) begin $display("FAIL unexpected read on hit"); $finish; end

        // 3. 2-way set-associative (+16 KB = 25'h0005000 stays resident with 0x0001000)
        //    plus 3-way LRU eviction at +32 KB (25'h0009000)
        do_read(25'h0005002, rval);
        if (rval !== 16'h1400) begin $display("FAIL way1 fill: %h", rval); $finish; end
        repeat (3) @(posedge clk); // Let CWF beats 1..3 finish before timing pure hit latency
        mr_before = mem_reads;
        do_read_timed(25'h0001002, rval, last_ack_cyc); // touches Way 0 -> Way 1 (0x5000) is now LRU
        if (rval !== 16'h0400 || mem_reads !== mr_before || last_ack_cyc > 2) begin
            $display("FAIL 2-way co-residency way0: %h mr=%0d cyc=%0d", rval, mem_reads - mr_before, last_ack_cyc);
            $finish;
        end
        do_read_timed(25'h0005002, rval, last_ack_cyc); // touches Way 1 -> Way 0 (0x1000) is now LRU
        if (rval !== 16'h1400 || mem_reads !== mr_before || last_ack_cyc > 2) begin
            $display("FAIL 2-way co-residency way1: %h mr=%0d cyc=%0d", rval, mem_reads - mr_before, last_ack_cyc);
            $finish;
        end
        // Re-touch 0x0001002 so 0x0005000 becomes LRU, then fill 3rd line 0x0009002 (+32 KB)
        do_read(25'h0001002, rval);
        do_read(25'h0009002, rval);
        if (rval !== 16'h2400) begin $display("FAIL 3rd way fill: %h", rval); $finish; end
        mr_before = mem_reads;
        do_read(25'h0001002, rval); // must STILL hit
        if (rval !== 16'h0400 || mem_reads !== mr_before) begin
            $display("FAIL LRU evicted MRU way0"); $finish;
        end
        do_read(25'h0005002, rval); // was LRU -> must miss and reload (+1 mem_read)
        if (rval !== 16'h1400 || mem_reads !== mr_before + 1) begin
            $display("FAIL LRU way1 miss expected"); $finish;
        end
        // Re-load 0x0001002 (Way 0) while 0x0005002 is in Way 1, verify per-way write-hit isolation
        do_read(25'h0001002, rval);
        do_write_timed(25'h0005000, 4'b1100, 16'hBEE1, 1'b0, last_ack_cyc);
        if (last_ack_cyc > 2) begin $display("FAIL write hit latency %0d > 2", last_ack_cyc); $finish; end
        do_read(25'h0005000, rval);
        if (rval !== 16'hBEE1) begin $display("FAIL way1 write hit readback: %h", rval); $finish; end
        do_read(25'h0001000, rval);
        if (rval !== 16'hA000) begin $display("FAIL way1 write corrupted way0: %h", rval); $finish; end
        // Drain WCB so backing[0x1400] is updated, restore backing/cache before test 4
        @(negedge clk); wcb_drain_req = 1'b1;
        while (wcb_busy) @(posedge clk);
        @(negedge clk); wcb_drain_req = 1'b0;
        backing[14'h1400] = 32'hA000_1400;
        do_write(25'h0005000, 4'b1100, 16'hA000, 1'b0);
        @(negedge clk); wcb_drain_req = 1'b1;
        while (wcb_busy) @(posedge clk);
        @(negedge clk); wcb_drain_req = 1'b0;

        // 4. Write hit (posted WCB) + bypass read drains WCB before reading LPDDR
        mw_before = mem_writes;
        do_write(25'h0001000, 4'b1000, 16'h5A00, 1'b0);
        do_read(25'h0001000, rval);
        if (rval !== 16'h5A00) begin $display("FAIL cached byte write: %h", rval); $finish; end

        // Bypass read must drain WCB and see written byte directly from LPDDR
        @(negedge clk); cache_en = 1'b0;
        mr_before = mem_reads;
        do_read(25'h0001000, rval);
        if (rval !== 16'h5A00 || mem_reads !== mr_before + 1 || mem_writes !== mw_before + 1) begin
            $display("FAIL bypass read: %h mr=%0d mw=%0d", rval, mem_reads - mr_before, mem_writes - mw_before); $finish;
        end
        @(negedge clk); cache_en = 1'b1;

        // 5. Write miss (no-write-allocate) -> immediate read miss returns new data (RAW ordering)
        do_write(25'h0002002, 4'b0011, 16'hBEEF, 1'b0);
        do_read(25'h0002002, rval);
        if (rval !== 16'hBEEF) begin $display("FAIL write miss readback: %h", rval); $finish; end

        // 6. Write protection drops write silently
        mw_before = mem_writes;
        do_write(25'h0001002, 4'b0011, 16'hDEAD, 1'b1);
        if (mem_writes !== mw_before) begin $display("FAIL wp wrote lpddr"); $finish; end
        do_read(25'h0001002, rval);
        if (rval !== 16'h0400) begin $display("FAIL wp modified cache: %h", rval); $finish; end

        // 7. Cache flush drains WCB, invalidates lines, and forces reload
        do_write(25'h0001004, 4'b1100, 16'hCAFE, 1'b0);
        @(negedge clk); flush_req = 1'b1;
        @(posedge clk);
        @(negedge clk); flush_req = 1'b0;
        while (flushing) @(posedge clk);
        if (backing[14'h0401][31:16] !== 16'hCAFE) begin
            $display("FAIL flush drain: %h", backing[14'h0401]); $finish;
        end
        mr_before = mem_reads;
        do_read(25'h0001002, rval);
        if (mem_reads !== mr_before + 1 || rval !== 16'h0400) begin
            $display("FAIL flush reload"); $finish;
        end

        // 8. 8x16-bit write combining into single BL=4 LPDDR burst + overlapped read hit
        mw_before = mem_writes;
        mr_before = mem_reads;
        for (i = 0; i < 8; i = i + 1) begin
            do_write(25'h0003000 + (i << 1), ((i & 1) != 0) ? 4'b0011 : 4'b1100, 16'hC000 | i[15:0], 1'b0);
        end
        // Immediately write Line B to roll over Line A into LPDDR, while doing L1 cache read hits on 0x1002
        do_write(25'h0003100, 4'b1100, 16'h1234, 1'b0);
        do_read(25'h0001002, rval);
        if (rval !== 16'h0400 || mem_reads !== mr_before) begin
            $display("FAIL overlapped read hit during WCB rollover: %h", rval); $finish;
        end
        repeat (25) @(posedge clk); // Allow idle auto-flush of Line B as well
        if (mem_writes !== mw_before + 2) begin
            $display("FAIL coalesced write count=%0d (expected 2)", mem_writes - mw_before); $finish;
        end
        if (backing[14'h0C00] !== 32'hC000_C001 || backing[14'h0C03] !== 32'hC006_C007 ||
            backing[14'h0C40][31:16] !== 16'h1234) begin
            $display("FAIL coalesced data: w0=%h w3=%h b=%h",
                     backing[14'h0C00], backing[14'h0C03], backing[14'h0C40]);
            $finish;
        end

        // 9. Partial byte-enable masking preserves untouched bytes in same word/line
        do_write(25'h0003200, 4'b1000, 16'h7700, 1'b0);
        do_write(25'h000320E, 4'b0001, 16'h0088, 1'b0);
        repeat (25) @(posedge clk); // Wait for idle auto-flush
        if (backing[14'h0C80] !== 32'h7700_0C80 || backing[14'h0C83] !== 32'hA000_0C88) begin
            $display("FAIL partial wstrb: w0=%h w3=%h", backing[14'h0C80], backing[14'h0C83]); $finish;
        end

        // 10. Blitter WCB drain hook flushes WCB to LPDDR while preserving L1 tag hits
        do_read(25'h0001100, rval);
        do_write(25'h0001100, 4'b1100, 16'h4B5A, 1'b0);
        if (!wcb_busy) begin $display("FAIL wcb_busy expected after write"); $finish; end
        @(negedge clk); wcb_drain_req = 1'b1;
        while (wcb_busy) @(posedge clk);
        @(negedge clk); wcb_drain_req = 1'b0;
        if (backing[14'h0440][31:16] !== 16'h4B5A) begin
            $display("FAIL wcb_drain backing: %h", backing[14'h0440]); $finish;
        end
        mr_before = mem_reads;
        do_read(25'h0001100, rval);
        if (rval !== 16'h4B5A || mem_reads !== mr_before) begin
            $display("FAIL wcb_drain should preserve L1 hit: %h mr=%0d", rval, mem_reads - mr_before); $finish;
        end

        // 11. Snoop invalidate hook invalidates BOTH ways of targeted set without touching neighbors
        do_read(25'h0001100, rval); // Way 0 of set 0x110
        do_read(25'h0005100, rval); // Way 1 of set 0x110
        do_read(25'h0001110, rval); // Neighbor line (set 0x111)
        backing[14'h0440] = 32'h1357_2468; // Simulate external DMA write to Way 0 address
        backing[14'h1440] = 32'h9ABC_DEF0; // Simulate external DMA write to Way 1 address
        @(negedge clk);
        snoop_inv_index = 10'h110;
        snoop_inv_valid = 1'b1;
        @(posedge clk);
        @(negedge clk);
        snoop_inv_valid = 1'b0;
        while (snoop_inv_busy) @(posedge clk);
        mr_before = mem_reads;
        do_read(25'h0001110, rval);
        if (mem_reads !== mr_before) begin
            $display("FAIL snoop_inv invalidated neighbor line"); $finish;
        end
        do_read(25'h0001100, rval);
        if (rval !== 16'h1357 || mem_reads !== mr_before + 1) begin
            $display("FAIL snoop_inv did not reload way0: %h", rval); $finish;
        end
        do_read(25'h0005100, rval);
        if (rval !== 16'h9ABC || mem_reads !== mr_before + 2) begin
            $display("FAIL snoop_inv did not reload way1: %h", rval); $finish;
        end

        // 12. Critical-Word-First early req_ack on beat 0 for widx=0..3 + subsequent hits on all 4 words
        repeat (3) @(posedge clk);
        backing[14'h1800] = 32'hD000_D001;
        backing[14'h1801] = 32'hD002_D003;
        backing[14'h1802] = 32'hD004_D005;
        backing[14'h1803] = 32'hD006_D007;
        backing[14'h1804] = 32'hE000_E001;
        backing[14'h1805] = 32'hE002_E003;
        backing[14'h1806] = 32'hE004_E005;
        backing[14'h1807] = 32'hE006_E007;
        backing[14'h1808] = 32'hF000_F001;
        backing[14'h1809] = 32'hF002_F003;
        backing[14'h180A] = 32'hF004_F005;
        backing[14'h180B] = 32'hF006_F007;
        backing[14'h180C] = 32'h1000_1001;
        backing[14'h180D] = 32'h1002_1003;
        backing[14'h180E] = 32'h1004_1005;
        backing[14'h180F] = 32'h1006_1007;

        do_read_timed(25'h0006000, rval, last_ack_cyc); // widx=0 hi
        if (rval !== 16'hD000 || last_ack_cyc !== 8) begin
            $display("FAIL CWF widx=0: val=%h cyc=%0d", rval, last_ack_cyc); $finish;
        end
        repeat (3) @(posedge clk);
        do_read_timed(25'h0006016, rval, last_ack_cyc); // widx=1 lo
        if (rval !== 16'hE003 || last_ack_cyc !== 8) begin
            $display("FAIL CWF widx=1: val=%h cyc=%0d", rval, last_ack_cyc); $finish;
        end
        repeat (3) @(posedge clk);
        do_read_timed(25'h0006028, rval, last_ack_cyc); // widx=2 hi
        if (rval !== 16'hF004 || last_ack_cyc !== 8) begin
            $display("FAIL CWF widx=2: val=%h cyc=%0d", rval, last_ack_cyc); $finish;
        end
        repeat (3) @(posedge clk);
        do_read_timed(25'h000603E, rval, last_ack_cyc); // widx=3 lo
        if (rval !== 16'h1007 || last_ack_cyc !== 8) begin
            $display("FAIL CWF widx=3: val=%h cyc=%0d", rval, last_ack_cyc); $finish;
        end
        // Immediate back-to-back read on next cycle while CWF fill completes
        mr_before = mem_reads;
        do_read(25'h0006030, rval);
        if (rval !== 16'h1000 || mem_reads !== mr_before) begin
            $display("FAIL CWF back-to-back hit w0: val=%h mr=%0d", rval, mem_reads - mr_before); $finish;
        end
        do_read(25'h0006020, rval); if (rval !== 16'hF000) begin $display("FAIL CWF line hit w0"); $finish; end
        do_read(25'h0006024, rval); if (rval !== 16'hF002) begin $display("FAIL CWF line hit w1"); $finish; end
        do_read(25'h000602C, rval); if (rval !== 16'hF006) begin $display("FAIL CWF line hit w3"); $finish; end
        if (mem_reads !== mr_before) begin $display("FAIL CWF line read caused extra LPDDR reads"); $finish; end

        $display("PASS: tb_mac_l1_cache (32KB 2-way, 2-cycle hits, CWF miss ack, LRU, BL=4 burst writes, WCB coalescing, snoop inv)");
        $finish;
    end
endmodule
