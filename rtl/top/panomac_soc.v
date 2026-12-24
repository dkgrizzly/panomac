// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac SoC Core (M4)
// Integrates TG68K.C (68020 mode), 24/32-bit MMU + BERR decoder, 68030 PMMU
// opcode stub, 16 KB L1 cache, 4 KB Boot ROM BRAM, 2 KB Boot SRAM, SYS_CTRL,
// AHB-Lite peripherals (GPIO/UART, SPI, IDT/I2C, Slot $9 ISP1760 USB), 6522 VIA1,
// RBV/VIA2, RBV Slot $0 Video + Ariel CLUT, 256 B RTC/PRAM, and I/O stubs.

`timescale 1ns / 1ps

module panomac_soc #(
    parameter BOOT_INIT_HEX         = "build/boot.hex",
    parameter integer SIM_FAST_TICK = 0,
    parameter integer CPU_CLK_MHZ   = 25,
    parameter integer VID_FAST_DMA  = 0
) (
    input  wire        clk_25,
    input  wire        clk_50,
    input  wire        rst_n,
    input  wire        clk_24,
    input  wire        pix_clk,
    output wire        pix_clk_sel_ext,
    input  wire        usb_dcm_locked,

    // lpddr_ctrl Memory Interface (clk_25 domain + optional clk_50 video port)
    input  wire        lpddr_init_done,
    output wire [2:0]  lpddr_rd_tap,
    output wire        mem_req,
    output wire        mem_we,
    output wire        mem_burst,
    output wire [24:2] mem_addr,
    output wire [31:0] mem_wdata,
    output wire [31:0] mem_wdata1,
    output wire [31:0] mem_wdata2,
    output wire [31:0] mem_wdata3,
    output wire [3:0]  mem_wstrb,
    output wire [3:0]  mem_wstrb1,
    output wire [3:0]  mem_wstrb2,
    output wire [3:0]  mem_wstrb3,
    input  wire [31:0] mem_rdata,
    input  wire        mem_rvalid,
    input  wire        mem_ready,

    output wire        vid_lpddr_req,
    output wire [24:2] vid_lpddr_addr,
    output wire [6:0]  vid_lpddr_words,
    input  wire [31:0] vid_lpddr_rdata,
    input  wire        vid_lpddr_rvalid,
    input  wire        vid_lpddr_ready,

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
    output wire        audio_bclk,
    output wire        audio_daclrc,
    output wire        audio_dacdat,
    output wire        audio_adclrc,
    inout  wire        audio_scl,
    inout  wire        audio_sda,
`ifdef VERILATOR
    input  wire        sim_audio_scl_i,
    output wire        sim_audio_scl_oe_n,
    input  wire        sim_audio_sda_i,
    output wire        sim_audio_sda_oe_n,
`endif

    // TI THS8135 / VESA Video Outputs (pix_clk domain)
    output wire [7:0]  vga_r,
    output wire [7:0]  vga_g,
    output wire [7:0]  vga_b,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire        vga_blank_n,

    // NuBus Slot $9 USB Host (NXP ISP1760BE + SMSC USB2513)
    output wire        usb_cs_n,
    output wire        usb_rd_n,
    output wire        usb_wr_n,
    input  wire        usb_irq,
    output wire [17:1] usb_a,
    inout  wire [15:0] usb_d,
    input  wire        uhub_hs_ind,
    inout  wire        uhub_scl,
    inout  wire        uhub_sda,
`ifdef VERILATOR
    input  wire [15:0] sim_usb_d_i,
    output wire [15:0] sim_usb_d_o,
    output wire        sim_usb_d_oe,
    input  wire        sim_uhub_scl_i,
    output wire        sim_uhub_scl_oe_n,
    input  wire        sim_uhub_sda_i,
    output wire        sim_uhub_sda_oe_n,
`endif

    // NuBus Slot $A Ethernet (Micrel KSZ8721BL 10/100 MII + MDIO)
    inout  wire        eth_mdio,
    output wire        eth_mdc,
    input  wire [3:0]  eth_rxd,
    input  wire        eth_rxdv,
    input  wire        eth_rxc,
    input  wire        eth_rxer,
    output wire        eth_txer,
    input  wire        eth_txc,
    output wire        eth_txen,
    output wire [3:0]  eth_txd,
    input  wire        eth_col,
    input  wire        eth_crs,
    input  wire        eth_int_n,
    input  wire        eth_link,
`ifdef VERILATOR
    input  wire        sim_mdio_i,
    output wire        sim_mdio_o,
    output wire        sim_mdio_oe,
