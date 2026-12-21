// SPDX-License-Identifier: GPL-3.0-or-later
// Clean-Room 10/100 MII + Optional 1000M GMII Ethernet MAC + MDIO + Dual-Port BRAM Rings (0x1000_5000)
// Parameterized RX/TX 2 KB Dual-Port BRAM Rings (RAMB16_S9_S36), Hardware CRC-32, Async CDC

`timescale 1ns / 1ps

module eth_mac #(
    parameter integer CLK_MHZ      = 25,
    parameter integer SUPPORT_GMII = 0,
    parameter integer RX_RING_BITS = 2,
    parameter integer TX_RING_BITS = 0
) (
    input  wire        clk,        // SoC bus clock (25 MHz G1 / 50 MHz G2)
    input  wire        rst_n,

    // AHB-Lite Slave (4 KB @ 0x1000_5000)
    input  wire        hsel,
    input  wire [1:0]  htrans,
    input  wire        hwrite,
    input  wire [31:0] haddr,
    input  wire [31:0] hwdata,
    input  wire        hready_in,
    output reg  [31:0] hrdata,
    output wire        hreadyout,
    output wire        hresp,

    output wire        eth_irq,

    // MII / GMII & MDIO Pads
    inout  wire        eth_mdio,
    output wire        eth_mdc,
    input  wire [3:0]  eth_rxd,
    input  wire [3:0]  eth_rxd_hi,
    input  wire        eth_rxdv,
    input  wire        eth_rxc,
    input  wire        eth_rxer,
    output wire        eth_txer,
    input  wire        eth_txc,
    output wire        eth_txen,
    output wire [3:0]  eth_txd,
    output wire [3:0]  eth_txd_hi,
    input  wire        eth_gtx_clk_in,
    output wire        eth_gtx_clk_out,
    input  wire        eth_col,
    input  wire        eth_crs,
    input  wire        eth_int_n,
    input  wire        eth_link
`ifdef VERILATOR
    ,
    input  wire        sim_mdio_i,
    output wire        sim_mdio_o,
    output wire        sim_mdio_oe
`endif
);

    localparam [31:0] CRC_RESIDUE = 32'hDEBB20E3;

    assign hreadyout = 1'b1;
    assign hresp     = 1'b0;
    assign eth_txer  = 1'b0;

    // -------------------------------------------------------------------------
    // MII Clock Buffers & MDIO Tristate Pad Buffer
    // -------------------------------------------------------------------------
    wire rx_clk;
    wire tx_clk;
    wire mdio_o;
    wire mdio_oe;
    wire mdio_i;

`ifdef SIMULATION
    assign rx_clk   = eth_rxc;
    assign tx_clk   = (SUPPORT_GMII != 0 && ctrl_gmii_en) ? eth_gtx_clk_in : eth_txc;
    assign eth_gtx_clk_out = (SUPPORT_GMII != 0 && ctrl_gmii_en) ? ~tx_clk : 1'b0;
`ifdef VERILATOR
    assign eth_mdio    = 1'b0;
    assign sim_mdio_o  = mdio_o;
    assign sim_mdio_oe = mdio_oe;
    assign mdio_i      = sim_mdio_i;
`else
    assign eth_mdio = mdio_oe ? mdio_o : 1'bz;
    assign mdio_i   = eth_mdio;
