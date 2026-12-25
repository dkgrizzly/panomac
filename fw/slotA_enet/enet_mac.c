/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A .ENET Driver (KSZ8721BL 10/100 MII MAC, PIC zero-.data/.bss) */

#include "enet_state.h"
#include "../common/panomac_dbg.h"

#define ETH_REG_CTRL      0x000u
#define ETH_REG_STATUS    0x004u
#define ETH_REG_RX_INFO   0x008u
#define ETH_REG_RX_POP    0x00Cu
#define ETH_REG_TX_PUSH   0x010u
#define ETH_REG_MDIO_CMD  0x014u
#define ETH_REG_MDIO_DATA 0x018u
#define ETH_REG_DMA_ADDR  0x028u
#define ETH_REG_DMA_CMD   0x02Cu
#define ETH_REG_BUF       0x800u

#define ETH_CTRL_RX_EN    (1u << 0)
#define ETH_CTRL_TX_EN    (1u << 1)
#define ETH_CTRL_RX_IRQ   (1u << 2)
#define ETH_CTRL_BE_BUF   (1u << 5)
#define ETH_CTRL_SOFT_RST (1u << 31)

#define ETH_STAT_RX_AVAIL (1u << 0)
#define ETH_STAT_TX_READY (1u << 1)
#define ETH_STAT_PHY_LINK (1u << 3)
#define ETH_RX_INFO_DDP_OK (1u << 16)
#define ETH_DMA_BUSY      (1u << 0)
#define ETH_DMA_TX        (1u << 16)
#define ETH_DMA_AUTO      (1u << 17)
#define ETH_DMA_MMU_MASK  0x0007F000u /* bits [18:12]: mmu_32bit, mmu_active, vram_32k */

#define CS_EDELMULTI      245u
#define CS_EADDMULTI      246u
#define CS_EATTACHPH      247u
#define CS_EDETACHPH      248u
#define CS_EWRITE         249u
#define CS_EREAD          250u
#define CS_ERDCANCEL      251u
#define CS_EGETINFO       252u
#define CS_ESETGENERAL    253u

#define ERR_NO_ERR        0
#define ERR_CONTROL       (-17)
#define ERR_STATUS        (-18)
#define ERR_OPEN          (-23)
#define ERR_EBUF_SIZE     (-91)
#define ERR_EBUF_OVERFLOW (-92)
#define ERR_ENO_SUCH_PROT (-93)
#define ERR_LAP_PROT      (-94)

extern void enet_call_ph(void *fn, uint16_t ethertype, uint16_t rem_len,
                         const uint8_t *rha_ptr, const uint8_t *data_ptr,
                         enet_state_t *st);
extern void enet_memcpy_fast(uint8_t *dst, const uint8_t *src, uint32_t n);

static inline void **mac_new_ptr_clear(uint32_t bytes, enet_state_t **out_ptr)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA71E\n\t" /* _NewPtrSysClear */
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return 0;
    *out_ptr = (enet_state_t *)(uintptr_t)a0;
    return (void **)out_ptr;
}

static inline int16_t mac_vinstall(void *vbl_task)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl_task;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA033\n\t" /* _VInstall */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline void mac_vremove(void *vbl_task)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)vbl_task;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA034\n\t" /* _VRemove */
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline int16_t mac_sint_install(void *iqe, uint8_t slot)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)iqe;
    register uint32_t d0 __asm__("d0") = (uint32_t)slot;
    __asm__ volatile (
        ".short 0xA075\n\t" /* _SIntInstall */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    return (int16_t)d0;
}

