/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac 68020 M1 Boot Stub
 * - Calibrates LPDDR rd_tap (uncached) at $0190_0000
 * - Enables L1 cache & initializes IDT ICS307M + USB2513 hub reset
 * - Loads PMRM header + LZ4 ROM payload from SPI flash 0x09_0000
 * - Decompresses ROM into $4080_0000, enables ROM WP + overlay, jumps to +4
 */

#include <stdint.h>

#ifndef PANOMAC_UART_DEBUG
#define PANOMAC_UART_DEBUG 1
#endif

extern int lz4_decompress_block(const uint8_t *src, uint32_t src_len,
                                uint8_t *dst, uint32_t max_dst_len);

#define SYS_CTRL      (*(volatile uint32_t *)0xF0010000U)
#define SYS_SCRATCH   (*(volatile uint32_t *)0xF001000CU)
#define SYS_PRAM_ADDR (*(volatile uint32_t *)0xF0010010U)
#define SYS_PRAM_DATA (*(volatile uint32_t *)0xF0010014U)
#define SYS_VIDEO     (*(volatile uint32_t *)0xF0010018U)
#define SYS_TIME_US   (*(volatile uint32_t *)0xF001001CU)
#define SYS_ROMDISK   (*(volatile uint32_t *)0xF0010020U)
#define SYS_RD_PAGE   (*(volatile uint32_t *)0xF0010024U)
#define SYS_PWR       (*(volatile uint32_t *)0xF0010028U)

#define GPIO_OUT      (*(volatile uint32_t *)0xF0011000U)
#define GPIO_IN       (*(volatile uint32_t *)0xF0011004U)
#define UART_DATA     (*(volatile uint32_t *)0xF0011010U)
#define UART_STAT     (*(volatile uint32_t *)0xF0011014U)

#define SPI_CTRL      (*(volatile uint32_t *)0xF0012000U)
#define SPI_STAT      (*(volatile uint32_t *)0xF0012004U)
#define SPI_XFER8     (*(volatile uint32_t *)0xF0012008U)
#define SPI_XFER32    (*(volatile uint32_t *)0xF001200CU)

#define IDT_WORD      (*(volatile uint32_t *)0xF0013000U)
#define IDT_STAT      (*(volatile uint32_t *)0xF0013004U)
#define I2C_CTRL      (*(volatile uint32_t *)0xF0013010U)
#define I2C_CMD       (*(volatile uint32_t *)0xF0013014U)
#define I2C_STAT      (*(volatile uint32_t *)0xF0013018U)
#define ARIEL_ADDR    (*(volatile uint8_t *)0x50F24000U)
#define ARIEL_DATA    (*(volatile uint8_t *)0x50F24004U)

#define SYS_BOOT_OVL  (1U << 0)
#define SYS_ROM_OVL   (1U << 1)
#define SYS_ROM_WP    (1U << 2)
#define SYS_MMU_32BIT (1U << 3)
#define SYS_CACHE_EN  (1U << 4)
#define SYS_FLUSH     (1U << 5)
#define SYS_SLOT9_EN  (1U << 6)
#define SYS_TAP_SHIFT 8U
#define SYS_TAP_MASK  (7U << 8)
#define SYS_SLOTA_EN  (1U << 11)
#define SYS_SLOTC_EN  (1U << 12)
#define SYS_SLOTD_EN  (1U << 13)
#define SYS_LPDDR_RDY (1U << 16)
#define SYS_FLUSHING  (1U << 17)
#define SYS_PMMU_EN   (1U << 31)

#define LPDDR_CAL_BUF  ((volatile uint32_t *)0x01F00000U)
#define SPI_STAGING    ((uint8_t *)0x01D00000U)
#define ROMDISK_DST    ((uint8_t *)0x01900000U)
#define ROMDISK_HDR    ((volatile uint32_t *)0x01900000U)
#define MAC_ROM_DST    ((uint8_t *)0x40800000U)
#define MAC_ROM_HDR    ((volatile uint32_t *)0x40800000U)

