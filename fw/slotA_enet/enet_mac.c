/* SPDX-License-Identifier: GPL-3.0-or-later */
/* PanoMac Slot $A .ENET Driver (KSZ8721BL 10/100 MII MAC, PIC zero-.data/.bss) */

#include "enet_state.h"

#define ETH_REG_CTRL      0x000u
#define ETH_REG_STATUS    0x004u
#define ETH_REG_RX_INFO   0x008u
#define ETH_REG_RX_POP    0x00Cu
#define ETH_REG_TX_PUSH   0x010u
#define ETH_REG_MDIO_CMD  0x014u
#define ETH_REG_MDIO_DATA 0x018u
#define ETH_REG_BUF       0x800u

#define ETH_CTRL_RX_EN    (1u << 0)
#define ETH_CTRL_TX_EN    (1u << 1)
#define ETH_CTRL_SOFT_RST (1u << 31)

#define ETH_STAT_RX_AVAIL (1u << 0)
#define ETH_STAT_TX_READY (1u << 1)
#define ETH_STAT_PHY_LINK (1u << 3)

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

static inline uint32_t enet_sys_base(void)
{
    return enet_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

static inline uint32_t enet_gpio_base(void)
{
    return enet_mmu32() ? 0x50FF1000u : 0x00FF1000u;
}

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

static void enet_uart_putc(char c)
{
    uint32_t base = enet_gpio_base();
    while ((*(volatile uint32_t *)(uintptr_t)(base + 0x14u)) & 1u) {
    }
    *(volatile uint32_t *)(uintptr_t)(base + 0x10u) = (uint32_t)(uint8_t)c;
}

static void enet_uart_puts(const char *s)
{
    while (*s)
        enet_uart_putc(*s++);
}

static void enet_uart_hex(uint32_t v, uint8_t digits)
{
    static const char hex[] = "0123456789ABCDEF";
    for (int i = (int)digits - 1; i >= 0; i--)
        enet_uart_putc(hex[(v >> ((uint8_t)i * 4u)) & 0x0Fu]);
}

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

uint32_t enet_ph_read(enet_state_t *st, uint32_t req_len, uint8_t *dst, uint32_t *a3_adv_out)
{
    uint32_t rem = (st && st->rx_off < st->rx_len) ? (uint32_t)(st->rx_len - st->rx_off) : 0u;
    uint32_t n = (req_len > rem) ? rem : req_len;
    uint8_t *cdst = (uint8_t *)enet_clean_ptr(dst);
    if (cdst && n > 0u) {
        for (uint32_t i = 0u; i < n; i++)
            cdst[i] = st->rx_pkt[st->rx_off + i];
    }
    if (st && n > 0u)
        st->rx_off = (uint16_t)(st->rx_off + n);
    *a3_adv_out = cdst ? n : 0u;
    uint32_t rem_after = (st && st->rx_off < st->rx_len) ? (uint32_t)(st->rx_len - st->rx_off) : 0u;
    int16_t d3_rem = (int16_t)((int32_t)req_len - (int32_t)n);
    return (rem_after << 16) | (uint16_t)d3_rem;
}

uint32_t enet_ph_read_rest(enet_state_t *st, uint32_t req_len, uint8_t *dst, uint32_t *a3_adv_out)
{
    uint32_t rem_before = (st && st->rx_off < st->rx_len) ? (uint32_t)(st->rx_len - st->rx_off) : 0u;
    uint32_t n = (req_len > rem_before) ? rem_before : req_len;
    uint8_t *cdst = (uint8_t *)enet_clean_ptr(dst);
    if (cdst && n > 0u) {
        for (uint32_t i = 0u; i < n; i++)
            cdst[i] = st->rx_pkt[st->rx_off + i];
    }
    if (st)
        st->rx_off = st->rx_len;
    *a3_adv_out = cdst ? n : 0u;
    int16_t d3_diff = (int16_t)((int32_t)req_len - (int32_t)rem_before);
    return (uint16_t)d3_diff;
}

static void eth_write_frame(enet_state_t *st, const uint8_t *frame, uint16_t len)
{
    if (len < 60u) {
        for (uint16_t i = len; i < 60u; i++)
            st->tx_pkt[i] = 0u;
        len = 60u;
    }
    if (len > ENET_MAX_FRAME)
        len = ENET_MAX_FRAME;

    uint32_t eth_base = enet_slot_base(st->slot);
    uint32_t words = ((uint32_t)len + 3u) >> 2;
    for (uint32_t i = 0u; i < words; i++) {
        uint32_t b = i << 2;
        uint32_t w = (uint32_t)frame[b] |
                     ((b + 1u < len) ? ((uint32_t)frame[b + 1u] << 8)  : 0u) |
                     ((b + 2u < len) ? ((uint32_t)frame[b + 2u] << 16) : 0u) |
                     ((b + 3u < len) ? ((uint32_t)frame[b + 3u] << 24) : 0u);
        eth_wr32(eth_base, ETH_REG_BUF + (i << 2), w);
    }
    eth_wr32(eth_base, ETH_REG_TX_PUSH, (uint32_t)len);
    st->tx_ok++;
}

static int eth_send_wds(enet_state_t *st, const uint8_t *wds)
{
    uint16_t total = 0u;
    const uint8_t *p = wds;

    for (uint32_t seg = 0u; seg < 64u; seg++) {
        uint16_t slen = *(const uint16_t *)p;
        if (slen == 0u)
            break;
        const uint8_t *sptr = (const uint8_t *)enet_clean_ptr(*(const uint8_t * const *)(p + 2u));
        if (!sptr)
            return ERR_CONTROL;
        if ((uint32_t)total + (uint32_t)slen > ENET_MAX_FRAME)
            return ERR_EBUF_OVERFLOW;
        for (uint16_t i = 0u; i < slen; i++)
            st->tx_pkt[total + i] = sptr[i];
        total = (uint16_t)(total + slen);
        p += 6u;
    }

    if (total < 14u)
        return ERR_EBUF_SIZE;

    for (uint32_t i = 0u; i < 6u; i++)
        st->tx_pkt[6u + i] = st->mac[i];

    uint32_t eth_base = enet_slot_base(st->slot);
    uint32_t t0 = sys_time_us();
    while (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_TX_READY)) {
        if ((sys_time_us() - t0) > 20000u)
            return ERR_CONTROL;
    }

    eth_write_frame(st, st->tx_pkt, total);
    return ERR_NO_ERR;
}

