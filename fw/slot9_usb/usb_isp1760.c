/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68020 Position-Independent NXP ISP1760BE + USB2513 Host Controller Driver */

#include "usb9_state.h"

#define ISP_USBCMD         0x0020u
#define ISP_CONFIGFLAG     0x0060u
#define ISP_PORTSC1        0x0064u
#define ISP_ISO_SKIP       0x0134u
#define ISP_INT_DONE       0x0140u
#define ISP_INT_SKIP       0x0144u
#define ISP_INT_LAST       0x0148u
#define ISP_ATL_DONE       0x0150u
#define ISP_ATL_SKIP       0x0154u
#define ISP_ATL_LAST       0x0158u
#define ISP_HW_MODE_CTRL   0x0300u
#define ISP_CHIP_ID        0x0304u
#define ISP_SCRATCH        0x0308u
#define ISP_SW_RESET       0x030Cu
#define ISP_BUFFER_STATUS  0x0334u
#define ISP_MEMORY_REG     0x033Cu
#define ISP_PORT1_CTRL     0x0374u

#define USB_BRIDGE_CTRL     0x40000u
#define USB_BRIDGE_STATUS   0x40004u
#define USB_BRIDGE_DCM_OK   (1u << 0)
#define USB_BRIDGE_CAP_SWAP (1u << 5)
#define USB_BRIDGE_CAP_DMA  (1u << 6)
#define USB_BRIDGE_WS_FAST  0x0249u /* reg=1, mem_rd=1, mem_wr=1, rec=1 (60ns @ 16.67 MHz) */
#define USB_BRIDGE_WS_SAFE  0x0251u /* reg=1, mem_rd=2, mem_wr=1, rec=1 (120ns rd fallback) */
#define USB_BRIDGE_WS_DEF   0x029Au /* RTL reset default */
#define UHUB_I2C_OUT        0x40008u
#define UHUB_I2C_SCL_OE_N   (1u << 0)
#define UHUB_I2C_SDA_OE_N   (1u << 1)
#define USB_DMA_ADDR        0x40010u
#define USB_DMA_ISP         0x40014u
#define USB_DMA_CMD         0x40018u
#define USB_DMA_BUSY        (1u << 0)
#define USB_DMA_TX          (1u << 16)
#define USB_DMA_SWAP        (1u << 17)
#define ISP_SWAP_OFF        0x50000u

#define SYS_TIME_US_OFF    0x001Cu

#define GPIO_OUT_OFF       0x0000u
#define GPIO_USB_RST_N     (1u << 4)
#define GPIO_UHUB_RST_N    (1u << 5)
#define GPIO_ETH_RST_N     (1u << 6)

#define ISP_INT_PTD0_OFF   0x0800u
#define ISP_ATL_PTD0_OFF   0x0C00u
#define ISP_ATL_PAY_OFF    0x2400u
#define ISP_ATL_MAX_CHUNK  16384u
#define ISP_INT_PAY_OFF    0x2000u

#define TOK_OUT            0u
#define TOK_IN             1u
#define TOK_SETUP          2u

#define EPT_CTRL           0u
#define EPT_BULK           2u
#define EPT_INT            3u

static inline uint32_t isp_rd32(const usb9_state_t *st, uint32_t off)
{
    return *(volatile uint32_t *)(usb9_slot_base(st->slot) + off);
}

static inline void isp_wr32(const usb9_state_t *st, uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(usb9_slot_base(st->slot) + off) = val;
}

static inline uint32_t time_us(void)
{
    return *(volatile uint32_t *)(usb9_sys_base() + SYS_TIME_US_OFF);
}

static void delay_us(uint32_t us)
{
    uint32_t t0 = time_us();
    while ((uint32_t)(time_us() - t0) < us) {
    }
}

static void delay_ms(uint32_t ms)
{
    delay_us(ms * 1000u);
}

static void mem_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0u; i < n; i++)
        p[i] = 0u;
}

#if PANOMAC_UART_DEBUG
__attribute__((noinline))
static uint8_t usb_dbg_on(void)
{
    return pm_dbg_enabled(usb9_sys_base());
}

static void usb_uart_putc_raw(char c)
{
    uint32_t base = usb9_gpio_base();
    while ((*(volatile uint32_t *)(base + 0x14u)) & 1u) {
    }
    *(volatile uint32_t *)(base + 0x10u) = (uint32_t)(uint8_t)c;
}

static void usb_uart_puts_local(const char *s)
{
    while (*s)
        usb_uart_putc_raw(*s++);
}

void usb_delay_ms(uint32_t ms)
{
    delay_ms(ms);
}

void usb_uart_puts(const char *s)
{
    if (!usb_dbg_on())
        return;
    usb_uart_puts_local(s);
}

void usb_uart_hex(uint32_t v, uint8_t digits)
{
    static const char hex[] = "0123456789abcdef";
    if (!usb_dbg_on())
        return;
    for (int8_t i = (int8_t)(digits - 1u); i >= 0; i--)
        usb_uart_putc_raw(hex[(v >> ((uint8_t)i * 4u)) & 0x0Fu]);
}

void usb_uart_dec(uint32_t v)
{
    char buf[10];
    uint8_t n = 0u;
    if (!usb_dbg_on())
        return;
    if (v == 0u) {
        usb_uart_putc_raw('0');
        return;
    }
    while (v > 0u && n < (uint8_t)sizeof(buf)) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0u)
        usb_uart_putc_raw(buf[--n]);
}

static void usb_uart_dec2(uint8_t v)
{
    usb_uart_putc_raw((char)('0' + (v / 10u) % 10u));
    usb_uart_putc_raw((char)('0' + (v % 10u)));
}

static void read_usb_string(usb9_state_t *st, const usb_device_t *dev,
                            uint8_t str_idx, char *out, uint8_t max_len)
{
    if (max_len == 0u)
        return;
    out[0] = 0;
    if (str_idx == 0u)
        return;

    uint8_t sbuf[64];
    mem_zero(sbuf, (uint32_t)sizeof(sbuf));
    int rc = usb_ctrl_xfer(st, dev, 0x80u, 0x06u,
                           (uint16_t)(0x0300u | str_idx), 0x0409u,
                           sbuf, (uint16_t)sizeof(sbuf));
    if (rc < 4 || sbuf[1] != 0x03u)
        return;

    uint8_t blen = sbuf[0];
    if (blen > (uint8_t)rc)
        blen = (uint8_t)rc;
    uint8_t o = 0u;
    for (uint8_t i = 2u; (uint8_t)(i + 1u) < blen && (uint8_t)(o + 1u) < max_len; i += 2u) {
        uint8_t lo = sbuf[i];
        uint8_t hi = sbuf[i + 1u];
        out[o++] = (hi == 0u && lo >= 0x20u && lo < 0x7Fu) ? (char)lo : '.';
    }
    out[o] = 0;
}