#define PMRM_MAGIC      0x504D524DU
#define PMDR_MAGIC      0x504D4452U
#define PMDR_EXT_SLOTC  0x504D4331U
#define PMDR_EXT_SLOTCD 0x504D4344U
#define PMRD_MAGIC      0x504D5244U
#define PRAM_MAGIC     0x5052414DU
#define PTCF_MAGIC     0x50544346U
#define WLSC_MAGIC     0x574C5343U
#define BANKB_WLSC     (*(volatile uint32_t *)0x047FFFE0U)
#define FLASH_ROM_OFF_4MB 0x000C0000U
#define FLASH_ROM_OFF_1MB 0x00090000U
#define FLASH_CFG_OFF_4MB 0x003F0000U
#define MAX_ROM_BYTES     0x00080000U
#define MAX_RD_BYTES      0x00400000U
#define MAX_RD_LZ4        0x002F0000U
#define SYS_RD_FLAG_FLASH (1U << 30)
#define SYS_RD_FLAG_ACTIVE (1U << 31)

#define IDT_WORD_640X480  0x325CACU
#define IDT_WORD_1024X768 0x331C8AU
#define IDT_WORD_800X600  0x371A0AU

#if PANOMAC_UART_DEBUG
static void uart_putc(char c)
{
    while (UART_STAT & 1U) {
    }
    UART_DATA = (uint32_t)(uint8_t)c;
}

static void uart_puts(const char *s)
{
    while (*s)
        uart_putc(*s++);
}
#else
#define uart_putc(c) ((void)0)
#define uart_puts(s) ((void)0)
#endif

static void cache_flush_sync(void)
{
    SYS_CTRL |= SYS_FLUSH;
    while (SYS_CTRL & SYS_FLUSHING) {
    }
}

static void set_rd_tap(uint32_t tap)
{
    uint32_t v = SYS_CTRL;
    v = (v & ~SYS_TAP_MASK) | ((tap & 7U) << SYS_TAP_SHIFT);
    SYS_CTRL = v;
}

static int i2c_op(uint32_t cmd)
{
    uint32_t t0 = SYS_TIME_US;
    I2C_CMD = cmd;
    while (I2C_STAT & 0x100U) {
        if ((SYS_TIME_US - t0) > 2000U)
            return -1;
    }
    return 0;
}

static void wm8750_init(void)
{
    static const uint16_t wm_init[] = {
        (15U << 9) | 0x000U, /* R15: Reset */
        (25U << 9) | 0x0C0U, /* R25: VMID=50k + VREF */
        (23U << 9) | 0x1C1U, /* R23: VSEL=3.3V, TOEN=1 */
        (24U << 9) | 0x010U, /* R24: ROUT2INV=1 for BTL speaker */
        (26U << 9) | 0x1F8U, /* R26: DACL+DACR+LOUT1/2+ROUT1/2 */
        ( 7U << 9) | 0x002U, /* R7:  Slave Philips I2S 16-bit */
        ( 8U << 9) | 0x023U, /* R8:  12 MHz USB mode @ 44.1 kHz */
        (34U << 9) | 0x100U, /* R34: LD2LO */
        (37U << 9) | 0x100U, /* R37: RD2RO */
        (10U << 9) | 0x1FFU, /* R10: Left DAC 0 dB */
        (11U << 9) | 0x1FFU, /* R11: Right DAC 0 dB */
        ( 2U << 9) | 0x175U, /* R2:  LOUT1 volume */
        ( 3U << 9) | 0x175U, /* R3:  ROUT1 volume */
        (40U << 9) | 0x175U, /* R40: LOUT2 volume */
        (41U << 9) | 0x175U, /* R41: ROUT2 volume */
        ( 5U << 9) | 0x000U  /* R5:  Unmute DACs */
    };
    uint32_t i;

    I2C_CTRL = 42U;
    for (i = 0U; i < (uint32_t)(sizeof(wm_init) / sizeof(wm_init[0])); i++) {
        uint16_t rv = wm_init[i];
        uint8_t b0 = (uint8_t)(rv >> 8);
        uint8_t b1 = (uint8_t)(rv & 0xFFU);
        if (i2c_op(0x100U) < 0 ||
            i2c_op(0x334U) < 0 || (I2C_STAT & 0x200U) ||
            i2c_op(0x300U | b0) < 0 || (I2C_STAT & 0x200U) ||
            i2c_op(0x300U | b1) < 0 || (I2C_STAT & 0x200U)) {
            (void)i2c_op(0x200U);
            return;
        }
        (void)i2c_op(0x200U);
    }
}