`endif

    // Status / Simulation Observability
    output wire        power_off_out,
    output wire        lpddr_rst_n_out,
    output wire [31:0] dbg_sys_scratch,
    output wire [31:0] dbg_pmmu_cnt,
    output wire [31:0] dbg_cpu_addr,
    output wire        dbg_cpu_fetch,
    output wire        dbg_berr,
    output wire        dbg_via1_irq,
    output wire        dbg_rbv_irq,
    output wire        dbg_vid_dma_req,
    output wire        dbg_vid_odd_line,
    output wire        dbg_asc_irq,
    output wire        dbg_eth_irq,
    output wire signed [15:0] dbg_asc_pcm_l,
    output wire signed [15:0] dbg_asc_pcm_r
);

    // -------------------------------------------------------------------------
    // System Control & Status Registers ($F001_0000 & $50FF_0000)
    // -------------------------------------------------------------------------
    reg        reg_boot_overlay = 1'b1;
    reg        reg_rom_overlay  = 1'b0;
    reg        reg_rom_wp       = 1'b0;
    reg        reg_mmu_32bit    = 1'b1;
    reg        reg_cache_en     = 1'b1;
    reg        reg_slot9_en     = 1'b0;
    reg        reg_slotA_en     = 1'b0;
    reg        reg_slotC_en     = 1'b0;
    reg        reg_slotD_en     = 1'b0;
    reg        reg_mmu_active   = 1'b0;
    reg [3:0]  reg_fp24_hi      = 4'd0;
    reg        reg_fp24_lo15    = 1'b0;
    reg        reg_fp24_seen    = 1'b0;
    reg        reg_pmmu_stub_en = 1'b1;
    wire [4:0] vram_32k         = 5'd0 - {reg_fp24_hi, reg_fp24_lo15};
    reg [2:0]  reg_rd_tap       = 3'd4;
    reg        cache_flush_req  = 1'b0;
    reg [31:0] reg_sys_scratch  = 32'd0;
    reg [2:0]  reg_mon_sense    = 3'b110; // Default 13" RGB 640x480
    reg        reg_vid_en       = 1'b0;   // Enabled by boot stub before Mac ROM entry
    reg        reg_sc_vid_en    = 1'b0;   // 1 = Slot $C primary display active
    reg        reg_sc_mode_800  = 1'b0;   // 1 = 800x600@60Hz (40 MHz), 0 = 640x480@60Hz
    reg        reg_pix_clk_ext  = 1'b0;   // 1 = Use external IDT ICS307M clock for all modes
    reg        reg_sc_mode_512  = 1'b0;   // 1 = 512x384 doubled to 1024x768@60Hz (65 MHz)
    reg [31:0] reg_romdisk_blocks = 32'd0;
    reg [6:0]  reg_rd_page      = 7'd0;

    // PRAM MMIO seed/readback control ($F001_0010 ADDR, $F001_0014 DATA)
    reg [7:0]  reg_pram_addr    = 8'd0;
    reg [7:0]  reg_pram_wdata   = 8'd0;
    reg        pram_mmio_we     = 1'b0;
    reg        pram_clear_dirty = 1'b0;
    wire [7:0] pram_mmio_rdata;
    wire       pram_dirty;

    wire        cache_flushing;
    wire [31:0] pmmu_cnt;

    assign lpddr_rd_tap    = reg_rd_tap;
    assign pix_clk_sel_ext = reg_pix_clk_ext || (reg_mon_sense == 3'b010) || (reg_sc_vid_en && (reg_sc_mode_800 || reg_sc_mode_512));
    assign dbg_sys_scratch = reg_sys_scratch;
    assign dbg_pmmu_cnt    = pmmu_cnt;

    // -------------------------------------------------------------------------
    // Always-On Power, Reset & Pano Button Controller (clk_25, POR rst_n)
    // -------------------------------------------------------------------------
    localparam [4:0]  US_DIV_MAX   = CPU_CLK_MHZ - 1;
    localparam [15:0] BTN_DB_MAX   = (SIM_FAST_TICK != 0) ? 16'd4     : 16'd20000;
    localparam [23:0] HOLD_4S_US   = (SIM_FAST_TICK != 0) ? 24'd80    : 24'd4000000;
    localparam [23:0] HOLD_10S_US  = (SIM_FAST_TICK != 0) ? 24'd200   : 24'd10000000;
    localparam [19:0] OFF_HZ_US    = (SIM_FAST_TICK != 0) ? 20'd2500  : 20'd1000000;

    reg [4:0]  us_div           = 5'd0;
    wire       us_tick          = (us_div == US_DIV_MAX);
    reg [19:0] off_hz_cnt       = 20'd0;
    reg        off_tick_1hz     = 1'b0;

    reg [1:0]  pwr_btn_sync     = 2'b00;
    reg        btn_deb          = 1'b0;
    reg [15:0] btn_db_cnt       = 16'd0;
    reg [23:0] hold_us          = 24'd0;

    reg        power_off        = 1'b0;
    reg [4:0]  cold_rst_cnt     = 5'd0;
    reg        btn_short_pend   = 1'b0;
    reg        ignore_until_rel = 1'b0;
    reg        reg_cold_on_reset= 1'b0;
    reg        reg_pram_seeded  = 1'b0;
    reg        last_reset_warm  = 1'b0;
    reg        adb_pwr_trig     = 1'b0;
    reg        rbv_power_off_d  = 1'b0;
    reg        cpu_nreset_out_d = 1'b1;
    reg        warm_rst_n_r     = 1'b1;

    wire       rbv_power_off;
    wire       soc_rst_n        = rst_n && !power_off && (cold_rst_cnt == 5'd0);
    wire       mac_warm_rst_n   = soc_rst_n && warm_rst_n_r;
    wire       warm_rst_trig    = soc_rst_n && !reg_boot_overlay && !cpu_nreset_out && cpu_nreset_out_d && !reg_cold_on_reset;
    reg        reg_warm_pend    = 1'b0;

    assign power_off_out   = power_off;
    assign lpddr_rst_n_out = soc_rst_n;

    // -------------------------------------------------------------------------
    // TG68K.C CPU (68020 mode: CPU = 2'b11) + Interrupts + Bus Error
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
    wire        via1_irq;
    wire        rbv_irq;
    wire        cpu_berr;

    assign dbg_cpu_addr  = cpu_addr;
    assign dbg_cpu_fetch = (cpu_busstate == 2'b00) && !cpu_skip_fetch;
    assign dbg_berr      = cpu_berr;
    assign dbg_via1_irq = via1_irq;
    assign dbg_rbv_irq  = rbv_irq;

    wire [2:0] cpu_ipl = rbv_irq  ? 3'b101 : // Level 2 (RBV / VIA2)
                         via1_irq ? 3'b110 : // Level 1 (VIA1)
                                    3'b111;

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
        .nReset         (soc_rst_n),
        .clkena_in      (cpu_clkena),
        .data_in        (cpu_rdata_raw),
        .IPL            (cpu_ipl),
        .IPL_autovector (1'b1),
        .berr           (cpu_berr),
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

    wire is_iack    = (cpu_fc == 3'b111);
    wire bus_idle   = (cpu_busstate == 2'b01) || ((cpu_busstate == 2'b00) && cpu_skip_fetch) || is_iack;
    wire bus_active = !bus_idle;
    wire is_write   = (cpu_busstate == 2'b11);
    wire we_hi      = is_write && !cpu_nuds;
    wire we_lo      = is_write && !cpu_nlds;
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
    wire        sel_via1;
    wire        sel_rbv;
    wire        sel_asc;
    wire        sel_ariel;
    wire        sel_slot9_usb;
    wire        sel_slotA_eth;
    wire        sel_slotC_qd;
    wire        sel_slotD_fpu;
    wire        sel_io_stubs;
    wire        sel_mac_io;
    wire        sel_berr;
    wire        sel_lpddr;
    wire        is_wp;
    wire [24:0] lpddr_addr;
    wire [2:0]  slot9_cache_page;

    mac_mmu_addr u_mmu_addr (
        .cpu_addr     (cpu_addr),
        .boot_overlay (reg_boot_overlay),
        .rom_overlay  (reg_rom_overlay),
        .rom_wp       (reg_rom_wp),
        .mmu_32bit    (reg_mmu_32bit),
        .mmu_active   (reg_mmu_active),
        .vram_32k     (vram_32k),
        .slot9_en     (reg_slot9_en),
        .slotA_en     (reg_slotA_en),
        .slotC_en     (reg_slotC_en),
        .slotD_en     (reg_slotD_en),
        .rd_page      (reg_rd_page),
        .slot9_cache_page(slot9_cache_page),
        .sel_boot_rom (sel_boot_rom),
        .sel_boot_sram(sel_boot_sram),
        .sel_sys_regs (sel_sys_regs),
        .sel_gpio     (sel_gpio),
        .sel_spi      (sel_spi),
        .sel_idt      (sel_idt),
        .sel_via1     (sel_via1),
        .sel_rbv      (sel_rbv),
        .sel_asc      (sel_asc),
        .sel_ariel    (sel_ariel),
        .sel_slot9_usb(sel_slot9_usb),
        .sel_slotA_eth(sel_slotA_eth),
        .sel_slotC_qd (sel_slotC_qd),
        .sel_slotD_fpu(sel_slotD_fpu),
        .sel_io_stubs (sel_io_stubs),
        .sel_mac_io   (sel_mac_io),
        .sel_berr     (sel_berr),
        .sel_lpddr    (sel_lpddr),
        .is_wp        (is_wp),
        .lpddr_addr   (lpddr_addr)
    );

    mac_pmmu_stub u_pmmu_stub (
        .clk          (clk_25),
        .rst_n        (mac_warm_rst_n),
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

    always @(posedge clk_25 or negedge soc_rst_n) begin
        if (!soc_rst_n) begin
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
    // 2 KB Internal Boot Scratchpad SRAM ($F000_1000 - $F000_17FF) - 2x RAMB16
    // Split into separate high/low byte arrays (1024x8 each) so XST 14.7 infers
    // clean single-port Block RAMs without part-select byte-write corruption.
    // -------------------------------------------------------------------------
    (* ram_style = "block" *) reg [7:0] boot_sram_hi [0:1023];
    (* ram_style = "block" *) reg [7:0] boot_sram_lo [0:1023];
    reg [7:0] boot_sram_rdata_hi = 8'd0;
    reg [7:0] boot_sram_rdata_lo = 8'd0;
    reg       boot_sram_pending  = 1'b0;

    wire boot_sram_go = bus_active && sel_boot_sram && !boot_sram_pending;

    always @(posedge clk_25) begin
        if (boot_sram_go) begin
            if (we_hi)
                boot_sram_hi[cpu_addr[10:1]] <= cpu_wdata[15:8];
            boot_sram_rdata_hi <= boot_sram_hi[cpu_addr[10:1]];
        end
    end

    always @(posedge clk_25) begin
        if (boot_sram_go) begin
            if (we_lo)
                boot_sram_lo[cpu_addr[10:1]] <= cpu_wdata[7:0];
            boot_sram_rdata_lo <= boot_sram_lo[cpu_addr[10:1]];
        end
    end

    always @(posedge clk_25 or negedge soc_rst_n) begin
        if (!soc_rst_n)
            boot_sram_pending <= 1'b0;
        else if (boot_sram_pending)
            boot_sram_pending <= 1'b0;
        else if (boot_sram_go)
            boot_sram_pending <= 1'b1;
    end

    wire        boot_sram_ack   = boot_sram_pending;
    wire [15:0] boot_sram_rdata = {boot_sram_rdata_hi, boot_sram_rdata_lo};

    // -------------------------------------------------------------------------
    // System Control Registers ($F001_0000 & $50FF_0000) & Mac I/O / BERR Ack
    // -------------------------------------------------------------------------
    reg        sys_pending    = 1'b0;
    reg [15:0] sys_rdata      = 16'd0;
    reg        mac_io_pending = 1'b0;
    reg        berr_pending   = 1'b0;

    wire [31:0] sys_ctrl_word = {
        reg_pmmu_stub_en,
        13'd0,
        cache_flushing,
        lpddr_init_done,
        2'd0,
        reg_slotD_en,
        reg_slotC_en,
        reg_slotA_en,
        reg_rd_tap,
        reg_mmu_active,
        reg_slot9_en,
        1'b0,
        reg_cache_en,
        reg_mmu_32bit,
        reg_rom_wp,
        reg_rom_overlay,
        reg_boot_overlay
    };

    wire [1:0] rbv_depth;
    wire       rbv_vid_blank;
    wire       vid_vblank_25;

    reg [31:0] reg_time_us = 32'd0;

    wire [31:0] sys_pwr_word = {
        15'd0,
        last_reset_warm,
        7'd0,
        reg_pram_seeded,
        5'd0,
        btn_deb,
        reg_cold_on_reset,
        btn_short_pend
    };

    reg [31:0] sys_rd_word;
    always @(*) begin
        case (cpu_addr[5:2])
            4'd0: sys_rd_word = sys_ctrl_word;
            4'd1: sys_rd_word = 32'h504D_0009;
            4'd2: sys_rd_word = pmmu_cnt;
            4'd3: sys_rd_word = reg_sys_scratch;
            4'd4: sys_rd_word = {15'd0, pram_dirty, 8'd0, reg_pram_addr};
            4'd5: sys_rd_word = {24'd0, pram_mmio_rdata};
            4'd6: sys_rd_word = {20'd0, reg_sc_mode_512, reg_pix_clk_ext, reg_sc_mode_800, reg_sc_vid_en, vid_vblank_25, rbv_vid_blank, rbv_depth, reg_vid_en, reg_mon_sense};
            4'd7: sys_rd_word = reg_time_us;
            4'd8: sys_rd_word = reg_romdisk_blocks;
            4'd9: sys_rd_word = {25'd0, reg_rd_page};
            4'd10: sys_rd_word = sys_pwr_word;
            default: sys_rd_word = 32'd0;
        endcase
    end

    wire sys_pwr_wr_go = soc_rst_n && bus_active && sel_sys_regs && !sys_pending &&
                         is_write && (cpu_addr[5:2] == 4'd10);

    always @(posedge clk_25 or negedge rst_n) begin
        if (!rst_n) begin
            us_div            <= 5'd0;
            off_hz_cnt        <= 20'd0;
            off_tick_1hz      <= 1'b0;
            pwr_btn_sync      <= 2'b00;
            btn_deb           <= 1'b0;
            btn_db_cnt        <= 16'd0;
            hold_us           <= 24'd0;
            power_off         <= 1'b0;
            cold_rst_cnt      <= 5'd0;
            btn_short_pend    <= 1'b0;
            ignore_until_rel  <= 1'b0;
            reg_cold_on_reset <= 1'b0;
            reg_pram_seeded   <= 1'b0;
            last_reset_warm   <= 1'b0;
            adb_pwr_trig      <= 1'b0;
            rbv_power_off_d   <= 1'b0;
            cpu_nreset_out_d  <= 1'b1;
            warm_rst_n_r      <= 1'b1;
        end else begin
            off_tick_1hz     <= 1'b0;
            adb_pwr_trig     <= 1'b0;
            rbv_power_off_d  <= rbv_power_off && soc_rst_n;
            cpu_nreset_out_d <= cpu_nreset_out;
            warm_rst_n_r     <= warm_rst_trig ? 1'b0 : 1'b1;

            pwr_btn_sync <= {pwr_btn_sync[0], button};

            if (us_tick)
                us_div <= 5'd0;
            else
                us_div <= us_div + 5'd1;

            if (us_tick) begin
                if (off_hz_cnt + 20'd1 >= OFF_HZ_US) begin
                    off_hz_cnt   <= 20'd0;
                    off_tick_1hz <= 1'b1;
                end else begin
                    off_hz_cnt <= off_hz_cnt + 20'd1;
                end

                if (pwr_btn_sync[1] != btn_deb) begin
                    if (btn_db_cnt >= BTN_DB_MAX) begin
                        btn_db_cnt <= 16'd0;
                        btn_deb    <= pwr_btn_sync[1];
                        if (!pwr_btn_sync[1]) begin
                            // Button released
                            if (ignore_until_rel) begin
                                ignore_until_rel <= 1'b0;
                            end else if (!power_off) begin
                                if (hold_us >= HOLD_4S_US) begin
                                    cold_rst_cnt    <= 5'd31;
                                    last_reset_warm <= 1'b0;
                                end else begin
                                    btn_short_pend <= 1'b1;
                                end
                            end
                            hold_us <= 24'd0;
                        end else begin
                            hold_us <= 24'd0;
                        end
                    end else begin
                        btn_db_cnt <= btn_db_cnt + 16'd1;
                    end
                end else begin
                    btn_db_cnt <= 16'd0;
                    if (!power_off && btn_deb && !ignore_until_rel) begin
                        if (hold_us >= HOLD_10S_US) begin
                            power_off        <= 1'b1;
                            ignore_until_rel <= 1'b1;
                            btn_short_pend   <= 1'b0;
                            hold_us          <= 24'd0;
                        end else begin
                            hold_us <= hold_us + 24'd1;
                        end
                    end
                end
            end

            if (cold_rst_cnt != 5'd0)
                cold_rst_cnt <= cold_rst_cnt - 5'd1;

            if (power_off) begin
                reg_cold_on_reset <= 1'b0;
                btn_short_pend    <= 1'b0;
                if (btn_deb && !ignore_until_rel) begin
                    power_off        <= 1'b0;
                    ignore_until_rel <= 1'b1;
                    cold_rst_cnt     <= 5'd31;
                    last_reset_warm  <= 1'b0;
                end
            end else begin
                if (sys_pwr_wr_go) begin
                    if (cpu_wstrb[0]) begin
                        if (cpu_wdata[0])
                            btn_short_pend <= 1'b0;
                        if (cpu_wdata[1])
                            reg_cold_on_reset <= 1'b1;
                        if (cpu_wdata[2])
                            adb_pwr_trig <= 1'b1;
                        if (cpu_wdata[3]) begin
                            power_off      <= 1'b1;
                            btn_short_pend <= 1'b0;
                        end
                    end
                    if (cpu_wstrb[1] && cpu_wdata[8])
                        reg_pram_seeded <= 1'b1;
                end

                if (!reg_boot_overlay && rbv_power_off && !rbv_power_off_d && soc_rst_n) begin
                    power_off      <= 1'b1;
                    btn_short_pend <= 1'b0;
                end

                if (soc_rst_n && !reg_boot_overlay && !cpu_nreset_out && cpu_nreset_out_d) begin
                    if (reg_cold_on_reset) begin
                        reg_cold_on_reset <= 1'b0;
                        cold_rst_cnt      <= 5'd31;
                        last_reset_warm   <= 1'b0;
                    end else begin
                        last_reset_warm   <= 1'b1;
                    end
                end
            end
        end
    end

    always @(posedge clk_25 or negedge soc_rst_n) begin
        if (!soc_rst_n) begin
            reg_boot_overlay   <= 1'b1;
            reg_rom_overlay    <= 1'b0;
            reg_rom_wp         <= 1'b0;
            reg_mmu_32bit      <= 1'b1;
            reg_cache_en       <= 1'b1;
            reg_slot9_en       <= 1'b0;
            reg_slotA_en       <= 1'b0;
            reg_slotC_en       <= 1'b0;
            reg_slotD_en       <= 1'b0;
            reg_mmu_active     <= 1'b0;
            reg_fp24_hi        <= 4'd0;
            reg_fp24_lo15      <= 1'b0;
            reg_fp24_seen      <= 1'b0;
            reg_warm_pend      <= 1'b0;
            reg_pmmu_stub_en   <= 1'b1;
            reg_rd_tap         <= 3'd4;
            cache_flush_req    <= 1'b0;
            reg_sys_scratch    <= 32'd0;
            reg_mon_sense      <= 3'b110;
            reg_vid_en         <= 1'b0;
            reg_sc_vid_en      <= 1'b0;
            reg_sc_mode_800    <= 1'b0;
            reg_pix_clk_ext    <= 1'b0;
            reg_sc_mode_512    <= 1'b0;
            reg_romdisk_blocks <= 32'd0;
            reg_rd_page        <= 7'd0;
            reg_pram_addr    <= 8'd0;
            reg_pram_wdata   <= 8'd0;
            pram_mmio_we     <= 1'b0;
            pram_clear_dirty <= 1'b0;
            sys_pending      <= 1'b0;
            sys_rdata        <= 16'd0;
            mac_io_pending   <= 1'b0;
            berr_pending     <= 1'b0;
            reg_time_us      <= 32'd0;
        end else begin
            cache_flush_req  <= 1'b0;
            pram_mmio_we     <= 1'b0;
            pram_clear_dirty <= 1'b0;

            if (us_tick)
                reg_time_us <= reg_time_us + 32'd1;

            if (warm_rst_trig) begin
                cache_flush_req <= 1'b1;
                reg_mmu_active  <= 1'b0;
                reg_fp24_hi     <= 4'd0;
                reg_fp24_lo15   <= 1'b0;
                reg_fp24_seen   <= 1'b0;
                if (cpu_addr[31:28] == 4'h4) begin
                    reg_mmu_32bit <= 1'b1;
                    reg_warm_pend <= 1'b0;
                end else begin
                    reg_warm_pend <= 1'b1;
                end
            end else if (reg_warm_pend && (cpu_addr[31:28] == 4'h4)) begin
                reg_mmu_32bit <= 1'b1;
                reg_warm_pend <= 1'b0;
            end

            // Snoop SetupMMU fp@(-24) = 0x01800000 - vram_sz (phys LPDDR 0x017F_FFCC..CF)
            if (!reg_boot_overlay && !reg_mmu_active && bus_active && sel_lpddr &&
                cache_ack && is_write) begin
                if (lpddr_addr[24:1] == 24'hBF_FFE6) begin
                    reg_fp24_hi   <= cpu_wdata[3:0];
                    reg_fp24_seen <= 1'b1;
                end else if (lpddr_addr[24:1] == 24'hBF_FFE7) begin
                    reg_fp24_lo15 <= cpu_wdata[15];
                    reg_fp24_seen <= 1'b1;
                end
            end

            // Enable Mac IIci logical MMU translation when SetupMMU executes final pmove (a3),tc
            if (!reg_boot_overlay && reg_pmmu_stub_en && cpu_pmmu_op && reg_fp24_seen &&
                (pmmu_cnt == 32'd3)) begin
                reg_mmu_active <= 1'b1;
            end

            if (!reg_boot_overlay && bus_active && sel_lpddr && cache_ack && is_write &&
                !cpu_nuds && cpu_nlds && (cpu_addr[23:1] == 23'h000659) &&
                (!reg_mmu_32bit || (cpu_addr[31:24] == 8'h00))) begin
                reg_mmu_32bit <= (cpu_wdata[15:8] != 8'h00);
            end

            if (sys_pending) begin
                sys_pending <= 1'b0;
            end else if (bus_active && sel_sys_regs) begin
                sys_pending <= 1'b1;
                sys_rdata   <= cpu_addr[1] ? sys_rd_word[15:0] : sys_rd_word[31:16];

                if (is_write) begin
                    case (cpu_addr[5:2])
                        4'd0: begin
                            if (cpu_wstrb[0]) begin
                                reg_boot_overlay <= cpu_wdata[0];
                                reg_rom_overlay  <= cpu_wdata[1];
                                reg_rom_wp       <= cpu_wdata[2];
                                reg_mmu_32bit    <= cpu_wdata[3];
                                reg_cache_en     <= cpu_wdata[4];
                                if (cpu_wdata[5])
                                    cache_flush_req <= 1'b1;
                                reg_slot9_en     <= cpu_wdata[6];
                                reg_mmu_active   <= cpu_wdata[7];
                            end
                            if (cpu_wstrb[1]) begin
                                reg_rd_tap   <= cpu_wdata[10:8];
                                reg_slotA_en <= cpu_wdata[11];
                                reg_slotC_en <= cpu_wdata[12];
                                reg_slotD_en <= cpu_wdata[13];
                            end
                            if (cpu_wstrb[3])
                                reg_pmmu_stub_en <= cpu_wdata[15];
                        end
                        4'd3: begin
                            if (cpu_wstrb[0]) reg_sys_scratch[7:0]   <= cpu_wdata[7:0];
                            if (cpu_wstrb[1]) reg_sys_scratch[15:8]  <= cpu_wdata[15:8];
                            if (cpu_wstrb[2]) reg_sys_scratch[23:16] <= cpu_wdata[7:0];
                            if (cpu_wstrb[3]) reg_sys_scratch[31:24] <= cpu_wdata[15:8];
                        end
                        4'd4: begin
                            if (cpu_wstrb[0])
                                reg_pram_addr <= cpu_wdata[7:0];
                            if (cpu_wstrb[2] && cpu_wdata[0])
                                pram_clear_dirty <= 1'b1;
                        end
                        4'd5: begin
                            if (cpu_wstrb[0]) begin
                                reg_pram_wdata <= cpu_wdata[7:0];
                                pram_mmio_we   <= 1'b1;
                            end
                        end
                        4'd6: begin
                            if (cpu_wstrb[0]) begin
                                reg_mon_sense <= cpu_wdata[2:0];
                                reg_vid_en    <= cpu_wdata[3];
                            end
                            if (cpu_wstrb[1]) begin
                                reg_sc_vid_en   <= cpu_wdata[8];
                                reg_sc_mode_800 <= cpu_wdata[9];
                                reg_pix_clk_ext <= cpu_wdata[10];
                                reg_sc_mode_512 <= cpu_wdata[11];
                            end
                        end
                        4'd8: begin
                            if (cpu_wstrb[0]) reg_romdisk_blocks[7:0]   <= cpu_wdata[7:0];
                            if (cpu_wstrb[1]) reg_romdisk_blocks[15:8]  <= cpu_wdata[15:8];
                            if (cpu_wstrb[2]) reg_romdisk_blocks[23:16] <= cpu_wdata[7:0];
                            if (cpu_wstrb[3]) reg_romdisk_blocks[31:24] <= cpu_wdata[15:8];
                        end
                        4'd9: begin
                            if (cpu_wstrb[0])
                                reg_rd_page <= cpu_wdata[6:0];
                        end
                        default: ;
                    endcase
                end
            end

            if (mac_io_pending)
                mac_io_pending <= 1'b0;
            else if (bus_active && sel_mac_io)
                mac_io_pending <= 1'b1;

            if (berr_pending)
                berr_pending <= 1'b0;
            else if (bus_active && sel_berr)
                berr_pending <= 1'b1;
        end
    end

    assign cpu_berr = sel_berr && berr_pending;

    // -------------------------------------------------------------------------
    // Macintosh IIci Motherboard I/O: VIA1, RTC/PRAM, RBV, and Probe Stubs
    // -------------------------------------------------------------------------
    wire        rtc_enb_n, rtc_clk, rtc_data_out, rtc_data_in, tick_1hz;
    wire        via1_ack, rbv_ack, io_stubs_ack;
    wire [15:0] via1_rdata, rbv_rdata, io_stubs_rdata;

    mac_rtc_pram u_rtc_pram (
        .clk             (clk_25),
        .rst_n           (rst_n),
        .tick_1hz        (power_off ? off_tick_1hz : tick_1hz),
        .rtc_enb_n       (rtc_enb_n),
        .rtc_clk         (rtc_clk),
        .rtc_data_in     (rtc_data_out),
        .rtc_data_out    (rtc_data_in),
        .mmio_addr       (reg_pram_addr),
        .mmio_wdata      (reg_pram_wdata),
        .mmio_we         (pram_mmio_we),
        .mmio_clear_dirty(pram_clear_dirty),
        .mmio_rdata      (pram_mmio_rdata),
        .pram_dirty      (pram_dirty)
    );

    mac_via1 #(
        .SIM_FAST_TICK (SIM_FAST_TICK),
        .CPU_CLK_MHZ   (CPU_CLK_MHZ)
    ) u_via1 (
        .clk         (clk_25),
        .rst_n       (mac_warm_rst_n),
        .req_valid   (bus_active && sel_via1),
        .req_write   (is_write),
        .addr        (cpu_addr[12:0]),
        .we_hi       (we_hi),
        .we_lo       (we_lo),
        .wdata       (cpu_wdata),
        .req_ack     (via1_ack),
        .rdata       (via1_rdata),
        .rtc_enb_n   (rtc_enb_n),
        .rtc_clk     (rtc_clk),
        .rtc_data_out(rtc_data_out),
        .rtc_data_in (rtc_data_in),
        .tick_1hz    (tick_1hz),
        .porta_strap (8'hC7),
        .adb_pwr_trig(adb_pwr_trig),
        .via1_irq    (via1_irq)
    );

    wire usb_irq_out;

    wire        asc_ack;
    wire [15:0] asc_rdata;
    wire        asc_irq;
    wire        eth_irq;
    wire        sc_vbl_irq;
    wire [2:0]  sc_depth;
    assign dbg_asc_irq = asc_irq;
    assign dbg_eth_irq = eth_irq;

    mac_rbv #(
        .SIM_FAST_TICK (SIM_FAST_TICK),
        .CPU_CLK_MHZ   (CPU_CLK_MHZ)
    ) u_rbv (
        .clk          (clk_25),
        .rst_n        (mac_warm_rst_n),
        .req_valid    (bus_active && sel_rbv),
        .req_write    (is_write),
        .addr         (cpu_addr[4:0]),
        .we_hi        (we_hi),
        .we_lo        (we_lo),
        .wdata        (cpu_wdata),
        .req_ack      (rbv_ack),
        .rdata        (rbv_rdata),
        .mon_sense    (reg_mon_sense),
        .slot_irqs    ({2'b00, sc_vbl_irq, 1'b0, eth_irq, usb_irq_out}),
        .asc_irq      (asc_irq),
        .vid_en       (reg_vid_en),
        .vid_vblank   (vid_vblank_25),
        .rbv_depth    (rbv_depth),
        .rbv_vid_blank(rbv_vid_blank),
        .rbv_power_off(rbv_power_off),
        .rbv_irq      (rbv_irq)
    );

    wire        ariel_ack;
    wire [15:0] ariel_rdata;
    wire        raw_vid_dma_req;
    wire        raw_vid_dma_we;
    wire        raw_vid_dma_burst;
    wire [24:2] raw_vid_dma_addr;
    wire [6:0]  raw_vid_dma_words;
    wire [31:0] raw_vid_dma_rdata;
    wire        raw_vid_dma_rvalid;
    wire        raw_vid_dma_ready;

    wire        vid_dma_req    = (VID_FAST_DMA != 0) ? 1'b0 : raw_vid_dma_req;
    wire        vid_dma_we     = raw_vid_dma_we;
    wire        vid_dma_burst  = raw_vid_dma_burst;
    wire [24:2] vid_dma_addr   = raw_vid_dma_addr;
    wire        vid_dma_rvalid;
    wire        vid_dma_ready;

    assign vid_lpddr_req       = (VID_FAST_DMA != 0) ? raw_vid_dma_req   : 1'b0;
    assign vid_lpddr_addr      = (VID_FAST_DMA != 0) ? raw_vid_dma_addr  : 23'd0;
    assign vid_lpddr_words     = (VID_FAST_DMA != 0) ? raw_vid_dma_words : 7'd0;
    assign raw_vid_dma_rdata   = (VID_FAST_DMA != 0) ? vid_lpddr_rdata   : mem_rdata;
    assign raw_vid_dma_rvalid  = (VID_FAST_DMA != 0) ? vid_lpddr_rvalid  : vid_dma_rvalid;
    assign raw_vid_dma_ready   = (VID_FAST_DMA != 0) ? vid_lpddr_ready   : vid_dma_ready;

    assign dbg_vid_dma_req = raw_vid_dma_req;

    // Forward declarations for Slot $C Video/Cursor AHB sub-block (decoded below)
    wire        qd_vid_hsel;
    wire        m_hready;
    wire [1:0]  m_htrans;
    wire        m_hwrite;
    wire [31:0] m_haddr;
    wire [31:0] m_hwdata;
    wire [31:0] qd_vid_hrdata;
    wire        qd_vid_hreadyout;
    wire        qd_vid_hresp;

    mac_rbv_video #(
        .VID_FAST_DMA (VID_FAST_DMA)
    ) u_video (
        .clk_25          (clk_25),
        .dma_clk         ((VID_FAST_DMA != 0) ? clk_50 : clk_25),
        .rst_n           (soc_rst_n),
        .pix_clk         (pix_clk),
        .ariel_valid     (bus_active && sel_ariel),
        .ariel_write     (is_write),
        .ariel_addr      (cpu_addr[3:0]),
        .ariel_we_hi     (we_hi),
        .ariel_we_lo     (we_lo),
        .ariel_wdata     (cpu_wdata),
        .ariel_ack       (ariel_ack),
        .ariel_rdata     (ariel_rdata),
        .sc_hsel         (qd_vid_hsel),
        .sc_htrans       (m_htrans),
        .sc_hwrite       (m_hwrite),
        .sc_haddr        (m_haddr[7:2]),
        .sc_hwdata       (m_hwdata),
        .sc_hready_in    (m_hready),
        .sc_hrdata       (qd_vid_hrdata),
        .sc_hreadyout    (qd_vid_hreadyout),
        .sc_hresp        (qd_vid_hresp),
        .vid_en          (reg_vid_en),
        .mon_sense       (reg_mon_sense),
        .rbv_depth       (rbv_depth),
        .rbv_vid_blank   (rbv_vid_blank),
        .sc_vid_en       (reg_sc_vid_en),
        .sc_mode_800     (reg_sc_mode_800),
        .sc_mode_512     (reg_sc_mode_512),
        .sc_depth_out    (sc_depth),
        .sc_vbl_irq      (sc_vbl_irq),
        .vid_vblank_25   (vid_vblank_25),
        .dbg_vid_odd_line(dbg_vid_odd_line),
        .dma_req         (raw_vid_dma_req),
        .dma_we          (raw_vid_dma_we),
        .dma_burst       (raw_vid_dma_burst),
        .dma_addr        (raw_vid_dma_addr),
        .dma_words       (raw_vid_dma_words),
        .dma_rdata       (raw_vid_dma_rdata),
        .dma_rvalid      (raw_vid_dma_rvalid),
        .dma_ready       (raw_vid_dma_ready),
        .vga_r           (vga_r),
        .vga_g           (vga_g),
        .vga_b           (vga_b),
        .vga_hsync       (vga_hsync),
        .vga_vsync       (vga_vsync),
        .vga_blank_n     (vga_blank_n)
    );

    mac_io_stubs u_io_stubs (
        .clk       (clk_25),
        .rst_n     (mac_warm_rst_n),
        .req_valid (bus_active && sel_io_stubs),
        .req_write (is_write),
        .addr      (cpu_addr[23:0]),
        .we_hi     (we_hi),
        .we_lo     (we_lo),
        .wdata     (cpu_wdata),
        .req_ack   (io_stubs_ack),
        .rdata     (io_stubs_rdata)
    );

    mac_asc #(
        .CPU_CLK_MHZ   (CPU_CLK_MHZ),
        .SIM_FAST_TICK (SIM_FAST_TICK)
    ) u_asc (
        .clk_25          (clk_25),
        .rst_n_25        (mac_warm_rst_n),
        .clk_24          (clk_24),
        .rst_n_24        (soc_rst_n),
        .req_valid       (bus_active && sel_asc),
        .req_write       (is_write),
        .addr            (cpu_addr[11:0]),
        .we_hi           (we_hi),
        .we_lo           (we_lo),
        .wdata           (cpu_wdata),
        .req_ack         (asc_ack),
        .rdata           (asc_rdata),
        .asc_irq         (asc_irq),
        .audio_bclk      (audio_bclk),
        .audio_daclrc    (audio_daclrc),
        .audio_dacdat    (audio_dacdat),
        .audio_adclrc    (audio_adclrc),
        .dbg_pcm_l       (dbg_asc_pcm_l),
        .dbg_pcm_r       (dbg_asc_pcm_r),
        .dbg_sample_tick ()
    );

    // -------------------------------------------------------------------------
    // 32 KB 2-Way L1 Cache & Video DMA Arbiter -> LPDDR Controller (18x RAMB16)
    // -------------------------------------------------------------------------
    wire        cache_ack;
    wire [15:0] cache_rdata;
    wire        blt_wcb_drain_req;
    wire        eth_wcb_drain_req;
    wire        usb_wcb_drain_req;
    wire        wcb_drain_req = blt_wcb_drain_req || eth_wcb_drain_req || usb_wcb_drain_req;
    wire        wcb_busy;
    wire        blt_inv_valid;
    wire [9:0]  blt_inv_index;
    wire        eth_inv_req;
    wire [9:0]  eth_inv_index;
    wire        usb_inv_req;
    wire [9:0]  usb_inv_index;
    wire        snoop_inv_busy;
    wire        snoop_inv_valid = blt_inv_valid || (!snoop_inv_busy && (eth_inv_req || usb_inv_req));
    wire [9:0]  snoop_inv_index = blt_inv_valid ? blt_inv_index :
                                  (eth_inv_req ? eth_inv_index : usb_inv_index);
    wire        eth_inv_ack     = !blt_inv_valid && !snoop_inv_busy && eth_inv_req;
    wire        usb_inv_ack     = !blt_inv_valid && !snoop_inv_busy && !eth_inv_req && usb_inv_req;
    wire        cpu_mem_req;
    wire        cpu_mem_we;
    wire        cpu_mem_burst;
    wire [24:2] cpu_mem_addr;
    wire [31:0] cpu_mem_wdata;
    wire [31:0] cpu_mem_wdata1;
    wire [31:0] cpu_mem_wdata2;
    wire [31:0] cpu_mem_wdata3;
    wire [3:0]  cpu_mem_wstrb;
    wire [3:0]  cpu_mem_wstrb1;
    wire [3:0]  cpu_mem_wstrb2;
    wire [3:0]  cpu_mem_wstrb3;
    wire        cpu_mem_rvalid;
    wire        cpu_mem_ready;

    wire        eth_dma_req;
    wire        eth_dma_we;
    wire        eth_dma_burst;
    wire [24:2] eth_dma_addr;
    wire [31:0] eth_dma_wdata0;
    wire [31:0] eth_dma_wdata1;
    wire [31:0] eth_dma_wdata2;
    wire [31:0] eth_dma_wdata3;
    wire        eth_dma_rvalid;
    wire        eth_dma_ack;
    wire        eth_dma_done;

    wire        usb_dma_req;
    wire        usb_dma_we;
    wire        usb_dma_burst;
    wire [24:2] usb_dma_addr;
    wire [31:0] usb_dma_wdata0;
    wire [31:0] usb_dma_wdata1;
    wire [31:0] usb_dma_wdata2;
    wire [31:0] usb_dma_wdata3;
    wire        usb_dma_rvalid;
    wire        usb_dma_ack;
    wire        usb_dma_done;

    wire        blt_dma_req;
    wire        blt_dma_we;
    wire        blt_dma_burst;
    wire [24:2] blt_dma_addr;
    wire [31:0] blt_dma_wdata0;
    wire [31:0] blt_dma_wdata1;
    wire [31:0] blt_dma_wdata2;
    wire [31:0] blt_dma_wdata3;
    wire [3:0]  blt_dma_wstrb0;
    wire [3:0]  blt_dma_wstrb1;
    wire [3:0]  blt_dma_wstrb2;
    wire [3:0]  blt_dma_wstrb3;
    wire        blt_dma_rvalid;
    wire        blt_dma_ready;

    mac_l1_cache u_l1_cache (
        .clk            (clk_25),
        .rst_n          (soc_rst_n),
        .cache_en       (reg_cache_en),
        .flush_req      (cache_flush_req),
        .flushing       (cache_flushing),
        .wcb_drain_req  (wcb_drain_req),
        .wcb_busy       (wcb_busy),
        .snoop_inv_valid(snoop_inv_valid),
        .snoop_inv_index(snoop_inv_index),
        .snoop_inv_busy (snoop_inv_busy),
        .req_valid      (bus_active && sel_lpddr),
        .req_write      (is_write),
        .req_addr       (lpddr_addr),
        .req_wstrb      (cpu_wstrb),
        .req_wdata      (cpu_wdata),
        .req_is_wp      (is_wp),
        .req_ack        (cache_ack),
        .req_rdata      (cache_rdata),
        .mem_req        (cpu_mem_req),
        .mem_we         (cpu_mem_we),
        .mem_burst      (cpu_mem_burst),
        .mem_addr       (cpu_mem_addr),
        .mem_wdata      (cpu_mem_wdata),
        .mem_wdata1     (cpu_mem_wdata1),
        .mem_wdata2     (cpu_mem_wdata2),
        .mem_wdata3     (cpu_mem_wdata3),
        .mem_wstrb      (cpu_mem_wstrb),
        .mem_wstrb1     (cpu_mem_wstrb1),
        .mem_wstrb2     (cpu_mem_wstrb2),
        .mem_wstrb3     (cpu_mem_wstrb3),
        .mem_rdata      (mem_rdata),
        .mem_rvalid     (cpu_mem_rvalid),
        .mem_ready      (cpu_mem_ready)
    );

    localparam [1:0]
        ARB_IDLE = 2'd0,
        ARB_HOLD = 2'd1,
        ARB_WAIT = 2'd2;

    localparam [2:0]
        OWN_CPU = 3'd0,
        OWN_BLT = 3'd1,
        OWN_VID = 3'd2,
        OWN_ETH = 3'd3,
        OWN_USB = 3'd4;

    reg [1:0] arb_state = ARB_IDLE;
    reg [2:0] arb_owner = OWN_CPU;

    wire arb_grant_vid = (arb_state == ARB_IDLE) && vid_dma_req;
    wire arb_grant_eth = (arb_state == ARB_IDLE) && !vid_dma_req && eth_dma_req;
    wire arb_grant_usb = (arb_state == ARB_IDLE) && !vid_dma_req && !eth_dma_req && usb_dma_req;
    wire arb_grant_blt = (arb_state == ARB_IDLE) && !vid_dma_req && !eth_dma_req && !usb_dma_req && blt_dma_req;
    wire arb_grant_cpu = (arb_state == ARB_IDLE) && !vid_dma_req && !eth_dma_req && !usb_dma_req && !blt_dma_req && cpu_mem_req;

    assign mem_req        = arb_grant_vid || arb_grant_eth || arb_grant_usb || arb_grant_blt || arb_grant_cpu;
    assign mem_we         = arb_grant_vid ? vid_dma_we    :
                            arb_grant_eth ? eth_dma_we    :
                            arb_grant_usb ? usb_dma_we    :
                            arb_grant_blt ? blt_dma_we    : cpu_mem_we;
    assign mem_burst      = arb_grant_vid ? vid_dma_burst :
                            arb_grant_eth ? eth_dma_burst :
                            arb_grant_usb ? usb_dma_burst :
                            arb_grant_blt ? blt_dma_burst : cpu_mem_burst;
    assign mem_addr       = arb_grant_vid ? vid_dma_addr  :
                            arb_grant_eth ? eth_dma_addr  :
                            arb_grant_usb ? usb_dma_addr  :
                            arb_grant_blt ? blt_dma_addr  : cpu_mem_addr;
    assign mem_wdata      = arb_grant_eth ? eth_dma_wdata0 : (arb_grant_usb ? usb_dma_wdata0 : (arb_grant_blt ? blt_dma_wdata0 : cpu_mem_wdata));
    assign mem_wdata1     = arb_grant_eth ? eth_dma_wdata1 : (arb_grant_usb ? usb_dma_wdata1 : (arb_grant_blt ? blt_dma_wdata1 : cpu_mem_wdata1));
    assign mem_wdata2     = arb_grant_eth ? eth_dma_wdata2 : (arb_grant_usb ? usb_dma_wdata2 : (arb_grant_blt ? blt_dma_wdata2 : cpu_mem_wdata2));
    assign mem_wdata3     = arb_grant_eth ? eth_dma_wdata3 : (arb_grant_usb ? usb_dma_wdata3 : (arb_grant_blt ? blt_dma_wdata3 : cpu_mem_wdata3));
    assign mem_wstrb      = (arb_grant_eth || arb_grant_usb) ? 4'b1111 : (arb_grant_blt ? blt_dma_wstrb0 : cpu_mem_wstrb);
    assign mem_wstrb1     = (arb_grant_eth || arb_grant_usb) ? 4'b1111 : (arb_grant_blt ? blt_dma_wstrb1 : cpu_mem_wstrb1);
    assign mem_wstrb2     = (arb_grant_eth || arb_grant_usb) ? 4'b1111 : (arb_grant_blt ? blt_dma_wstrb2 : cpu_mem_wstrb2);
    assign mem_wstrb3     = (arb_grant_eth || arb_grant_usb) ? 4'b1111 : (arb_grant_blt ? blt_dma_wstrb3 : cpu_mem_wstrb3);

    assign vid_dma_ready  = (arb_state == ARB_IDLE) && mem_ready && vid_dma_req;
    assign eth_dma_ack    = arb_grant_eth && mem_ready;
    assign eth_dma_done   = (arb_state == ARB_WAIT) && (arb_owner == OWN_ETH) && mem_ready;
    assign usb_dma_ack    = arb_grant_usb && mem_ready;
    assign usb_dma_done   = (arb_state == ARB_WAIT) && (arb_owner == OWN_USB) && mem_ready;
    assign blt_dma_ready  = ((arb_state == ARB_IDLE) && mem_ready && !vid_dma_req && !eth_dma_req && !usb_dma_req) ||
                            ((arb_state == ARB_WAIT) && (arb_owner == OWN_BLT) && mem_ready);
    assign cpu_mem_ready  = ((arb_state == ARB_IDLE) && mem_ready && !vid_dma_req && !eth_dma_req && !usb_dma_req && !blt_dma_req) ||
                            ((arb_state == ARB_WAIT) && (arb_owner == OWN_CPU) && mem_ready);
    assign vid_dma_rvalid = (arb_state != ARB_IDLE) && (arb_owner == OWN_VID) && mem_rvalid;
    assign eth_dma_rvalid = (arb_state != ARB_IDLE) && (arb_owner == OWN_ETH) && mem_rvalid;
    assign usb_dma_rvalid = (arb_state != ARB_IDLE) && (arb_owner == OWN_USB) && mem_rvalid;
    assign blt_dma_rvalid = (arb_state != ARB_IDLE) && (arb_owner == OWN_BLT) && mem_rvalid;
    assign cpu_mem_rvalid = (arb_state != ARB_IDLE) && (arb_owner == OWN_CPU) && mem_rvalid;

    always @(posedge clk_25 or negedge soc_rst_n) begin
        if (!soc_rst_n) begin
            arb_state <= ARB_IDLE;
            arb_owner <= OWN_CPU;
        end else begin
            case (arb_state)
                ARB_IDLE: begin
                    if (mem_ready && (vid_dma_req || eth_dma_req || usb_dma_req || blt_dma_req || cpu_mem_req)) begin
                        arb_owner <= vid_dma_req ? OWN_VID :
                                     (eth_dma_req ? OWN_ETH : (usb_dma_req ? OWN_USB : (blt_dma_req ? OWN_BLT : OWN_CPU)));
                        arb_state <= ARB_HOLD;
                    end
                end
                ARB_HOLD: begin
                    arb_state <= ARB_WAIT;
                end
                ARB_WAIT: begin
                    if (mem_ready)
                        arb_state <= ARB_IDLE;
                end
                default: arb_state <= ARB_IDLE;
            endcase
        end
    end

    // -------------------------------------------------------------------------
    // 16-bit 68k -> 32-bit AHB-Lite Bridge + Peripherals ($F001_1xxx-3xxx, Slot $9/$A/$C/$D)
    // -------------------------------------------------------------------------
    wire        ahb_sel_bus = bus_active && (sel_gpio || sel_spi || sel_idt || sel_slot9_usb || sel_slotA_eth || sel_slotC_qd || sel_slotD_fpu);
    wire        ahb_ack;
    wire [15:0] ahb_rdata;

    wire        m_hsel;
    reg  [31:0] m_hrdata;
    wire        m_hready_in;

    wire        m_is_pano  = (m_haddr[31:16] == 16'hF001) || (m_haddr[23:14] == 10'h3FC);
    wire [3:0]  m_slot_nib = reg_mmu_32bit ? m_haddr[27:24] : m_haddr[23:20];
    wire        gpio_hsel  = m_hsel && m_is_pano && (m_haddr[13:12] == 2'd1);
    wire        spi_hsel   = m_hsel && m_is_pano && (m_haddr[13:12] == 2'd2);
    wire        idt_hsel   = m_hsel && m_is_pano && (m_haddr[13:12] == 2'd3);
    wire        usb_hsel   = m_hsel && !m_is_pano && (m_slot_nib == 4'h9);
    wire        eth_hsel   = m_hsel && !m_is_pano && (m_slot_nib == 4'hA);
    wire        qd_hsel    = m_hsel && !m_is_pano && (m_slot_nib == 4'hC);
    wire        qd_blt_hsel = qd_hsel && !m_haddr[8];
    assign      qd_vid_hsel = qd_hsel &&  m_haddr[8];
    wire        fpu_hsel   = m_hsel && !m_is_pano && (m_slot_nib == 4'hD);

    reg         dph_gpio   = 1'b0;
    reg         dph_spi    = 1'b0;
    reg         dph_idt    = 1'b0;
    reg         dph_usb    = 1'b0;
    reg         dph_eth    = 1'b0;
    reg         dph_qd     = 1'b0;
    reg         dph_qd_vid = 1'b0;
    reg         dph_fpu    = 1'b0;

    wire [31:0] gpio_hrdata, spi_hrdata, idt_hrdata, usb_hrdata, eth_hrdata, qd_hrdata, fpu_hrdata;
    wire        gpio_hreadyout, spi_hreadyout, idt_hreadyout, usb_hreadyout, eth_hreadyout, qd_hreadyout, fpu_hreadyout;
    wire        gpio_hresp, spi_hresp, idt_hresp, usb_hresp, eth_hresp, qd_hresp, fpu_hresp;
    wire        gpio_btn_irq, uart_rx_irq, idt_mclk_sel_44k1;

    assign m_hready_in = (dph_gpio   ? gpio_hreadyout   : 1'b1) &&
                         (dph_spi    ? spi_hreadyout    : 1'b1) &&
                         (dph_idt    ? idt_hreadyout    : 1'b1) &&
                         (dph_usb    ? usb_hreadyout    : 1'b1) &&
                         (dph_eth    ? eth_hreadyout    : 1'b1) &&
                         (dph_qd     ? qd_hreadyout     : 1'b1) &&
                         (dph_qd_vid ? qd_vid_hreadyout : 1'b1) &&
                         (dph_fpu    ? fpu_hreadyout    : 1'b1);

    always @(*) begin
        if (dph_gpio)        m_hrdata = gpio_hrdata;
        else if (dph_spi)    m_hrdata = spi_hrdata;
        else if (dph_idt)    m_hrdata = idt_hrdata;
        else if (dph_usb)    m_hrdata = usb_hrdata;
        else if (dph_eth)    m_hrdata = eth_hrdata;
        else if (dph_qd)     m_hrdata = qd_hrdata;
        else if (dph_qd_vid) m_hrdata = qd_vid_hrdata;
        else if (dph_fpu)    m_hrdata = fpu_hrdata;
        else                 m_hrdata = 32'd0;
    end

    always @(posedge clk_25 or negedge soc_rst_n) begin
        if (!soc_rst_n) begin
            dph_gpio   <= 1'b0;
            dph_spi    <= 1'b0;
            dph_idt    <= 1'b0;
            dph_usb    <= 1'b0;
            dph_eth    <= 1'b0;
            dph_qd     <= 1'b0;
            dph_qd_vid <= 1'b0;
            dph_fpu    <= 1'b0;
        end else if (m_hready_in) begin
            dph_gpio   <= gpio_hsel   && m_htrans[1];
            dph_spi    <= spi_hsel    && m_htrans[1];
            dph_idt    <= idt_hsel    && m_htrans[1];
            dph_usb    <= usb_hsel    && m_htrans[1];
            dph_eth    <= eth_hsel    && m_htrans[1];
            dph_qd     <= qd_blt_hsel && m_htrans[1];
            dph_qd_vid <= qd_vid_hsel && m_htrans[1];
            dph_fpu    <= fpu_hsel    && m_htrans[1];
        end
    end

    m68k_ahb_bridge u_ahb_bridge (
        .clk       (clk_25),
        .rst_n     (soc_rst_n),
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

    wire gpio_led_red;
    wire gpio_led_green;
    wire gpio_led_blue;
    wire led_amber_arm = !power_off && btn_deb && !ignore_until_rel && (hold_us >= HOLD_4S_US);
    wire amber_on      = hold_us[17];

    assign led_red   = power_off ? 1'b1 : (led_amber_arm ? ~amber_on : gpio_led_red);
    assign led_green = power_off ? 1'b1 : (led_amber_arm ? ~amber_on : gpio_led_green);
    assign led_blue  = power_off ? 1'b1 : (led_amber_arm ? 1'b1      : gpio_led_blue);

    gpio_ctrl #(
        .CLK_MHZ        (CPU_CLK_MHZ),
        .BTN_ACTIVE_LOW (0),
        .LED_ACTIVE_LOW (1)
    ) u_gpio (
        .clk          (clk_25),
        .rst_n        (soc_rst_n),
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
        .led_red      (gpio_led_red),
        .led_green    (gpio_led_green),
        .led_blue     (gpio_led_blue),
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
        .rst_n     (soc_rst_n),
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
        .CLK_MHZ          (CPU_CLK_MHZ),
        .INTERNAL_MCLK_SEL(0)
    ) u_idt_i2c (
        .clk               (clk_25),
        .rst_n             (soc_rst_n),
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

    isp1760_bridge u_usb (
        .clk               (clk_25),
        .rst_n             (soc_rst_n),
        .usb_dcm_locked    (usb_dcm_locked),
        .hsel              (usb_hsel),
        .htrans            (m_htrans),
        .hwrite            (m_hwrite),
        .hsize             (3'b010),
        .haddr             (m_haddr),
        .hwdata            (m_hwdata),
        .hready_in         (m_hready),
        .hrdata            (usb_hrdata),
        .hreadyout         (usb_hreadyout),
        .hresp             (usb_hresp),
        .usb_irq_out       (usb_irq_out),
        .cache_page        (slot9_cache_page),
        .vram_32k          (vram_32k),
        .mmu_active        (reg_mmu_active),
        .mmu_32bit         (reg_mmu_32bit),
        .wcb_drain_req     (usb_wcb_drain_req),
        .wcb_busy          (wcb_busy),
        .inv_req           (usb_inv_req),
        .inv_index         (usb_inv_index),
        .inv_ack           (usb_inv_ack),
        .inv_busy          (snoop_inv_busy),
        .dma_req           (usb_dma_req),
        .dma_we            (usb_dma_we),
        .dma_burst         (usb_dma_burst),
        .dma_addr          (usb_dma_addr),
        .dma_wdata0        (usb_dma_wdata0),
        .dma_wdata1        (usb_dma_wdata1),
        .dma_wdata2        (usb_dma_wdata2),
        .dma_wdata3        (usb_dma_wdata3),
        .dma_rdata         (mem_rdata),
        .dma_rvalid        (usb_dma_rvalid),
        .dma_ack           (usb_dma_ack),
        .dma_done          (usb_dma_done),
        .usb_cs_n          (usb_cs_n),
        .usb_rd_n          (usb_rd_n),
        .usb_wr_n          (usb_wr_n),
        .usb_irq           (usb_irq),
        .usb_a             (usb_a),
        .usb_d             (usb_d),
        .uhub_hs_ind       (uhub_hs_ind),
        .uhub_scl          (uhub_scl),
        .uhub_sda          (uhub_sda)
`ifdef VERILATOR
        ,
        .sim_usb_d_i       (sim_usb_d_i),
        .sim_usb_d_o       (sim_usb_d_o),
        .sim_usb_d_oe      (sim_usb_d_oe),
        .sim_uhub_scl_i    (sim_uhub_scl_i),
        .sim_uhub_scl_oe_n (sim_uhub_scl_oe_n),
        .sim_uhub_sda_i    (sim_uhub_sda_i),
        .sim_uhub_sda_oe_n (sim_uhub_sda_oe_n)
