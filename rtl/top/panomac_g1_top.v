// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac Top-Level FPGA Wrapper for Panologic G1 (XC3S1600E-5FGG320C)

`timescale 1ns / 1ps

module panomac_g1_top #(
    parameter BOOT_INIT_HEX       = "boot.hex",
    parameter integer SIM_FAST_INIT = 0
) (
    input  wire        osc_clk,

    // User Pushbutton & RGB LEDs
    input  wire        button,
    output wire        led_red,
    output wire        led_green,
    output wire        led_blue,

    // Debug UART
    output wire        uart_txd,
    input  wire        uart_rxd,

    // SPI Flash (M25P80)
    output wire        spi_cs_n,
    output wire        spi_clk,
    output wire        spi_mosi,
    input  wire        spi_miso,

    // IDT ICS307M & Wolfson WM8750BL Control
    output wire        idt_sclk,
    output wire        idt_data,
    output wire        idt_strobe,
    output wire        idt_iclk,
    input  wire        idt_clk1,
    output wire        audio_mclk,
    output wire        audio_bclk,
    output wire        audio_dacdat,
    output wire        audio_daclrc,
    input  wire        audio_adcdat,
    output wire        audio_adclrc,
    inout  wire        audio_sda,
    inout  wire        audio_scl,

    // TI THS8135 VGA DAC Outputs
    output wire        vga_clk,
    output wire        vga_blank_n,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire [7:0]  vga_r,
    output wire [7:0]  vga_g,
    output wire [7:0]  vga_b,

    // Peripheral Reset & USB Host Outputs
    output wire        usb_reset_n,
    output wire        uhub_reset_n,
    output wire        eth_rst_n,

    // Ethernet PHY (Micrel KSZ8721BL 10/100 MII + MDIO)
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
    output wire        eth_refclk,

    output wire        usb_cs_n,
    output wire        usb_rd_n,
    output wire        usb_wr_n,
    input  wire        usb_irq,
    output wire        usb_clkin,
    output wire [17:1] usb_a,
    inout  wire [15:0] usb_d,
    output wire        uhub_clkin,
    input  wire        uhub_hs_ind,
    inout  wire        uhub_scl,
    inout  wire        uhub_sda,

    // Mobile LPDDR SDRAM (MT46H8M32LFB5-6)
    output wire        lpddr_ck_p,
    output wire        lpddr_ck_n,
    output wire        lpddr_cke,
    output wire        lpddr_ras_n,
    output wire        lpddr_cas_n,
    output wire        lpddr_we_n,
    output wire [1:0]  lpddr_ba,
    output wire [11:0] lpddr_a,
    output wire [3:0]  lpddr_dm,
    inout  wire [31:0] lpddr_dq,
    inout  wire [3:0]  lpddr_dqs
);

    wire clk_100;
    wire clk_50;
    wire clk_25;
    wire clk_24;
    wire dcm_locked;
    wire usb_dcm_locked;
    wire rst_n;

    wire clk_100_in;
`ifdef SIMULATION
    assign clk_100_in = osc_clk;
