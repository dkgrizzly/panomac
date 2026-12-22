/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared compile-time and runtime PRAM-backed UART debug flag for PanoMac firmware */

#ifndef PANOMAC_DBG_H
#define PANOMAC_DBG_H

#include <stdint.h>

#ifndef PANOMAC_UART_DEBUG
#define PANOMAC_UART_DEBUG 1
#endif

#define PM_PRAM_DBG_ADDR 0x97u
#define PM_PRAM_DBG_ON   0x44u /* 'D' */

static inline uint8_t pm_dbg_enabled(uint32_t sys_base)
{
#if PANOMAC_UART_DEBUG && defined(__m68k__) && !defined(HOST_UNIT_TEST)
    uint16_t sr;
    __asm__ volatile (
        "move.w %%sr, %0\n\t"
        "ori.w  #0x0700, %%sr"
        : "=d"(sr)
        :
        : "cc", "memory"
    );
    volatile uint32_t *pram_addr = (volatile uint32_t *)(uintptr_t)(sys_base + 0x10u);
    volatile uint32_t *pram_data = (volatile uint32_t *)(uintptr_t)(sys_base + 0x14u);
    uint32_t saved = *pram_addr & 0xFFu;
    *pram_addr = PM_PRAM_DBG_ADDR;
    uint32_t val = *pram_data & 0xFFu;
    *pram_addr = saved;
    __asm__ volatile ("move.w %0, %%sr" : : "d"(sr) : "cc", "memory");
    return (val == PM_PRAM_DBG_ON) ? 1u : 0u;
#else
    (void)sys_base;
    return 0u;
#endif
}

static inline void pm_dbg_set(uint32_t sys_base, uint8_t on)
{
#if PANOMAC_UART_DEBUG && defined(__m68k__) && !defined(HOST_UNIT_TEST)
    uint16_t sr;
    __asm__ volatile (
        "move.w %%sr, %0\n\t"
        "ori.w  #0x0700, %%sr"
        : "=d"(sr)
        :
        : "cc", "memory"
    );
    volatile uint32_t *pram_addr = (volatile uint32_t *)(uintptr_t)(sys_base + 0x10u);
    volatile uint32_t *pram_data = (volatile uint32_t *)(uintptr_t)(sys_base + 0x14u);
    uint32_t saved = *pram_addr & 0xFFu;
    *pram_addr = PM_PRAM_DBG_ADDR;
    *pram_data = on ? PM_PRAM_DBG_ON : 0x00u;
    *pram_addr = saved;
    __asm__ volatile ("move.w %0, %%sr" : : "d"(sr) : "cc", "memory");
#else
    (void)sys_base;
    (void)on;
#endif
}

#endif /* PANOMAC_DBG_H */