`endif
    );

    eth_mac #(
        .CLK_MHZ      (CPU_CLK_MHZ),
        .SUPPORT_GMII (0),
        .RX_RING_BITS (3),
        .TX_RING_BITS (0)
    ) u_eth (
        .clk             (clk_25),
        .rst_n           (soc_rst_n),
        .hsel            (eth_hsel),
        .htrans          (m_htrans),
        .hwrite          (m_hwrite),
        .haddr           (m_haddr),
        .hwdata          (m_hwdata),
        .hready_in       (m_hready),
        .hrdata          (eth_hrdata),
        .hreadyout       (eth_hreadyout),
        .hresp           (eth_hresp),
        .eth_irq         (eth_irq),
        .eth_mdio        (eth_mdio),
        .eth_mdc         (eth_mdc),
        .eth_rxd         (eth_rxd),
        .eth_rxd_hi      (4'd0),
        .eth_rxdv        (eth_rxdv),
        .eth_rxc         (eth_rxc),
        .eth_rxer        (eth_rxer),
        .eth_txer        (eth_txer),
        .eth_txc         (eth_txc),
        .eth_txen        (eth_txen),
        .eth_txd         (eth_txd),
        .eth_txd_hi      (),
        .eth_gtx_clk_in  (1'b0),
        .eth_gtx_clk_out (),
        .eth_col         (eth_col),
        .eth_crs         (eth_crs),
        .eth_int_n       (eth_int_n),
        .eth_link        (eth_link),
        .vram_32k        (vram_32k),
        .mmu_active      (reg_mmu_active),
        .mmu_32bit       (reg_mmu_32bit),
        .wcb_drain_req   (eth_wcb_drain_req),
        .wcb_busy        (wcb_busy),
        .inv_req         (eth_inv_req),
        .inv_index       (eth_inv_index),
        .inv_ack         (eth_inv_ack),
        .inv_busy        (snoop_inv_busy),
        .dma_req         (eth_dma_req),
        .dma_we          (eth_dma_we),
        .dma_burst       (eth_dma_burst),
        .dma_addr        (eth_dma_addr),
        .dma_wdata0      (eth_dma_wdata0),
        .dma_wdata1      (eth_dma_wdata1),
        .dma_wdata2      (eth_dma_wdata2),
        .dma_wdata3      (eth_dma_wdata3),
        .dma_rdata       (mem_rdata),
        .dma_rvalid      (eth_dma_rvalid),
        .dma_ack         (eth_dma_ack),
        .dma_done        (eth_dma_done)
`ifdef VERILATOR
        ,
        .sim_mdio_i      (sim_mdio_i),
        .sim_mdio_o      (sim_mdio_o),
        .sim_mdio_oe     (sim_mdio_oe)
