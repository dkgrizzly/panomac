// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-Room NXP ISP1760BE 16-bit Async Parallel AHB-Lite Bridge + USB2513 Open-Drain I2C (0x2000_0000)

`timescale 1ns / 1ps

module isp1760_bridge (
    input  wire        clk,             // SoC bus clock
    input  wire        rst_n,
    input  wire        usb_dcm_locked,

    // AHB-Lite Slave (512 KB @ 0x2000_0000)
    input  wire        hsel,
    input  wire [1:0]  htrans,
    input  wire        hwrite,
    input  wire [2:0]  hsize,
    input  wire [31:0] haddr,
    input  wire [31:0] hwdata,
    input  wire        hready_in,
    output wire [31:0] hrdata,
    output wire        hreadyout,
    output wire        hresp,

    output wire        usb_irq_out,
    output reg  [2:0]  cache_page = 3'd0,

    // MMU / Coherence Status & LPDDR Burst DMA Master
    input  wire [4:0]  vram_32k,
    input  wire        mmu_active,
    input  wire        mmu_32bit,
    output wire        wcb_drain_req,
    input  wire        wcb_busy,
    output reg         inv_req = 1'b0,
    output reg  [9:0]  inv_index = 10'd0,
    input  wire        inv_ack,
    input  wire        inv_busy,
    output reg         dma_req = 1'b0,
    output reg         dma_we = 1'b0,
    output wire        dma_burst,
    output reg  [24:2] dma_addr = 23'd0,
    output reg  [31:0] dma_wdata0 = 32'd0,
    output reg  [31:0] dma_wdata1 = 32'd0,
    output reg  [31:0] dma_wdata2 = 32'd0,
    output reg  [31:0] dma_wdata3 = 32'd0,
    input  wire [31:0] dma_rdata,
    input  wire        dma_rvalid,
    input  wire        dma_ack,
    input  wire        dma_done,

    // NXP ISP1760BE 16-bit Async Parallel Host Interface
    output reg         usb_cs_n,
    output reg         usb_rd_n,
    output reg         usb_wr_n,
    input  wire        usb_irq,
    output reg  [17:1] usb_a,
    inout  wire [15:0] usb_d,

    // SMSC USB2513 Hub Open-Drain SMBus/I2C & Status
    input  wire        uhub_hs_ind,
    inout  wire        uhub_scl,
    inout  wire        uhub_sda
`ifdef VERILATOR
    ,
    input  wire [15:0] sim_usb_d_i,
    output wire [15:0] sim_usb_d_o,
    output wire        sim_usb_d_oe,
    input  wire        sim_uhub_scl_i,
    output wire        sim_uhub_scl_oe_n,
    input  wire        sim_uhub_sda_i,
    output wire        sim_uhub_sda_oe_n
`endif
);

    // -------------------------------------------------------------------------
    // Pad Buffers (16-bit bidirectional usb_d, open-drain uhub_scl / uhub_sda)
    // -------------------------------------------------------------------------
    reg  [15:0] usb_d_o       = 16'd0;
    reg         usb_d_oe      = 1'b0;
    wire [15:0] usb_d_i;

    reg         uhub_scl_oe_n = 1'b1;
    reg         uhub_sda_oe_n = 1'b1;
    wire        uhub_scl_i;
    wire        uhub_sda_i;

`ifdef SIMULATION
`ifdef VERILATOR
    assign usb_d             = 16'd0;
    assign uhub_scl          = 1'b0;
    assign uhub_sda          = 1'b0;
    assign usb_d_i           = sim_usb_d_i;
    assign sim_usb_d_o       = usb_d_o;
    assign sim_usb_d_oe      = usb_d_oe;
    assign uhub_scl_i        = sim_uhub_scl_i;
    assign sim_uhub_scl_oe_n = uhub_scl_oe_n;
    assign uhub_sda_i        = sim_uhub_sda_i;
    assign sim_uhub_sda_oe_n = uhub_sda_oe_n;
`else
    assign usb_d      = usb_d_oe ? usb_d_o : 16'hZZZZ;
    assign usb_d_i    = usb_d;
    assign uhub_scl   = uhub_scl_oe_n ? 1'bz : 1'b0;
    assign uhub_scl_i = uhub_scl;
    assign uhub_sda   = uhub_sda_oe_n ? 1'bz : 1'b0;
    assign uhub_sda_i = uhub_sda;