static void log_usb_dev(const usb_device_t *dev, const char *mfg, const char *prod)
{
    const char *spd = (dev->speed == USB_SPEED_HIGH) ? "HS" :
                      (dev->speed == USB_SPEED_LOW)  ? "LS" : "FS";
    usb_uart_puts_local("USB: Bus 001 Dev ");
    usb_uart_dec2(dev->addr);
    usb_uart_puts_local(" (");
    usb_uart_puts_local(spd);
    usb_uart_puts_local(" p");
    usb_uart_putc_raw((char)('0' + (dev->parent_addr % 10u)));
    usb_uart_putc_raw('.');
    usb_uart_putc_raw((char)('0' + (dev->parent_port % 10u)));
    usb_uart_puts_local("): ID ");
    usb_uart_hex(dev->vid, 4u);
    usb_uart_putc_raw(':');
    usb_uart_hex(dev->pid, 4u);
    if (dev->is_hub) {
        usb_uart_puts_local(" Hub(");
        usb_uart_putc_raw((char)('0' + (dev->hub_ports % 10u)));
        usb_uart_puts_local(" ports)");
    }
    if (dev->has_hid) {
        uint8_t has_kbd = 0u, has_mouse = 0u;
        for (uint8_t e = 0u; e < dev->hid_ep_count; e++) {
            if (dev->hid_eps[e].subclass == 1u && dev->hid_eps[e].proto == 1u)
                has_kbd = 1u;
            else if (dev->hid_eps[e].subclass == 1u && dev->hid_eps[e].proto == 2u)
                has_mouse = 1u;
        }
        usb_uart_puts_local(" HID(");
        if (has_kbd && has_mouse)
            usb_uart_puts_local("Kbd+Mouse");
        else if (has_kbd)
            usb_uart_puts_local("Kbd");
        else if (has_mouse)
            usb_uart_puts_local("Mouse");
        else
            usb_uart_puts_local("Dev");
        usb_uart_putc_raw(')');
    }
    if (dev->has_msc) {
        usb_uart_puts_local((dev->msc_subclass == 0x04u) ? " MSC(UFI)" : " MSC(BOT)");
    }
    if (!dev->is_hub && !dev->has_hid && !dev->has_msc)
        usb_uart_puts_local(" Dev");
    if ((mfg && mfg[0]) || (prod && prod[0])) {
        usb_uart_puts_local(" [");
        if (mfg && mfg[0]) {
            usb_uart_puts_local(mfg);
            if (prod && prod[0])
                usb_uart_putc_raw(' ');
        }
        if (prod && prod[0])
            usb_uart_puts_local(prod);
        usb_uart_putc_raw(']');
    }
    usb_uart_puts_local("\r\n");
}

static void log_usb_device(usb9_state_t *st, const usb_device_t *dev,
                           uint8_t i_mfg, uint8_t i_prod)
{
    if (!usb_dbg_on())
        return;
    char mfg_str[32], prod_str[32];
    read_usb_string(st, dev, i_mfg,  mfg_str,  (uint8_t)sizeof(mfg_str));
    read_usb_string(st, dev, i_prod, prod_str, (uint8_t)sizeof(prod_str));
    log_usb_dev(dev, mfg_str, prod_str);
}
#else
void usb_delay_ms(uint32_t ms)
{
    delay_ms(ms);
}

static inline void log_usb_device(usb9_state_t *st, const usb_device_t *dev,
                                  uint8_t i_mfg, uint8_t i_prod)
{
    (void)st;
    (void)dev;
    (void)i_mfg;
    (void)i_prod;
}
#endif

typedef uint32_t __attribute__((may_alias, aligned(1))) isp_u32_ua_t;

static inline uint32_t bswap32(uint32_t v)
{
#if defined(__m68k__) && !defined(HOST_UNIT_TEST)
    __asm__ ("rol.w #8, %0\n\tswap %0\n\trol.w #8, %0" : "+d"(v));
    return v;
#else
    return ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) |
           ((v & 0x00FF0000u) >> 8)  | ((v & 0xFF000000u) >> 24);
#endif
}

static void isp_ptd_write(const usb9_state_t *st, uint16_t off, const uint32_t *ptd, uint32_t nwords)
{
    volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(usb9_slot_base(st->slot) + off);
    for (uint32_t i = 0u; i < nwords; i++)
        dst[i] = ptd[i];
}

static void isp_ptd_read(const usb9_state_t *st, uint16_t off, uint32_t *ptd, uint32_t nwords)
{
    uint32_t sbase = usb9_slot_base(st->slot);
    *(volatile uint32_t *)(uintptr_t)(sbase + ISP_MEMORY_REG) = (uint32_t)(off & ~7u);
    delay_us(2u);
    volatile uint32_t *src = (volatile uint32_t *)(uintptr_t)(sbase + off);
    for (uint32_t i = 0u; i < nwords; i++)
        ptd[i] = src[i];
}

static int usb_translate_span(uint32_t log_addr, uint32_t span_bytes,
                              uint32_t dma_stat, uint32_t *phys_out)
{
    uint32_t vram_32k   = (dma_stat >> 12) & 0x1Fu;
    uint8_t  mmu_active = (uint8_t)((dma_stat >> 17) & 1u);
    uint8_t  mmu_32bit  = (uint8_t)((dma_stat >> 18) & 1u);
    uint32_t vram_bytes = vram_32k << 15;
    uint32_t a          = mmu_32bit ? log_addr : (log_addr & 0x00FFFFFFu);

    if (span_bytes == 0u || (a & 15u) != 0u)
        return 0;
    if (mmu_32bit ? (a >= 0x02000000u) : (a >= 0x00800000u))
        return 0;
    if (!mmu_active) {
        if ((a + span_bytes) <= 0x00800000u) {
            *phys_out = a;
            return 1;
        }
        return 0;
    }
    if (vram_32k == 0u) {
        if ((a + span_bytes) <= 0x01800000u) {
            *phys_out = a;
            return 1;
        }
        return 0;
    }

    uint32_t b_main_end = 0x00800000u - vram_bytes;
    uint32_t a_end      = 0x01800000u - (vram_bytes << 1);
    uint32_t ram_top    = 0x01800000u - vram_bytes;

    if (a < b_main_end) {
        if ((a + span_bytes) <= b_main_end) {
            *phys_out = 0x01000000u + a;
            return 1;
        }
    } else if (a < a_end) {
        if ((a + span_bytes) <= a_end) {
            *phys_out = (a - b_main_end) + vram_bytes;
            return 1;
        }
    } else if (a < ram_top) {
        if ((a + span_bytes) <= ram_top) {
            *phys_out = a + vram_bytes;
            return 1;
        }
    }
    return 0;
}

static void isp_dma_run(uint32_t sbase, uint16_t isp_off, uint32_t phys,
                        uint32_t dma_bytes, uint8_t is_tx)
{
    *(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_ADDR) = phys;
    *(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_ISP)  = (uint32_t)isp_off;
    *(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_CMD)  =
        (is_tx ? USB_DMA_TX : 0u) | USB_DMA_SWAP | (dma_bytes >> 4);
    while ((*(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_CMD)) & USB_DMA_BUSY) {
    }
}