static uint32_t calibrate_lpddr(void)
{
    static const uint32_t pats[4] = {
        0x55AA33CCU, 0xA5A55A5AU, 0x12345678U, 0xF00DCAFEU
    };
    uint32_t first_pass = 8U;
    uint32_t last_pass = 0U;
    uint32_t tap;

    /* Run calibration uncached so reads reflect actual LPDDR sampling */
    SYS_CTRL &= ~SYS_CACHE_EN;

    for (tap = 0U; tap < 8U; tap++) {
        uint32_t i;
        uint32_t ok = 1U;
        set_rd_tap(tap);
        for (i = 0U; i < 4U; i++)
            LPDDR_CAL_BUF[i] = pats[i];
        for (i = 0U; i < 4U; i++) {
            if (LPDDR_CAL_BUF[i] != pats[i])
                ok = 0U;
        }
        if (ok) {
            if (first_pass == 8U)
                first_pass = tap;
            last_pass = tap;
        }
    }

    tap = (first_pass < 8U) ? ((first_pass + last_pass) >> 1) : 4U;
    set_rd_tap(tap);
    SYS_CTRL |= SYS_CACHE_EN;
    BANKB_WLSC = WLSC_MAGIC;

    cache_flush_sync();
    return tap;
}

static void spi_wakeup(void)
{
    uint32_t t0;

    /* Release SPI flash from Deep Power-Down (G1 MX25L3233F / M25P40). */
    SPI_CTRL = 0x0101U; /* CS active, clk_div=1 (6.25 MHz) */
    while (SPI_STAT & 1U) {
    }
    SPI_XFER8 = 0xFFU;
    while (SPI_STAT & 1U) {
    }
    SPI_CTRL = 0x0100U;
    t0 = SYS_TIME_US;
    while ((SYS_TIME_US - t0) < 10U) {
    }

    SPI_CTRL = 0x0101U;
    while (SPI_STAT & 1U) {
    }
    SPI_XFER8 = 0xABU;
    while (SPI_STAT & 1U) {
    }
    SPI_CTRL = 0x0100U;
    t0 = SYS_TIME_US;
    while ((SYS_TIME_US - t0) < 100U) {
    }
}

static void spi_read_flash(uint32_t addr, uint32_t *dst_words, uint32_t nbytes)
{
    uint32_t i;
    uint32_t nwords = (nbytes + 3U) >> 2;

    SPI_CTRL = 0x0001U; /* CS active, clk_div=0 (8.33 MHz @ 16.67 MHz CPU) */
    while (SPI_STAT & 1U) {
    }
    SPI_XFER32 = (0x03U << 24) | (addr & 0x00FFFFFFU);
    while (SPI_STAT & 1U) {
    }
    if (nwords > 0U) {
        SPI_XFER32 = 0xFFFFFFFFU;
        for (i = 0U; i + 1U < nwords; i++) {
            uint32_t w;
            while (SPI_STAT & 1U) {
            }
            w = SPI_XFER32;
            SPI_XFER32 = 0xFFFFFFFFU;
            dst_words[i] = w;
        }
        while (SPI_STAT & 1U) {
        }
        dst_words[nwords - 1U] = SPI_XFER32;
    }
    SPI_CTRL = 0x0000U;
}

static uint32_t sum_words(const uint32_t *p, uint32_t nwords)
{
    uint32_t sum = 0U;
    uint32_t i;

    for (i = 0U; i + 4U <= nwords; i += 4U)
        sum += p[i] + p[i + 1U] + p[i + 2U] + p[i + 3U];
    for (; i < nwords; i++)
        sum += p[i];
    return sum;
}

static void vram_fill_rows(uint32_t base_addr, uint32_t y0, uint32_t y1,
                           uint32_t wpr, uint32_t even_pat, uint32_t odd_pat)
{
    volatile uint32_t *vram = (volatile uint32_t *)(uintptr_t)base_addr;
    uint32_t y, x;

    for (y = y0; y < y1; y++) {
        uint32_t pat = (y & 1U) ? odd_pat : even_pat;
        uint32_t base = y * wpr;
        for (x = 0U; x < wpr; x++)
            vram[base + x] = pat;
    }
}

static void fail_halt(const char *msg)
{
    (void)msg;
    uart_puts(msg);
    vram_fill_rows(0x01000000U, 224U, 272U, 20U, 0xFFFFFFFFU, 0xFFFFFFFFU);
    GPIO_OUT = 0x71U; /* Red LED on, keep resets released */
    SYS_SCRATCH = 0xDEAD0001U;
    for (;;) {
    }
}