static uint16_t eth_pop_rx(enet_state_t *st)
{
    uint32_t eth_base = enet_slot_base(st->slot);
    if (!(eth_rd32(eth_base, ETH_REG_STATUS) & ETH_STAT_RX_AVAIL))
        return 0u;

    uint32_t info = eth_rd32(eth_base, ETH_REG_RX_INFO);
    uint16_t flen = (uint16_t)(info & 0x7FFu);
    if (flen < 14u || flen > ENET_MAX_FRAME) {
        eth_wr32(eth_base, ETH_REG_RX_POP, 1u);
        st->rx_err++;
        return 0u;
    }

    uint32_t words = ((uint32_t)flen + 3u) >> 2;
    for (uint32_t i = 0u; i < words; i++) {
        uint32_t w = eth_rd32(eth_base, ETH_REG_BUF + (i << 2));
        uint32_t b = i << 2;
        st->rx_pkt[b] = (uint8_t)(w & 0xFFu);
        if (b + 1u < flen) st->rx_pkt[b + 1u] = (uint8_t)((w >> 8)  & 0xFFu);
        if (b + 2u < flen) st->rx_pkt[b + 2u] = (uint8_t)((w >> 16) & 0xFFu);
        if (b + 3u < flen) st->rx_pkt[b + 3u] = (uint8_t)((w >> 24) & 0xFFu);
    }
    eth_wr32(eth_base, ETH_REG_RX_POP, 1u);
    st->rx_ok++;
    return flen;
}