static void isp_mem_write(const usb9_state_t *st, uint16_t off, const void *src, uint32_t len)
{
    uint32_t sbase   = usb9_slot_base(st->slot);
    const uint8_t *p = (const uint8_t *)src;
    uint32_t i       = 0u;

    if ((off & 3u) == 0u) {
        if (st->bus.has_hw_dma && len >= 64u && (((uintptr_t)src & 3u) == 0u)) {
            uint32_t head      = (16u - ((uint32_t)(uintptr_t)src & 15u)) & 15u;
            uint32_t dma_bytes = (len - head) & ~15u;
            uint32_t dma_stat  = *(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_CMD);
            uint32_t phys      = 0u;
            if (dma_bytes >= 16u && !(dma_stat & USB_DMA_BUSY) &&
                usb_translate_span((uint32_t)(uintptr_t)src + head, dma_bytes, dma_stat, &phys)) {
                volatile uint32_t *dst    = (volatile uint32_t *)(uintptr_t)(sbase + ISP_SWAP_OFF + off);
                const isp_u32_ua_t *src32 = (const isp_u32_ua_t *)src;
                while (i < head) {
                    *dst++ = *src32++;
                    i += 4u;
                }
                isp_dma_run(sbase, (uint16_t)(off + head), phys, dma_bytes, 1u);
                i += dma_bytes;
            }
        }

        const isp_u32_ua_t *src32 = (const isp_u32_ua_t *)(p + i);
        uint32_t nwords           = (len - i) >> 2;
        if (st->bus.has_hw_swap) {
            volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(sbase + ISP_SWAP_OFF + off + i);
            while (nwords >= 4u) {
                dst[0] = src32[0];
                dst[1] = src32[1];
                dst[2] = src32[2];
                dst[3] = src32[3];
                dst   += 4;
                src32 += 4;
                nwords -= 4u;
                i     += 16u;
            }
            while (nwords-- > 0u) {
                *dst++ = *src32++;
                i += 4u;
            }
        } else {
            volatile uint32_t *dst = (volatile uint32_t *)(uintptr_t)(sbase + off + i);
            while (nwords-- > 0u) {
                *dst++ = bswap32(*src32++);
                i += 4u;
            }
        }
    }

    for (; i < len; i += 4u) {
        uint32_t w = 0u;
        for (uint32_t b = 0u; b < 4u && (i + b) < len; b++)
            w |= ((uint32_t)p[i + b]) << (b * 8u);
        *(volatile uint32_t *)(uintptr_t)(sbase + off + i) = w;
    }
}

static void isp_mem_read(const usb9_state_t *st, uint16_t off, void *dst, uint32_t len)
{
    uint32_t sbase = usb9_slot_base(st->slot);
    uint8_t *p     = (uint8_t *)dst;
    uint16_t base  = (uint16_t)(off & ~7u);
    uint32_t end   = (uint32_t)off + len;
    *(volatile uint32_t *)(uintptr_t)(sbase + ISP_MEMORY_REG) = (uint32_t)base;
    delay_us(2u);

    if ((off & 7u) == 0u) {
        uint32_t done = 0u;
        if (st->bus.has_hw_dma && len >= 64u && (((uintptr_t)dst & 3u) == 0u)) {
            uint32_t head      = (16u - ((uint32_t)(uintptr_t)dst & 15u)) & 15u;
            uint32_t dma_bytes = (len - head) & ~15u;
            uint32_t dma_stat  = *(volatile uint32_t *)(uintptr_t)(sbase + USB_DMA_CMD);
            uint32_t phys      = 0u;
            if (dma_bytes >= 16u && !(dma_stat & USB_DMA_BUSY) &&
                usb_translate_span((uint32_t)(uintptr_t)dst + head, dma_bytes, dma_stat, &phys)) {
                volatile uint32_t *sram = (volatile uint32_t *)(uintptr_t)(sbase + ISP_SWAP_OFF + off);
                isp_u32_ua_t *d32       = (isp_u32_ua_t *)dst;
                while (done < head) {
                    *d32++ = *sram++;
                    done += 4u;
                }
                isp_dma_run(sbase, (uint16_t)(off + head), phys, dma_bytes, 0u);
                done += dma_bytes;
            }
        }

        isp_u32_ua_t *dst32 = (isp_u32_ua_t *)(p + done);
        uint32_t nwords     = (len - done) >> 2;
        if (st->bus.has_hw_swap) {
            volatile uint32_t *sram = (volatile uint32_t *)(uintptr_t)(sbase + ISP_SWAP_OFF + off + done);
            while (nwords >= 4u) {
                dst32[0] = sram[0];
                dst32[1] = sram[1];
                dst32[2] = sram[2];
                dst32[3] = sram[3];
                sram   += 4;
                dst32  += 4;
                nwords -= 4u;
                done   += 16u;
            }
            while (nwords-- > 0u) {
                *dst32++ = *sram++;
                done += 4u;
            }
        } else {
            volatile uint32_t *sram = (volatile uint32_t *)(uintptr_t)(sbase + off + done);
            while (nwords-- > 0u) {
                *dst32++ = bswap32(*sram++);
                done += 4u;
            }
        }
        if (done < len) {
            uint32_t w = *(volatile uint32_t *)(uintptr_t)(sbase + off + done);
            for (uint32_t b = 0u; done < len; b++, done++)
                p[done] = (uint8_t)(w >> (b * 8u));
        }
        return;
    }

    for (uint32_t cur = base; cur < end; cur += 4u) {
        uint32_t w = *(volatile uint32_t *)(uintptr_t)(sbase + cur);
        for (uint32_t b = 0u; b < 4u; b++) {
            uint32_t pos = cur + b;
            if (pos >= off && pos < end)
                p[pos - off] = (uint8_t)(w >> (b * 8u));
        }
    }
}

static void build_ptd(uint32_t ptd[8], const usb_device_t *dev,
                      uint8_t ep, uint8_t token, uint8_t ep_type,
                      uint16_t mps, uint16_t len, uint8_t dt,
                      uint8_t ping, uint16_t pay_off, uint8_t uframe, uint8_t rl)
{
    uint32_t split = (dev->speed != USB_SPEED_HIGH) ? 1u : 0u;
    uint32_t se    = (dev->speed == USB_SPEED_LOW) ? 2u : 0u;
    uint16_t dsa   = (uint16_t)((pay_off - 0x0400u) >> 3);

    ptd[0] = 1u |
             (((uint32_t)len & 0x7FFFu) << 3) |
             (((uint32_t)mps & 0x7FFu) << 18) |
             (1u << 29) |
             (((uint32_t)ep & 1u) << 31);

    ptd[1] = (((uint32_t)ep >> 1) & 7u) |
             (((uint32_t)dev->addr & 0x7Fu) << 3) |
             (((uint32_t)token & 3u) << 10) |
             (((uint32_t)ep_type & 3u) << 12);
    if (split) {
        ptd[1] |= (1u << 14) |
                  ((se & 3u) << 16) |
                  (((uint32_t)dev->tt_port & 0x7Fu) << 18) |
                  (((uint32_t)dev->tt_hub & 0x7Fu) << 25);
    }

    ptd[2] = ((uint32_t)uframe & 0xFFu) |
             (((uint32_t)dsa & 0xFFFFu) << 8) |
             (((uint32_t)rl & 0xFu) << 25);

    ptd[3] = (1u << 31) |
             (((dev->speed == USB_SPEED_HIGH && token == TOK_OUT) ? ((uint32_t)(ping & 1u) << 26) : 0u)) |
             (((uint32_t)dt & 1u) << 25) |
             (3u << 23) |
             (((uint32_t)rl & 0xFu) << 19);

    ptd[4] = (ep_type == EPT_INT) ? 0x01u : 0u;
    ptd[5] = (split && ep_type == EPT_INT) ? 0xFFu : 0u;
    ptd[6] = 0u;
    ptd[7] = 0u;
}