static void load_decl_rom(uint32_t flash_off, uint32_t raw_len, uint32_t lz4_len,
                          uint32_t expect_sum, uint32_t slot_top, uint32_t en_bit,
                          const char *ok_msg)
{
    (void)ok_msg;
    uint32_t sum = 0U;
    uint32_t i;
    uint8_t *dst;
    volatile uint32_t *dst_w;

    if (raw_len == 0U || raw_len > 65536U || (raw_len & 3U) != 0U ||
        lz4_len == 0U || lz4_len > 65536U)
        return;

    SYS_CTRL |= en_bit;
    dst = (uint8_t *)(uintptr_t)(slot_top - raw_len);
    dst_w = (volatile uint32_t *)dst;

    spi_read_flash(flash_off, (uint32_t *)SPI_STAGING, lz4_len);
    if (lz4_decompress_block(SPI_STAGING, lz4_len, dst, raw_len) != (int)raw_len)
        fail_halt("ERR DLZ\r\n");

    for (i = 0U; i < (raw_len >> 2); i++)
        sum += dst_w[i];
    if (sum != expect_sum)
        fail_halt("ERR DSUM\r\n");

    uart_puts(ok_msg);
}

void boot_main(void)
{
    uint32_t hdr[4];
    uint32_t ptcf[2];
    uint32_t sense = 6U;
    uint32_t tap;
    uint32_t rom_off = FLASH_ROM_OFF_4MB;
    uint32_t decl_off, ptcf_off, pram_off, rd_off;
    uint32_t raw_len, lz4_len, expect_sum;
    uint32_t sum = 0U;
    uint32_t i;
    int dec_len;

    GPIO_OUT = 0x74U; /* Release usb_rst_n/uhub_rst_n/eth_rst_n; blue LED (LPDDR cal) */
    uart_puts("PanoMac M1 Boot\r\n");

    while (!(SYS_CTRL & SYS_LPDDR_RDY)) {
    }

    tap = calibrate_lpddr();
    (void)tap;
    uart_puts("CAL TAP ");
    uart_putc((char)('0' + (int)tap));
    uart_puts("\r\n");

    /* Turn on 640x480@60Hz video with full-screen Mac desktop stipple immediately after LPDDR calibration */
    ARIEL_ADDR = 0xFEU;
    ARIEL_DATA = 0xFFU; ARIEL_DATA = 0xFFU; ARIEL_DATA = 0xFFU;
    ARIEL_DATA = 0x00U; ARIEL_DATA = 0x00U; ARIEL_DATA = 0x00U;
    vram_fill_rows(0x01000000U, 0U, 480U, 20U, 0x55555555U, 0xAAAAAAAAU);
    SYS_VIDEO = (1U << 3) | 6U;

    GPIO_OUT = 0x73U; /* Yellow LED: SPI wakeup & Mac ROM unpack */
    spi_wakeup();

    /* Locate PMRM header at 0x0C_0000 (4 MB G1 layout) or fall back to 0x09_0000 (1 MB/sim) */
    spi_read_flash(rom_off, hdr, 16U);
    if (hdr[0] != PMRM_MAGIC) {
        rom_off = FLASH_ROM_OFF_1MB;
        spi_read_flash(rom_off, hdr, 16U);
    }
    if (hdr[0] != PMRM_MAGIC)
        fail_halt("ERR HDR\r\n");

    decl_off = rom_off + 0x00058000U;
    ptcf_off = rom_off + 0x0006A000U;
    pram_off = rom_off + 0x0006B000U;
    rd_off   = rom_off + 0x00070000U;

    /* Read PTCF display mode config (4 MB flash config sector overrides packed PTCF) */
    spi_read_flash(ptcf_off, ptcf, 8U);
    if (ptcf[0] == PTCF_MAGIC) {
        uint32_t cfg_sense = ptcf[1] & 15U;
        if (cfg_sense == 2U || cfg_sense == 6U || cfg_sense == 10U ||
            cfg_sense == 11U || cfg_sense == 12U)
            sense = cfg_sense;
    }
    if (rom_off == FLASH_ROM_OFF_4MB) {
        uint32_t *cfg = (uint32_t *)SPI_STAGING;
        spi_read_flash(FLASH_CFG_OFF_4MB, cfg, 272U);
        if (cfg[0] == PTCF_MAGIC &&
            (cfg[1] == 2U || cfg[1] == 6U || cfg[1] == 10U ||
             cfg[1] == 11U || cfg[1] == 12U)) {
            uint32_t exp = cfg[0] + cfg[1] + cfg[2] +
                           ((cfg[2] & 1U) ? sum_words(&cfg[4], 64U) : 0U);
            if (cfg[3] == exp)
                sense = cfg[1];
        }
    }

    wm8750_init();

    raw_len = hdr[1];
    lz4_len = hdr[2];
    expect_sum = hdr[3];
    if (raw_len == 0U || raw_len > MAX_ROM_BYTES || lz4_len == 0U || lz4_len > MAX_ROM_BYTES)
        fail_halt("ERR LEN\r\n");

    spi_read_flash(rom_off + 16U, (uint32_t *)SPI_STAGING, lz4_len);

    dec_len = lz4_decompress_block(SPI_STAGING, lz4_len, MAC_ROM_DST, MAX_ROM_BYTES);
    if (dec_len != (int)raw_len)
        fail_halt("ERR LZ4\r\n");

    sum = sum_words((const uint32_t *)MAC_ROM_DST, raw_len >> 2);
    if (sum != expect_sum)
        fail_halt("ERR SUM\r\n");

    /* Unpack NuBus Slot $9 / $A / $C / $D Decl ROMs if PMDR container exists */
    {
        uint32_t pmdr[8];
        spi_read_flash(decl_off, pmdr, 32U);
        if (pmdr[0] == PMDR_MAGIC) {
            uint32_t s9_off = decl_off + 32U;
            uint32_t sa_off = s9_off + ((pmdr[2] + 3U) & ~3U);
            load_decl_rom(s9_off, pmdr[1], pmdr[2], pmdr[3], 0xFA000000U, SYS_SLOT9_EN, "SLOT9 OK\r\n");
            load_decl_rom(sa_off, pmdr[4], pmdr[5], pmdr[6], 0xFB000000U, SYS_SLOTA_EN, "SLOTA OK\r\n");
            if (pmdr[7] == PMDR_EXT_SLOTC || pmdr[7] == PMDR_EXT_SLOTCD) {
                uint32_t sc_hdr[3];
                uint32_t sc_off = sa_off + ((pmdr[5] + 3U) & ~3U);
                spi_read_flash(sc_off, sc_hdr, 12U);
                load_decl_rom(sc_off + 12U, sc_hdr[0], sc_hdr[1], sc_hdr[2],
                              0xFD000000U, SYS_SLOTC_EN, "SLOTC OK\r\n");
                if (pmdr[7] == PMDR_EXT_SLOTCD) {
                    uint32_t sd_hdr[3];
                    uint32_t sd_off = sc_off + 12U + ((sc_hdr[1] + 3U) & ~3U);
                    spi_read_flash(sd_off, sd_hdr, 12U);
                    load_decl_rom(sd_off + 12U, sd_hdr[0], sd_hdr[1], sd_hdr[2],
                                  0xFE000000U, SYS_SLOTD_EN, "SLOTD OK\r\n");
                }
            }
        }
    }

    /* Probe optional 4 MB Flash PMRD header only; defer LZ4 unpack to Slot $9 on demand */
    SYS_ROMDISK = 0U;
    SYS_RD_PAGE = 0U;
    {
        uint32_t rdhdr[4];
        spi_read_flash(rd_off, rdhdr, 16U);
        if (rdhdr[0] == PMRD_MAGIC) {
            uint32_t rd_raw = rdhdr[1];
            uint32_t rd_lz4 = rdhdr[2];
            if (rd_raw > 0U && rd_raw <= MAX_RD_BYTES && (rd_raw & 511U) == 0U &&
                rd_lz4 > 0U && rd_lz4 <= MAX_RD_LZ4) {
                SYS_ROMDISK = (rd_raw >> 9) | SYS_RD_FLAG_FLASH;
                uart_puts("ROMDISK OK\r\n");
            }
        }
    }

    /* Seed 256-byte PRAM once on FPGA power-up: prefer 4 MB SPI config sector,
     * then packed PRAM image, then default IIci + Slot $9 PRAM.
     * Preserve live PRAM across 4 s hard resets and soft power-off/on cycles.
     */
    if ((SYS_PWR & (1U << 8)) == 0U) {
        uint8_t seeded = 0U;
        if (rom_off == FLASH_ROM_OFF_4MB) {
            uint32_t *cfg = (uint32_t *)SPI_STAGING;
            spi_read_flash(FLASH_CFG_OFF_4MB, cfg, 272U);
            if (cfg[0] == PTCF_MAGIC && (cfg[2] & 1U) != 0U) {
                uint32_t exp = cfg[0] + cfg[1] + cfg[2] + sum_words(&cfg[4], 64U);
                if (cfg[3] == exp) {
                    uint8_t *pram_buf = SPI_STAGING + 16U;
                    for (i = 0U; i < 256U; i++) {
                        SYS_PRAM_ADDR = i;
                        SYS_PRAM_DATA = pram_buf[i];
                    }
                    SYS_PRAM_ADDR = (1U << 16);
                    seeded = 1U;
                    uart_puts("CFG PRAM\r\n");
                }
            }
        }
        if (!seeded) {
            uint32_t pram_magic = 0U;
            spi_read_flash(pram_off, &pram_magic, 4U);
            if (pram_magic == PRAM_MAGIC) {
                uint8_t *pram_buf = SPI_STAGING;
                spi_read_flash(pram_off + 4U, (uint32_t *)pram_buf, 256U);
                for (i = 0U; i < 256U; i++) {
                    SYS_PRAM_ADDR = i;
                    SYS_PRAM_DATA = pram_buf[i];
                }
                SYS_PRAM_ADDR = (1U << 16); /* clear dirty flag */
                uart_puts("PRAM SEED\r\n");
            } else if ((SYS_CTRL & SYS_SLOT9_EN) != 0U) {
                static const uint8_t s9_pram_addrs[] = {
                    0x01U,
                    0x08U, 0x09U, 0x0AU, 0x0BU,
                    0x0CU, 0x0DU, 0x0EU, 0x0FU,
                    0x10U, 0x13U, 0x14U, 0x15U, 0x16U, 0x17U,
                    0x76U, 0x77U, 0x78U, 0x79U, 0x7AU, 0x7BU
                };
                static const uint8_t s9_pram_vals[] = {
                    0x80U,
                    0x13U, 0x88U, 0x00U, 0x4CU,
                    0x4EU, 0x75U, 0x4DU, 0x63U,
                    0xA8U, 0x22U, 0xCCU, 0x0AU, 0xCCU, 0x0AU,
                    0x00U, 0x01U, 0x00U, 0x00U, 0x09U, 0x80U
                };
                for (i = 0U; i < (uint32_t)sizeof(s9_pram_addrs); i++) {
                    SYS_PRAM_ADDR = s9_pram_addrs[i];
                    SYS_PRAM_DATA = s9_pram_vals[i];
                }
                SYS_PRAM_ADDR = (1U << 16); /* clear dirty flag */
            }
        }
        SYS_PWR = (1U << 8);
    }

    BANKB_WLSC = WLSC_MAGIC;
    if ((sense == 10U || sense == 11U || sense == 12U) && ((SYS_CTRL & SYS_SLOTC_EN) == 0U))
        sense = 6U;

    IDT_WORD = (sense == 2U || sense == 12U) ? IDT_WORD_1024X768 :
               (sense == 11U)                ? IDT_WORD_800X600  : IDT_WORD_640X480;
    while (IDT_STAT & 1U) {
    }

    if (sense == 10U || sense == 11U || sense == 12U) {
        uint32_t is_512 = (sense == 12U) ? 1U : 0U;
        uint32_t is_800 = (sense == 11U) ? 1U : 0U;
        vram_fill_rows(0x01F00000U, 0U,
                       is_512 ? 384U : (is_800 ? 600U : 480U),
                       is_512 ? 16U  : (is_800 ? 28U  : 20U),
                       0x55555555U, 0xAAAAAAAAU);
        SYS_VIDEO = (is_512 << 11) | (1U << 10) | (is_800 << 9) | (1U << 8) | (1U << 3) | 7U;
    } else {
        SYS_VIDEO = (1U << 10) | (1U << 3) | (sense & 7U);
    }

    cache_flush_sync();
    GPIO_OUT = 0x72U; /* Green LED: Mac ROM handoff */
    uart_puts("ROM OK\r\n");

    /* Write-protect ROM shadows and drop boot/ROM overlays so Bank A starts at $0 */
    {
        uint32_t ctrl = SYS_CTRL;
        ctrl &= ~(SYS_BOOT_OVL | SYS_ROM_OVL);
        ctrl |= SYS_ROM_WP | SYS_MMU_32BIT | SYS_CACHE_EN | SYS_PMMU_EN;
        SYS_CTRL = ctrl;
    }

    {
        void (*entry)(void) = (void (*)(void))(uintptr_t)MAC_ROM_HDR[1];
        entry();
    }
}