static inline void mac_sint_remove(void *iqe, uint8_t slot)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)iqe;
    register uint32_t d0 __asm__("d0") = (uint32_t)slot;
    __asm__ volatile (
        ".short 0xA076\n\t" /* _SIntRemove */
        : "+a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline uint16_t enet_irq_lock(void)
{
    uint16_t sr;
    __asm__ volatile (
        "move.w %%sr, %0\n\t"
        "ori.w  #0x0700, %%sr"
        : "=d"(sr)
        :
        : "cc", "memory"
    );
    return sr;
}

static inline void enet_irq_unlock(uint16_t sr)
{
    __asm__ volatile ("move.w %0, %%sr" : : "d"(sr) : "cc", "memory");
}

static inline uint32_t eth_rd32(uint32_t base, uint32_t off)
{
    return *(volatile uint32_t *)(uintptr_t)(base + off);
}

static inline void eth_wr32(uint32_t base, uint32_t off, uint32_t v)
{
    *(volatile uint32_t *)(uintptr_t)(base + off) = v;
}

static inline uint8_t enet_mmu32(void)
{
    return (*(volatile uint8_t *)0x0CB2u) != 0u;
}

static inline uint32_t enet_slot_base(uint8_t slot)
{
    return enet_mmu32() ? (0xF0000000u | ((uint32_t)slot << 24))
                        : ((uint32_t)slot << 20);
}

static inline uint32_t enet_eth_base(const enet_state_t *st)
{
    return enet_mmu32() ? st->eth_base_32 : st->eth_base_24;
}

static inline uint32_t enet_sys_base(void)
{
    return enet_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

static inline uint32_t enet_gpio_base(void)
{
    return enet_mmu32() ? 0x50FF1000u : 0x00FF1000u;
}

static inline uint32_t enet_rbv_base(void)
{
    return enet_mmu32() ? 0x50F26000u : 0x00F26000u;
}

typedef uint32_t u32_unaligned __attribute__((aligned(1)));
typedef uint16_t u16_unaligned __attribute__((aligned(1)));

static inline void *enet_clean_ptr(const void *p)
{
    uintptr_t a = (uintptr_t)p;
    if (!enet_mmu32())
        a &= 0x00FFFFFFu;
    return (void *)a;
}

static inline uint32_t sys_time_us(void)
{
    return *(volatile uint32_t *)(uintptr_t)(enet_sys_base() + 0x1Cu);
}

#if PANOMAC_UART_DEBUG
static void enet_uart_putc(char c)
{
    uint32_t base = enet_gpio_base();
    while ((*(volatile uint32_t *)(uintptr_t)(base + 0x14u)) & 1u) {
    }
    *(volatile uint32_t *)(uintptr_t)(base + 0x10u) = (uint32_t)(uint8_t)c;
}

static void enet_uart_puts(const char *s)
{
    if (!pm_dbg_enabled(enet_sys_base()))
        return;
    while (*s)
        enet_uart_putc(*s++);
}

static void enet_uart_hex(uint32_t v, uint8_t digits)
{
    static const char hex[] = "0123456789ABCDEF";
    if (!pm_dbg_enabled(enet_sys_base()))
        return;
    for (int i = (int)digits - 1; i >= 0; i--)
        enet_uart_putc(hex[(v >> ((uint8_t)i * 4u)) & 0x0Fu]);
}
#else
#define enet_uart_putc(c)   ((void)0)
#define enet_uart_puts(s)   ((void)0)
#define enet_uart_hex(v, d) ((void)0)
#endif

static uint16_t eth_mdio_read(uint32_t eth_base, uint8_t phy, uint8_t reg)
{
    uint32_t t0 = sys_time_us();
    while (eth_rd32(eth_base, ETH_REG_MDIO_DATA) & 0x10000u) {
        if ((sys_time_us() - t0) > 500u)
            return 0xFFFFu;
    }
    eth_wr32(eth_base, ETH_REG_MDIO_CMD,
             (1u << 10) | (((uint32_t)phy & 31u) << 5) | ((uint32_t)reg & 31u));
    t0 = sys_time_us();
    while (1) {
        uint32_t d = eth_rd32(eth_base, ETH_REG_MDIO_DATA);
        if ((d & 0x10000u) == 0u)
            return (uint16_t)(d & 0xFFFFu);
        if ((sys_time_us() - t0) > 500u)
            return 0xFFFFu;
    }
}

static enet_state_t *g_active_from_pb(const uint8_t *dce)
{
    dce = (const uint8_t *)enet_clean_ptr(dce);
    if (!dce)
        return 0;
    enet_state_t *st = (enet_state_t *)enet_clean_ptr(*(enet_state_t * const *)(dce + 16u));
    if (!st || st->magic != ENET_STATE_MAGIC)
        return 0;
    return st;
}

static int enet_translate_span(uint32_t log_addr, uint32_t span_bytes,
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

static void enet_refresh_dma_phys(enet_state_t *st, uint32_t dma_stat)
{
    uint32_t key = (dma_stat & ETH_DMA_MMU_MASK) | 1u;
    if (st->dma_mmu_key == key)
        return;

    uint32_t phys = 0u;
    if (enet_translate_span((uint32_t)(uintptr_t)st->tx_pkt, ENET_MAX_FRAME, dma_stat, &phys) &&
        ((phys & 15u) == 0u)) {
        st->tx_phys = phys;
    } else {
        st->tx_phys = 0xFFFFFFFFu;
    }

    for (uint32_t i = 0u; i < ENET_SW_RX_SLOTS; i++) {
        if (enet_translate_span((uint32_t)(uintptr_t)st->rx_ring[i], ENET_MAX_FRAME, dma_stat, &phys) &&
            ((phys & 15u) == 0u)) {
            st->rx_phys[i] = phys;
        } else {
            st->rx_phys[i] = 0xFFFFFFFFu;
        }
    }
    st->dma_mmu_key = key;
}

static inline void eth_wait_dma_idle(enet_state_t *st, uint32_t eth_base)
{
    if (st->tx_dma_pend) {
        while (eth_rd32(eth_base, ETH_REG_DMA_CMD) & ETH_DMA_BUSY) {
        }
        st->tx_dma_pend = 0u;
    }
}

static void eth_write_frame(enet_state_t *st, uint32_t eth_base, uint16_t len, uint8_t sync_wait)
{
    if (len < 60u) {
        for (uint16_t i = len; i < 60u; i++)
            st->tx_pkt[i] = 0u;
        len = 60u;
    }
    if (len > ENET_MAX_FRAME)
        len = ENET_MAX_FRAME;

    uint32_t dma_stat = eth_rd32(eth_base, ETH_REG_DMA_CMD);
    uint32_t mmu_key  = (dma_stat & ETH_DMA_MMU_MASK) | 1u;
    if (st->dma_mmu_key != mmu_key)
        enet_refresh_dma_phys(st, dma_stat);

    if (!(dma_stat & ETH_DMA_BUSY) && st->tx_phys != 0xFFFFFFFFu) {
        eth_wr32(eth_base, ETH_REG_DMA_ADDR, st->tx_phys);
        eth_wr32(eth_base, ETH_REG_DMA_CMD, ETH_DMA_TX | ETH_DMA_AUTO | (uint32_t)len);
        if (sync_wait) {
            while (eth_rd32(eth_base, ETH_REG_DMA_CMD) & ETH_DMA_BUSY) {
            }
            st->tx_dma_pend = 0u;
        } else {
            st->tx_dma_pend = 1u;
        }
        st->tx_ok++;
        return;
    }

    uint16_t padded = (uint16_t)((len + 3u) & ~3u);
    for (uint16_t i = len; i < padded; i++)
        st->tx_pkt[i] = 0u;

    uint32_t words = (uint32_t)padded >> 2;
    const u32_unaligned *src32 = (const u32_unaligned *)st->tx_pkt;
    volatile uint32_t *dst32 = (volatile uint32_t *)(uintptr_t)(eth_base + ETH_REG_BUF);
    for (uint32_t i = 0u; i < words; i++)
        dst32[i] = src32[i];
    eth_wr32(eth_base, ETH_REG_TX_PUSH, (uint32_t)len);
    st->tx_dma_pend = 0u;
    st->tx_ok++;
}

static int eth_send_wds(enet_state_t *st, const uint8_t *wds)
{
    uint32_t eth_base = enet_eth_base(st);

    uint16_t sr = enet_irq_lock();
    eth_wait_dma_idle(st, eth_base);

    if (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_TX_READY)) {
        uint32_t t0 = sys_time_us();
        while (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_TX_READY)) {
            if ((sys_time_us() - t0) > 20000u) {
                enet_irq_unlock(sr);
                return ERR_CONTROL;
            }
        }
    }

    uint16_t total = 0u;
    const uint8_t *p = wds;
    uint8_t is32 = enet_mmu32();

    for (uint32_t seg = 0u; seg < 64u; seg++) {
        uint16_t slen = *(const uint16_t *)p;
        if (slen == 0u)
            break;
        uintptr_t sp = (uintptr_t)(*(const uint8_t * const *)(p + 2u));
        if (!is32)
            sp &= 0x00FFFFFFu;
        if (!sp) {
            enet_irq_unlock(sr);
            return ERR_CONTROL;
        }
        if ((uint32_t)total + (uint32_t)slen > ENET_MAX_FRAME) {
            enet_irq_unlock(sr);
            return ERR_EBUF_OVERFLOW;
        }
        enet_memcpy_fast(st->tx_pkt + total, (const uint8_t *)sp, slen);
        total = (uint16_t)(total + slen);
        p += 6u;
    }

    if (total < 14u) {
        enet_irq_unlock(sr);
        return ERR_EBUF_SIZE;
    }

    *(u32_unaligned *)(st->tx_pkt + 6u)  = *(const u32_unaligned *)(st->mac + 0u);
    *(u16_unaligned *)(st->tx_pkt + 10u) = *(const u16_unaligned *)(st->mac + 4u);

    eth_write_frame(st, eth_base, total, 0u);
    enet_irq_unlock(sr);
    return ERR_NO_ERR;
}

static uint16_t eth_pop_rx_into(enet_state_t *st, uint32_t eth_base, uint8_t slot_idx)
{
    uint32_t info = eth_rd32(eth_base, ETH_REG_RX_INFO);
    if ((int32_t)info >= 0) /* bit 31 = rx_avail_sys */
        return 0u;
    uint16_t flen = (uint16_t)(info & 0x7FFu);
    if (flen < 14u || flen > ENET_MAX_FRAME) {
        eth_wr32(eth_base, ETH_REG_RX_POP, 1u);
        st->rx_err++;
        return 0u;
    }

    eth_wait_dma_idle(st, eth_base);

    uint8_t *dst      = st->rx_ring[slot_idx];
    uint32_t dma_stat = eth_rd32(eth_base, ETH_REG_DMA_CMD);
    uint32_t mmu_key  = (dma_stat & ETH_DMA_MMU_MASK) | 1u;
    if (st->dma_mmu_key != mmu_key)
        enet_refresh_dma_phys(st, dma_stat);

    uint32_t phys = st->rx_phys[slot_idx];
    if (!(dma_stat & ETH_DMA_BUSY) && phys != 0xFFFFFFFFu) {
        eth_wr32(eth_base, ETH_REG_DMA_ADDR, phys);
        eth_wr32(eth_base, ETH_REG_DMA_CMD, ETH_DMA_AUTO | (uint32_t)flen);
        while (eth_rd32(eth_base, ETH_REG_DMA_CMD) & ETH_DMA_BUSY) {
        }
    } else {
        uint32_t words = ((uint32_t)flen + 3u) >> 2;
        const volatile uint32_t *src32 = (const volatile uint32_t *)(uintptr_t)(eth_base + ETH_REG_BUF);
        u32_unaligned *dst32 = (u32_unaligned *)dst;
        for (uint32_t i = 0u; i < words; i++)
            dst32[i] = src32[i];
        eth_wr32(eth_base, ETH_REG_RX_POP, 1u);
    }

    if ((info & ETH_RX_INFO_DDP_OK) != 0u && flen >= 26u) {
        *(u16_unaligned *)(dst + 24u) = 0u;
    }
    st->rx_ok++;
    return flen;
}

static inline int mac_match(const uint8_t *a, const uint8_t *b)
{
    return (*(const u32_unaligned *)a == *(const u32_unaligned *)b) &&
           (*(const u16_unaligned *)(a + 4u) == *(const u16_unaligned *)(b + 4u));
}

static inline int rx_filter_accept(const enet_state_t *st, const uint8_t *dst)
{
    if (mac_match(dst, st->mac))
        return 1;
    if ((*(const u32_unaligned *)dst == 0xFFFFFFFFu) &&
        (*(const u16_unaligned *)(dst + 4u) == 0xFFFFu))
        return 1;
    if (dst[0] & 0x01u) {
        for (uint32_t i = 0u; i < ENET_MAX_MCAST; i++) {
            if (st->mcast_used[i] && mac_match(dst, st->mcast[i]))
                return 1;
        }
    }
    return 0;
}

static void enet_update_rx_irq(enet_state_t *st)
{
    if (!st)
        return;

    uint8_t cnt = 0u;
    for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
        if (st->phs[i].active)
            cnt++;
    }
    st->active_ph_cnt = cnt;

    uint32_t eth_base = enet_eth_base(st);
    uint32_t ctrl = ETH_CTRL_RX_EN | ETH_CTRL_TX_EN | ETH_CTRL_BE_BUF;
    if (st->isr_installed && cnt != 0u) {
        *(volatile uint8_t *)(uintptr_t)(enet_rbv_base() + 0x12u) =
            (uint8_t)(0x80u | (1u << (st->slot - 9u)));
        eth_wr32(eth_base, ETH_REG_CTRL, ctrl | ETH_CTRL_RX_IRQ);
    } else {
        eth_wr32(eth_base, ETH_REG_CTRL, ctrl);
    }
}