static int mac_match(const uint8_t *a, const uint8_t *b)
{
    for (uint32_t i = 0u; i < 6u; i++) {
        if (a[i] != b[i])
            return 0;
    }
    return 1;
}

static int rx_filter_accept(const enet_state_t *st, const uint8_t *dst)
{
    if (mac_match(dst, st->mac))
        return 1;
    if ((dst[0] & dst[1] & dst[2] & dst[3] & dst[4] & dst[5]) == 0xFFu)
        return 1;
    if (dst[0] & 0x01u) {
        for (uint32_t i = 0u; i < ENET_MAX_MCAST; i++) {
            if (st->mcast_used[i] && mac_match(dst, st->mcast[i]))
                return 1;
        }
    }
    return 0;
}

void enet_vbl_poll(enet_state_t *st)
{
    if (!st)
        return;

    uint8_t has_ph = 0u;
    for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
        if (st->phs[i].active) {
            has_ph = 1u;
            break;
        }
    }
    if (!has_ph)
        return;

    for (uint32_t burst = 0u; burst < 8u; burst++) {
        uint16_t flen = eth_pop_rx(st);
        if (flen == 0u)
            break;
        if (!rx_filter_accept(st, st->rx_pkt))
            continue;

        /* eth_mac already strips the 4-byte Ethernet FCS; trim 802.3 padding */
        uint16_t etype = ((uint16_t)st->rx_pkt[12] << 8) | st->rx_pkt[13];
        uint16_t payload_end = (etype <= 1500u && (uint16_t)(14u + etype) <= flen)
                               ? (uint16_t)(14u + etype)
                               : flen;
        uint16_t match_type = (etype <= 1500u) ? 0u : etype;
        uint8_t dispatched = 0u;

        for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
            if (st->phs[i].active && st->phs[i].prot_type == match_type && st->phs[i].handler) {
                for (uint32_t k = 0u; k < 14u; k++)
                    st->rha[k] = st->rx_pkt[k];
                st->rx_len = payload_end;
                st->rx_off = 14u;
                uint16_t rem = (payload_end > 14u) ? (uint16_t)(payload_end - 14u) : 0u;
                dispatched = 1u;
                enet_call_ph(st->phs[i].handler, etype, rem,
                             st->rha + 14u, st->rha + 14u, st);
                break;
            }
        }
        if (st->rx_log_cnt < 16u) {
            st->rx_log_cnt++;
            enet_uart_puts("ENET: rx fl=");
            enet_uart_hex(flen, 4u);
            enet_uart_puts(" pl=");
            enet_uart_hex(payload_end, 4u);
            enet_uart_puts(" et=");
            enet_uart_hex(etype, 4u);
            enet_uart_puts(" ph=");
            enet_uart_hex(dispatched, 1u);
            enet_uart_puts("\r\n");
        }
    }
}

static int run_loopback_selftest(enet_state_t *st)
{
    uint32_t eth_base = enet_slot_base(st->slot);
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

    eth_write_frame(st, st->tx_pkt, 60u);

    uint32_t t0 = sys_time_us();
    while ((sys_time_us() - t0) < 500u) {
        uint16_t flen = eth_pop_rx(st);
        if (flen >= 60u &&
            st->rx_pkt[12] == 0x90u && st->rx_pkt[13] == 0x00u &&
            st->rx_pkt[14] == 'P'   && st->rx_pkt[15] == 'M' &&
            st->rx_pkt[16] == 'A'   && st->rx_pkt[17] == 'R') {
            return 1;
        }
    }
    return 0;
}