static int isp_run_atl(usb9_state_t *st, const usb_device_t *dev,
                       uint8_t ep, uint8_t token, uint8_t ep_type,
                       uint16_t mps, uint8_t *dt_io, void *data, uint16_t len)
{
    uint8_t  rl   = (dev->speed == USB_SPEED_HIGH) ? 15u : 0u;
    uint8_t  dt   = dt_io ? *dt_io : 0u;
    uint8_t  ping = 0u;
    uint16_t done = 0u;
    uint16_t rem  = len;
    uint8_t *buf  = (uint8_t *)data;
    uint32_t t_start = time_us();

    for (;;) {
        uint32_t ptd[8];
        build_ptd(ptd, dev, ep, token, ep_type, mps, rem, dt, ping, ISP_ATL_PAY_OFF, 0u, rl);

        if (rem > 0u && token != TOK_IN)
            isp_mem_write(st, ISP_ATL_PAY_OFF, buf + done, rem);

        (void)isp_rd32(st, ISP_ATL_DONE);
        isp_ptd_write(st, ISP_ATL_PTD0_OFF + 4u, &ptd[1], 7u);
        isp_wr32(st, ISP_ATL_PTD0_OFF, ptd[0]);
        isp_wr32(st, ISP_ATL_SKIP, 0xFFFFFFFEu);
        isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) | 0x01u);

        uint32_t ptd_rb[4] = {0u, 0u, 0u, 0u};
        uint32_t t0        = time_us();
        uint32_t polls     = 0u;
        int      timed_out = 0;

        while ((isp_rd32(st, ISP_ATL_DONE) & 1u) == 0u) {
            if (polls >= 64u)
                delay_us((polls < 72u) ? 4u : 20u);
            uint32_t elapsed = (uint32_t)(time_us() - t0);
            if (elapsed > 250000u && (polls & 0xFFu) == 0u) {
                isp_ptd_read(st, ISP_ATL_PTD0_OFF, ptd_rb, 4u);
                if ((ptd_rb[0] & 1u) == 0u && (ptd_rb[3] & 0x80000000u) == 0u)
                    break;
            }
            polls++;
            if (elapsed > 3000000u) {
                timed_out = 1;
                break;
            }
        }

        isp_ptd_read(st, ISP_ATL_PTD0_OFF, ptd_rb, 4u);
        (void)isp_rd32(st, ISP_ATL_DONE);
        uint32_t dw3 = ptd_rb[3];
        st->bus.last_dw3 = dw3;
        isp_wr32(st, ISP_ATL_SKIP, 0xFFFFFFFFu);
        isp_wr32(st, ISP_ATL_PTD0_OFF, 0u);
        isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) & ~0x01u);

        dt   = (uint8_t)((dw3 >> 25) & 1u);
        ping = (uint8_t)((dw3 >> 26) & 1u);
        if (timed_out) {
            if (dt_io) *dt_io = dt;
            return -1;
        }
        if (dw3 & (1u << 30)) {
            if (dt_io) *dt_io = dt;
            return -2;
        }
        if (dw3 & ((1u << 29) | (1u << 28))) {
            if (dt_io) *dt_io = dt;
            return -3;
        }

        uint16_t xferred = (uint16_t)(dw3 & 0x7FFFu);
        if (xferred > rem)
            xferred = rem;
        if (xferred > 0u && token == TOK_IN)
            isp_mem_read(st, ISP_ATL_PAY_OFF, buf + done, xferred);
        done = (uint16_t)(done + xferred);
        rem  = (uint16_t)(rem - xferred);

        uint8_t short_in = (token == TOK_IN && xferred > 0u && mps > 0u && (xferred % mps) != 0u);
        uint8_t nak_exhausted = (rl > 0u && !short_in &&
                                 ((dw3 >> 19) & 0x0Fu) == 0u &&
                                 (dw3 & 0x78000000u) == 0u && rem > 0u);
        if (!nak_exhausted && ((dw3 & (1u << 31)) == 0u || (len > 0u && rem == 0u)))
            break;
        if ((uint32_t)(time_us() - t_start) > 8000000u) {
            if (dt_io) *dt_io = dt;
            return -1;
        }
        delay_us(50u);
    }

    if (dt_io) *dt_io = dt;
    return (int)done;
}

static int ctrl_xfer_once(usb9_state_t *st, const usb_device_t *dev,
                          uint8_t bmRequestType, uint8_t bRequest,
                          uint16_t wValue, uint16_t wIndex,
                          void *data, uint16_t wLength)
{
    uint8_t setup[8];
    setup[0] = bmRequestType;
    setup[1] = bRequest;
    setup[2] = (uint8_t)(wValue & 0xFFu);
    setup[3] = (uint8_t)(wValue >> 8);
    setup[4] = (uint8_t)(wIndex & 0xFFu);
    setup[5] = (uint8_t)(wIndex >> 8);
    setup[6] = (uint8_t)(wLength & 0xFFu);
    setup[7] = (uint8_t)(wLength >> 8);

    uint8_t dt = 0u;
    int rc = isp_run_atl(st, dev, 0u, TOK_SETUP, EPT_CTRL, dev->ep0_mps, &dt, setup, 8u);
    if (rc < 0)
        return rc;

    uint16_t max_chunk = (dev->speed != USB_SPEED_HIGH && dev->ep0_mps > 0u)
                         ? (uint16_t)dev->ep0_mps : 512u;
    uint16_t rem    = wLength;
    uint8_t *p      = (uint8_t *)data;
    uint8_t  dir_in = (bmRequestType & 0x80u) ? 1u : 0u;
    dt = 1u;
    while (rem > 0u) {
        uint16_t chunk = (rem > max_chunk) ? max_chunk : rem;
        rc = isp_run_atl(st, dev, 0u, dir_in ? TOK_IN : TOK_OUT, EPT_CTRL,
                         dev->ep0_mps, &dt, p, chunk);
        if (rc < 0)
            return rc;
        p   += rc;
        rem -= (uint16_t)rc;
        if ((uint16_t)rc < chunk)
            break;
    }

    uint8_t st_dt = 1u;
    rc = isp_run_atl(st, dev, 0u, dir_in ? TOK_OUT : TOK_IN, EPT_CTRL,
                     dev->ep0_mps, &st_dt, 0, 0u);
    if (rc < 0)
        return rc;
    return (int)(p - (uint8_t *)data);
}

int usb_ctrl_xfer(usb9_state_t *st, const usb_device_t *dev,
                  uint8_t bmRequestType, uint8_t bRequest,
                  uint16_t wValue, uint16_t wIndex,
                  void *data, uint16_t wLength)
{
    int rc = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        rc = ctrl_xfer_once(st, dev, bmRequestType, bRequest, wValue, wIndex, data, wLength);
        if (rc >= 0)
            return rc;
        delay_ms(2u);
    }
    return rc;
}