static inline void enet_hw_drain_to_sw(enet_state_t *st, uint32_t eth_base)
{
    while (st->rx_q_cnt < ENET_SW_RX_SLOTS) {
        uint8_t tail = st->rx_q_tail;
        uint16_t flen = eth_pop_rx_into(st, eth_base, tail);
        if (flen == 0u)
            break;
        st->rx_ring_len[tail] = flen;
        st->rx_q_tail = (uint8_t)((tail + 1u) & (ENET_SW_RX_SLOTS - 1u));
        st->rx_q_cnt++;
    }
}

static void enet_drain_rx(enet_state_t *st)
{
    if (!st || st->in_rx_poll)
        return;
    st->in_rx_poll = 1u;

    if (st->active_ph_cnt == 0u) {
        enet_update_rx_irq(st);
        st->in_rx_poll = 0u;
        return;
    }

    uint32_t eth_base = enet_eth_base(st);
    enet_hw_drain_to_sw(st, eth_base);

    for (uint32_t burst = 0u; burst < 16u && st->rx_q_cnt > 0u; burst++) {
        uint8_t cur = st->rx_q_head;
        uint16_t flen = st->rx_ring_len[cur];
        st->rx_q_head = (uint8_t)((cur + 1u) & (ENET_SW_RX_SLOTS - 1u));
        st->rx_q_cnt--;

        const uint8_t *pkt = st->rx_ring[cur];
        if (rx_filter_accept(st, pkt)) {
            /* eth_mac already strips the 4-byte Ethernet FCS; trim 802.3 padding */
            uint16_t etype = *(const u16_unaligned *)(pkt + 12u);
            uint16_t payload_end = (etype <= 1500u && (uint16_t)(14u + etype) <= flen)
                                   ? (uint16_t)(14u + etype)
                                   : flen;
            uint16_t match_type = (etype <= 1500u) ? 0u : etype;

            for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
                if (st->phs[i].active && st->phs[i].prot_type == match_type && st->phs[i].handler) {
                    *(u32_unaligned *)(st->rha + 0u)  = *(const u32_unaligned *)(pkt + 0u);
                    *(u32_unaligned *)(st->rha + 4u)  = *(const u32_unaligned *)(pkt + 4u);
                    *(u32_unaligned *)(st->rha + 8u)  = *(const u32_unaligned *)(pkt + 8u);
                    *(u16_unaligned *)(st->rha + 12u) = *(const u16_unaligned *)(pkt + 12u);
                    uint16_t rem = (payload_end > 14u) ? (uint16_t)(payload_end - 14u) : 0u;
                    st->cur_rx_slot = cur;
                    st->rx_len      = payload_end;
                    st->rx_off      = 14u;
                    st->rx_cur_ptr  = pkt + 14u;
                    st->rx_rem      = rem;
                    enet_call_ph(st->phs[i].handler, etype, rem,
                                 st->rha + 14u, st->rha + 14u, st);
                    break;
                }
            }
        }

        enet_hw_drain_to_sw(st, eth_base);
    }

    st->in_rx_poll = 0u;
}