`endif
`else
    wire rxc_ibuf;
    wire txc_ibuf;
    IBUF u_ibuf_rxc (.I(eth_rxc), .O(rxc_ibuf));
    BUFG u_bufg_rxc (.I(rxc_ibuf), .O(rx_clk));
    IBUF u_ibuf_txc (.I(eth_txc), .O(txc_ibuf));

    generate
        if (SUPPORT_GMII != 0) begin : gen_gmii_txclk
            BUFGMUX #(
                .CLK_SEL_TYPE ("ASYNC")
            ) u_txclk_mux (
                .I0 (txc_ibuf),
                .I1 (eth_gtx_clk_in),
                .S  (ctrl_gmii_en),
                .O  (tx_clk)
            );
            ODDR2 #(
                .DDR_ALIGNMENT ("NONE"),
                .INIT          (1'b0),
                .SRTYPE        ("SYNC")
            ) u_oddr_gtx (
                .Q  (eth_gtx_clk_out),
                .C0 (tx_clk),
                .C1 (~tx_clk),
                .CE (ctrl_gmii_en),
                .D0 (1'b0),
                .D1 (1'b1),
                .R  (1'b0),
                .S  (1'b0)
            );
        end else begin : gen_mii_only_txclk
            BUFG u_bufg_txc (.I(txc_ibuf), .O(tx_clk));
            assign eth_gtx_clk_out = 1'b0;
        end
    endgenerate

    IOBUF u_iobuf_mdio (
        .I  (mdio_o),
        .O  (mdio_i),
        .T  (!mdio_oe),
        .IO (eth_mdio)
    );
`endif

    // -------------------------------------------------------------------------
    // Helper Functions for Parameterized Gray Codes
    // -------------------------------------------------------------------------
    localparam integer RX_SLOTS  = (1 << RX_RING_BITS);
    localparam integer RX_PTR_W  = RX_RING_BITS + 1;
    localparam integer TX_SLOTS  = (1 << TX_RING_BITS);
    localparam integer TX_PTR_W  = TX_RING_BITS + 1;
    localparam integer TX_SLOT_W = (TX_RING_BITS > 0) ? TX_RING_BITS : 1;

    localparam [RX_PTR_W-1:0] RX_PTR_ZERO = {RX_PTR_W{1'b0}};
    localparam [RX_PTR_W-1:0] RX_PTR_ONE  = {{(RX_PTR_W-1){1'b0}}, 1'b1};
    localparam [TX_PTR_W-1:0] TX_PTR_ZERO = {TX_PTR_W{1'b0}};
    localparam [TX_PTR_W-1:0] TX_PTR_ONE  = 1;

    function [RX_PTR_W-1:0] bin2gray_rx;
        input [RX_PTR_W-1:0] b;
        begin
            bin2gray_rx = b ^ (b >> 1);
        end
    endfunction

    function [RX_PTR_W-1:0] gray2bin_rx;
        input [RX_PTR_W-1:0] g;
        integer gi;
        begin
            gray2bin_rx[RX_PTR_W-1] = g[RX_PTR_W-1];
            for (gi = RX_PTR_W - 2; gi >= 0; gi = gi - 1)
                gray2bin_rx[gi] = gray2bin_rx[gi + 1] ^ g[gi];
        end
    endfunction

    function [TX_PTR_W-1:0] bin2gray_tx;
        input [TX_PTR_W-1:0] b;
        begin
            bin2gray_tx = b ^ (b >> 1);
        end
    endfunction

    function [TX_PTR_W-1:0] gray2bin_tx;
        input [TX_PTR_W-1:0] g;
        integer gi;
        begin
            gray2bin_tx[TX_PTR_W-1] = g[TX_PTR_W-1];
            for (gi = TX_PTR_W - 2; gi >= 0; gi = gi - 1)
                gray2bin_tx[gi] = gray2bin_tx[gi + 1] ^ g[gi];
        end
    endfunction

    // -------------------------------------------------------------------------
    // Control, Status & MDIO Registers (clk_25 Domain)
    // -------------------------------------------------------------------------
    reg        ctrl_rx_en    = 1'b0;
    reg        ctrl_tx_en    = 1'b0;
    reg        ctrl_irq_rx   = 1'b0;
    reg        ctrl_irq_tx   = 1'b0;
    reg        ctrl_gmii_en  = 1'b0;
    reg [4:0]  soft_rst_cnt  = 5'd0;
    wire       soft_rst_req  = (soft_rst_cnt != 5'd0);
    wire       mac_rst_n     = rst_n && !soft_rst_req;

    reg        mdio_start    = 1'b0;
    reg        mdio_rw_r     = 1'b0;
    reg [4:0]  mdio_phy_r    = 5'd0;
    reg [4:0]  mdio_reg_r    = 5'd0;
    reg [15:0] mdio_wdata_r  = 16'd0;
    wire       mdio_busy;
    wire       mdio_busy_eff = mdio_busy || mdio_start;
    wire [15:0] mdio_rdata;

    eth_mdio #(
        .CLK_MHZ (CLK_MHZ)
    ) u_mdio (
        .clk      (clk),
        .rst_n    (rst_n),
        .start    (mdio_start),
        .rw       (mdio_rw_r),
        .phy_addr (mdio_phy_r),
        .reg_addr (mdio_reg_r),
        .wdata    (mdio_wdata_r),
        .busy     (mdio_busy),
        .rdata    (mdio_rdata),
        .mdc      (eth_mdc),
        .mdio_o   (mdio_o),
        .mdio_oe  (mdio_oe),
        .mdio_i   (mdio_i)
    );

    // Status input synchronizers (clk_25)
    reg [1:0] phy_link_sync = 2'b00;
    reg [1:0] phy_intn_sync = 2'b11;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            phy_link_sync <= 2'b00;
            phy_intn_sync <= 2'b11;
        end else begin
            phy_link_sync <= {phy_link_sync[0], eth_link};
            phy_intn_sync <= {phy_intn_sync[0], eth_int_n};
        end
    end

    // Reset synchronizers into rx_clk & tx_clk domains (held >= 20 clk_25 = 800 ns)
    (* ASYNC_REG = "TRUE", keep = "TRUE" *) reg [1:0] rx_rst_sync = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [1:0] tx_rst_sync = 2'b00;
    always @(posedge rx_clk or negedge mac_rst_n) begin
        if (!mac_rst_n) rx_rst_sync <= 2'b00;
        else            rx_rst_sync <= {rx_rst_sync[0], 1'b1};
    end
    always @(posedge tx_clk or negedge mac_rst_n) begin
        if (!mac_rst_n) tx_rst_sync <= 2'b00;
        else            tx_rst_sync <= {tx_rst_sync[0], 1'b1};
    end
    wire rx_rst_n = rx_rst_sync[1];
    wire tx_rst_n = tx_rst_sync[1];

    // Control enable + GMII mode synchronizers
    (* ASYNC_REG = "TRUE" *) reg [1:0] rx_en_sync   = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [1:0] tx_en_sync   = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [1:0] rx_gmii_sync = 2'b00;
    (* ASYNC_REG = "TRUE" *) reg [1:0] tx_gmii_sync = 2'b00;
    always @(posedge rx_clk or negedge rx_rst_n) begin
        if (!rx_rst_n) begin
            rx_en_sync   <= 2'b00;
            rx_gmii_sync <= 2'b00;
        end else begin
            rx_en_sync   <= {rx_en_sync[0], ctrl_rx_en};
            rx_gmii_sync <= {rx_gmii_sync[0], ctrl_gmii_en};
        end
    end
    always @(posedge tx_clk or negedge tx_rst_n) begin
        if (!tx_rst_n) begin
            tx_en_sync   <= 2'b00;
            tx_gmii_sync <= 2'b00;
        end else begin
            tx_en_sync   <= {tx_en_sync[0], ctrl_tx_en};
            tx_gmii_sync <= {tx_gmii_sync[0], ctrl_gmii_en};
        end
    end
    wire rx_gmii_mode = (SUPPORT_GMII != 0) && rx_gmii_sync[1];
    wire tx_gmii_mode = (SUPPORT_GMII != 0) && tx_gmii_sync[1];

    // -------------------------------------------------------------------------
    // RX Ring (4 x 2 KB BRAMs, rx_clk write byte -> clk_25 read 32-bit word)
    // -------------------------------------------------------------------------
    reg [RX_PTR_W-1:0] rx_wr_ptr_rx     = RX_PTR_ZERO;
    reg [RX_PTR_W-1:0] rx_wr_gray_rx    = RX_PTR_ZERO;
    reg [RX_PTR_W-1:0] rx_rd_ptr_sys    = RX_PTR_ZERO;
    reg [RX_PTR_W-1:0] rx_rd_gray_sys   = RX_PTR_ZERO;
    (* ASYNC_REG = "TRUE" *) reg [RX_PTR_W-1:0] rx_rd_gray_s1 = RX_PTR_ZERO, rx_rd_gray_s2 = RX_PTR_ZERO;
    (* ASYNC_REG = "TRUE" *) reg [RX_PTR_W-1:0] rx_wr_gray_s1 = RX_PTR_ZERO, rx_wr_gray_s2 = RX_PTR_ZERO;

    wire [RX_PTR_W-1:0] rx_rd_ptr_rx     = gray2bin_rx(rx_rd_gray_s2);
    wire [RX_PTR_W-1:0] rx_wr_ptr_sys    = gray2bin_rx(rx_wr_gray_s2);

    wire                rx_full_rx       = (rx_wr_ptr_rx[RX_PTR_W-1] != rx_rd_ptr_rx[RX_PTR_W-1]) &&
                                           (rx_wr_ptr_rx[RX_RING_BITS-1:0] == rx_rd_ptr_rx[RX_RING_BITS-1:0]);
    wire [RX_PTR_W-1:0] rx_fill_cnt_raw  = rx_wr_ptr_sys - rx_rd_ptr_sys;
    wire [31:0]         rx_fill_cnt_32   = {{(32-RX_PTR_W){1'b0}}, rx_fill_cnt_raw};
    wire [2:0]          rx_fill_cnt_sys  = (rx_fill_cnt_32 > 32'd7) ? 3'd7 : rx_fill_cnt_32[2:0];
    wire                rx_avail_sys     = (rx_wr_ptr_sys != rx_rd_ptr_sys);
    wire                rx_full_sys      = (rx_wr_ptr_sys[RX_PTR_W-1] != rx_rd_ptr_sys[RX_PTR_W-1]) &&
                                           (rx_wr_ptr_sys[RX_RING_BITS-1:0] == rx_rd_ptr_sys[RX_RING_BITS-1:0]);

    reg [10:0] rx_slot_len [0:RX_SLOTS-1];
    integer rx_init_i;
    initial begin
        for (rx_init_i = 0; rx_init_i < RX_SLOTS; rx_init_i = rx_init_i + 1)
            rx_slot_len[rx_init_i] = 11'd0;
    end

    // RX MII / GMII Engine (rx_clk)
    (* IOB = "TRUE" *) reg [3:0] mii_rxd_r    = 4'd0;
    (* IOB = "TRUE" *) reg [3:0] mii_rxd_hi_r = 4'd0;
    (* IOB = "TRUE" *) reg       mii_rxdv_r   = 1'b0;
    (* IOB = "TRUE" *) reg       mii_rxer_r   = 1'b0;

    localparam [1:0]
        RX_IDLE = 2'd0,
        RX_DATA = 2'd1,
        RX_DROP = 2'd2,
        RX_END  = 2'd3;

    reg [3:0]  rx_d_s0       = 4'd0;
    reg [3:0]  rx_d_hi_s0    = 4'd0;
    reg        rx_dv_s0      = 1'b0;
    reg        rx_er_s0      = 1'b0;
    reg [3:0]  rx_d_s1       = 4'd0;
    reg [3:0]  rx_d_hi_s1    = 4'd0;
    reg        rx_dv_s1      = 1'b0;
    reg        rx_er_s1      = 1'b0;
    reg [1:0]  rx_state      = RX_IDLE;
    reg        rx_hi_nib     = 1'b0;
    reg [3:0]  rx_lo_nib     = 4'd0;
    reg [10:0] rx_byte_cnt   = 11'd0;
    reg        rx_err_flag   = 1'b0;
    reg        rx_crc_ok     = 1'b0;
    reg        rx_len_ok     = 1'b0;
    reg [31:0] rx_crc_reg    = 32'hFFFF_FFFF;
    wire [31:0] rx_crc4_next;
    wire [31:0] rx_crc8_next;
    wire [31:0] rx_crc_next   = rx_gmii_mode ? rx_crc8_next : rx_crc4_next;
    reg        rx_we_pulse   = 1'b0;
    reg [10:0] rx_we_addr    = 11'd0;
    reg [7:0]  rx_we_data    = 8'd0;
    reg [RX_SLOTS-1:0] rx_slot_oh_rx = {{(RX_SLOTS-1){1'b0}}, 1'b1};

    reg        rx_ok_tog_rx  = 1'b0;
    reg        rx_drop_tog_rx = 1'b0;

    eth_crc32 u_rx_crc (
        .crc_in  (rx_crc_reg),
        .nib_in  (rx_d_s1),
        .crc_out (rx_crc4_next)
    );

    generate
        if (SUPPORT_GMII != 0) begin : gen_rx_crc8
            eth_crc32_8b u_rx_crc8 (
                .crc_in  (rx_crc_reg),
                .byte_in ({rx_d_hi_s1, rx_d_s1}),
                .crc_out (rx_crc8_next)
            );
        end else begin : gen_no_rx_crc8
            assign rx_crc8_next = 32'd0;
        end
    endgenerate

    always @(posedge rx_clk or negedge rx_rst_n) begin
        if (!rx_rst_n) begin
            mii_rxd_r      <= 4'd0;
            mii_rxd_hi_r   <= 4'd0;
            mii_rxdv_r     <= 1'b0;
            mii_rxer_r     <= 1'b0;
            rx_d_s0        <= 4'd0;
            rx_d_hi_s0     <= 4'd0;
            rx_dv_s0       <= 1'b0;
            rx_er_s0       <= 1'b0;
            rx_d_s1        <= 4'd0;
            rx_d_hi_s1     <= 4'd0;
            rx_dv_s1       <= 1'b0;
            rx_er_s1       <= 1'b0;
            rx_state       <= RX_IDLE;
            rx_hi_nib      <= 1'b0;
            rx_lo_nib      <= 4'd0;
            rx_byte_cnt    <= 11'd0;
            rx_err_flag    <= 1'b0;
            rx_crc_ok      <= 1'b0;
            rx_len_ok      <= 1'b0;
            rx_crc_reg     <= 32'hFFFF_FFFF;
            rx_we_pulse    <= 1'b0;
            rx_we_addr     <= 11'd0;
            rx_we_data     <= 8'd0;
            rx_wr_ptr_rx   <= RX_PTR_ZERO;
            rx_wr_gray_rx  <= RX_PTR_ZERO;
            rx_slot_oh_rx  <= {{(RX_SLOTS-1){1'b0}}, 1'b1};
            rx_rd_gray_s1  <= RX_PTR_ZERO;
            rx_rd_gray_s2  <= RX_PTR_ZERO;
            rx_ok_tog_rx   <= 1'b0;
            rx_drop_tog_rx <= 1'b0;
        end else begin
            rx_rd_gray_s1 <= rx_rd_gray_sys;
            rx_rd_gray_s2 <= rx_rd_gray_s1;
            mii_rxd_r     <= eth_rxd;
            mii_rxd_hi_r  <= (SUPPORT_GMII != 0) ? eth_rxd_hi : 4'd0;
            mii_rxdv_r    <= eth_rxdv;
            mii_rxer_r    <= eth_rxer;
            rx_d_s0       <= mii_rxd_r;
            rx_d_hi_s0    <= mii_rxd_hi_r;
            rx_dv_s0      <= mii_rxdv_r;
            rx_er_s0      <= mii_rxer_r;
            rx_d_s1       <= rx_d_s0;
            rx_d_hi_s1    <= rx_d_hi_s0;
            rx_dv_s1      <= rx_dv_s0;
            rx_er_s1      <= rx_er_s0;
            rx_we_pulse   <= 1'b0;

            case (rx_state)
                RX_IDLE: begin
                    if (rx_en_sync[1] && rx_dv_s1) begin
                        if (rx_er_s1) begin
                            rx_state <= RX_DROP;
                        end else if (rx_gmii_mode ? ({rx_d_hi_s1, rx_d_s1} == 8'hD5)
                                                  : (rx_d_s1 == 4'hD)) begin
                            if (rx_full_rx) begin
                                rx_state <= RX_DROP;
                            end else begin
                                rx_state    <= RX_DATA;
                                rx_hi_nib   <= 1'b0;
                                rx_byte_cnt <= 11'd0;
                                rx_err_flag <= 1'b0;
                                rx_crc_reg  <= 32'hFFFF_FFFF;
                            end
                        end
                    end
                end

                RX_DATA: begin
                    if (!rx_dv_s1) begin
                        rx_crc_ok <= (rx_crc_reg == CRC_RESIDUE);
                        rx_len_ok <= !rx_err_flag && (rx_gmii_mode || !rx_hi_nib) &&
                                     (rx_byte_cnt >= 11'd64) && (rx_byte_cnt <= 11'd1540);
                        rx_state  <= RX_END;
                    end else begin
                        if (rx_er_s1)
                            rx_err_flag <= 1'b1;
                        rx_crc_reg <= rx_crc_next;
                        if (rx_gmii_mode) begin
                            if (rx_byte_cnt < 11'd1540) begin
                                rx_we_pulse <= 1'b1;
                                rx_we_addr  <= rx_byte_cnt;
                                rx_we_data  <= {rx_d_hi_s1, rx_d_s1};
                                rx_byte_cnt <= rx_byte_cnt + 11'd1;
                            end else begin
                                rx_err_flag <= 1'b1;
                            end
                        end else if (!rx_hi_nib) begin
                            rx_lo_nib <= rx_d_s1;
                            rx_hi_nib <= 1'b1;
                        end else begin
                            rx_hi_nib <= 1'b0;
                            if (rx_byte_cnt < 11'd1540) begin
                                rx_we_pulse <= 1'b1;
                                rx_we_addr  <= rx_byte_cnt;
                                rx_we_data  <= {rx_d_s1, rx_lo_nib};
                                rx_byte_cnt <= rx_byte_cnt + 11'd1;
                            end else begin
                                rx_err_flag <= 1'b1;
                            end
                        end
                    end
                end

                RX_END: begin
                    // Frame end: check min/max length, no rxer, odd nibble (MII), valid FCS
                    if (rx_crc_ok && rx_len_ok) begin
                        rx_slot_len[rx_wr_ptr_rx[RX_RING_BITS-1:0]] <= rx_byte_cnt - 11'd4;
                        rx_wr_ptr_rx  <= rx_wr_ptr_rx + RX_PTR_ONE;
                        rx_wr_gray_rx <= bin2gray_rx(rx_wr_ptr_rx + RX_PTR_ONE);
                        rx_slot_oh_rx <= {rx_slot_oh_rx[RX_SLOTS-2:0], rx_slot_oh_rx[RX_SLOTS-1]};
                        rx_ok_tog_rx  <= ~rx_ok_tog_rx;
                    end else begin
                        rx_drop_tog_rx <= ~rx_drop_tog_rx;
                    end
                    rx_state <= RX_IDLE;
                end

                RX_DROP: begin
                    if (!rx_dv_s1) begin
                        rx_drop_tog_rx <= ~rx_drop_tog_rx;
                        rx_state       <= RX_IDLE;
                    end
                end

                default: rx_state <= RX_IDLE;
            endcase
        end
    end

    // Instantiate RX_SLOTS x 2 KB RX Dual-Port BRAMs
    wire [8:0]  cpu_buf_waddr = (hsel && htrans[1] && hready_in) ? haddr[10:2] : 9'd0;
    wire [31:0] rx_slot_dout [0:RX_SLOTS-1];
    genvar r;
    generate
        for (r = 0; r < RX_SLOTS; r = r + 1) begin : gen_rx_bram
            wire       rx_slot_we = rx_we_pulse && rx_slot_oh_rx[r];
            wire [7:0] rx_doa_unused;
            dp_bram_8x32 u_rx_bram (
                .clk_a  (rx_clk),
                .en_a   (rx_slot_we),
                .we_a   (rx_slot_we),
                .addr_a (rx_we_addr),
                .din_a  (rx_we_data),
                .dout_a (rx_doa_unused),
                .clk_b  (clk),
                .en_b   (1'b1),
                .we_b   (1'b0),
                .addr_b (cpu_buf_waddr),
                .din_b  (32'd0),
                .dout_b (rx_slot_dout[r])
            );
        end
    endgenerate

    // -------------------------------------------------------------------------
    // TX Ring Buffer (TX_SLOTS x 2 KB BRAM, clk write word -> tx_clk read byte)
    // -------------------------------------------------------------------------
    reg [TX_PTR_W-1:0] tx_wr_ptr_sys  = TX_PTR_ZERO;
    reg [TX_PTR_W-1:0] tx_wr_gray_sys = TX_PTR_ZERO;
    reg [TX_PTR_W-1:0] tx_rd_ptr_tx   = TX_PTR_ZERO;
    reg [TX_PTR_W-1:0] tx_rd_gray_tx  = TX_PTR_ZERO;
    (* ASYNC_REG = "TRUE" *) reg [TX_PTR_W-1:0] tx_wr_gray_s1 = TX_PTR_ZERO, tx_wr_gray_s2 = TX_PTR_ZERO;
    (* ASYNC_REG = "TRUE" *) reg [TX_PTR_W-1:0] tx_rd_gray_s1 = TX_PTR_ZERO, tx_rd_gray_s2 = TX_PTR_ZERO;

    wire [TX_PTR_W-1:0] tx_wr_ptr_tx     = gray2bin_tx(tx_wr_gray_s2);
    wire [TX_PTR_W-1:0] tx_rd_ptr_sys    = gray2bin_tx(tx_rd_gray_s2);
    wire [TX_SLOT_W-1:0] tx_wr_slot      = (TX_RING_BITS > 0) ? tx_wr_ptr_sys[TX_SLOT_W-1:0] : {TX_SLOT_W{1'b0}};
    wire [TX_SLOT_W-1:0] tx_rd_slot      = (TX_RING_BITS > 0) ? tx_rd_ptr_tx[TX_SLOT_W-1:0]  : {TX_SLOT_W{1'b0}};

    wire                tx_busy_sys      = (tx_wr_ptr_sys != tx_rd_ptr_sys);
    wire                tx_full_sys      = (TX_RING_BITS == 0) ? tx_busy_sys :
                                           ((tx_wr_ptr_sys[TX_PTR_W-1] != tx_rd_ptr_sys[TX_PTR_W-1]) &&
                                            (tx_wr_ptr_sys[TX_SLOT_W-1:0] == tx_rd_ptr_sys[TX_SLOT_W-1:0]));
    wire                tx_ready_sys     = !tx_full_sys;
    wire [TX_PTR_W-1:0] tx_fill_cnt_raw  = tx_wr_ptr_sys - tx_rd_ptr_sys;
    wire [31:0]         tx_fill_cnt_32   = {{(32-TX_PTR_W){1'b0}}, tx_fill_cnt_raw};
    wire [1:0]          tx_fill_cnt_sys  = (tx_fill_cnt_32 > 32'd3) ? 2'd3 : tx_fill_cnt_32[1:0];

    reg [10:0] tx_slot_len [0:TX_SLOTS-1];
    integer tx_init_i;
    initial begin
        for (tx_init_i = 0; tx_init_i < TX_SLOTS; tx_init_i = tx_init_i + 1)
            tx_slot_len[tx_init_i] = 11'd0;
    end

    // TX MII Engine (tx_clk)
    localparam [2:0]
        TX_IDLE = 3'd0,
        TX_PRE  = 3'd1,
        TX_DATA = 3'd2,
        TX_FCS  = 3'd3,
        TX_IFG  = 3'd4;

    reg [2:0]  tx_state      = TX_IDLE;
    reg [4:0]  tx_cnt        = 5'd0;
    reg [10:0] tx_len        = 11'd0;
    reg [10:0] tx_pad_len    = 11'd0;
    reg [10:0] tx_last_idx   = 11'd59;
    reg [10:0] tx_byte_idx   = 11'd0;
    reg [10:0] tx_next_idx   = 11'd1;
    reg        tx_hi_nib     = 1'b0;
    reg [7:0]  tx_cur_byte   = 8'd0;
    reg [31:0] tx_crc_reg    = 32'hFFFF_FFFF;
    reg [31:0] tx_fcs_shift  = 32'd0;
    wire [31:0] tx_crc4_next;
    wire [31:0] tx_crc8_next;
    reg        tx_done_tog_tx = 1'b0;

    reg        tx_en_s1   = 1'b0;
    reg [3:0]  tx_d_s1    = 4'd0;
    reg [3:0]  tx_d_hi_s1 = 4'd0;
    (* IOB = "TRUE" *) reg       mii_txen_r   = 1'b0;
    (* IOB = "TRUE" *) reg [3:0] mii_txd_r    = 4'd0;
    (* IOB = "TRUE" *) reg [3:0] mii_txd_hi_r = 4'd0;
    assign eth_txen   = mii_txen_r;
    assign eth_txd    = mii_txd_r;
    assign eth_txd_hi = (SUPPORT_GMII != 0) ? mii_txd_hi_r : 4'd0;

    wire [7:0]  tx_bram_dout_a;
    reg  [10:0] tx_bram_addr_a = 11'd0;
    reg  [7:0]  tx_pipe_byte   = 8'd0;
    wire [3:0]  tx_crc_nib     = tx_hi_nib ? tx_cur_byte[7:4] : tx_cur_byte[3:0];

    eth_crc32 u_tx_crc (
        .crc_in  (tx_crc_reg),
        .nib_in  (tx_crc_nib),
        .crc_out (tx_crc4_next)
    );

    generate
        if (SUPPORT_GMII != 0) begin : gen_tx_crc8
            eth_crc32_8b u_tx_crc8 (
                .crc_in  (tx_crc_reg),
                .byte_in (tx_pipe_byte),
                .crc_out (tx_crc8_next)
            );
        end else begin : gen_no_tx_crc8
            assign tx_crc8_next = 32'd0;
        end
    endgenerate

    always @(posedge tx_clk or negedge tx_rst_n) begin
        if (!tx_rst_n) begin
            tx_state       <= TX_IDLE;
            tx_cnt         <= 5'd0;
            tx_len         <= 11'd0;
            tx_pad_len     <= 11'd0;
            tx_last_idx    <= 11'd59;
            tx_byte_idx    <= 11'd0;
            tx_next_idx    <= 11'd1;
            tx_hi_nib      <= 1'b0;
            tx_cur_byte    <= 8'd0;
            tx_crc_reg     <= 32'hFFFF_FFFF;
            tx_fcs_shift   <= 32'd0;
            tx_bram_addr_a <= 11'd0;
            tx_pipe_byte   <= 8'd0;
            tx_rd_ptr_tx   <= TX_PTR_ZERO;
            tx_rd_gray_tx  <= TX_PTR_ZERO;
            tx_wr_gray_s1  <= TX_PTR_ZERO;
            tx_wr_gray_s2  <= TX_PTR_ZERO;
            tx_done_tog_tx <= 1'b0;
            tx_en_s1       <= 1'b0;
            tx_d_s1        <= 4'd0;
            tx_d_hi_s1     <= 4'd0;
            mii_txen_r     <= 1'b0;
            mii_txd_r      <= 4'd0;
            mii_txd_hi_r   <= 4'd0;
        end else begin
            tx_wr_gray_s1  <= tx_wr_gray_sys;
            tx_wr_gray_s2  <= tx_wr_gray_s1;
            mii_txen_r     <= tx_en_s1;
            mii_txd_r      <= tx_d_s1;
            mii_txd_hi_r   <= tx_d_hi_s1;

            case (tx_state)
                TX_IDLE: begin
                    tx_en_s1       <= 1'b0;
                    tx_d_s1        <= 4'd0;
                    tx_d_hi_s1     <= 4'd0;
                    tx_bram_addr_a <= 11'd0;
                    if (tx_en_sync[1] && (tx_wr_ptr_tx != tx_rd_ptr_tx)) begin
                        tx_len      <= tx_slot_len[tx_rd_slot];
                        tx_pad_len  <= (tx_slot_len[tx_rd_slot] < 11'd60) ? 11'd60 : tx_slot_len[tx_rd_slot];
                        tx_last_idx <= (tx_slot_len[tx_rd_slot] < 11'd60) ? 11'd59 : (tx_slot_len[tx_rd_slot] - 11'd1);
                        tx_state    <= TX_PRE;
                        tx_cnt      <= 5'd0;
                        tx_crc_reg    <= 32'hFFFF_FFFF;
                        tx_byte_idx   <= 11'd0;
                        tx_next_idx   <= 11'd1;
                        tx_hi_nib     <= 1'b0;
                    end
                end

                TX_PRE: begin
                    tx_en_s1 <= 1'b1;
                    if (tx_gmii_mode) begin
                        if (tx_cnt == 5'd5) begin
                            tx_d_s1        <= 4'h5;
                            tx_d_hi_s1     <= 4'h5;
                            tx_bram_addr_a <= 11'd0; // BRAM outputs byte 0 during tx_cnt==6
                            tx_cnt         <= 5'd6;
                        end else if (tx_cnt == 5'd6) begin
                            tx_d_s1        <= 4'h5;
                            tx_d_hi_s1     <= 4'h5;
                            tx_bram_addr_a <= 11'd1; // BRAM outputs byte 1 during tx_cnt==7
                            tx_cnt         <= 5'd7;
                        end else if (tx_cnt == 5'd7) begin
                            tx_d_s1        <= 4'h5;
                            tx_d_hi_s1     <= 4'hD; // SFD 0xD5
                            tx_pipe_byte   <= (tx_len != 11'd0) ? tx_bram_dout_a : 8'h00;
                            tx_bram_addr_a <= 11'd2;
                            tx_state       <= TX_DATA;
                            tx_byte_idx    <= 11'd0;
                        end else begin
                            tx_d_s1        <= 4'h5;
                            tx_d_hi_s1     <= 4'h5;
                            tx_cnt         <= tx_cnt + 5'd1;
                        end
                    end else begin
                        tx_d_hi_s1 <= 4'd0;
                        if (tx_cnt == 5'd13) begin
                            tx_d_s1        <= 4'h5;
                            tx_bram_addr_a <= 11'd0; // BRAM outputs byte 0 during tx_cnt==14
                            tx_cnt         <= 5'd14;
                        end else if (tx_cnt == 5'd14) begin
                            tx_d_s1        <= 4'h5;
                            tx_bram_addr_a <= 11'd1; // BRAM outputs byte 1 during tx_cnt==15
                            tx_cnt         <= 5'd15;
                        end else if (tx_cnt == 5'd15) begin
                            tx_d_s1        <= 4'hD; // SFD
                            tx_cur_byte    <= (tx_len != 11'd0) ? tx_bram_dout_a : 8'h00;
                            tx_state       <= TX_DATA;
                            tx_byte_idx    <= 11'd0;
                            tx_hi_nib      <= 1'b0;
                        end else begin
                            tx_d_s1        <= 4'h5;
                            tx_cnt         <= tx_cnt + 5'd1;
                        end
                    end
                end

                TX_DATA: begin
                    tx_en_s1 <= 1'b1;
                    if (tx_gmii_mode) begin
                        tx_crc_reg     <= tx_crc8_next;
                        tx_d_s1        <= tx_pipe_byte[3:0];
                        tx_d_hi_s1     <= tx_pipe_byte[7:4];
                        tx_pipe_byte   <= (tx_next_idx < tx_len) ? tx_bram_dout_a : 8'h00;
                        tx_bram_addr_a <= tx_byte_idx + 11'd3;
                        if (tx_byte_idx == tx_last_idx) begin
                            tx_fcs_shift <= ~tx_crc8_next;
                            tx_state     <= TX_FCS;
                            tx_cnt       <= 5'd0;
                        end else begin
                            tx_byte_idx   <= tx_next_idx;
                            tx_next_idx   <= tx_next_idx + 11'd1;
                        end
                    end else begin
                        tx_d_hi_s1 <= 4'd0;
                        tx_crc_reg <= tx_crc4_next;
                        if (!tx_hi_nib) begin
                            tx_d_s1   <= tx_cur_byte[3:0];
                            tx_hi_nib <= 1'b1;
                        end else begin
                            tx_d_s1   <= tx_cur_byte[7:4];
                            tx_hi_nib <= 1'b0;
                            if (tx_byte_idx == tx_last_idx) begin
                                tx_fcs_shift <= ~tx_crc4_next;
                                tx_state     <= TX_FCS;
                                tx_cnt       <= 5'd0;
                            end else begin
                                tx_cur_byte    <= (tx_next_idx < tx_len) ? tx_bram_dout_a : 8'h00;
                                tx_bram_addr_a <= tx_byte_idx + 11'd2;
                                tx_byte_idx    <= tx_next_idx;
                                tx_next_idx    <= tx_next_idx + 11'd1;
                            end
                        end
                    end
                end

                TX_FCS: begin
                    tx_en_s1 <= 1'b1;
                    if (tx_gmii_mode) begin
                        tx_d_s1      <= tx_fcs_shift[3:0];
                        tx_d_hi_s1   <= tx_fcs_shift[7:4];
                        tx_fcs_shift <= {8'd0, tx_fcs_shift[31:8]};
                        if (tx_cnt == 5'd3) begin
                            tx_state <= TX_IFG;
                            tx_cnt   <= 5'd0;
                        end else begin
                            tx_cnt   <= tx_cnt + 5'd1;
                        end
                    end else begin
                        tx_d_s1      <= tx_fcs_shift[3:0];
                        tx_d_hi_s1   <= 4'd0;
                        tx_fcs_shift <= {4'd0, tx_fcs_shift[31:4]};
                        if (tx_cnt == 5'd7) begin
                            tx_state <= TX_IFG;
                            tx_cnt   <= 5'd0;
                        end else begin
                            tx_cnt   <= tx_cnt + 5'd1;
                        end
                    end
                end

                TX_IFG: begin
                    tx_en_s1   <= 1'b0;
                    tx_d_s1    <= 4'd0;
                    tx_d_hi_s1 <= 4'd0;
                    if (tx_cnt == (tx_gmii_mode ? 5'd11 : 5'd23)) begin
                        tx_rd_ptr_tx   <= tx_rd_ptr_tx + TX_PTR_ONE;
                        tx_rd_gray_tx  <= bin2gray_tx(tx_rd_ptr_tx + TX_PTR_ONE);
                        tx_done_tog_tx <= ~tx_done_tog_tx;
                        tx_state       <= TX_IDLE;
                    end else begin
                        tx_cnt <= tx_cnt + 5'd1;
                    end
                end

                default: tx_state <= TX_IDLE;
            endcase
        end
    end

    // CPU Data Phase State & TX_SLOTS x 2 KB TX Dual-Port BRAMs
    reg        dph_active = 1'b0;
    reg        dph_write  = 1'b0;
    reg [9:0]  dph_addr   = 10'd0; // haddr[11:2]
    reg [31:0] reg_rdata  = 32'd0;

    wire       cpu_tx_we_now = dph_active && dph_write && dph_addr[9];
    wire [7:0] tx_slot_dout [0:TX_SLOTS-1];
    genvar t;
    generate
        for (t = 0; t < TX_SLOTS; t = t + 1) begin : gen_tx_bram
            localparam [TX_SLOT_W-1:0] T_IDX = t;
            wire        tx_slot_sel = (TX_RING_BITS == 0) ? 1'b1 : (tx_wr_slot == T_IDX);
            wire        tx_slot_we  = cpu_tx_we_now && tx_ready_sys && tx_slot_sel;
            wire [31:0] tx_dob_unused;
            dp_bram_8x32 u_tx_bram (
                .clk_a  (tx_clk),
                .en_a   (1'b1),
                .we_a   (1'b0),
                .addr_a (tx_bram_addr_a),
                .din_a  (8'd0),
                .dout_a (tx_slot_dout[t]),
                .clk_b  (clk),
                .en_b   (tx_slot_we),
                .we_b   (tx_slot_we),
                .addr_b (dph_addr[8:0]),
                .din_b  (hwdata),
                .dout_b (tx_dob_unused)
            );
        end
    endgenerate
    assign tx_bram_dout_a = (TX_RING_BITS == 0) ? tx_slot_dout[0] : tx_slot_dout[tx_rd_slot];

    // -------------------------------------------------------------------------
    // Statistics & CDC Edge Counters (clk_25)
    // -------------------------------------------------------------------------
    (* ASYNC_REG = "TRUE" *) reg [2:0] rx_ok_sync   = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] rx_drop_sync = 3'd0;
    (* ASYNC_REG = "TRUE" *) reg [2:0] tx_done_sync = 3'd0;

    reg [31:0] rx_ok_cnt   = 32'd0;
    reg [31:0] rx_drop_cnt = 32'd0;
    reg [31:0] tx_ok_cnt   = 32'd0;

    wire rx_irq_pend = ctrl_irq_rx && rx_avail_sys;
    wire tx_irq_pend = ctrl_irq_tx && tx_ready_sys;
    assign eth_irq   = rx_irq_pend || tx_irq_pend;

    wire [10:0] head_rx_len = rx_avail_sys ? rx_slot_len[rx_rd_ptr_sys[RX_RING_BITS-1:0]] : 11'd0;

    wire [31:0] status_word = {
        14'd0,
        tx_irq_pend,
        rx_irq_pend,
        2'd0,
        tx_fill_cnt_sys,
        1'b0,
        rx_fill_cnt_sys,
        1'b0,
        tx_busy_sys,
        rx_full_sys,
        !phy_intn_sync[1],
        phy_link_sync[1],
        mdio_busy_eff,
        tx_ready_sys,
        rx_avail_sys
    };

    always @(*) begin
        if (dph_addr[9]) begin
            hrdata = rx_slot_dout[rx_rd_ptr_sys[RX_RING_BITS-1:0]];
        end else begin
            hrdata = reg_rdata;
        end
    end

    integer tx_i;

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            ctrl_rx_en     <= 1'b0;
            ctrl_tx_en     <= 1'b0;
            ctrl_irq_rx    <= 1'b0;
            ctrl_irq_tx    <= 1'b0;
            ctrl_gmii_en   <= 1'b0;
            soft_rst_cnt   <= 5'd0;
            mdio_start     <= 1'b0;
            mdio_rw_r      <= 1'b0;
            mdio_phy_r     <= 5'd0;
            mdio_reg_r     <= 5'd0;
            mdio_wdata_r   <= 16'd0;
            dph_active     <= 1'b0;
            dph_write      <= 1'b0;
            dph_addr       <= 10'd0;
            reg_rdata      <= 32'd0;

            rx_wr_gray_s1  <= RX_PTR_ZERO;
            rx_wr_gray_s2  <= RX_PTR_ZERO;
            rx_rd_ptr_sys  <= RX_PTR_ZERO;
            rx_rd_gray_sys <= RX_PTR_ZERO;

            tx_rd_gray_s1  <= TX_PTR_ZERO;
            tx_rd_gray_s2  <= TX_PTR_ZERO;
            tx_wr_ptr_sys  <= TX_PTR_ZERO;
            tx_wr_gray_sys <= TX_PTR_ZERO;
            for (tx_i = 0; tx_i < TX_SLOTS; tx_i = tx_i + 1)
                tx_slot_len[tx_i] <= 11'd0;

            rx_ok_sync     <= 3'd0;
            rx_drop_sync   <= 3'd0;
            tx_done_sync   <= 3'd0;
            rx_ok_cnt      <= 32'd0;
            rx_drop_cnt    <= 32'd0;
            tx_ok_cnt      <= 32'd0;
        end else begin
            mdio_start <= 1'b0;

            if (soft_rst_cnt != 5'd0)
                soft_rst_cnt <= soft_rst_cnt - 5'd1;

            // Sync ring pointers & counters
            rx_wr_gray_s1  <= rx_wr_gray_rx;
            rx_wr_gray_s2  <= rx_wr_gray_s1;
            tx_rd_gray_s1  <= tx_rd_gray_tx;
            tx_rd_gray_s2  <= tx_rd_gray_s1;

            rx_ok_sync    <= {rx_ok_sync[1:0], rx_ok_tog_rx};
            rx_drop_sync  <= {rx_drop_sync[1:0], rx_drop_tog_rx};
            tx_done_sync  <= {tx_done_sync[1:0], tx_done_tog_tx};

            if (rx_ok_sync[2] != rx_ok_sync[1])
                rx_ok_cnt <= rx_ok_cnt + 32'd1;
            if (rx_drop_sync[2] != rx_drop_sync[1])
                rx_drop_cnt <= rx_drop_cnt + 32'd1;
            if (tx_done_sync[2] != tx_done_sync[1])
                tx_ok_cnt <= tx_ok_cnt + 32'd1;

            if (soft_rst_req) begin
                rx_rd_ptr_sys  <= RX_PTR_ZERO;
                rx_rd_gray_sys <= RX_PTR_ZERO;
                tx_wr_ptr_sys  <= TX_PTR_ZERO;
                tx_wr_gray_sys <= TX_PTR_ZERO;
            end

            // AHB-Lite Data Phase Writes (Registers 0x000..0x024)
            if (dph_active && dph_write && !dph_addr[9]) begin
                case (dph_addr[4:0])
                    5'h00: begin // ETH_CTRL
                        ctrl_rx_en   <= hwdata[0];
                        ctrl_tx_en   <= hwdata[1];
                        ctrl_irq_rx  <= hwdata[2];
                        ctrl_irq_tx  <= hwdata[3];
                        ctrl_gmii_en <= (SUPPORT_GMII != 0) ? hwdata[4] : 1'b0;
                        if (hwdata[31]) begin
                            ctrl_rx_en   <= 1'b0;
                            ctrl_tx_en   <= 1'b0;
                            soft_rst_cnt <= 5'd20;
                            rx_ok_cnt    <= 32'd0;
                            rx_drop_cnt  <= 32'd0;
                            tx_ok_cnt    <= 32'd0;
                        end
                    end
                    5'h03: begin // ETH_RX_POP
                        if (rx_avail_sys) begin
                            rx_rd_ptr_sys  <= rx_rd_ptr_sys + RX_PTR_ONE;
                            rx_rd_gray_sys <= bin2gray_rx(rx_rd_ptr_sys + RX_PTR_ONE);
                        end
                    end
                    5'h04: begin // ETH_TX_PUSH
                        if (tx_ready_sys && (hwdata[10:0] != 11'd0)) begin
                            tx_slot_len[tx_wr_slot] <= (hwdata[10:0] > 11'd1536) ?
                                                       11'd1536 : hwdata[10:0];
                            tx_wr_ptr_sys  <= tx_wr_ptr_sys + TX_PTR_ONE;
                            tx_wr_gray_sys <= bin2gray_tx(tx_wr_ptr_sys + TX_PTR_ONE);
                        end
                    end
                    5'h05: begin // ETH_MDIO_CMD
                        if (!mdio_busy_eff) begin
                            mdio_reg_r   <= hwdata[4:0];
                            mdio_phy_r   <= hwdata[9:5];
                            mdio_rw_r    <= hwdata[10];
                            mdio_wdata_r <= hwdata[31:16];
                            mdio_start   <= 1'b1;
                        end
                    end
                    default: ;
                endcase
            end

            // AHB-Lite Address Phase Latch & Register Read Pre-Fetch
            if (hready_in) begin
                dph_active <= hsel && htrans[1];
                dph_write  <= hwrite;
                dph_addr   <= haddr[11:2];

                if (hsel && htrans[1] && !hwrite && !haddr[11]) begin
                    case (haddr[6:2])
                        5'h00: reg_rdata <= {27'd0, ctrl_gmii_en, ctrl_irq_tx, ctrl_irq_rx, ctrl_tx_en, ctrl_rx_en};
                        5'h01: reg_rdata <= status_word;
                        5'h02: reg_rdata <= {rx_avail_sys, 20'd0, head_rx_len};
                        5'h05: reg_rdata <= {mdio_wdata_r, 5'd0, mdio_rw_r, mdio_phy_r, mdio_reg_r};
                        5'h06: reg_rdata <= {15'd0, mdio_busy_eff, mdio_rdata};
                        5'h07: reg_rdata <= rx_drop_cnt;
                        5'h08: reg_rdata <= tx_ok_cnt;
                        5'h09: reg_rdata <= rx_ok_cnt;
                        default: reg_rdata <= 32'd0;
                    endcase
                end
            end
        end
    end

endmodule