`else
    IBUFG u_ibufg_osc (
        .I (osc_clk),
        .O (clk_100_in)
    );
`endif

    clock_reset_gen #(
        .CLKDV_DIV (2.0)
    ) u_clk_rst (
        .clk_100_in     (clk_100_in),
        .ext_rst_n      (1'b1),
        .clk_100        (clk_100),
        .clk_50         (clk_50),
        .clk_25         (clk_25),
        .clk_24         (clk_24),
        .dcm_locked     (dcm_locked),
        .usb_dcm_locked (usb_dcm_locked),
        .rst_n          (rst_n)
    );

    assign idt_iclk = clk_24;

    reg clk_12_q = 1'b0;
    always @(posedge clk_24 or negedge rst_n) begin
        if (!rst_n)
            clk_12_q <= 1'b0;
        else
            clk_12_q <= ~clk_12_q;
    end

    reg pix_clk_25_raw = 1'b0;
    always @(posedge clk_50 or negedge rst_n) begin
        if (!rst_n)
            pix_clk_25_raw <= 1'b0;
        else
            pix_clk_25_raw <= ~pix_clk_25_raw;
    end

    wire pix_clk;
    wire pix_clk_sel_ext;
    wire power_off;
    wire lpddr_rst_n;
`ifdef SIMULATION
    assign pix_clk    = pix_clk_sel_ext ? idt_clk1 : pix_clk_25_raw;
    assign vga_clk    = power_off ? 1'b0 : ~pix_clk;
    assign uhub_clkin = power_off ? 1'b0 : clk_24;
    assign usb_clkin  = power_off ? 1'b0 : clk_12_q;
    assign audio_mclk = power_off ? 1'b0 : clk_12_q;
    assign eth_refclk = power_off ? 1'b0 : pix_clk_25_raw;
`else
    wire idt_clk1_ibuf;
    IBUFG u_ibufg_idt_clk1 (
        .I (idt_clk1),
        .O (idt_clk1_ibuf)
    );
    BUFGMUX u_bufg_pix_clk (
        .I0 (pix_clk_25_raw),
        .I1 (idt_clk1_ibuf),
        .S  (pix_clk_sel_ext),
        .O  (pix_clk)
    );

    (* ASYNC_REG = "TRUE" *) reg power_off_24_s0 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg power_off_24    = 1'b0;
    always @(posedge clk_24 or negedge rst_n) begin
        if (!rst_n) begin
            power_off_24_s0 <= 1'b0;
            power_off_24    <= 1'b0;
        end else begin
            power_off_24_s0 <= power_off;
            power_off_24    <= power_off_24_s0;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg power_off_pix_s0 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg power_off_pix    = 1'b0;
    always @(posedge pix_clk or negedge rst_n) begin
        if (!rst_n) begin
            power_off_pix_s0 <= 1'b0;
            power_off_pix    <= 1'b0;
        end else begin
            power_off_pix_s0 <= power_off;
            power_off_pix    <= power_off_pix_s0;
        end
    end

    (* ASYNC_REG = "TRUE" *) reg power_off_50_s0 = 1'b0;
    (* ASYNC_REG = "TRUE" *) reg power_off_50    = 1'b0;
    always @(posedge clk_50 or negedge rst_n) begin
        if (!rst_n) begin
            power_off_50_s0 <= 1'b0;
            power_off_50    <= 1'b0;
        end else begin
            power_off_50_s0 <= power_off;
            power_off_50    <= power_off_50_s0;
        end
    end

    ODDR2 #(
        .DDR_ALIGNMENT ("NONE"),
        .INIT          (1'b0),
        .SRTYPE        ("SYNC")
    ) u_oddr_eth_refclk (
        .Q  (eth_refclk),
        .C0 (clk_50),
        .C1 (~clk_50),
        .CE (1'b1),
        .D0 (pix_clk_25_raw && !power_off_50),
        .D1 (pix_clk_25_raw && !power_off_50),
        .R  (1'b0),
        .S  (1'b0)
    );

    ODDR2 #(
        .DDR_ALIGNMENT ("NONE"),
        .INIT          (1'b0),
        .SRTYPE        ("SYNC")
    ) u_oddr_uhub_clkin (
        .Q  (uhub_clkin),
        .C0 (clk_24),
        .C1 (~clk_24),
        .CE (1'b1),
        .D0 (~power_off_24),
        .D1 (1'b0),
        .R  (1'b0),
        .S  (1'b0)
    );

    ODDR2 #(
        .DDR_ALIGNMENT ("NONE"),
        .INIT          (1'b0),
        .SRTYPE        ("SYNC")
    ) u_oddr_usb_clkin (
        .Q  (usb_clkin),
        .C0 (clk_24),
        .C1 (~clk_24),
        .CE (1'b1),
        .D0 (clk_12_q && !power_off_24),
        .D1 (clk_12_q && !power_off_24),
        .R  (1'b0),
        .S  (1'b0)
    );

    ODDR2 #(
        .DDR_ALIGNMENT ("NONE"),
        .INIT          (1'b0),
        .SRTYPE        ("SYNC")
    ) u_oddr_audio_mclk (
        .Q  (audio_mclk),
        .C0 (clk_24),
        .C1 (~clk_24),
        .CE (1'b1),
        .D0 (clk_12_q && !power_off_24),
        .D1 (clk_12_q && !power_off_24),
        .R  (1'b0),
        .S  (1'b0)
    );

    ODDR2 #(
        .DDR_ALIGNMENT ("NONE"),
        .INIT          (1'b0),
        .SRTYPE        ("SYNC")
    ) u_oddr_vga_clk (
        .Q  (vga_clk),
        .C0 (pix_clk),
        .C1 (~pix_clk),
        .CE (1'b1),
        .D0 (1'b0),
        .D1 (~power_off_pix),
        .R  (1'b0),
        .S  (1'b0)
    );
`endif

    wire        lpddr_init_done;
    wire [2:0]  lpddr_rd_tap;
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
    wire [31:0] mem_rdata;
    wire        mem_rvalid;
    wire        mem_ready;

    wire        vid_lpddr_req;
    wire [24:2] vid_lpddr_addr;
    wire [6:0]  vid_lpddr_words;
    wire [31:0] vid_lpddr_rdata;
    wire        vid_lpddr_rvalid;
    wire        vid_lpddr_ready;

    lpddr_ctrl #(
        .SIM_FAST_INIT (SIM_FAST_INIT)
    ) u_lpddr (
        .clk_25       (clk_25),
        .rst_n        (lpddr_rst_n),
        .clk_100      (clk_100),
        .clk_50       (clk_50),
        .rd_tap       (lpddr_rd_tap),
        .mem_init_done(lpddr_init_done),
        .mem_req      (mem_req),
        .mem_we       (mem_we),
        .mem_burst    (mem_burst),
        .mem_addr     (mem_addr),
        .mem_wdata    (mem_wdata),
        .mem_wdata1   (mem_wdata1),
        .mem_wdata2   (mem_wdata2),
        .mem_wdata3   (mem_wdata3),
        .mem_wstrb    (mem_wstrb),
        .mem_wstrb1   (mem_wstrb1),
        .mem_wstrb2   (mem_wstrb2),
        .mem_wstrb3   (mem_wstrb3),
        .mem_rdata    (mem_rdata),
        .mem_rvalid   (mem_rvalid),
        .mem_ready    (mem_ready),
        .vid_req      (vid_lpddr_req),
        .vid_addr     (vid_lpddr_addr),
        .vid_words    (vid_lpddr_words),
        .vid_ready    (vid_lpddr_ready),
        .vid_rvalid   (vid_lpddr_rvalid),
        .vid_rdata    (vid_lpddr_rdata),
        .lpddr_ck_p   (lpddr_ck_p),
        .lpddr_ck_n   (lpddr_ck_n),
        .lpddr_cke    (lpddr_cke),
        .lpddr_ras_n  (lpddr_ras_n),
        .lpddr_cas_n  (lpddr_cas_n),
        .lpddr_we_n   (lpddr_we_n),
        .lpddr_ba     (lpddr_ba),
        .lpddr_a      (lpddr_a),
        .lpddr_dm     (lpddr_dm),
        .lpddr_dq     (lpddr_dq),
        .lpddr_dqs    (lpddr_dqs)
    );

    wire [31:0] dbg_sys_scratch;
    wire [31:0] dbg_pmmu_cnt;
    wire [31:0] dbg_cpu_addr;
    wire        dbg_cpu_fetch;
    wire        dbg_berr;
    wire        dbg_via1_irq;
    wire        dbg_rbv_irq;
    wire        dbg_vid_dma_req;
    wire        dbg_vid_odd_line;
    wire        soc_led_red;
    wire        soc_led_green;
    wire        soc_led_blue;

    // Pre-boot hardware liveness LEDs (active-low on G1):
    //   !rst_n (DCM locking / POR): White (R+G+B on)
    //   power_off (standby): OFF (R+G+B off)
    //   rst_n && CPU has not written GPIO_OUT yet: Magenta (R+B on)
    //   Otherwise: software GPIO_OUT / amber-blink override
    wire soc_leds_idle = soc_led_red && soc_led_green && soc_led_blue;
    assign led_red   = !rst_n ? 1'b0 : (power_off ? 1'b1 : (soc_leds_idle ? 1'b0 : soc_led_red));
    assign led_green = !rst_n ? 1'b0 : (power_off ? 1'b1 : (soc_leds_idle ? 1'b1 : soc_led_green));
    assign led_blue  = !rst_n ? 1'b0 : (power_off ? 1'b1 : (soc_leds_idle ? 1'b0 : soc_led_blue));

    panomac_soc #(
        .BOOT_INIT_HEX (BOOT_INIT_HEX),
        .SIM_FAST_TICK (0),
        .CPU_CLK_MHZ   (25),
        .VID_FAST_DMA  (1)
    ) u_soc (
        .clk_25          (clk_25),
        .clk_50          (clk_50),
        .rst_n           (rst_n),
        .clk_24          (clk_24),
        .pix_clk         (pix_clk),
        .pix_clk_sel_ext (pix_clk_sel_ext),
        .usb_dcm_locked  (usb_dcm_locked),
        .lpddr_init_done (lpddr_init_done),
        .lpddr_rd_tap    (lpddr_rd_tap),
        .mem_req         (mem_req),
        .mem_we          (mem_we),
        .mem_burst       (mem_burst),
        .mem_addr        (mem_addr),
        .mem_wdata       (mem_wdata),
        .mem_wdata1      (mem_wdata1),
        .mem_wdata2      (mem_wdata2),
        .mem_wdata3      (mem_wdata3),
        .mem_wstrb       (mem_wstrb),
        .mem_wstrb1      (mem_wstrb1),
        .mem_wstrb2      (mem_wstrb2),
        .mem_wstrb3      (mem_wstrb3),
        .mem_rdata       (mem_rdata),
        .mem_rvalid      (mem_rvalid),
        .mem_ready       (mem_ready),
        .vid_lpddr_req   (vid_lpddr_req),
        .vid_lpddr_addr  (vid_lpddr_addr),
        .vid_lpddr_words (vid_lpddr_words),
        .vid_lpddr_rdata (vid_lpddr_rdata),
        .vid_lpddr_rvalid(vid_lpddr_rvalid),
        .vid_lpddr_ready (vid_lpddr_ready),
        .button         (button),
        .led_red        (soc_led_red),
        .led_green      (soc_led_green),
        .led_blue       (soc_led_blue),
        .usb_rst_n       (usb_reset_n),
        .uhub_rst_n      (uhub_reset_n),
        .eth_rst_n       (eth_rst_n),
        .uart_txd        (uart_txd),
        .uart_rxd        (uart_rxd),
        .spi_cs_n        (spi_cs_n),
        .spi_clk         (spi_clk),
        .spi_mosi        (spi_mosi),
        .spi_miso        (spi_miso),
        .idt_sclk        (idt_sclk),
        .idt_data        (idt_data),
        .idt_strobe     (idt_strobe),
        .audio_bclk     (audio_bclk),
        .audio_daclrc   (audio_daclrc),
        .audio_dacdat   (audio_dacdat),
        .audio_adclrc   (audio_adclrc),
        .audio_scl      (audio_scl),
        .audio_sda      (audio_sda),
        .vga_r           (vga_r),
        .vga_g           (vga_g),
        .vga_b           (vga_b),
        .vga_hsync       (vga_hsync),
        .vga_vsync       (vga_vsync),
        .vga_blank_n     (vga_blank_n),
        .usb_cs_n        (usb_cs_n),
        .usb_rd_n        (usb_rd_n),
        .usb_wr_n        (usb_wr_n),
        .usb_irq         (usb_irq),
        .usb_a           (usb_a),
        .usb_d           (usb_d),
        .uhub_hs_ind     (uhub_hs_ind),
        .uhub_scl        (uhub_scl),
        .uhub_sda        (uhub_sda),
        .eth_mdio        (eth_mdio),
        .eth_mdc         (eth_mdc),
        .eth_rxd         (eth_rxd),
        .eth_rxdv        (eth_rxdv),
        .eth_rxc         (eth_rxc),
        .eth_rxer        (eth_rxer),
        .eth_txer        (eth_txer),
        .eth_txc         (eth_txc),
        .eth_txen        (eth_txen),
        .eth_txd         (eth_txd),
        .eth_col         (eth_col),
        .eth_crs         (eth_crs),
        .eth_int_n       (eth_int_n),
        .eth_link        (eth_link),
        .power_off_out   (power_off),
        .lpddr_rst_n_out (lpddr_rst_n),
        .dbg_sys_scratch (dbg_sys_scratch),
        .dbg_pmmu_cnt    (dbg_pmmu_cnt),
        .dbg_cpu_addr    (dbg_cpu_addr),
        .dbg_cpu_fetch   (dbg_cpu_fetch),
        .dbg_berr        (dbg_berr),
        .dbg_via1_irq    (dbg_via1_irq),
        .dbg_rbv_irq     (dbg_rbv_irq),
        .dbg_vid_dma_req (dbg_vid_dma_req),
        .dbg_vid_odd_line(dbg_vid_odd_line),
        .dbg_asc_irq     (),
        .dbg_eth_irq     (),
        .dbg_asc_pcm_l   (),
        .dbg_asc_pcm_r   ()
    );

endmodule