void enet_rx_isr(enet_state_t *st)
{
    enet_drain_rx(st);
}

void enet_vbl_poll(enet_state_t *st)
{
    enet_drain_rx(st);
}

static int run_loopback_selftest(enet_state_t *st)
{
    uint32_t eth_base = enet_eth_base(st);
    if (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_PHY_LINK))
        return 0;
    if (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_TX_READY))
        return 0;

    for (uint32_t i = 0u; i < 6u; i++) {
        st->tx_pkt[i]      = st->mac[i];
        st->tx_pkt[6u + i] = st->mac[i];
    }
    st->tx_pkt[12] = 0x90u;
    st->tx_pkt[13] = 0x00u;
    st->tx_pkt[14] = 'P';
    st->tx_pkt[15] = 'M';
    st->tx_pkt[16] = 'A';
    st->tx_pkt[17] = 'R';
    for (uint32_t i = 18u; i < 60u; i++)
        st->tx_pkt[i] = (uint8_t)i;

    eth_write_frame(st, eth_base, 60u, 1u);

    uint32_t t0 = sys_time_us();
    while ((sys_time_us() - t0) < 500u) {
        uint16_t flen = eth_pop_rx_into(st, eth_base, 0u);
        if (flen >= 60u &&
            st->rx_ring[0][12] == 0x90u && st->rx_ring[0][13] == 0x00u &&
            st->rx_ring[0][14] == 'P'   && st->rx_ring[0][15] == 'M' &&
            st->rx_ring[0][16] == 'A'   && st->rx_ring[0][17] == 'R') {
            return 1;
        }
    }
    return 0;
}

