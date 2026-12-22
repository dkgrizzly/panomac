/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared state struct for PanoMac Slot $A .ENET driver */

#ifndef ENET_STATE_H
#define ENET_STATE_H

#include <stdint.h>

#define ENET_STATE_MAGIC 0x504D454Eu
#define ENET_MAX_PHS     8u
#define ENET_MAX_MCAST   16u
#define ENET_MAX_FRAME   1536u

typedef struct {
    uint16_t prot_type;
    uint16_t active;
    void    *handler;
} enet_ph_t;

typedef struct {
    uint8_t   ph_tramp[16]; /* offset 0: ReadPacket(+0)/ReadRest(+2) A4 trampolines */
    uint8_t   vbl_task[14];
    void     *st_ptr;
    uint32_t  magic;
    uint8_t   slot;
    uint8_t   general_mode;
    uint8_t   link_up;
    uint8_t   vbl_installed;
    uint8_t   rx_log_cnt;
    uint8_t   mac[6];
    uint8_t   rha[14u + 64u];
    uint32_t  rx_ok;
    uint32_t  tx_ok;
    uint32_t  rx_err;
    enet_ph_t phs[ENET_MAX_PHS];
    uint8_t   mcast[ENET_MAX_MCAST][6];
    uint8_t   mcast_used[ENET_MAX_MCAST];
    uint8_t   rx_pkt[ENET_MAX_FRAME];
    uint16_t  rx_len;
    uint16_t  rx_off;
    uint8_t   tx_pkt[ENET_MAX_FRAME];
} enet_state_t;

#endif