`endif
    );

    mac_blitter u_blitter (
        .clk          (clk_25),
        .rst_n        (soc_rst_n),
        .hsel         (qd_blt_hsel),
        .htrans       (m_htrans),
        .hwrite       (m_hwrite),
        .haddr        (m_haddr),
        .hwdata       (m_hwdata),
        .hready_in    (m_hready),
        .hrdata       (qd_hrdata),
        .hreadyout    (qd_hreadyout),
        .hresp        (qd_hresp),
        .vram_32k     (vram_32k),
        .mmu_active   (reg_mmu_active),
        .mmu_32bit    (reg_mmu_32bit),
        .rbv_depth    (rbv_depth),
        .wcb_drain_req(blt_wcb_drain_req),
        .wcb_busy     (wcb_busy),
        .inv_valid    (blt_inv_valid),
        .inv_index    (blt_inv_index),
        .inv_busy     (snoop_inv_busy),
        .dma_req      (blt_dma_req),
        .dma_we       (blt_dma_we),
        .dma_burst    (blt_dma_burst),
        .dma_addr     (blt_dma_addr),
        .dma_wdata0   (blt_dma_wdata0),
        .dma_wdata1   (blt_dma_wdata1),
        .dma_wdata2   (blt_dma_wdata2),
        .dma_wdata3   (blt_dma_wdata3),
        .dma_wstrb0   (blt_dma_wstrb0),
        .dma_wstrb1   (blt_dma_wstrb1),
        .dma_wstrb2   (blt_dma_wstrb2),
        .dma_wstrb3   (blt_dma_wstrb3),
        .dma_rdata    (mem_rdata),
        .dma_rvalid   (blt_dma_rvalid),
        .dma_ready    (blt_dma_ready)
    );

    mac_fpu_math u_slotD_fpu (
        .clk       (clk_25),
        .rst_n     (soc_rst_n),
        .hsel      (fpu_hsel),
        .htrans    (m_htrans),
        .hwrite    (m_hwrite),
        .haddr     (m_haddr),
        .hwdata    (m_hwdata),
        .hready_in (m_hready),
        .hrdata    (fpu_hrdata),
        .hreadyout (fpu_hreadyout),
        .hresp     (fpu_hresp)
    );

    // -------------------------------------------------------------------------
    // CPU Ack & Data Return Mux
    // -------------------------------------------------------------------------
    assign cpu_clkena = bus_idle ||
                        (sel_boot_rom  && boot_rom_ack) ||
                        (sel_boot_sram && boot_sram_ack) ||
                        (sel_sys_regs  && sys_pending) ||
                        (sel_via1      && via1_ack) ||
                        (sel_rbv       && rbv_ack) ||
                        (sel_asc       && asc_ack) ||
                        (sel_ariel     && ariel_ack) ||
                        (sel_io_stubs  && io_stubs_ack) ||
                        (sel_mac_io    && mac_io_pending) ||
                        (sel_berr      && berr_pending) ||
                        (sel_lpddr     && cache_ack) ||
                        ((sel_gpio || sel_spi || sel_idt || sel_slot9_usb || sel_slotA_eth || sel_slotC_qd || sel_slotD_fpu) && ahb_ack);

    assign cpu_rdata_raw =
        sel_boot_rom  ? boot_rom_rdata :
        sel_boot_sram ? boot_sram_rdata :
        sel_sys_regs  ? sys_rdata :
        sel_via1      ? via1_rdata :
        sel_rbv       ? rbv_rdata :
        sel_asc       ? asc_rdata :
        sel_ariel     ? ariel_rdata :
        sel_io_stubs  ? io_stubs_rdata :
        sel_lpddr     ? cache_rdata :
        (sel_gpio || sel_spi || sel_idt || sel_slot9_usb || sel_slotA_eth || sel_slotC_qd || sel_slotD_fpu) ? ahb_rdata :
        16'h0000;

endmodule