int16_t enet_driver_open(uint8_t *pb, uint8_t *dce, void *isr_fn, void *vbl_fn,
                         void *read_pkt_fn, void *read_rest_fn)
{
    _Static_assert(__builtin_offsetof(enet_state_t, rx_cur_ptr) == 16u,
                   "rx_cur_ptr offset mismatch with slotA_drvr.S");
    _Static_assert(__builtin_offsetof(enet_state_t, rx_rem) == 20u,
                   "rx_rem offset mismatch with slotA_drvr.S");
    _Static_assert(__builtin_offsetof(enet_state_t, st_ptr) ==
                   __builtin_offsetof(enet_state_t, vbl_task) + 14u,
                   "vbl_trampoline st_ptr offset mismatch");
    _Static_assert((__builtin_offsetof(enet_state_t, rx_ring) & 15u) == 0u,
                   "rx_ring must be 16-byte aligned");
    _Static_assert((__builtin_offsetof(enet_state_t, tx_pkt) & 15u) == 0u,
                   "tx_pkt must be 16-byte aligned");
    (void)pb;
    dce = (uint8_t *)enet_clean_ptr(dce);
    if (!dce)
        return ERR_OPEN;
    uint8_t slot = *(const uint8_t *)(dce + 40u); /* AuxDCE.dCtlSlot */
    if (slot < 0x09u || slot > 0x0Eu)
        return ERR_OPEN;

    uint32_t eth_base = enet_slot_base(slot);
    enet_state_t *st = g_active_from_pb(dce);
    if (!st) {
        enet_state_t *raw = 0;
        if (!mac_new_ptr_clear((uint32_t)sizeof(enet_state_t) + 16u, &raw))
            return ERR_OPEN;
        st = (enet_state_t *)(((uintptr_t)raw + 15u) & ~(uintptr_t)15u);

        st->magic       = ENET_STATE_MAGIC;
        st->slot        = slot;
        st->eth_base_32 = 0xF0000000u | ((uint32_t)slot << 24);
        st->eth_base_24 = (uint32_t)slot << 20;

        /* Populate A4+0 (bra.s +4 -> JMP read_pkt_fn) and A4+2 (bra.s +8 -> JMP read_rest_fn) */
        *(uint16_t *)(st->ph_tramp + 0u)  = 0x6002u;
        *(uint16_t *)(st->ph_tramp + 2u)  = 0x6006u;
        *(uint16_t *)(st->ph_tramp + 4u)  = 0x4EF9u;
        *(uint32_t *)(st->ph_tramp + 6u)  = (uint32_t)(uintptr_t)read_pkt_fn;
        *(uint16_t *)(st->ph_tramp + 10u) = 0x4EF9u;
        *(uint32_t *)(st->ph_tramp + 12u) = (uint32_t)(uintptr_t)read_rest_fn;

        st->mac[0] = 0x02u;
        st->mac[1] = 0x50u;
        st->mac[2] = 0x4Du;
        st->mac[3] = 0x00u;
        st->mac[4] = 0x00u;
        st->mac[5] = 0x01u;

        *(enet_state_t **)(dce + 16u) = st;

        eth_wr32(eth_base, ETH_REG_CTRL, ETH_CTRL_SOFT_RST);
        uint32_t t0 = sys_time_us();
        while ((sys_time_us() - t0) < 5u) {
        }
        eth_wr32(eth_base, ETH_REG_CTRL, ETH_CTRL_RX_EN | ETH_CTRL_TX_EN | ETH_CTRL_BE_BUF);

        int lb_ok = run_loopback_selftest(st);
        *(volatile uint32_t *)(uintptr_t)(enet_sys_base() + 0x0Cu) = lb_ok ? 0x504D4152u : 0x504D414Fu;
    }

    if (!st->isr_installed) {
        *(uint32_t *)(st->slot_iqe + 0u)  = 0u;
        *(uint16_t *)(st->slot_iqe + 4u)  = 6u; /* sIQType = 6 */
        *(uint16_t *)(st->slot_iqe + 6u)  = 0x0080u;
        *(void **)(st->slot_iqe + 8u)     = isr_fn;
        *(void **)(st->slot_iqe + 12u)    = st;
        if (mac_sint_install(st->slot_iqe, st->slot) == 0)
            st->isr_installed = 1u;
    }

    if (!st->isr_installed && !st->vbl_installed) {
        *(uint16_t *)(st->vbl_task + 4u)  = 1u; /* qType = vType */
        *(void **)(st->vbl_task + 6u)     = vbl_fn;
        *(uint16_t *)(st->vbl_task + 10u) = 1u;
        st->st_ptr = st;
        if (mac_vinstall(st->vbl_task) == 0)
            st->vbl_installed = 1u;
    }

    enet_update_rx_irq(st);

    uint32_t stat = eth_rd32(eth_base, ETH_REG_STATUS);
    uint16_t bmsr = eth_mdio_read(eth_base, 1u, 1u);
    if (bmsr == 0xFFFFu)
        bmsr = eth_mdio_read(eth_base, 0u, 1u);
    st->link_up = ((stat & ETH_STAT_PHY_LINK) || ((bmsr != 0xFFFFu) && (bmsr & 0x0004u))) ? 1u : 0u;
    enet_uart_puts("ENET: open slot=");
    enet_uart_hex(slot, 1u);
    enet_uart_puts(" stat=");
    enet_uart_hex(stat, 2u);
    enet_uart_puts(" bmsr=");
    enet_uart_hex(bmsr, 4u);
    enet_uart_puts(" rc=0\r\n");
    return ERR_NO_ERR;
}

