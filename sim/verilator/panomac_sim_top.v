// SPDX-License-Identifier: GPL-3.0-or-later
// Top wrapper for PanoMac M1 SoC (uses ghdl-exported TG68KdotC_Kernel)

`timescale 1ns / 1ps

module panomac_sim_top #(
    parameter BOOT_INIT_HEX         = "build/boot.hex",
    parameter integer SIM_FAST_TICK = 1
) (
    input  wire        clk_25,
    input  wire        rst_n,
    input  wire        pix_clk,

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

    input  wire        button,
    output wire        led_red,
    output wire        led_green,
    output wire        led_blue,
    output wire        usb_rst_n,
    output wire        uhub_rst_n,
    output wire        eth_rst_n,
    output wire        uart_txd,
    input  wire        uart_rxd,

    output wire        spi_cs_n,
    output wire        spi_clk,
    output wire        spi_mosi,
    input  wire        spi_miso,

    output wire        idt_sclk,
    output wire        idt_data,
    output wire        idt_strobe,

    output wire [7:0]  vga_r,
    output wire [7:0]  vga_g,
    output wire [7:0]  vga_b,
    output wire        vga_hsync,
    output wire        vga_vsync,
    output wire        vga_blank_n,

    output wire [31:0] dbg_sys_scratch,
    output wire [31:0] dbg_pmmu_cnt,
    output wire [31:0] dbg_cpu_addr,
    output wire        dbg_cpu_fetch,
    output wire        dbg_berr,
    output wire        dbg_via1_irq,
    output wire        dbg_rbv_irq,
    output wire        dbg_vid_dma_req,
    output wire        dbg_vid_odd_line
);

    wire audio_scl_unused, audio_sda_unused;
    wire sim_scl_oe_n, sim_sda_oe_n;

    panomac_soc #(
        .BOOT_INIT_HEX (BOOT_INIT_HEX),
        .SIM_FAST_TICK (SIM_FAST_TICK)
    ) u_soc (
        .clk_25            (clk_25),
        .rst_n             (rst_n),
        .pix_clk           (pix_clk),
        .lpddr_init_done   (lpddr_init_done),
        .lpddr_rd_tap      (lpddr_rd_tap),
        .mem_req           (mem_req),
        .mem_we            (mem_we),
        .mem_burst         (mem_burst),
        .mem_addr          (mem_addr),
        .mem_wdata         (mem_wdata),
        .mem_wstrb         (mem_wstrb),
        .mem_rdata         (mem_rdata),
        .mem_rvalid        (mem_rvalid),
        .mem_ready         (mem_ready),
        .button            (button),
        .led_red           (led_red),
        .led_green         (led_green),
        .led_blue          (led_blue),
        .usb_rst_n         (usb_rst_n),
        .uhub_rst_n        (uhub_rst_n),
        .eth_rst_n         (eth_rst_n),
        .uart_txd          (uart_txd),
        .uart_rxd          (uart_rxd),
        .spi_cs_n          (spi_cs_n),
        .spi_clk           (spi_clk),
        .spi_mosi          (spi_mosi),
        .spi_miso          (spi_miso),
        .idt_sclk          (idt_sclk),
        .idt_data          (idt_data),
        .idt_strobe        (idt_strobe),
        .audio_scl         (audio_scl_unused),
        .audio_sda         (audio_sda_unused),
        .sim_audio_scl_i   (1'b1),
        .sim_audio_scl_oe_n(sim_scl_oe_n),
        .sim_audio_sda_i   (1'b1),
        .sim_audio_sda_oe_n(sim_sda_oe_n),
        .vga_r             (vga_r),
        .vga_g             (vga_g),
        .vga_b             (vga_b),
        .vga_hsync         (vga_hsync),
        .vga_vsync         (vga_vsync),
        .vga_blank_n       (vga_blank_n),
        .dbg_sys_scratch   (dbg_sys_scratch),
        .dbg_pmmu_cnt      (dbg_pmmu_cnt),
        .dbg_cpu_addr      (dbg_cpu_addr),
        .dbg_cpu_fetch     (dbg_cpu_fetch),
        .dbg_berr          (dbg_berr),
        .dbg_via1_irq      (dbg_via1_irq),
        .dbg_rbv_irq       (dbg_rbv_irq),
        .dbg_vid_dma_req   (dbg_vid_dma_req),
        .dbg_vid_odd_line  (dbg_vid_odd_line)
    );

endmodule