int usb_bulk_xfer(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint8_t dir_in,
                  uint16_t mps, uint8_t *dt_io, void *data, uint32_t len)
{
    uint32_t max_chunk = (dev->speed != USB_SPEED_HIGH && mps > 0u) ? (uint32_t)mps : ISP_ATL_MAX_CHUNK;
    if (max_chunk > ISP_ATL_MAX_CHUNK)
        max_chunk = ISP_ATL_MAX_CHUNK;
    uint8_t *p   = (uint8_t *)data;
    uint32_t done = 0u;
    while (done < len) {
        uint16_t chunk = (uint16_t)((len - done > max_chunk) ? max_chunk : (len - done));
        int rc = isp_run_atl(st, dev, ep & 0x0Fu, dir_in ? TOK_IN : TOK_OUT,
                             EPT_BULK, mps, dt_io, p + done, chunk);
        if (rc < 0)
            return rc;
        done += (uint32_t)rc;
        if ((uint16_t)rc < chunk)
            break;
    }
    return (int)done;
}

static uint8_t calc_int_uframe(const usb_device_t *dev, uint8_t interval)
{
    if (dev->speed == USB_SPEED_HIGH)
        return 0x08u;
    if (interval >= 16u)
        return 0x40u;
    if (interval >= 8u)
        return 0x20u;
    return 0x08u;
}

static uint32_t highest_set_bit_mask(uint32_t mask)
{
    uint32_t last = 1u;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (mask & (1u << i))
            last = (1u << i);
    }
    return last;
}

int usb_int_in_arm_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot)
{
    if (!st || !dev || slot >= 8u || ep_idx >= dev->hid_ep_count)
        return -1;
    const usb_hid_ep_t *ep = &dev->hid_eps[ep_idx];

    uint16_t mps = ep->mps_in ? ep->mps_in : 8u;
    if (mps > 64u)
        mps = 64u;
    uint16_t ptd_off = (uint16_t)(ISP_INT_PTD0_OFF + (uint16_t)slot * 32u);
    uint16_t pay_off = (uint16_t)(ISP_INT_PAY_OFF + (uint16_t)slot * 64u);
    uint8_t  uframe  = calc_int_uframe(dev, ep->interval);

    uint32_t ptd[8];
    build_ptd(ptd, dev, ep->ep_in & 0x0Fu, TOK_IN, EPT_INT,
              mps, mps, ep->dt_in, 0u, pay_off, uframe, 0u);
    isp_ptd_write(st, (uint16_t)(ptd_off + 4u), &ptd[1], 7u);
    isp_wr32(st, ptd_off, ptd[0]);

    st->bus.int_active_mask |= (1u << slot);
    isp_wr32(st, ISP_INT_LAST, highest_set_bit_mask(st->bus.int_active_mask));
    isp_wr32(st, ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) | 0x02u);
    return 0;
}

int usb_int_in_poll_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot,
                         void *buf, uint16_t max_len)
{
    if (!st || !dev || slot >= 8u || ep_idx >= dev->hid_ep_count)
        return -1;

    uint32_t mask    = (1u << slot);
    uint16_t ptd_off = (uint16_t)(ISP_INT_PTD0_OFF + (uint16_t)slot * 32u);
    uint16_t pay_off = (uint16_t)(ISP_INT_PAY_OFF + (uint16_t)slot * 64u);

    st->bus.int_done_latch |= isp_rd32(st, ISP_INT_DONE);
    uint32_t ptd_rb[4] = {0u, 0u, 0u, 0u};
    int done = ((st->bus.int_done_latch & mask) != 0u);
    if (!done && (st->poll_count & 3u) == 0u) {
        isp_ptd_read(st, ptd_off, ptd_rb, 4u);
        if ((ptd_rb[0] & 1u) == 0u || (ptd_rb[3] & 0x80000000u) == 0u)
            done = 1;
    }
    if (!done)
        return 0;

    st->bus.int_done_latch &= ~mask;
    isp_ptd_read(st, ptd_off, ptd_rb, 4u);
    uint32_t dw3 = ptd_rb[3];

    st->bus.int_active_mask &= ~mask;
    isp_wr32(st, ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(st, ptd_off, 0u);

    dev->hid_eps[ep_idx].dt_in = (uint8_t)((dw3 >> 25) & 1u);

    int out_len = 0;
    if (dw3 & (1u << 30)) {
        out_len = -2;
    } else if (dw3 & ((1u << 29) | (1u << 28))) {
        out_len = -3;
    } else {
        uint16_t n = (uint16_t)(dw3 & 0x7FFFu);
        if (n > max_len)
            n = max_len;
        if (n > 0u && buf)
            isp_mem_read(st, pay_off, buf, n);
        out_len = (int)n;
    }
    (void)usb_int_in_arm_slot(st, dev, ep_idx, slot);
    return out_len;
}

void usb_int_in_clear_slots(usb9_state_t *st)
{
    st->bus.int_active_mask = 0u;
    st->bus.int_done_latch  = 0u;
    isp_wr32(st, ISP_INT_SKIP, 0xFFFFFFFFu);
    isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) & ~0x02u);
}

int usb_int_in_xfer_once(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint16_t mps,
                         uint8_t interval, uint8_t *dt_io, void *buf, uint16_t len,
                         uint32_t timeout_ms)
{
    (void)interval;
    if (!st || !dev || ep == 0u || len == 0u)
        return -1;

    const uint8_t  slot    = 7u;
    const uint32_t mask    = (1u << slot);
    const uint16_t ptd_off = (uint16_t)(ISP_INT_PTD0_OFF + (uint16_t)slot * 32u);
    const uint16_t pay_off = (uint16_t)(ISP_INT_PAY_OFF + (uint16_t)slot * 64u);

    uint16_t eff_mps = mps ? mps : 8u;
    if (eff_mps > 64u)
        eff_mps = 64u;
    uint16_t xlen = (len > 64u) ? 64u : len;
    uint8_t  dt   = dt_io ? *dt_io : 0u;

    uint32_t ptd[8];
    build_ptd(ptd, dev, ep & 0x0Fu, TOK_IN, EPT_INT,
              eff_mps, xlen, dt, 0u, pay_off, 0x08u, 0u);

    st->bus.int_done_latch &= ~mask;
    isp_ptd_write(st, (uint16_t)(ptd_off + 4u), &ptd[1], 7u);
    isp_wr32(st, ptd_off, ptd[0]);
    st->bus.int_active_mask |= mask;
    isp_wr32(st, ISP_INT_LAST, highest_set_bit_mask(st->bus.int_active_mask));
    isp_wr32(st, ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) | 0x02u);

    uint32_t ptd_rb[4] = {0u, 0u, 0u, 0u};
    uint32_t t0        = time_us();
    uint32_t timeout_us = timeout_ms * 1000u;
    uint32_t polls     = 0u;
    int      timed_out = 0;

    for (;;) {
        st->bus.int_done_latch |= isp_rd32(st, ISP_INT_DONE);
        if (st->bus.int_done_latch & mask)
            break;
        if ((++polls & 3u) == 0u) {
            isp_ptd_read(st, ptd_off, ptd_rb, 4u);
            if ((ptd_rb[0] & 1u) == 0u || (ptd_rb[3] & 0x80000000u) == 0u)
                break;
        }
        if ((uint32_t)(time_us() - t0) >= timeout_us) {
            timed_out = 1;
            break;
        }
        delay_us(100u);
    }

    isp_ptd_read(st, ptd_off, ptd_rb, 4u);
    st->bus.int_done_latch &= ~mask;
    st->bus.int_active_mask &= ~mask;
    isp_wr32(st, ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(st, ptd_off, 0u);
    isp_wr32(st, ISP_INT_LAST, st->bus.int_active_mask ? highest_set_bit_mask(st->bus.int_active_mask) : 1u);
    if (st->bus.int_active_mask == 0u)
        isp_wr32(st, ISP_BUFFER_STATUS, isp_rd32(st, ISP_BUFFER_STATUS) & ~0x02u);

    uint32_t dw3 = ptd_rb[3];
    if (dt_io)
        *dt_io = (uint8_t)((dw3 >> 25) & 1u);
    if (timed_out)
        return -1;
    if (dw3 & (1u << 30))
        return -2;
    if (dw3 & ((1u << 29) | (1u << 28)))
        return -3;

    uint16_t n = (uint16_t)(dw3 & 0x7FFFu);
    if (n > xlen)
        n = xlen;
    if (n > 0u && buf)
        isp_mem_read(st, pay_off, buf, n);
    return (int)n;
}