int16_t enet_driver_prime(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    (void)dce;
    return ERR_CONTROL;
}

static int16_t enet_ctl_inner(uint8_t *pb, enet_state_t *st, uint16_t cs)
{
    if (cs == 1u) /* killIO */
        return ERR_NO_ERR;

    if (cs == CS_EGETINFO) {
        uint8_t *buf = (uint8_t *)enet_clean_ptr(*(uint8_t **)(pb + 30u));
        uint16_t bsz = *(uint16_t *)(pb + 34u);
        if (!buf || bsz < 6u)
            return ERR_EBUF_SIZE;
        uint8_t info[18];
        for (uint32_t i = 0u; i < 6u; i++)
            info[i] = st->mac[i];
        *(uint32_t *)(info + 6u)  = st->rx_err;
        *(uint32_t *)(info + 10u) = 0u;
        *(uint32_t *)(info + 14u) = st->rx_ok + st->tx_ok;
        uint16_t n = (bsz < 18u) ? bsz : 18u;
        for (uint16_t i = 0u; i < n; i++)
            buf[i] = info[i];
        *(uint16_t *)(pb + 36u) = n;
        return ERR_NO_ERR;
    }

    if (cs == CS_EWRITE) {
        const uint8_t *wds = (const uint8_t *)enet_clean_ptr(*(const uint8_t * const *)(pb + 30u));
        if (!wds)
            return ERR_CONTROL;
        return (int16_t)eth_send_wds(st, wds);
    }

    if (cs == CS_EREAD) {
        uint8_t *buf = (uint8_t *)enet_clean_ptr(*(uint8_t **)(pb + 30u));
        uint16_t bsz = *(uint16_t *)(pb + 34u);
        if (!buf || bsz < 14u)
            return ERR_EBUF_SIZE;
        uint32_t eth_base = enet_eth_base(st);
        uint16_t flen = eth_pop_rx_into(st, eth_base, 0u);
        if (flen == 0u)
            return ERR_NO_ERR;
        uint16_t copy_n = (flen > bsz) ? bsz : flen;
        enet_memcpy_fast(buf, st->rx_ring[0], copy_n);
        *(uint16_t *)(pb + 36u) = copy_n;
        return (flen > bsz) ? ERR_EBUF_SIZE : ERR_NO_ERR;
    }

    if (cs == CS_EATTACHPH) {
        uint16_t ptype = *(uint16_t *)(pb + 28u);
        void *fn = enet_clean_ptr(*(void **)(pb + 30u));
        uint16_t sr = enet_irq_lock();
        int32_t free_idx = -1;
        for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
            if (st->phs[i].active) {
                if (st->phs[i].prot_type == ptype) {
                    enet_irq_unlock(sr);
                    return ERR_LAP_PROT;
                }
            } else if (free_idx < 0) {
                free_idx = (int32_t)i;
            }
        }
        if (free_idx < 0) {
            enet_irq_unlock(sr);
            return ERR_LAP_PROT;
        }
        st->phs[free_idx].prot_type = ptype;
        st->phs[free_idx].handler   = fn;
        st->phs[free_idx].active    = 1u;
        enet_update_rx_irq(st);
        enet_irq_unlock(sr);
        return ERR_NO_ERR;
    }

    if (cs == CS_EDETACHPH) {
        uint16_t ptype = *(uint16_t *)(pb + 28u);
        uint16_t sr = enet_irq_lock();
        for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
            if (st->phs[i].active && st->phs[i].prot_type == ptype) {
                st->phs[i].active = 0u;
                enet_update_rx_irq(st);
                enet_irq_unlock(sr);
                return ERR_NO_ERR;
            }
        }
        enet_irq_unlock(sr);
        return ERR_ENO_SUCH_PROT;
    }

    if (cs == CS_EADDMULTI) {
        const uint8_t *addr = pb + 28u;
        for (uint32_t i = 0u; i < ENET_MAX_MCAST; i++) {
            if (st->mcast_used[i] && mac_match(st->mcast[i], addr))
                return ERR_NO_ERR;
        }
        for (uint32_t i = 0u; i < ENET_MAX_MCAST; i++) {
            if (!st->mcast_used[i]) {
                st->mcast_used[i] = 1u;
                for (uint32_t k = 0u; k < 6u; k++)
                    st->mcast[i][k] = addr[k];
                return ERR_NO_ERR;
            }
        }
        return ERR_EBUF_OVERFLOW;
    }

    if (cs == CS_EDELMULTI) {
        const uint8_t *addr = pb + 28u;
        for (uint32_t i = 0u; i < ENET_MAX_MCAST; i++) {
            if (st->mcast_used[i] && mac_match(st->mcast[i], addr)) {
                st->mcast_used[i] = 0u;
                return ERR_NO_ERR;
            }
        }
        return ERR_CONTROL;
    }

    if (cs == CS_ERDCANCEL)
        return ERR_NO_ERR;

    if (cs == CS_ESETGENERAL) {
        st->general_mode = 1u;
        return ERR_NO_ERR;
    }

    return ERR_CONTROL;
}