`endif
`else
    genvar b;
    generate
        for (b = 0; b < 16; b = b + 1) begin : gen_usb_dq_iob
            IOBUF u_iobuf_usb_d (
                .I  (usb_d_o[b]),
                .O  (usb_d_i[b]),
                .T  (!usb_d_oe),
                .IO (usb_d[b])
            );
        end
    endgenerate

    IOBUF u_iobuf_uhub_scl (
        .I  (1'b0),
        .O  (uhub_scl_i),
        .T  (uhub_scl_oe_n),
        .IO (uhub_scl)
    );

    IOBUF u_iobuf_uhub_sda (
        .I  (1'b0),
        .O  (uhub_sda_i),
        .T  (uhub_sda_oe_n),
        .IO (uhub_sda)
    );
`endif

    // -------------------------------------------------------------------------
    // Input Synchronizers & Interrupt Routing
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg [1:0] usb_irq_sync   = 2'b11;
    (* ASYNC_REG = "TRUE" *) reg [1:0] uhub_hs_sync   = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [1:0] uhub_scl_sync  = 2'b11;
    (* ASYNC_REG = "TRUE" *) reg [1:0] uhub_sda_sync  = 2'b11;
    (* ASYNC_REG = "TRUE" *) reg [1:0] dcm_lock_sync  = 2'b00;

    reg [2:0] cfg_reg_ws         = 3'd2; // 80 ns reg strobe
    reg [2:0] cfg_mem_rd_ws      = 3'd3; // 120 ns SRAM read strobe (>= 90 ns prefetch)
    reg [2:0] cfg_mem_wr_ws      = 3'd2; // 80 ns SRAM write strobe
    reg [1:0] cfg_rec_ws         = 2'd1; // 40 ns CS recovery
    reg       cfg_irq_active_hi  = 1'b0;
    reg       cfg_irq_en         = 1'b0;

    assign usb_irq_out = cfg_irq_en && (cfg_irq_active_hi ? usb_irq_sync[1] : !usb_irq_sync[1]);

    wire [31:0] bridge_ctrl_word = {
        18'd0,
        cfg_irq_en,
        cfg_irq_active_hi,
        1'b0,
        cfg_rec_ws,
        cfg_mem_wr_ws,
        cfg_mem_rd_ws,
        cfg_reg_ws
    };

    wire [31:0] bridge_status_word = {
        25'd0,
        1'b1,              // bit 6: 16-byte burst LPDDR DMA engine present
        1'b1,              // bit 5: HW byte-swap alias (+0x50000..+0x5FFFF) present
        uhub_sda_sync[1],
        uhub_scl_sync[1],
        uhub_hs_sync[1],
        usb_irq_sync[1],
        dcm_lock_sync[1]
    };

    // -------------------------------------------------------------------------
    // Bridge, ISP1760 Async Parallel FSM & LPDDR Burst DMA Engine
    // -------------------------------------------------------------------------
    localparam [2:0]
        ST_IDLE      = 3'd0,
        ST_WDATA_CAP = 3'd1,
        ST_SETUP     = 3'd2,
        ST_STROBE    = 3'd3,
        ST_WR_HOLD   = 3'd4,
        ST_RECOVER   = 3'd5;

    localparam [3:0]
        DMA_IDLE        = 4'd0,
        DMA_WCB_WAIT    = 4'd1,
        DMA_RX_ISP_REQ  = 4'd2,
        DMA_RX_ISP_WAIT = 4'd3,
        DMA_RX_WR_REQ   = 4'd4,
        DMA_RX_WR_WAIT  = 4'd5,
        DMA_TX_RD_REQ   = 4'd6,
        DMA_TX_RD_WAIT  = 4'd7,
        DMA_TX_ISP_REQ  = 4'd8,
        DMA_TX_ISP_WAIT = 4'd9;

    reg [2:0]  state         = ST_IDLE;
    reg        ext_busy      = 1'b0;
    reg        dph_is_ext    = 1'b0;
    reg        dph_reg_act   = 1'b0;
    reg        dph_reg_wr    = 1'b0;
    reg [2:0]  dph_reg_addr  = 3'd0;
    reg [31:0] reg_rdata     = 32'd0;
    reg [31:0] ext_rdata     = 32'd0;

    reg [17:1] ext_addr      = 17'd0;
    reg [31:0] ext_wdata     = 32'd0;
    reg        ext_write     = 1'b0;
    reg        ext_word32    = 1'b0;
    reg        ext_hi_phase  = 1'b0;
    reg        ext_is_mem    = 1'b0;
    reg        ext_swap      = 1'b0;
    reg        ext_is_dma    = 1'b0;
    reg [2:0]  ws_cnt        = 3'd0;

    reg        cpu_ext_pend   = 1'b0;
    reg [17:1] cpu_ext_addr   = 17'd0;
    reg [31:0] cpu_ext_wdata  = 32'd0;
    reg        cpu_ext_write  = 1'b0;
    reg        cpu_ext_word32 = 1'b0;
    reg        cpu_ext_is_mem = 1'b0;
    reg        cpu_ext_swap   = 1'b0;

    reg [3:0]  dma_state      = DMA_IDLE;
    reg [24:4] reg_dma_addr   = 21'd0;
    reg [15:2] reg_dma_isp    = 14'd0;
    reg [24:4] dma_line_addr  = 21'd0;
    reg [15:2] dma_isp_word   = 14'd0;
    reg [10:0] dma_bursts_rem = 11'd0;
    reg [1:0]  dma_lane       = 2'd0;
    reg        dma_dir_tx     = 1'b0;
    reg        dma_swap       = 1'b0;
    reg        dma_wr_done    = 1'b0;

    wire       dma_busy       = (dma_state != DMA_IDLE);
    assign     dma_burst      = 1'b1;
    assign     wcb_drain_req  = (dma_state == DMA_WCB_WAIT);

    wire [2:0] cur_ws_raw = ext_write ? (ext_is_mem ? cfg_mem_wr_ws : cfg_reg_ws)
                                      : (ext_is_mem ? cfg_mem_rd_ws : cfg_reg_ws);
    wire [2:0] cur_ws_eff = (cur_ws_raw == 3'd0) ? 3'd1 : cur_ws_raw;
    wire [2:0] rec_ws_eff = (cfg_rec_ws == 2'd0) ? 3'd1 : {1'b0, cfg_rec_ws};

    wire        req_valid   = hsel && htrans[1] && hready_in;
    wire        req_is_reg  = (haddr[18:16] == 3'b100);
    wire        req_is_swap = (haddr[18:16] == 3'b101);
    wire        req_word32  = (hsize == 3'b010);
    wire [17:1] req_a_base  = req_is_swap ? {2'b00, haddr[15:1]} : haddr[17:1];
    wire [17:1] req_a17_1   = req_word32 ? {req_a_base[17:2], 1'b0} : req_a_base;
    wire        req_is_mem  = req_is_swap ? (haddr[15:10] != 6'd0) : (haddr[17:10] != 8'd0);

    wire [31:0] wdata_eff = ext_swap
        ? {hwdata[7:0], hwdata[15:8], hwdata[23:16], hwdata[31:24]}
        : hwdata;
    wire [31:0] cpu_wdata_eff = cpu_ext_swap
        ? {hwdata[7:0], hwdata[15:8], hwdata[23:16], hwdata[31:24]}
        : hwdata;
    wire [31:0] ext_rdata_eff = ext_swap
        ? {ext_rdata[7:0], ext_rdata[15:8], ext_rdata[23:16], ext_rdata[31:24]}
        : ext_rdata;

    wire [31:0] tx_word_raw = (dma_lane == 2'd0) ? dma_wdata0 :
                              (dma_lane == 2'd1) ? dma_wdata1 :
                              (dma_lane == 2'd2) ? dma_wdata2 : dma_wdata3;
    wire [31:0] tx_word_eff = dma_swap
        ? {tx_word_raw[7:0], tx_word_raw[15:8], tx_word_raw[23:16], tx_word_raw[31:24]}
        : tx_word_raw;
    wire        isp_word_done = (state == ST_RECOVER) && (ws_cnt == 3'd1) &&
                                (!ext_word32 || ext_hi_phase);

    assign hreadyout = !ext_busy;
    assign hresp     = 1'b0;
    assign hrdata    = dph_is_ext ? ext_rdata_eff : reg_rdata;

    initial begin
        usb_cs_n = 1'b1;
        usb_rd_n = 1'b1;
        usb_wr_n = 1'b1;
        usb_a    = 17'd0;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            usb_irq_sync      <= 2'b11;
            uhub_hs_sync      <= 2'b00;
            uhub_scl_sync     <= 2'b11;
            uhub_sda_sync     <= 2'b11;
            dcm_lock_sync     <= 2'b00;

            cfg_reg_ws        <= 3'd2;
            cfg_mem_rd_ws     <= 3'd3;
            cfg_mem_wr_ws     <= 3'd2;
            cfg_rec_ws        <= 2'd1;
            cfg_irq_active_hi <= 1'b0;
            cfg_irq_en        <= 1'b0;
            cache_page        <= 3'd0;
            uhub_scl_oe_n     <= 1'b1;
            uhub_sda_oe_n     <= 1'b1;

            state             <= ST_IDLE;
            ext_busy          <= 1'b0;
            dph_is_ext        <= 1'b0;
            dph_reg_act       <= 1'b0;
            dph_reg_wr        <= 1'b0;
            dph_reg_addr      <= 3'd0;
            reg_rdata         <= 32'd0;
            ext_rdata         <= 32'd0;

            ext_addr          <= 17'd0;
            ext_wdata         <= 32'd0;
            ext_write         <= 1'b0;
            ext_word32        <= 1'b0;
            ext_hi_phase      <= 1'b0;
            ext_is_mem        <= 1'b0;
            ext_swap          <= 1'b0;
            ext_is_dma        <= 1'b0;
            ws_cnt            <= 3'd0;

            cpu_ext_pend      <= 1'b0;
            cpu_ext_addr      <= 17'd0;
            cpu_ext_wdata     <= 32'd0;
            cpu_ext_write     <= 1'b0;
            cpu_ext_word32    <= 1'b0;
            cpu_ext_is_mem    <= 1'b0;
            cpu_ext_swap      <= 1'b0;

            dma_state         <= DMA_IDLE;
            reg_dma_addr      <= 21'd0;
            reg_dma_isp       <= 14'd0;
            dma_line_addr     <= 21'd0;
            dma_isp_word      <= 14'd0;
            dma_bursts_rem    <= 11'd0;
            dma_lane          <= 2'd0;
            dma_dir_tx        <= 1'b0;
            dma_swap          <= 1'b0;
            dma_wr_done       <= 1'b0;
            inv_req           <= 1'b0;
            inv_index         <= 10'd0;
            dma_req           <= 1'b0;
            dma_we            <= 1'b0;
            dma_addr          <= 23'd0;
            dma_wdata0        <= 32'd0;
            dma_wdata1        <= 32'd0;
            dma_wdata2        <= 32'd0;
            dma_wdata3        <= 32'd0;

            usb_cs_n          <= 1'b1;
            usb_rd_n          <= 1'b1;
            usb_wr_n          <= 1'b1;
            usb_a             <= 17'd0;
            usb_d_o           <= 16'd0;
            usb_d_oe          <= 1'b0;
        end else begin
            usb_irq_sync  <= {usb_irq_sync[0], usb_irq};
            uhub_hs_sync  <= {uhub_hs_sync[0], uhub_hs_ind};
            uhub_scl_sync <= {uhub_scl_sync[0], uhub_scl_i};
            uhub_sda_sync <= {uhub_sda_sync[0], uhub_sda_i};
            dcm_lock_sync <= {dcm_lock_sync[0], usb_dcm_locked};

            if (inv_req && inv_ack)
                inv_req <= 1'b0;

            // Local register data phase write (always 0 wait states, decoupled from DMA)
            if (dph_reg_act && dph_reg_wr) begin
                case (dph_reg_addr)
                    3'd0: begin // USB_BRIDGE_CTRL (0x2004_0000)
                        cfg_reg_ws        <= hwdata[2:0];
                        cfg_mem_rd_ws     <= hwdata[5:3];
                        cfg_mem_wr_ws     <= hwdata[8:6];
                        cfg_rec_ws        <= hwdata[10:9];
                        cfg_irq_active_hi <= hwdata[12];
                        cfg_irq_en        <= hwdata[13];
                    end
                    3'd2: begin // UHUB_I2C_OUT (0x2004_0008)
                        uhub_scl_oe_n     <= hwdata[0];
                        uhub_sda_oe_n     <= hwdata[1];
                    end
                    3'd3: begin // USB_CACHE_PAGE (0x2004_000C)
                        cache_page        <= hwdata[2:0];
                    end
                    3'd4: begin // USB_DMA_ADDR (0x2004_0010)
                        if (!dma_busy)
                            reg_dma_addr <= hwdata[24:4];
                    end
                    3'd5: begin // USB_DMA_ISP (0x2004_0014)
                        if (!dma_busy)
                            reg_dma_isp <= hwdata[15:2];
                    end
                    default: ;
                endcase
            end

            // AHB address phase latch for local bridge registers (even during active DMA)
            if (hready_in) begin
                if (hsel && htrans[1] && req_is_reg) begin
                    dph_is_ext   <= 1'b0;
                    dph_reg_act  <= 1'b1;
                    dph_reg_wr   <= hwrite;
                    dph_reg_addr <= haddr[4:2];
                    if (!hwrite) begin
                        case (haddr[4:2])
                            3'd0:    reg_rdata <= bridge_ctrl_word;
                            3'd1:    reg_rdata <= bridge_status_word;
                            3'd2:    reg_rdata <= {30'd0, uhub_sda_oe_n, uhub_scl_oe_n};
                            3'd3:    reg_rdata <= {29'd0, cache_page};
                            3'd4:    reg_rdata <= {7'd0, reg_dma_addr, 4'd0};
                            3'd5:    reg_rdata <= {16'd0, reg_dma_isp, 2'd0};
                            3'd6:    reg_rdata <= {13'd0, mmu_32bit, mmu_active, vram_32k, 11'd0, dma_busy};
                            default: reg_rdata <= 32'd0;
                        endcase
                    end
                end else begin
                    dph_reg_act <= 1'b0;
                end
            end else begin
                dph_reg_act <= 1'b0;
            end

            // Latch CPU external ISP1760 request if arriving while bus/DMA is busy
            if (req_valid && !req_is_reg && ((state != ST_IDLE) || dma_busy)) begin
                dph_is_ext     <= 1'b1;
                ext_busy       <= 1'b1;
                cpu_ext_pend   <= 1'b1;
                cpu_ext_addr   <= req_a17_1;
                cpu_ext_write  <= hwrite;
                cpu_ext_word32 <= req_word32;
                cpu_ext_is_mem <= req_is_mem;
                cpu_ext_swap   <= req_is_swap;
                cpu_ext_wdata  <= hwdata;
            end

            // External async ISP1760 bus FSM (shared between CPU AHB and Burst DMA)
            // Runs before dma_state so DMA_RX_ISP_REQ / DMA_TX_ISP_REQ can launch cleanly from ST_IDLE.
            case (state)
                ST_IDLE: begin
                    usb_cs_n    <= 1'b1;
                    usb_rd_n    <= 1'b1;
                    usb_wr_n    <= 1'b1;
                    usb_d_oe    <= 1'b0;

                    if (cpu_ext_pend && !dma_busy) begin
                        cpu_ext_pend <= 1'b0;
                        ext_is_dma   <= 1'b0;
                        ext_addr     <= cpu_ext_addr;
                        ext_write    <= cpu_ext_write;
                        ext_word32   <= cpu_ext_word32;
                        ext_hi_phase <= 1'b0;
                        ext_is_mem   <= cpu_ext_is_mem;
                        ext_swap     <= cpu_ext_swap;
                        if (cpu_ext_write) begin
                            ext_wdata <= cpu_ext_swap
                                ? {cpu_ext_wdata[7:0], cpu_ext_wdata[15:8], cpu_ext_wdata[23:16], cpu_ext_wdata[31:24]}
                                : cpu_ext_wdata;
                            usb_a     <= cpu_ext_addr;
                            usb_d_o   <= (cpu_ext_word32 || !cpu_ext_addr[1])
                                ? (cpu_ext_swap ? {cpu_ext_wdata[23:16], cpu_ext_wdata[31:24]} : cpu_ext_wdata[15:0])
                                : (cpu_ext_swap ? {cpu_ext_wdata[7:0], cpu_ext_wdata[15:8]} : cpu_ext_wdata[31:16]);
                            usb_d_oe  <= 1'b1;
                            usb_cs_n  <= 1'b0;
                            state     <= ST_SETUP;
                        end else begin
                            usb_a    <= cpu_ext_addr;
                            usb_cs_n <= 1'b0;
                            state    <= ST_SETUP;
                        end
                    end else if (req_valid && !req_is_reg && !dma_busy) begin
                        dph_is_ext   <= 1'b1;
                        ext_busy     <= 1'b1;
                        ext_is_dma   <= 1'b0;
                        ext_addr     <= req_a17_1;
                        ext_write    <= hwrite;
                        ext_word32   <= req_word32;
                        ext_hi_phase <= 1'b0;
                        ext_is_mem   <= req_is_mem;
                        ext_swap     <= req_is_swap;
                        if (hwrite) begin
                            state <= ST_WDATA_CAP;
                        end else begin
                            usb_a    <= req_a17_1;
                            usb_cs_n <= 1'b0;
                            state    <= ST_SETUP;
                        end
                    end
                end

                ST_WDATA_CAP: begin
                    ext_wdata <= wdata_eff;
                    usb_a     <= ext_addr;
                    usb_d_o   <= (ext_word32 || !ext_addr[1]) ? wdata_eff[15:0] : wdata_eff[31:16];
                    usb_d_oe  <= 1'b1;
                    usb_cs_n  <= 1'b0;
                    state     <= ST_SETUP;
                end

                ST_SETUP: begin
                    usb_rd_n <= ext_write;
                    usb_wr_n <= !ext_write;
                    ws_cnt   <= cur_ws_eff;
                    state    <= ST_STROBE;
                end

                ST_STROBE: begin
                    if (ws_cnt != 3'd1) begin
                        ws_cnt <= ws_cnt - 3'd1;
                    end else if (ext_write) begin
                        usb_wr_n <= 1'b1;
                        state    <= ST_WR_HOLD;
                    end else begin
                        if (!ext_word32)
                            ext_rdata <= {usb_d_i, usb_d_i};
                        else if (!ext_hi_phase)
                            ext_rdata[15:0] <= usb_d_i;
                        else
                            ext_rdata[31:16] <= usb_d_i;
                        usb_rd_n <= 1'b1;
                        usb_cs_n <= 1'b1;
                        ws_cnt   <= rec_ws_eff;
                        state    <= ST_RECOVER;
                    end
                end

                ST_WR_HOLD: begin
                    usb_cs_n <= 1'b1;
                    usb_d_oe <= 1'b0;
                    ws_cnt   <= rec_ws_eff;
                    state    <= ST_RECOVER;
                end

                ST_RECOVER: begin
                    if (ws_cnt != 3'd1) begin
                        ws_cnt <= ws_cnt - 3'd1;
                    end else if (ext_word32 && !ext_hi_phase) begin
                        ext_hi_phase <= 1'b1;
                        ext_addr[1]  <= 1'b1;
                        usb_a        <= {ext_addr[17:2], 1'b1};
                        usb_cs_n     <= 1'b0;
                        if (ext_write) begin
                            usb_d_o  <= ext_wdata[31:16];
                            usb_d_oe <= 1'b1;
                        end
                        state <= ST_SETUP;
                    end else begin
                        if (ext_is_dma)
                            ext_is_dma <= 1'b0;
                        else
                            ext_busy <= 1'b0;
                        state <= ST_IDLE;
                    end
                end

                default: begin
                    ext_busy   <= 1'b0;
                    ext_is_dma <= 1'b0;
                    state      <= ST_IDLE;
                end
            endcase

            // LPDDR Burst DMA FSM (16-byte bursts between LPDDR & ISP1760 SRAM)
            case (dma_state)
                DMA_IDLE: begin
                    dma_wr_done <= 1'b0;
                    if (dph_reg_act && dph_reg_wr && (dph_reg_addr == 3'd6) && (hwdata[10:0] != 11'd0)) begin
                        dma_line_addr  <= reg_dma_addr;
                        dma_isp_word   <= reg_dma_isp;
                        dma_bursts_rem <= hwdata[10:0];
                        dma_dir_tx     <= hwdata[16];
                        dma_swap       <= hwdata[17];
                        dma_state      <= DMA_WCB_WAIT;
                    end
                end

                DMA_WCB_WAIT: begin
                    if (!wcb_busy) begin
                        if (dma_dir_tx) begin
                            dma_req   <= 1'b1;
                            dma_we    <= 1'b0;
                            dma_addr  <= {dma_line_addr, 2'b00};
                            dma_state <= DMA_TX_RD_REQ;
                        end else begin
                            dma_lane  <= 2'd0;
                            dma_state <= DMA_RX_ISP_REQ;
                        end
                    end
                end

                DMA_RX_ISP_REQ: begin
                    if ((state == ST_IDLE) && !ext_busy && !cpu_ext_pend && !ext_is_dma && !(req_valid && !req_is_reg)) begin
                        ext_is_dma   <= 1'b1;
                        ext_addr     <= {2'b00, dma_isp_word, 1'b0};
                        ext_write    <= 1'b0;
                        ext_word32   <= 1'b1;
                        ext_hi_phase <= 1'b0;
                        ext_is_mem   <= 1'b1;
                        ext_swap     <= dma_swap;
                        usb_a        <= {2'b00, dma_isp_word, 1'b0};
                        usb_cs_n     <= 1'b0;
                        state        <= ST_SETUP;
                        dma_state    <= DMA_RX_ISP_WAIT;
                    end
                end

                DMA_RX_ISP_WAIT: begin
                    if (ext_is_dma && isp_word_done) begin
                        case (dma_lane)
                            2'd0: dma_wdata0 <= ext_rdata_eff;
                            2'd1: dma_wdata1 <= ext_rdata_eff;
                            2'd2: dma_wdata2 <= ext_rdata_eff;
                            2'd3: dma_wdata3 <= ext_rdata_eff;
                        endcase
                        dma_isp_word <= dma_isp_word + 14'd1;
                        if (dma_lane == 2'd3) begin
                            dma_req     <= 1'b1;
                            dma_we      <= 1'b1;
                            dma_addr    <= {dma_line_addr, 2'b00};
                            dma_wr_done <= 1'b0;
                            dma_state   <= DMA_RX_WR_REQ;
                        end else begin
                            dma_lane  <= dma_lane + 2'd1;
                            dma_state <= DMA_RX_ISP_REQ;
                        end
                    end
                end

                DMA_RX_WR_REQ: begin
                    if (dma_done)
                        dma_wr_done <= 1'b1;
                    if (dma_ack) begin
                        dma_req   <= 1'b0;
                        inv_req   <= 1'b1;
                        inv_index <= dma_line_addr[13:4];
                        dma_state <= DMA_RX_WR_WAIT;
                    end
                end

                DMA_RX_WR_WAIT: begin
                    if (dma_done)
                        dma_wr_done <= 1'b1;
                    if ((dma_wr_done || dma_done) && !inv_req && !inv_busy) begin
                        if (dma_bursts_rem == 11'd1) begin
                            dma_state <= DMA_IDLE;
                        end else begin
                            dma_line_addr  <= dma_line_addr + 21'd1;
                            dma_bursts_rem <= dma_bursts_rem - 11'd1;
                            dma_lane       <= 2'd0;
                            dma_state      <= DMA_RX_ISP_REQ;
                        end
                    end
                end

                DMA_TX_RD_REQ: begin
                    if (dma_ack) begin
                        dma_req   <= 1'b0;
                        dma_lane  <= 2'd0;
                        dma_state <= DMA_TX_RD_WAIT;
                    end
                end

                DMA_TX_RD_WAIT: begin
                    if (dma_rvalid) begin
                        case (dma_lane)
                            2'd0: dma_wdata0 <= dma_rdata;
                            2'd1: dma_wdata1 <= dma_rdata;
                            2'd2: dma_wdata2 <= dma_rdata;
                            2'd3: dma_wdata3 <= dma_rdata;
                        endcase
                        if (dma_lane == 2'd3) begin
                            dma_lane  <= 2'd0;
                            dma_state <= DMA_TX_ISP_REQ;
                        end else begin
                            dma_lane <= dma_lane + 2'd1;
                        end
                    end
                end

                DMA_TX_ISP_REQ: begin
                    if ((state == ST_IDLE) && !ext_busy && !cpu_ext_pend && !ext_is_dma && !(req_valid && !req_is_reg)) begin
                        ext_is_dma   <= 1'b1;
                        ext_addr     <= {2'b00, dma_isp_word, 1'b0};
                        ext_wdata    <= tx_word_eff;
                        ext_write    <= 1'b1;
                        ext_word32   <= 1'b1;
                        ext_hi_phase <= 1'b0;
                        ext_is_mem   <= 1'b1;
                        ext_swap     <= dma_swap;
                        usb_a        <= {2'b00, dma_isp_word, 1'b0};
                        usb_d_o      <= tx_word_eff[15:0];
                        usb_d_oe     <= 1'b1;
                        usb_cs_n     <= 1'b0;
                        state        <= ST_SETUP;
                        dma_state    <= DMA_TX_ISP_WAIT;
                    end
                end

                DMA_TX_ISP_WAIT: begin
                    if (ext_is_dma && isp_word_done) begin
                        dma_isp_word <= dma_isp_word + 14'd1;
                        if (dma_lane == 2'd3) begin
                            if (dma_bursts_rem == 11'd1) begin
                                dma_state <= DMA_IDLE;
                            end else begin
                                dma_line_addr  <= dma_line_addr + 21'd1;
                                dma_bursts_rem <= dma_bursts_rem - 11'd1;
                                dma_req        <= 1'b1;
                                dma_we         <= 1'b0;
                                dma_addr       <= {dma_line_addr + 21'd1, 2'b00};
                                dma_state      <= DMA_TX_RD_REQ;
                            end
                        end else begin
                            dma_lane  <= dma_lane + 2'd1;
                            dma_state <= DMA_TX_ISP_REQ;
                        end
                    end
                end

                default: dma_state <= DMA_IDLE;
            endcase
        end
    end

endmodule