static int alloc_dev_slot(const usb_bus_state_t *bus)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr == 0u)
            return (int)i;
    }
    return -1;
}

static int port_has_child(const usb_bus_state_t *bus, uint8_t hub_addr, uint8_t port)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr != 0u &&
            bus->devs[i].parent_addr == hub_addr &&
            bus->devs[i].parent_port == port)
            return 1;
    }
    return 0;
}

static void remove_dev_idx(usb_bus_state_t *bus, uint8_t idx)
{
    uint8_t addr   = bus->devs[idx].addr;
    uint8_t is_hub = bus->devs[idx].is_hub;
    mem_zero(&bus->devs[idx], (uint32_t)sizeof(bus->devs[idx]));
    if (is_hub && addr != 0u) {
        for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
            if (bus->devs[i].addr != 0u && bus->devs[i].parent_addr == addr)
                remove_dev_idx(bus, i);
        }
    }
}

static void remove_port_subtree(usb_bus_state_t *bus, uint8_t parent_addr, uint8_t parent_port)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr != 0u &&
            bus->devs[i].parent_addr == parent_addr &&
            bus->devs[i].parent_port == parent_port)
            remove_dev_idx(bus, i);
    }
    bus->msc_idx = -1;
    bus->hid_idx = -1;
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr == 0u)
            continue;
        if (bus->devs[i].has_msc && bus->msc_idx < 0)
            bus->msc_idx = (int8_t)i;
        if (bus->devs[i].has_hid && bus->hid_idx < 0)
            bus->hid_idx = (int8_t)i;
    }
}

static int enum_usb_dev(usb9_state_t *st, uint8_t speed,
                        uint8_t parent_addr, uint8_t parent_port,
                        uint8_t tt_hub, uint8_t tt_port, uint8_t depth)
{
    if (depth > 3u)
        return 0;

    int slot_idx = alloc_dev_slot(&st->bus);
    if (slot_idx < 0)
        return 0;

    uint8_t idx = (uint8_t)slot_idx;
    usb_device_t *dev = &st->bus.devs[idx];
    mem_zero(dev, (uint32_t)sizeof(*dev));
    dev->speed       = speed;
    dev->parent_addr = parent_addr;
    dev->parent_port = parent_port;
    dev->tt_hub      = tt_hub;
    dev->tt_port     = tt_port;
    dev->ep0_mps     = (speed == USB_SPEED_HIGH) ? 64u : 8u;

    uint8_t ddesc[18];
    mem_zero(ddesc, (uint32_t)sizeof(ddesc));
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0100u, 0u, ddesc, 8u) < 8)
        return -1;
    if (ddesc[7] >= 8u && ddesc[7] <= 64u)
        dev->ep0_mps = ddesc[7];

    uint8_t new_addr = (uint8_t)(idx + 1u);
    if (usb_ctrl_xfer(st, dev, 0x00u, 0x05u, new_addr, 0u, 0, 0u) < 0)
        return -1;
    delay_ms(2u);
    dev->addr = new_addr;
    if ((uint8_t)(idx + 1u) > st->bus.dev_count)
        st->bus.dev_count = (uint8_t)(idx + 1u);

    uint8_t i_mfg = 0u, i_prod = 0u;
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0100u, 0u, ddesc, 18u) >= 18) {
        dev->vid = (uint16_t)ddesc[8] | ((uint16_t)ddesc[9] << 8);
        dev->pid = (uint16_t)ddesc[10] | ((uint16_t)ddesc[11] << 8);
        i_mfg    = ddesc[14];
        i_prod   = ddesc[15];
        if (ddesc[4] == 0x09u)
            dev->is_hub = 1u;
    }

    uint8_t *cfg = st->sec_buf;
    uint16_t cfg_cap = (uint16_t)sizeof(st->sec_buf);
    mem_zero(cfg, (uint32_t)cfg_cap);
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0200u, 0u, cfg, 9u) < 9)
        return 0;
    uint16_t tot = (uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8);
    if (tot > cfg_cap)
        tot = cfg_cap;
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0200u, 0u, cfg, tot) < (int)tot)
        return 0;

    uint8_t  cfg_val = cfg[5];
    uint8_t  cur_cls = 0u, cur_sub = 0u, cur_prt = 0u, cur_if = 0u, cur_alt = 0u;
    uint16_t cur_hid_rdesc_len = 0u;
    uint32_t pos = 0u;
    while ((pos + 2u) <= tot) {
        uint8_t dlen  = cfg[pos];
        uint8_t dtype = cfg[pos + 1u];
        if (dlen < 2u || (pos + dlen) > tot)
            break;
        if (dtype == 4u && dlen >= 9u) {
            cur_if  = cfg[pos + 2u];
            cur_alt = cfg[pos + 3u];
            cur_cls = cfg[pos + 5u];
            cur_sub = cfg[pos + 6u];
            cur_prt = cfg[pos + 7u];
            cur_hid_rdesc_len = 0u;
            if (cur_cls == 0x09u)
                dev->is_hub = 1u;
        } else if (dtype == 0x21u && dlen >= 9u && cur_cls == 0x03u && cur_alt == 0u) {
            uint8_t ndesc = cfg[pos + 5u];
            for (uint8_t d = 0u; d < ndesc && (6u + (uint16_t)d * 3u + 3u) <= dlen; d++) {
                uint32_t doff = pos + 6u + (uint32_t)d * 3u;
                if (cfg[doff] == 0x22u)
                    cur_hid_rdesc_len = (uint16_t)cfg[doff + 1u] | ((uint16_t)cfg[doff + 2u] << 8);
            }
        } else if (dtype == 5u && dlen >= 7u && cur_alt == 0u) {
            uint8_t  ep_addr = cfg[pos + 2u];
            uint8_t  bm_attr = cfg[pos + 3u] & 3u;
            uint16_t mps     = (uint16_t)cfg[pos + 4u] | ((uint16_t)(cfg[pos + 5u] & 7u) << 8);
            uint8_t  ivl     = cfg[pos + 6u];

            if (cur_cls == 0x08u && (cur_sub == 0x06u || cur_sub == 0x04u) &&
                (cur_prt == 0x50u || cur_prt == 0x00u || cur_prt == 0x01u) &&
                (bm_attr == 2u || (bm_attr == 3u && (ep_addr & 0x80u)))) {
                dev->has_msc      = 1u;
                dev->msc_iface    = cur_if;
                dev->msc_subclass = cur_sub;
                dev->msc_proto    = cur_prt;
                if (bm_attr == 3u) {
                    dev->msc_ep_int   = ep_addr;
                    dev->msc_mps_int  = mps ? mps : 2u;
                    dev->msc_interval = ivl;
                    dev->msc_dt_int   = 0u;
                } else if (ep_addr & 0x80u) {
                    dev->msc_ep_in  = ep_addr;
                    dev->msc_mps_in = mps ? mps : 512u;
                } else {
                    dev->msc_ep_out  = ep_addr;
                    dev->msc_mps_out = mps ? mps : 512u;
                }
            } else if (cur_cls == 0x03u && bm_attr == 3u && (ep_addr & 0x80u)) {
                if (dev->hid_ep_count < USB_MAX_HID_EPS) {
                    usb_hid_ep_t *hep = &dev->hid_eps[dev->hid_ep_count++];
                    hep->iface     = cur_if;
                    hep->subclass  = cur_sub;
                    hep->proto     = cur_prt;
                    hep->ep_in     = ep_addr;
                    hep->interval  = ivl;
                    hep->dt_in     = 0u;
                    hep->mps_in    = mps ? mps : 8u;
                    hep->rdesc_len = cur_hid_rdesc_len;
                }
                dev->has_hid = 1u;
            }
        }
        pos += dlen;
    }

    (void)usb_ctrl_xfer(st, dev, 0x00u, 0x09u, cfg_val, 0u, 0, 0u);
    delay_ms(2u);

    if (dev->has_msc && st->bus.msc_idx < 0)
        st->bus.msc_idx = (int8_t)idx;
    if (dev->has_hid && st->bus.hid_idx < 0)
        st->bus.hid_idx = (int8_t)idx;

    if (dev->is_hub) {
        uint8_t hdesc[16];
        mem_zero(hdesc, (uint32_t)sizeof(hdesc));
        if (usb_ctrl_xfer(st, dev, 0xA0u, 0x06u, 0x2900u, 0u, hdesc, 9u) >= 7) {
            uint8_t  nports   = (hdesc[2] > 7u) ? 7u : hdesc[2];
            dev->hub_ports = nports;
        }
    }

    log_usb_device(st, dev, i_mfg, i_prod);

    if (dev->is_hub && dev->hub_ports > 0u) {
        uint8_t nports = dev->hub_ports;
        for (uint8_t p = 1u; p <= nports; p++)
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 8u, p, 0, 0u); /* PORT_POWER */
        delay_ms(40u);

        for (uint8_t p = 1u; p <= nports; p++) {
            uint8_t pst[4] = {0, 0, 0, 0};
            if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) < 4)
                continue;
            uint16_t ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
            if ((ps & 1u) == 0u)
                continue;

            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 16u, p, 0, 0u);
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 4u, p, 0, 0u); /* PORT_RESET */
            delay_ms(20u);
            for (int t = 0; t < 10; t++) {
                if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) >= 4) {
                    ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
                    if ((ps & (1u << 4)) == 0u && (ps & (1u << 1)) != 0u)
                        break;
                }
                delay_ms(5u);
            }
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 20u, p, 0, 0u);

            uint8_t cspd = USB_SPEED_FULL;
            if (ps & (1u << 9))
                cspd = USB_SPEED_LOW;
            else if (ps & (1u << 10))
                cspd = USB_SPEED_HIGH;

            uint8_t c_hub  = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? dev->addr : dev->tt_hub;
            uint8_t c_port = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? p : dev->tt_port;
            (void)enum_usb_dev(st, cspd, dev->addr, p, c_hub, c_port, (uint8_t)(depth + 1u));
        }
    }
    return 0;
}

