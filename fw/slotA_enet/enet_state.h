/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared state struct for PanoMac Slot $A .ENET driver */

#ifndef ENET_STATE_H
#define ENET_STATE_H

#include <stdint.h>

#define ENET_STATE_MAGIC  0x504D454Eu
#define ENET_MAX_PHS      8u
#define ENET_MAX_MCAST    16u
#define ENET_MAX_FRAME    1536u
#define ENET_SW_RX_SLOTS  8u

typedef struct {
    uint16_t prot_type;
    uint16_t active;
    void    *handler;
} enet_ph_t;

typedef struct {
    uint8_t   ph_tramp[16]; /* +0:  ReadPacket(+0)/ReadRest(+2) A4 trampolines */
    const uint8_t *rx_cur_ptr; /* +16: next unread RX byte (used by slotA_drvr.S) */
    uint16_t  rx_rem;       /* +20: unread bytes remaining (used by slotA_drvr.S) */
    uint16_t  rx_pad22;     /* +22 */
    uint8_t   vbl_task[14];
    void     *st_ptr;
    uint8_t   slot_iqe[16]; /* SlotIntQElement (16 bytes) */
    uint32_t  magic;
    uint32_t  eth_base_32;
    uint32_t  eth_base_24;
    uint32_t  dma_mmu_key;
    uint32_t  tx_phys;
    uint32_t  rx_phys[ENET_SW_RX_SLOTS];
    uint8_t   slot;
    uint8_t   general_mode;
    uint8_t   link_up;
    uint8_t   vbl_installed;
    uint8_t   isr_installed;
    uint8_t   in_rx_poll;
    uint8_t   active_ph_cnt;
    uint8_t   tx_dma_pend;
    uint8_t   rx_q_head;
    uint8_t   rx_q_tail;
    uint8_t   rx_q_cnt;
    uint8_t   cur_rx_slot;
    uint16_t  rx_len;
    uint16_t  rx_off;
    uint8_t   mac[6];
    uint8_t   rha[14u + 64u];
    uint32_t  rx_ok;
    uint32_t  tx_ok;
    uint32_t  rx_err;
    enet_ph_t phs[ENET_MAX_PHS];
    uint8_t   mcast[ENET_MAX_MCAST][6];
    uint8_t   mcast_used[ENET_MAX_MCAST];
    uint16_t  rx_ring_len[ENET_SW_RX_SLOTS];
    uint8_t   rx_ring[ENET_SW_RX_SLOTS][ENET_MAX_FRAME] __attribute__((aligned(16)));
    uint8_t   tx_pkt[ENET_MAX_FRAME] __attribute__((aligned(16)));
} enet_state_t;

#endif
