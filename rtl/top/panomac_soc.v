// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac SoC Core (M1)
// Integrates TG68K.C (68020 mode), 24/32-bit MMU address translator,
// 68030 PMMU opcode stub, 16 KB L1 cache, 4 KB Boot ROM BRAM,
// 2 KB Boot SRAM, SYS_CTRL registers, and AHB-Lite peripherals.

`timescale 1ns / 1ps

module panomac_soc #(
    parameter BOOT_INIT_HEX = "build/boot.hex"
) (
    input  wire        clk_25,
    input  wire        rst_n,

    // lpddr_ctrl Memory Interface (clk_25 domain)
    input  wire        lpddr_init_done,
    output wire [2:0]  lpddr_rd_tap,
    output wire        mem_req,
    output wire        mem_we,
    output wire        mem_burst,
    output wire [24:2] mem_addr,
    output wire [31:0] mem_wdata,
    output wire [3:0]  mem_wstrb,
    input  wire [31:0] mem_rdata,
    input  wire        mem_rvalid,
    input  wire        mem_ready,

    // Board GPIO, UART, LEDs & Resets
    input  wire        button,
    output wire        led_red,
    output wire        led_green,
    output wire        led_blue,
    output wire        usb_rst_n,
    output wire        uhub_rst_n,
    output wire        eth_rst_n,
    output wire        uart_txd,
    input  wire        uart_rxd,

    // SPI Flash Master (M25P80)
    output wire        spi_cs_n,
    output wire        spi_clk,
    output wire        spi_mosi,
    input  wire        spi_miso,

    // IDT ICS307M & WM8750 I2C Master
    output wire        idt_sclk,
    output wire        idt_data,
    output wire        idt_strobe,
    inout  wire        audio_scl,
    inout  wire        audio_sda,
`ifdef VERILATOR
    input  wire        sim_audio_scl_i,
    output wire        sim_audio_scl_oe_n,
    input  wire        sim_audio_sda_i,
    output wire        sim_audio_sda_oe_n,