int usb_scan_bus(usb9_state_t *st)
{
    usb_int_in_clear_slots(st);
    st->bus.dev_count = 0u;
    st->bus.msc_idx   = -1;
    st->bus.hid_idx   = -1;
    mem_zero(st->bus.devs, (uint32_t)sizeof(st->bus.devs));

    uint32_t psc = isp_rd32(st, ISP_PORTSC1);
    st->bus.portsc1        = psc;
    st->bus.root_connected = (uint8_t)(psc & 1u);
    st->bus.root_enabled   = 0u;
    if (!st->bus.root_connected)
        return 0;

    isp_wr32(st, ISP_PORTSC1, (psc & ~(1u << 2)) | (1u << 8)); /* PORT_RESET */
    delay_ms(50u);
    isp_wr32(st, ISP_PORTSC1, isp_rd32(st, ISP_PORTSC1) & ~(1u << 8));
    delay_ms(10u);

    for (int t = 0; t < 20; t++) {
        psc = isp_rd32(st, ISP_PORTSC1);
        if (psc & (1u << 2))
            break;
        delay_ms(5u);
    }
    st->bus.portsc1      = psc;
    st->bus.root_enabled = (uint8_t)((psc >> 2) & 1u);
    st->bus.root_speed   = USB_SPEED_HIGH;
    if (!st->bus.root_enabled)
        return -1;
    delay_ms(20u);

    return enum_usb_dev(st, USB_SPEED_HIGH, 0u, 1u, 0u, 0u, 0u);
}

int usb_poll_hotplug(usb9_state_t *st)
{
    if (!st)
        return 0;
    if (!st->bus.root_connected || st->bus.dev_count == 0u) {
        if (isp_rd32(st, ISP_PORTSC1) & 1u) {
            (void)usb_scan_bus(st);
            return (st->bus.dev_count > 0u) ? 1 : 0;
        }
        return 0;
    }

    int changed = 0;
    uint8_t scanned = 0u;
    for (uint8_t step = 0u; step < USB_MAX_DEVS && !scanned; step++) {
        uint8_t i = st->bus.hp_dev_idx;
        if (i >= USB_MAX_DEVS)
            i = 0u;
        usb_device_t *dev = &st->bus.devs[i];
        if (dev->addr == 0u || !dev->is_hub || dev->hub_ports == 0u) {
            st->bus.hp_dev_idx = (uint8_t)((i + 1u) % USB_MAX_DEVS);
            st->bus.hp_port    = 1u;
            continue;
        }
        uint8_t p = st->bus.hp_port;
        if (p < 1u || p > dev->hub_ports)
            p = 1u;

        scanned = 1u;
        if (p >= dev->hub_ports) {
            st->bus.hp_dev_idx = (uint8_t)((i + 1u) % USB_MAX_DEVS);
            st->bus.hp_port    = 1u;
        } else {
            st->bus.hp_dev_idx = i;
            st->bus.hp_port    = (uint8_t)(p + 1u);
        }

        uint8_t pst[4] = {0, 0, 0, 0};
        if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) < 4)
            continue;
        uint16_t ps   = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
        uint16_t pc   = (uint16_t)pst[2] | ((uint16_t)pst[3] << 8);
        int      conn = (ps & 1u) ? 1 : 0;
        int      had  = port_has_child(&st->bus, dev->addr, p);
        if ((pc & 1u) == 0u && conn == had)
            continue;

        (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 16u, p, 0, 0u);
        (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 17u, p, 0, 0u);
        if (had) {
#if PANOMAC_UART_DEBUG
            if (usb_dbg_on()) {
                usb_uart_puts_local("USB: disconnect p");
                usb_uart_putc_raw((char)('0' + (dev->addr % 10u)));
                usb_uart_putc_raw('.');
                usb_uart_putc_raw((char)('0' + (p % 10u)));
                usb_uart_puts_local("\r\n");
            }
#endif
            remove_port_subtree(&st->bus, dev->addr, p);
            changed = 1;
        }
        if (conn) {
            delay_ms(10u);
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 4u, p, 0, 0u);
            delay_ms(20u);
            for (int t = 0; t < 10; t++) {
                if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) >= 4) {
                    ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
                    if ((ps & (1u << 4)) == 0u && (ps & (1u << 1)) != 0u)
                        break;
                }
                delay_ms(5u);
            }
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 20u, p, 0, 0u);

            uint8_t cspd = USB_SPEED_FULL;
            if (ps & (1u << 9))
                cspd = USB_SPEED_LOW;
            else if (ps & (1u << 10))
                cspd = USB_SPEED_HIGH;

            uint8_t c_hub  = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? dev->addr : dev->tt_hub;
            uint8_t c_port = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? p : dev->tt_port;
            (void)enum_usb_dev(st, cspd, dev->addr, p, c_hub, c_port, 1u);
            changed = 1;
        }
    }
    return changed;
}

