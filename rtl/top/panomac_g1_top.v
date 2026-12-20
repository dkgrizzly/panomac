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
    inout  wire        audio_scl,
    inout  wire        audio_sda,

    // Peripheral Reset Outputs
    output wire        usb_rst_n,
    output wire        uhub_rst_n,
    output wire        eth_rst_n,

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

    clock_reset_gen u_clk_rst (
        .clk_100_in     (osc_clk),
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

    wire        lpddr_init_done;
    wire [2:0]  lpddr_rd_tap;
    wire        mem_req;
    wire        mem_we;
    wire        mem_burst;
    wire [24:2] mem_addr;
    wire [31:0] mem_wdata;
    wire [3:0]  mem_wstrb;
    wire [31:0] mem_rdata;
    wire        mem_rvalid;
    wire        mem_ready;

    lpddr_ctrl #(
        .SIM_FAST_INIT (SIM_FAST_INIT)
    ) u_lpddr (
        .clk_25       (clk_25),
        .rst_n        (rst_n),
        .clk_100      (clk_100),
        .clk_50       (clk_50),
        .rd_tap       (lpddr_rd_tap),
        .mem_init_done(lpddr_init_done),
        .mem_req      (mem_req),
        .mem_we       (mem_we),
        .mem_burst    (mem_burst),
        .mem_addr     (mem_addr),
        .mem_wdata    (mem_wdata),
        .mem_wstrb    (mem_wstrb),
        .mem_rdata    (mem_rdata),
        .mem_rvalid   (mem_rvalid),
        .mem_ready    (mem_ready),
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

    panomac_soc #(
        .BOOT_INIT_HEX (BOOT_INIT_HEX),
        .SIM_FAST_TICK (0)
    ) u_soc (
        .clk_25         (clk_25),
        .rst_n          (rst_n),
        .lpddr_init_done(lpddr_init_done),
        .lpddr_rd_tap   (lpddr_rd_tap),
        .mem_req        (mem_req),
        .mem_we         (mem_we),
        .mem_burst      (mem_burst),
        .mem_addr       (mem_addr),
        .mem_wdata      (mem_wdata),
        .mem_wstrb      (mem_wstrb),
        .mem_rdata      (mem_rdata),
        .mem_rvalid     (mem_rvalid),
        .mem_ready      (mem_ready),
        .button         (button),
        .led_red        (led_red),
        .led_green      (led_green),
        .led_blue       (led_blue),
        .usb_rst_n      (usb_rst_n),
        .uhub_rst_n     (uhub_rst_n),
        .eth_rst_n      (eth_rst_n),
        .uart_txd       (uart_txd),
        .uart_rxd       (uart_rxd),
        .spi_cs_n       (spi_cs_n),
        .spi_clk        (spi_clk),
        .spi_mosi       (spi_mosi),
        .spi_miso       (spi_miso),
        .idt_sclk       (idt_sclk),
        .idt_data       (idt_data),
        .idt_strobe     (idt_strobe),
        .audio_scl      (audio_scl),
        .audio_sda      (audio_sda),
        .dbg_sys_scratch(dbg_sys_scratch),
        .dbg_pmmu_cnt   (dbg_pmmu_cnt),
        .dbg_cpu_addr   (dbg_cpu_addr),
        .dbg_cpu_fetch  (dbg_cpu_fetch),
        .dbg_berr       (dbg_berr),
        .dbg_via1_irq   (dbg_via1_irq),
        .dbg_rbv_irq    (dbg_rbv_irq)
    );

endmodule