`endif

    // Status / Simulation Observability
    output wire [31:0] dbg_sys_scratch,
    output wire [31:0] dbg_pmmu_cnt,
    output wire [31:0] dbg_cpu_addr
);

    // -------------------------------------------------------------------------
    // System Control & Status Registers ($F001_0000 & $50FF_0000)
    // -------------------------------------------------------------------------
    reg        reg_boot_overlay = 1'b1;
    reg        reg_rom_overlay  = 1'b0;
    reg        reg_rom_wp       = 1'b0;
    reg        reg_mmu_32bit    = 1'b1;
    reg        reg_cache_en     = 1'b1;
    reg        reg_pmmu_stub_en = 1'b1;
    reg [2:0]  reg_rd_tap       = 3'd4;
    reg        cache_flush_req  = 1'b0;
    reg [31:0] reg_sys_scratch  = 32'd0;

    wire        cache_flushing;
    wire [31:0] pmmu_cnt;

    assign lpddr_rd_tap    = reg_rd_tap;
    assign dbg_sys_scratch = reg_sys_scratch;
    assign dbg_pmmu_cnt    = pmmu_cnt;

    // -------------------------------------------------------------------------
    // TG68K.C CPU (68020 mode: CPU = 2'b11)
    // -------------------------------------------------------------------------
    wire [31:0] cpu_addr;
    wire [15:0] cpu_wdata;
    wire        cpu_nwr;
    wire        cpu_nuds;
    wire        cpu_nlds;
    wire [1:0]  cpu_busstate;
    wire        cpu_longword;
    wire        cpu_nreset_out;
    wire [2:0]  cpu_fc;
    wire        cpu_clr_berr;
    wire        cpu_skip_fetch;
    wire [31:0] cpu_regin;
    wire [3:0]  cpu_cacr;
    wire [31:0] cpu_vbr;

    wire [15:0] cpu_rdata_raw;
    wire        cpu_pmmu_op;
    wire        cpu_clkena;

    assign dbg_cpu_addr = cpu_addr;

`ifdef SIMULATION
    TG68KdotC_Kernel u_tg68k (
`else
    TG68KdotC_Kernel #(
        .SR_Read       (1),
        .VBR_Stackframe(1),
        .extAddr_Mode  (1),
        .MUL_Mode      (1),
        .DIV_Mode      (1),
        .BitField      (1),
        .BarrelShifter (1),
        .MUL_Hardware  (1)
    ) u_tg68k (
`endif
        .clk            (clk_25),
        .nReset         (rst_n),
        .clkena_in      (cpu_clkena),
        .data_in        (cpu_rdata_raw),
        .IPL            (3'b111),
        .IPL_autovector (1'b0),
        .berr           (1'b0),
        .CPU            (2'b11),
        .addr_out       (cpu_addr),
        .data_write     (cpu_wdata),
        .nWr            (cpu_nwr),
        .nUDS           (cpu_nuds),
        .nLDS           (cpu_nlds),
        .busstate       (cpu_busstate),
        .longword       (cpu_longword),
        .nResetOut      (cpu_nreset_out),
        .FC             (cpu_fc),
        .clr_berr       (cpu_clr_berr),
        .skipFetch      (cpu_skip_fetch),
        .regin_out      (cpu_regin),
        .CACR_out       (cpu_cacr),
        .VBR_out        (cpu_vbr),
        .pmmu_stub_en   (reg_pmmu_stub_en),
        .pmmu_op        (cpu_pmmu_op)
    );

    wire bus_idle   = (cpu_busstate == 2'b01) || ((cpu_busstate == 2'b00) && cpu_skip_fetch);
    wire bus_active = !bus_idle;
    wire is_write   = (cpu_busstate == 2'b11);
    wire [3:0] cpu_wstrb = cpu_addr[1] ? {2'b00, ~cpu_nuds, ~cpu_nlds}
                                       : {~cpu_nuds, ~cpu_nlds, 2'b00};

    // -------------------------------------------------------------------------
    // MMU / Region Decoder & 68030 PMMU Stub
    // -------------------------------------------------------------------------
    wire        sel_boot_rom;
    wire        sel_boot_sram;
    wire        sel_sys_regs;
    wire        sel_gpio;
    wire        sel_spi;
    wire        sel_idt;
    wire        sel_mac_io;
    wire        sel_lpddr;
    wire        is_wp;
    wire [24:0] lpddr_addr;

    mac_mmu_addr u_mmu_addr (
        .cpu_addr     (cpu_addr),
        .boot_overlay (reg_boot_overlay),
        .rom_overlay  (reg_rom_overlay),
        .rom_wp       (reg_rom_wp),
        .mmu_32bit    (reg_mmu_32bit),
        .sel_boot_rom (sel_boot_rom),
        .sel_boot_sram(sel_boot_sram),
        .sel_sys_regs (sel_sys_regs),
        .sel_gpio     (sel_gpio),
        .sel_spi      (sel_spi),
        .sel_idt      (sel_idt),
        .sel_mac_io   (sel_mac_io),
        .sel_lpddr    (sel_lpddr),
        .is_wp        (is_wp),
        .lpddr_addr   (lpddr_addr)
    );

    mac_pmmu_stub u_pmmu_stub (
        .clk          (clk_25),
        .rst_n        (rst_n),
        .pmmu_stub_en (reg_pmmu_stub_en),
        .pmmu_op      (cpu_pmmu_op),
        .pmmu_cnt     (pmmu_cnt)
    );

    // -------------------------------------------------------------------------
    // 4 KB Internal Boot ROM BRAM ($F000_0000 & overlay @ $0000_0000) - 2x RAMB16
    // -------------------------------------------------------------------------
    (* ram_style = "block" *) reg [31:0] boot_rom [0:1023];
    initial begin
        if (BOOT_INIT_HEX != "")
            $readmemh(BOOT_INIT_HEX, boot_rom);
    end

    reg [31:0] boot_rom_word    = 32'd0;
    reg        boot_rom_half    = 1'b0;
    reg        boot_rom_pending = 1'b0;

    always @(posedge clk_25) begin
        if (bus_active && sel_boot_rom && !boot_rom_pending)
            boot_rom_word <= boot_rom[cpu_addr[11:2]];
    end

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            boot_rom_pending <= 1'b0;
            boot_rom_half    <= 1'b0;
        end else if (boot_rom_pending) begin
            boot_rom_pending <= 1'b0;
        end else if (bus_active && sel_boot_rom) begin
            boot_rom_pending <= 1'b1;
            boot_rom_half    <= cpu_addr[1];
        end
    end

    wire        boot_rom_ack   = boot_rom_pending;
    wire [15:0] boot_rom_rdata = boot_rom_half ? boot_rom_word[15:0] : boot_rom_word[31:16];

    // -------------------------------------------------------------------------
    // 2 KB Internal Boot Scratchpad SRAM ($F000_1000 - $F000_17FF) - 1x RAMB16
    // -------------------------------------------------------------------------
    (* ram_style = "block" *) reg [31:0] boot_sram [0:511];
    reg [31:0] boot_sram_word    = 32'd0;
    reg        boot_sram_half    = 1'b0;
    reg        boot_sram_pending = 1'b0;

    wire boot_sram_go = bus_active && sel_boot_sram && !boot_sram_pending;

    always @(posedge clk_25) begin
        if (boot_sram_go && is_write) begin
            if (cpu_wstrb[0]) boot_sram[cpu_addr[10:2]][7:0]   <= cpu_wdata[7:0];
            if (cpu_wstrb[1]) boot_sram[cpu_addr[10:2]][15:8]  <= cpu_wdata[15:8];
            if (cpu_wstrb[2]) boot_sram[cpu_addr[10:2]][23:16] <= cpu_wdata[7:0];
            if (cpu_wstrb[3]) boot_sram[cpu_addr[10:2]][31:24] <= cpu_wdata[15:8];
        end
        if (boot_sram_go)
            boot_sram_word <= boot_sram[cpu_addr[10:2]];
    end

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            boot_sram_pending <= 1'b0;
            boot_sram_half    <= 1'b0;
        end else if (boot_sram_pending) begin
            boot_sram_pending <= 1'b0;
        end else if (boot_sram_go) begin
            boot_sram_pending <= 1'b1;
            boot_sram_half    <= cpu_addr[1];
        end
    end

    wire        boot_sram_ack   = boot_sram_pending;
    wire [15:0] boot_sram_rdata = boot_sram_half ? boot_sram_word[15:0] : boot_sram_word[31:16];

    // -------------------------------------------------------------------------
    // System Control Registers ($F001_0000 & $50FF_0000) & Mac I/O Dummy Ack
    // -------------------------------------------------------------------------
    reg        sys_pending = 1'b0;
    reg [15:0] sys_rdata   = 16'd0;
    reg        mac_io_pending = 1'b0;

    wire [31:0] sys_ctrl_word = {
        reg_pmmu_stub_en,
        13'd0,
        cache_flushing,
        lpddr_init_done,
        5'd0,
        reg_rd_tap,
        2'd0,
        1'b0,
        reg_cache_en,
        reg_mmu_32bit,
        reg_rom_wp,
        reg_rom_overlay,
        reg_boot_overlay
    };

    reg [31:0] sys_rd_word;
    always @(*) begin
        case (cpu_addr[3:2])
            2'd0: sys_rd_word = sys_ctrl_word;
            2'd1: sys_rd_word = 32'h504D_0001;
            2'd2: sys_rd_word = pmmu_cnt;
            2'd3: sys_rd_word = reg_sys_scratch;
        endcase
    end

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            reg_boot_overlay <= 1'b1;
            reg_rom_overlay  <= 1'b0;
            reg_rom_wp       <= 1'b0;
            reg_mmu_32bit    <= 1'b1;
            reg_cache_en     <= 1'b1;
            reg_pmmu_stub_en <= 1'b1;
            reg_rd_tap       <= 3'd4;
            cache_flush_req  <= 1'b0;
            reg_sys_scratch  <= 32'd0;
            sys_pending      <= 1'b0;
            sys_rdata        <= 16'd0;
            mac_io_pending   <= 1'b0;
        end else begin
            cache_flush_req <= 1'b0;

            if (sys_pending) begin
                sys_pending <= 1'b0;
            end else if (bus_active && sel_sys_regs) begin
                sys_pending <= 1'b1;
                sys_rdata   <= cpu_addr[1] ? sys_rd_word[15:0] : sys_rd_word[31:16];

                if (is_write) begin
                    case (cpu_addr[3:2])
                        2'd0: begin
                            if (cpu_wstrb[0]) begin
                                reg_boot_overlay <= cpu_wdata[0];
                                reg_rom_overlay  <= cpu_wdata[1];
                                reg_rom_wp       <= cpu_wdata[2];
                                reg_mmu_32bit    <= cpu_wdata[3];
                                reg_cache_en     <= cpu_wdata[4];
                                if (cpu_wdata[5])
                                    cache_flush_req <= 1'b1;
                            end
                            if (cpu_wstrb[1])
                                reg_rd_tap <= cpu_wdata[10:8];
                            if (cpu_wstrb[3])
                                reg_pmmu_stub_en <= cpu_wdata[15];
                        end
                        2'd3: begin
                            if (cpu_wstrb[0]) reg_sys_scratch[7:0]   <= cpu_wdata[7:0];
                            if (cpu_wstrb[1]) reg_sys_scratch[15:8]  <= cpu_wdata[15:8];
                            if (cpu_wstrb[2]) reg_sys_scratch[23:16] <= cpu_wdata[7:0];
                            if (cpu_wstrb[3]) reg_sys_scratch[31:24] <= cpu_wdata[15:8];
                        end
                        default: ;
                    endcase
                end
            end

            if (mac_io_pending)
                mac_io_pending <= 1'b0;
            else if (bus_active && sel_mac_io)
                mac_io_pending <= 1'b1;
        end
    end

    // -------------------------------------------------------------------------
    // 16 KB L1 Cache -> LPDDR Controller (9x RAMB16)
    // -------------------------------------------------------------------------
    wire        cache_ack;
    wire [15:0] cache_rdata;

    mac_l1_cache u_l1_cache (
        .clk       (clk_25),
        .rst_n     (rst_n),
        .cache_en  (reg_cache_en),
        .flush_req (cache_flush_req),
        .flushing  (cache_flushing),
        .req_valid (bus_active && sel_lpddr),
        .req_write (is_write),
        .req_addr  (lpddr_addr),
        .req_wstrb (cpu_wstrb),
        .req_wdata (cpu_wdata),
        .req_is_wp (is_wp),
        .req_ack   (cache_ack),
        .req_rdata (cache_rdata),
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

    // -------------------------------------------------------------------------
    // 16-bit 68k -> 32-bit AHB-Lite Bridge + Peripherals ($F001_1xxx - 3xxx)
    // -------------------------------------------------------------------------
    wire        ahb_sel_bus = bus_active && (sel_gpio || sel_spi || sel_idt);
    wire        ahb_ack;
    wire [15:0] ahb_rdata;

    wire        m_hsel;
    wire [1:0]  m_htrans;
    wire        m_hwrite;
    wire [31:0] m_haddr;
    wire [31:0] m_hwdata;
    wire        m_hready;
    reg  [31:0] m_hrdata;
    wire        m_hready_in;

    wire        gpio_hsel = m_hsel && (m_haddr[13:12] == 2'd1);
    wire        spi_hsel  = m_hsel && (m_haddr[13:12] == 2'd2);
    wire        idt_hsel  = m_hsel && (m_haddr[13:12] == 2'd3);

    reg         dph_gpio = 1'b0;
    reg         dph_spi  = 1'b0;
    reg         dph_idt  = 1'b0;

    wire [31:0] gpio_hrdata, spi_hrdata, idt_hrdata;
    wire        gpio_hreadyout, spi_hreadyout, idt_hreadyout;
    wire        gpio_hresp, spi_hresp, idt_hresp;
    wire        gpio_btn_irq, uart_rx_irq, idt_mclk_sel_44k1;

    assign m_hready_in = (dph_gpio ? gpio_hreadyout : 1'b1) &&
                         (dph_spi  ? spi_hreadyout  : 1'b1) &&
                         (dph_idt  ? idt_hreadyout  : 1'b1);

    always @(*) begin
        if (dph_gpio)      m_hrdata = gpio_hrdata;
        else if (dph_spi)  m_hrdata = spi_hrdata;
        else if (dph_idt)  m_hrdata = idt_hrdata;
        else               m_hrdata = 32'd0;
    end

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            dph_gpio <= 1'b0;
            dph_spi  <= 1'b0;
            dph_idt  <= 1'b0;
        end else if (m_hready_in) begin
            dph_gpio <= gpio_hsel && m_htrans[1];
            dph_spi  <= spi_hsel  && m_htrans[1];
            dph_idt  <= idt_hsel  && m_htrans[1];
        end
    end

    m68k_ahb_bridge u_ahb_bridge (
        .clk       (clk_25),
        .rst_n     (rst_n),
        .req_valid (ahb_sel_bus),
        .req_write (is_write),
        .req_addr  (cpu_addr),
        .req_wdata (cpu_wdata),
        .req_ack   (ahb_ack),
        .req_rdata (ahb_rdata),
        .hsel      (m_hsel),
        .htrans    (m_htrans),
        .hwrite    (m_hwrite),
        .haddr     (m_haddr),
        .hwdata    (m_hwdata),
        .hready    (m_hready),
        .hrdata    (m_hrdata),
        .hready_in (m_hready_in)
    );

    gpio_ctrl #(
        .CLK_MHZ        (25),
        .BTN_ACTIVE_LOW (0),
        .LED_ACTIVE_LOW (1)
    ) u_gpio (
        .clk          (clk_25),
        .rst_n        (rst_n),
        .hsel         (gpio_hsel),
        .htrans       (m_htrans),
        .hwrite       (m_hwrite),
        .haddr        (m_haddr),
        .hwdata       (m_hwdata),
        .hready_in    (m_hready),
        .hrdata       (gpio_hrdata),
        .hreadyout    (gpio_hreadyout),
        .hresp        (gpio_hresp),
        .button       (button),
        .led_red      (led_red),
        .led_green    (led_green),
        .led_blue     (led_blue),
        .usb_rst_n    (usb_rst_n),
        .uhub_rst_n   (uhub_rst_n),
        .eth_rst_n    (eth_rst_n),
        .gpio_btn_irq (gpio_btn_irq),
        .uart_rx_irq  (uart_rx_irq),
        .uart_txd     (uart_txd),
        .uart_rxd     (uart_rxd)
    );

    spi_master u_spi (
        .clk       (clk_25),
        .rst_n     (rst_n),
        .hsel      (spi_hsel),
        .htrans    (m_htrans),
        .hwrite    (m_hwrite),
        .haddr     (m_haddr),
        .hwdata    (m_hwdata),
        .hready_in (m_hready),
        .hrdata    (spi_hrdata),
        .hreadyout (spi_hreadyout),
        .hresp     (spi_hresp),
        .spi_cs_n  (spi_cs_n),
        .spi_clk   (spi_clk),
        .spi_mosi  (spi_mosi),
        .spi_miso  (spi_miso)
    );

    idt_i2c_ctrl #(
        .CLK_MHZ          (25),
        .INTERNAL_MCLK_SEL(0)
    ) u_idt_i2c (
        .clk               (clk_25),
        .rst_n             (rst_n),
        .hsel              (idt_hsel),
        .htrans            (m_htrans),
        .hwrite            (m_hwrite),
        .haddr             (m_haddr),
        .hwdata            (m_hwdata),
        .hready_in         (m_hready),
        .hrdata            (idt_hrdata),
        .hreadyout         (idt_hreadyout),
        .hresp             (idt_hresp),
        .audio_mclk_in     (1'b0),
        .idt_sclk          (idt_sclk),
        .idt_data          (idt_data),
        .idt_strobe        (idt_strobe),
        .mclk_sel_44k1     (idt_mclk_sel_44k1),
        .audio_scl         (audio_scl),
        .audio_sda         (audio_sda)
`ifdef VERILATOR
        ,
        .sim_audio_scl_i   (sim_audio_scl_i),
        .sim_audio_scl_oe_n(sim_audio_scl_oe_n),
        .sim_audio_sda_i   (sim_audio_sda_i),
        .sim_audio_sda_oe_n(sim_audio_sda_oe_n)
`endif
    );

    // -------------------------------------------------------------------------
    // CPU Ack & Data Return Mux
    // -------------------------------------------------------------------------
    assign cpu_clkena = bus_idle ||
                        (sel_boot_rom  && boot_rom_ack) ||
                        (sel_boot_sram && boot_sram_ack) ||
                        (sel_sys_regs  && sys_pending) ||
                        (sel_mac_io    && mac_io_pending) ||
                        (sel_lpddr     && cache_ack) ||
                        ((sel_gpio || sel_spi || sel_idt) && ahb_ack);

    assign cpu_rdata_raw =
        sel_boot_rom  ? boot_rom_rdata :
        sel_boot_sram ? boot_sram_rdata :
        sel_sys_regs  ? sys_rdata :
        sel_lpddr     ? cache_rdata :
        (sel_gpio || sel_spi || sel_idt) ? ahb_rdata :
        16'h0000;

endmodule