int usb_isp1760_init(usb9_state_t *st)
{
    if (!st)
        return -1;
    mem_zero(&st->bus, (uint32_t)sizeof(st->bus));

    uint32_t bstat = isp_rd32(st, USB_BRIDGE_STATUS);
    st->bus.dcm_locked  = (uint8_t)((bstat & USB_BRIDGE_DCM_OK) != 0u);
    st->bus.has_hw_swap = (uint8_t)((bstat & USB_BRIDGE_CAP_SWAP) != 0u);
    st->bus.has_hw_dma  = (uint8_t)((bstat & USB_BRIDGE_CAP_DMA) != 0u);
    if (!st->bus.dcm_locked) {
        usb_uart_puts("USB: ERR dcm unlocked\r\n");
        return -1;
    }

    /* Hardware default strapping reset for USB2513 + ISP1760 */
    volatile uint32_t *gpio_out = (volatile uint32_t *)(usb9_gpio_base() + GPIO_OUT_OFF);
    uint32_t keep = (*gpio_out & ~(GPIO_USB_RST_N | GPIO_UHUB_RST_N)) | GPIO_ETH_RST_N;
    isp_wr32(st, UHUB_I2C_OUT, 0u);
    *gpio_out = keep;
    delay_ms(15u);
    *gpio_out = keep | GPIO_UHUB_RST_N;
    delay_ms(10u);
    isp_wr32(st, UHUB_I2C_OUT, UHUB_I2C_SCL_OE_N | UHUB_I2C_SDA_OE_N);
    delay_ms(10u);
    *gpio_out = keep | GPIO_UHUB_RST_N | GPIO_USB_RST_N;
    delay_ms(20u);

    isp_wr32(st, ISP_HW_MODE_CTRL, 0u);
    st->bus.chip_id = isp_rd32(st, ISP_CHIP_ID);
    uint16_t id16   = (uint16_t)(st->bus.chip_id & 0xFFFFu);
    if (id16 != 0x1760u && id16 != 0x1761u) {
        usb_uart_puts("USB: ERR chip_id=");
        usb_uart_hex(st->bus.chip_id, 8u);
        usb_uart_puts("\r\n");
        return -2;
    }

    isp_wr32(st, ISP_SCRATCH, 0xA55A1234u);
    if (isp_rd32(st, ISP_SCRATCH) != 0xA55A1234u) {
        usb_uart_puts("USB: ERR scratch\r\n");
        return -3;
    }

    /* Tighten ISP1760 async bus wait states after PIO + Burst DMA readback self-test */
    {
        static const uint32_t ws_modes[2] = { USB_BRIDGE_WS_FAST, USB_BRIDGE_WS_SAFE };
        uint32_t base_ctrl = isp_rd32(st, USB_BRIDGE_CTRL) & ~0x07FFu;
        uint32_t pat[32] __attribute__((aligned(16)));
        uint32_t rb[32]  __attribute__((aligned(16)));
        uint32_t chosen = USB_BRIDGE_WS_DEF;

        for (uint32_t i = 0u; i < 32u; i++)
            pat[i] = 0x11223344u ^ (i * 0x0103070Fu);

        for (int m = 0; m < 2; m++) {
            uint32_t candidate = ws_modes[m];
            isp_wr32(st, USB_BRIDGE_CTRL, base_ctrl | candidate);
            for (uint32_t i = 0u; i < 32u; i++)
                rb[i] = 0u;
            isp_mem_write(st, ISP_ATL_PAY_OFF, pat, (uint32_t)sizeof(pat));
            isp_mem_read(st, ISP_ATL_PAY_OFF, rb, (uint32_t)sizeof(rb));
            int ok = 1;
            for (uint32_t i = 0u; i < 32u; i++) {
                if (rb[i] != pat[i]) {
                    ok = 0;
                    break;
                }
            }
            if (ok) {
                chosen = candidate;
                break;
            }
        }
        isp_wr32(st, USB_BRIDGE_CTRL, base_ctrl | chosen);
        usb_uart_puts("USB: bridge_ctrl=");
        usb_uart_hex(chosen, 4u);
        usb_uart_puts("\r\n");
    }

    isp_wr32(st, ISP_SW_RESET, 0x00000001u);
    delay_ms(20u);
    isp_wr32(st, ISP_HW_MODE_CTRL, 0u);
    isp_wr32(st, ISP_HW_MODE_CTRL, 0x80000000u);
    delay_ms(10u);
    isp_wr32(st, ISP_HW_MODE_CTRL, 0u);

    isp_wr32(st, ISP_PORT1_CTRL, 0xFFFF0000u);
    isp_wr32(st, ISP_PORT1_CTRL, 0x0000041Eu);

    isp_wr32(st, ISP_USBCMD, 0x00000002u);
    for (int t = 0; t < 50 && (isp_rd32(st, ISP_USBCMD) & 2u); t++)
        delay_ms(1u);
    isp_wr32(st, ISP_USBCMD, 0x00000001u);
    isp_wr32(st, ISP_CONFIGFLAG, 0x00000001u);
    isp_wr32(st, ISP_ISO_SKIP, 0xFFFFFFFFu);
    isp_wr32(st, ISP_INT_SKIP, 0xFFFFFFFFu);
    isp_wr32(st, ISP_ATL_SKIP, 0xFFFFFFFFu);
    isp_wr32(st, ISP_INT_LAST, 1u);
    isp_wr32(st, ISP_ATL_LAST, 1u);

    isp_wr32(st, ISP_PORTSC1, isp_rd32(st, ISP_PORTSC1) | (1u << 12));
    delay_ms(50u);

    usb_uart_puts("USB: ISP1760 ID=");
    usb_uart_hex(st->bus.chip_id, 8u);
    usb_uart_puts(" PORTSC1=");
    usb_uart_hex(isp_rd32(st, ISP_PORTSC1), 8u);
    usb_uart_puts("\r\n");

    (void)usb_scan_bus(st);
    return 0;
}
