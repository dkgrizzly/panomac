// SPDX-License-Identifier: GPL-3.0-or-later
// Icarus Verilog unit testbench for mac_asc (Apple Sound Chip -> Philips I2S TX)

`timescale 1ns / 1ps

module tb_mac_asc;
    reg clk_25 = 1'b0;
    always #20 clk_25 = ~clk_25;

    reg clk_24 = 1'b0;
    always #21 clk_24 = ~clk_24;

    reg rst_n = 1'b0;

    reg         req_valid = 1'b0;
    reg         req_write = 1'b0;
    reg  [11:0] addr      = 12'd0;
    reg         we_hi     = 1'b0;
    reg         we_lo     = 1'b0;
    reg  [15:0] wdata     = 16'd0;
    wire        req_ack;
    wire [15:0] rdata;
    wire        asc_irq;
    wire        audio_bclk;
    wire        audio_daclrc;
    wire        audio_dacdat;
    wire        audio_adclrc;
    wire signed [15:0] dbg_pcm_l;
    wire signed [15:0] dbg_pcm_r;
    wire        dbg_sample_tick;

    mac_asc #(
        .CPU_CLK_MHZ   (25),
        .SIM_FAST_TICK (1)
    ) dut (
        .clk_25          (clk_25),
        .rst_n_25        (rst_n),
        .clk_24          (clk_24),
        .rst_n_24        (rst_n),
        .req_valid       (req_valid),
        .req_write       (req_write),
        .addr            (addr),
        .we_hi           (we_hi),
        .we_lo           (we_lo),
        .wdata           (wdata),
        .req_ack         (req_ack),
        .rdata           (rdata),
        .asc_irq         (asc_irq),
        .audio_bclk      (audio_bclk),
        .audio_daclrc    (audio_daclrc),
        .audio_dacdat    (audio_dacdat),
        .audio_adclrc    (audio_adclrc),
        .dbg_pcm_l       (dbg_pcm_l),
        .dbg_pcm_r       (dbg_pcm_r),
        .dbg_sample_tick (dbg_sample_tick)
    );

    // Philips I2S receiver decoder
    reg        rx_prev_lr  = 1'b0;
    reg [4:0]  rx_bit_cnt  = 5'd16;
    reg [15:0] rx_shift    = 16'd0;
    reg signed [15:0] rx_l = 16'sd0;
    reg signed [15:0] rx_r = 16'sd0;
    integer    rx_frames   = 0;

    always @(posedge audio_bclk or negedge rst_n) begin
        if (!rst_n) begin
            rx_prev_lr <= 1'b0;
            rx_bit_cnt <= 5'd16;
            rx_shift   <= 16'd0;
            rx_l       <= 16'sd0;
            rx_r       <= 16'sd0;
            rx_frames  <= 0;
        end else if (audio_daclrc !== rx_prev_lr) begin
            rx_bit_cnt <= 5'd0;
            rx_prev_lr <= audio_daclrc;
        end else if (rx_bit_cnt < 5'd16) begin
            rx_shift   <= {rx_shift[14:0], audio_dacdat};
            rx_bit_cnt <= rx_bit_cnt + 5'd1;
            if (rx_bit_cnt == 5'd15) begin
                if (audio_daclrc == 1'b0) begin
                    rx_l <= {rx_shift[14:0], audio_dacdat};
                end else begin
                    rx_r      <= {rx_shift[14:0], audio_dacdat};
                    rx_frames <= rx_frames + 1;
                end
            end
        end
    end

    task asc_wr8;
        input [11:0] a;
        input [7:0]  v;
        begin
            @(negedge clk_25);
            req_valid = 1'b1;
            req_write = 1'b1;
            addr      = a;
            we_hi     = ~a[0];
            we_lo     = a[0];
            wdata     = {v, v};
            @(posedge clk_25);
            while (!req_ack) @(posedge clk_25);
            @(negedge clk_25);
            req_valid = 1'b0;
            req_write = 1'b0;
            we_hi     = 1'b0;
            we_lo     = 1'b0;
        end
    endtask

    task asc_wr16;
        input [11:0] a;
        input [15:0] v;
        begin
            @(negedge clk_25);
            req_valid = 1'b1;
            req_write = 1'b1;
            addr      = {a[11:1], 1'b0};
            we_hi     = 1'b1;
            we_lo     = 1'b1;
            wdata     = v;
            @(posedge clk_25);
            while (!req_ack) @(posedge clk_25);
            @(negedge clk_25);
            req_valid = 1'b0;
            req_write = 1'b0;
            we_hi     = 1'b0;
            we_lo     = 1'b0;
        end
    endtask

    task asc_rd8;
        input  [11:0] a;
        output [7:0]  v;
        begin
            @(negedge clk_25);
            req_valid = 1'b1;
            req_write = 1'b0;
            addr      = a;
            we_hi     = 1'b0;
            we_lo     = 1'b0;
            @(posedge clk_25);
            while (!req_ack) @(posedge clk_25);
            v = a[0] ? rdata[7:0] : rdata[15:8];
            @(negedge clk_25);
            req_valid = 1'b0;
        end
    endtask

    task asc_wr32_wt;
        input [11:0] a;
        input [31:0] v;
        begin
            asc_wr16(a, v[31:16]);
            asc_wr16(a + 12'd2, v[15:0]);
        end
    endtask

    reg [7:0] v;
    integer i;
    integer pos_seen, neg_seen;
    integer frames_before;
    reg signed [15:0] min_l, max_l, first_l;
    integer diff_seen;

    initial begin
        #100;
        rst_n = 1'b1;
        repeat (4) @(posedge clk_25);

        // 1. TestASC-style register probes in Off mode (asc_mode == 0)
        asc_rd8(12'h800, v);
        if (v !== 8'h00) begin $display("FAIL asc ver=%h", v); $finish; end
        asc_wr8(12'h801, 8'h01); asc_rd8(12'h801, v);
        if (v !== 8'h01) begin $display("FAIL asc mode=%h", v); $finish; end
        asc_wr8(12'h801, 8'h00);
        asc_wr8(12'h802, 8'h1F); asc_rd8(12'h802, v);
        if (v !== 8'h1F) begin $display("FAIL asc ctrl=%h", v); $finish; end
        asc_wr8(12'h803, 8'h81); asc_rd8(12'h803, v);
        if (v !== 8'h81) begin $display("FAIL asc fifomode=%h", v); $finish; end
        asc_wr8(12'h803, 8'h00);
        asc_wr8(12'h804, 8'h08); asc_rd8(12'h804, v);
        if (v !== 8'h08) begin $display("FAIL asc statreg=%h", v); $finish; end
        asc_wr8(12'h804, 8'h00);
        asc_wr8(12'h805, 8'h0B); asc_rd8(12'h805, v);
        if (v !== 8'h0B) begin $display("FAIL asc wavectrl=%h", v); $finish; end
        asc_wr8(12'h806, 8'h1C); asc_rd8(12'h806, v);
        if (v !== 8'h1C) begin $display("FAIL asc vol=%h", v); $finish; end
        asc_wr8(12'h807, 8'h03); asc_rd8(12'h807, v);
        if (v !== 8'h03) begin $display("FAIL asc clkrate=%h", v); $finish; end
        asc_wr8(12'h807, 8'h00);

        // 2. Wavetable BRAM read/write + 4-voice chime + Philips I2S verification
        for (i = 0; i < 512; i = i + 1) begin
            // Ramp 0x04..0x3E across each 512-byte wavetable so 4-voice sum sweeps full 8-bit range
            v = (i < 256) ? 8'h3C : 8'h04;
            asc_wr8(i[11:0], v);
            asc_wr8(i[11:0] + 12'h200, v);
            asc_wr8(i[11:0] + 12'h400, v);
            asc_wr8(i[11:0] + 12'h600, v);
        end
        asc_rd8(12'h010, v);
        if (v !== 8'h3C) begin $display("FAIL asc wt rd0=%h", v); $finish; end
        asc_rd8(12'h710, v);
        if (v !== 8'h04) begin $display("FAIL asc wt rd1=%h", v); $finish; end

        // Zero phases and program Mac IIci chime increments (4x scale to cycle fast in sim)
        asc_wr32_wt(12'h810, 32'h00000000);
        asc_wr32_wt(12'h814, 32'h00100000);
        asc_wr32_wt(12'h818, 32'h00000000);
        asc_wr32_wt(12'h81C, 32'h00140000);
        asc_wr32_wt(12'h820, 32'h00000000);
        asc_wr32_wt(12'h824, 32'h00101000);
        asc_wr32_wt(12'h828, 32'h00000000);
        asc_wr32_wt(12'h82C, 32'h00180000);

        asc_wr8(12'h806, 8'h40); // vol = 3/8
        asc_wr8(12'h801, 8'h02); // wavetable mode

        pos_seen  = 0;
        neg_seen  = 0;
        min_l     = 16'sd32767;
        max_l     = -16'sd32768;
        frames_before = rx_frames;
        while (rx_frames < frames_before + 40) begin
            @(posedge dbg_sample_tick);
            @(posedge clk_25);
            if (dbg_pcm_l > max_l) max_l = dbg_pcm_l;
            if (dbg_pcm_l < min_l) min_l = dbg_pcm_l;
            if (rx_l > 0) pos_seen = pos_seen + 1;
            if (rx_l < 0) neg_seen = neg_seen + 1;
        end
        if (pos_seen == 0 || neg_seen == 0 || max_l <= 0 || min_l >= 0) begin
            $display("FAIL asc wavetable i2s pos=%0d neg=%0d min=%0d max=%0d rx_r=%0d",
                     pos_seen, neg_seen, min_l, max_l, rx_r);
            $finish;
        end

        // Mute check: asc_vol = 0x00 -> output == 0
        asc_wr8(12'h806, 8'h00);
        repeat (6) @(posedge dbg_sample_tick);
        repeat (4) @(posedge clk_25);
        if (dbg_pcm_l !== 16'sd0 || dbg_pcm_r !== 16'sd0) begin
            $display("FAIL asc mute l=%0d r=%0d", dbg_pcm_l, dbg_pcm_r);
            $finish;
        end

        // 3. FIFO mode: stereo + 16-bit writes + half-empty IRQ + clear strobe
        asc_wr8(12'h801, 8'h01); // FIFO mode
        asc_wr8(12'h802, 8'h02); // Stereo
        asc_wr8(12'h806, 8'hE0); // Max volume (8/8)
        asc_wr8(12'h803, 8'h80); // Clear FIFO
        asc_wr8(12'h803, 8'h00);

        // Push 640 bytes (320 words) into Ch A and 640 bytes into Ch B
        for (i = 0; i < 320; i = i + 1) begin
            asc_wr16(12'h000, ((i & 1) != 0) ? 16'hE0C0 : 16'hA090);
            asc_wr16(12'h400, 16'h2040);
        end
        asc_rd8(12'h804, v); // Clear initial read & check >512 => a_half=0, b_half=0
        if (v !== 8'h00) begin $display("FAIL asc fifo full stat=%h", v); $finish; end

        // Wait until 513 -> 512 half-empty IRQ fires on drain
        while (!asc_irq) @(posedge clk_25);
        asc_rd8(12'h804, v);
        if (v[0] !== 1'b1 || asc_irq !== 1'b0) begin
            $display("FAIL asc irq clear stat=%h irq=%b", v, asc_irq);
            $finish;
        end

        // Confirm Ch A (>0) and Ch B (<0) stereo separation in playback & I2S
        repeat (4) @(posedge dbg_sample_tick);
        frames_before = rx_frames;
        while (rx_frames < frames_before + 3) @(posedge clk_24);
        if (rx_l <= 0 || rx_r >= 0) begin
            $display("FAIL asc fifo stereo i2s rx_l=%0d rx_r=%0d", rx_l, rx_r);
            $finish;
        end

        // Clear FIFO via bit 7 and confirm initial clear-on-read 0x0F -> 0x00
        asc_wr8(12'h803, 8'h80);
        asc_rd8(12'h804, v);
        if (v !== 8'h0F) begin $display("FAIL asc fifo clr stat=%h", v); $finish; end
        asc_rd8(12'h804, v);
        if (v !== 8'h00) begin $display("FAIL asc fifo clr 2nd rd=%h", v); $finish; end

        // 4. System 7.1 snth 5 mono playback: poll ($804 & 0x0C) == 0x08 to fill 1024 B,
        // drain FIFO B even with asc_ctrl[1]==0 (mono), verify 513->512 & 1->0 IRQs,
        // and verify $804 clears cleanly with zero spurious re-triggers.
        asc_wr8(12'h803, 8'h00);
        asc_wr8(12'h802, 8'h00); // Mono mode (asc_ctrl[1] == 0)
        asc_wr8(12'h806, 8'hE0); // Max volume
        asc_wr8(12'h801, 8'h01); // FIFO mode
        asc_wr8(12'h803, 8'h80);
        asc_wr8(12'h803, 8'h00);
        asc_rd8(12'h804, v); // Clear initial 0x0F
        if (v !== 8'h0F) begin $display("FAIL snth5 init stat=%h", v); $finish; end

        i = 0;
        v = 8'h00;
        while ((v & 8'h0C) != 8'h08 && i < 1200) begin
            asc_wr8(12'h000, 8'h90);
            asc_wr8(12'h400, 8'h70);
            asc_rd8(12'h804, v);
            i = i + 1;
        end
        if (i < 1000 || i > 1250 || (v & 8'h0C) != 8'h08) begin
            $display("FAIL snth5 fill loop i=%0d stat=%h", i, v);
            $finish;
        end
        asc_rd8(12'h804, v); // Clear-on-read after full flag
        if (v !== 8'h00 || asc_irq !== 1'b0) begin
            $display("FAIL snth5 post-fill clr stat=%h irq=%b", v, asc_irq);
            $finish;
        end

        // Drain FIFO in mono mode -> must cross 513->512 on Ch A & B and fire asc_irq
        while (!asc_irq) @(posedge clk_25);
        asc_rd8(12'h804, v);
        if ((v & 8'h05) !== 8'h05 || asc_irq !== 1'b0) begin
            $display("FAIL snth5 half irq stat=%h irq=%b", v, asc_irq);
            $finish;
        end
        asc_rd8(12'h804, v);
        if (v !== 8'h00 || asc_irq !== 1'b0) begin
            $display("FAIL snth5 half clr stat=%h irq=%b", v, asc_irq);
            $finish;
        end

        // Drain below 512 (so short refill stays <= 512), refill 64 bytes -> $804 stays 0x00,
        // then drain all the way to 0 -> 0x0F + asc_irq
        repeat (100) @(posedge dbg_sample_tick);
        for (i = 0; i < 64; i = i + 1) begin
            asc_wr8(12'h000, 8'h80);
            asc_wr8(12'h400, 8'h80);
        end
        asc_rd8(12'h804, v);
        if (v !== 8'h00 || asc_irq !== 1'b0) begin
            $display("FAIL snth5 short refill stat=%h irq=%b", v, asc_irq);
            $finish;
        end
        while (!asc_irq) @(posedge clk_25);
        asc_rd8(12'h804, v);
        if (v !== 8'h0F || asc_irq !== 1'b0) begin
            $display("FAIL snth5 empty irq stat=%h irq=%b", v, asc_irq);
            $finish;
        end
        asc_rd8(12'h804, v);
        if (v !== 8'h00 || asc_irq !== 1'b0) begin
            $display("FAIL snth5 empty 2nd rd stat=%h irq=%b", v, asc_irq);
            $finish;
        end
        asc_wr8(12'h801, 8'h00);

        $display("PASS: tb_mac_asc (TestASC regs, 4-voice chime min=%0d max=%0d, FIFO stereo+snth5+IRQ, I2S frames=%0d)",
                 min_l, max_l, rx_frames);
        $finish;
    end
endmodule