int16_t enet_driver_ctl(uint8_t *pb, uint8_t *dce)
{
    pb = (uint8_t *)enet_clean_ptr(pb);
    enet_state_t *st = g_active_from_pb(dce);
    if (!pb || !st)
        return ERR_CONTROL;

    uint16_t cs = *(uint16_t *)(pb + 26u);
    int16_t rc = enet_ctl_inner(pb, st, cs);
    if (rc != ERR_NO_ERR || (cs != CS_EWRITE && cs != CS_EREAD)) {
        enet_uart_puts("ENET: ctl cs=");
        enet_uart_hex(cs, 4u);
        enet_uart_puts(" rc=");
        enet_uart_hex((uint16_t)rc, 4u);
        enet_uart_puts("\r\n");
    }
    return rc;
}

int16_t enet_driver_status(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    (void)dce;
    return ERR_STATUS;
}

int16_t enet_driver_close(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    enet_state_t *st = g_active_from_pb(dce);
    if (st) {
        eth_wr32(enet_eth_base(st), ETH_REG_CTRL, 0u);
        if (st->isr_installed) {
            *(volatile uint8_t *)(uintptr_t)(enet_rbv_base() + 0x12u) =
                (uint8_t)(1u << (st->slot - 9u));
            mac_sint_remove(st->slot_iqe, st->slot);
            st->isr_installed = 0u;
        }
        if (st->vbl_installed) {
            mac_vremove(st->vbl_task);
            st->vbl_installed = 0u;
        }
        enet_uart_puts("ENET: close\r\n");
    }
    return ERR_NO_ERR;
}