int16_t enet_driver_open(uint8_t *pb, uint8_t *dce, void *vbl_fn,
                         void *read_pkt_fn, void *read_rest_fn)
{
    _Static_assert(__builtin_offsetof(enet_state_t, st_ptr) ==
                   __builtin_offsetof(enet_state_t, vbl_task) + 14u,
                   "vbl_trampoline st_ptr offset mismatch");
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
        if (!mac_new_ptr_clear((uint32_t)sizeof(enet_state_t), &st))
            return ERR_OPEN;

        st->magic = ENET_STATE_MAGIC;
        st->slot  = slot;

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
        eth_wr32(eth_base, ETH_REG_CTRL, ETH_CTRL_RX_EN | ETH_CTRL_TX_EN);

        int lb_ok = run_loopback_selftest(st);
        *(volatile uint32_t *)(uintptr_t)(enet_sys_base() + 0x0Cu) = lb_ok ? 0x504D4152u : 0x504D414Fu;
    } else {
        eth_wr32(eth_base, ETH_REG_CTRL, ETH_CTRL_RX_EN | ETH_CTRL_TX_EN);
    }

    if (!st->vbl_installed) {
        *(uint16_t *)(st->vbl_task + 4u)  = 1u; /* qType = vType */
        *(void **)(st->vbl_task + 6u)     = vbl_fn;
        *(uint16_t *)(st->vbl_task + 10u) = 1u;
        st->st_ptr = st;
        if (mac_vinstall(st->vbl_task) == 0)
            st->vbl_installed = 1u;
    }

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
        uint16_t flen = eth_pop_rx(st);
        if (flen == 0u)
            return ERR_NO_ERR;
        uint16_t copy_n = (flen > bsz) ? bsz : flen;
        for (uint16_t i = 0u; i < copy_n; i++)
            buf[i] = st->rx_pkt[i];
        *(uint16_t *)(pb + 36u) = copy_n;
        return (flen > bsz) ? ERR_EBUF_SIZE : ERR_NO_ERR;
    }

    if (cs == CS_EATTACHPH) {
        uint16_t ptype = *(uint16_t *)(pb + 28u);
        void *fn = enet_clean_ptr(*(void **)(pb + 30u));
        int32_t free_idx = -1;
        for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
            if (st->phs[i].active) {
                if (st->phs[i].prot_type == ptype)
                    return ERR_LAP_PROT;
            } else if (free_idx < 0) {
                free_idx = (int32_t)i;
            }
        }
        if (free_idx < 0)
            return ERR_LAP_PROT;
        st->phs[free_idx].prot_type = ptype;
        st->phs[free_idx].handler   = fn;
        st->phs[free_idx].active    = 1u;
        return ERR_NO_ERR;
    }

    if (cs == CS_EDETACHPH) {
        uint16_t ptype = *(uint16_t *)(pb + 28u);
        for (uint32_t i = 0u; i < ENET_MAX_PHS; i++) {
            if (st->phs[i].active && st->phs[i].prot_type == ptype) {
                st->phs[i].active = 0u;
                return ERR_NO_ERR;
            }
        }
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
    pb = (uint8_t *)enet_clean_ptr(pb);
    (void)dce;
    uint16_t cs = pb ? *(uint16_t *)(pb + 26u) : 0u;
    enet_uart_puts("ENET: status cs=");
    enet_uart_hex(cs, 4u);
    enet_uart_puts("\r\n");
    return ERR_STATUS;
}

int16_t enet_driver_close(uint8_t *pb, uint8_t *dce)
{
    (void)pb;
    enet_state_t *st = g_active_from_pb(dce);
    if (st) {
        if (st->vbl_installed) {
            mac_vremove(st->vbl_task);
            st->vbl_installed = 0u;
        }
        eth_wr32(enet_slot_base(st->slot), ETH_REG_CTRL, 0u);
        enet_uart_puts("ENET: close\r\n");
    }
    return ERR_NO_ERR;
}
