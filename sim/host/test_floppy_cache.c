/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit test suite for 2 MB Slot $9 LPDDR Floppy Read-Ahead & Write-Back Cache */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../fw/slot9_usb/usb9_state.h"
#include "../../fw/slot9_usb/usb_floppy_cache.h"

#define DISK_SECTORS 2880u
#define PAGE_SIZE    (256u * 1024u)
#define CACHE_PAGES  8u

static uint8_t g_cache_ram[CACHE_PAGES * PAGE_SIZE];
static uint8_t g_cur_page = 0u;
static uint8_t g_disk[DISK_SECTORS * 512u];

static uint32_t g_phys_reads = 0u;
static uint32_t g_phys_read_sectors = 0u;
static uint32_t g_phys_writes = 0u;
static uint32_t g_phys_write_sectors = 0u;
static uint32_t g_last_write_lba = 0u;
static uint32_t g_last_write_cnt = 0u;
static int      g_log_drops = 0;

void fcache_host_set_page(uint8_t page)
{
    assert(page < CACHE_PAGES);
    g_cur_page = page;
}

uint8_t fcache_host_get_page(void)
{
    return g_cur_page;
}

uint8_t *fcache_host_win_ptr(void)
{
    return g_cache_ram + ((uint32_t)g_cur_page * PAGE_SIZE);
}

void fcache_host_log(const char *msg)
{
    (void)msg;
    g_log_drops++;
}

int fcache_host_rw_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                          uint32_t lba, uint32_t count, void *buf, uint8_t dir_in)
{
    (void)st;
    (void)drv;
    assert(lba + count <= DISK_SECTORS);
    if (dir_in) {
        g_phys_reads++;
        g_phys_read_sectors += count;
        memcpy(buf, g_disk + (lba * 512u), count * 512u);
    } else {
        g_phys_writes++;
        g_phys_write_sectors += count;
        g_last_write_lba = lba;
        g_last_write_cnt = count;
        memcpy(g_disk + (lba * 512u), buf, count * 512u);
    }
    return 0;
}

static void init_disk_pattern(void)
{
    for (uint32_t s = 0u; s < DISK_SECTORS; s++) {
        for (uint32_t b = 0u; b < 512u; b++)
            g_disk[s * 512u + b] = (uint8_t)((s * 37u + b) & 0xFFu);
    }
}

static void verify_sector_buf(uint32_t lba, const uint8_t *buf)
{
    for (uint32_t b = 0u; b < 512u; b++) {
        uint8_t expect = g_disk[lba * 512u + b];
        assert(buf[b] == expect);
    }
}

int main(void)
{
    usb9_state_t st;
    memset(&st, 0, sizeof(st));
    memset(g_cache_ram, 0xAA, sizeof(g_cache_ram));
    init_disk_pattern();

    usb_msc_drive_t *drv = &st.drives[0];
    drv->active        = 1u;
    drv->ready         = 1u;
    drv->is_ufi        = 1u;
    drv->media_present = 1u;
    drv->block_count   = DISK_SECTORS;
    drv->block_size    = 512u;

    usb9_fcache_probe(&st);
    assert(st.fcache.hw_ok == 1u);

    /* 1. Sequential 1-sector reads across 1 track (sectors 0..17) issue 1 physical 18-sector read */
    uint8_t sec[512 * 10];
    g_phys_reads = g_phys_read_sectors = 0u;
    for (uint32_t s = 0u; s < 18u; s++) {
        assert(usb9_fcache_rw(&st, drv, s, 1u, sec, 0u) == 0);
        verify_sector_buf(s, sec);
    }
    assert(g_phys_reads == 1u);
    assert(g_phys_read_sectors == 18u);

    /* 2. Reading across 256 KB page boundary (lba 508..515 crosses page 0 -> page 1 at 512)
     * 504..521 is ONE 18-sector track (28*18=504), so only 1 physical track read via scratch page 7!
     */
    g_phys_reads = 0u;
    assert(usb9_fcache_rw(&st, drv, 508u, 8u, sec, 0u) == 0);
    assert(g_phys_reads == 1u);
    for (uint32_t i = 0u; i < 8u; i++)
        verify_sector_buf(508u + i, sec + (i * 512u));

    /* 3. Write-back coalescing: write sectors 22, 20, 21 out-of-order -> single 3-sector write on flush */
    uint8_t w20[512], w21[512], w22[512];
    memset(w20, 0x20, 512);
    memset(w21, 0x21, 512);
    memset(w22, 0x22, 512);
    g_phys_writes = 0u;
    assert(usb9_fcache_rw(&st, drv, 22u, 1u, w22, 1u) == 0);
    assert(usb9_fcache_rw(&st, drv, 20u, 1u, w20, 1u) == 0);
    assert(usb9_fcache_rw(&st, drv, 21u, 1u, w21, 1u) == 0);
    assert(g_phys_writes == 0u);
    assert(st.fcache.dirty_count == 3u);

    /* 4. Track read-ahead on a partially dirty track (read sector 19 -> must NOT clobber 20..22!) */
    assert(usb9_fcache_rw(&st, drv, 19u, 4u, sec, 0u) == 0);
    verify_sector_buf(19u, sec);
    assert(sec[512] == 0x20u);
    assert(sec[1024] == 0x21u);
    assert(sec[1536] == 0x22u);

    /* 5. Idle VBL timer flush (60 ticks idle, then 61st tick flushes 1 coalesced run 20..22) */
    for (int t = 0; t < 60; t++) {
        usb9_fcache_vbl_tick(&st);
        assert(g_phys_writes == 0u);
    }
    usb9_fcache_vbl_tick(&st);
    assert(g_phys_writes == 1u);
    assert(g_last_write_lba == 20u);
    assert(g_last_write_cnt == 3u);
    assert(st.fcache.dirty_count == 0u);
    assert(g_disk[20u * 512u] == 0x20u);
    assert(g_disk[21u * 512u] == 0x21u);
    assert(g_disk[22u * 512u] == 0x22u);

    /* 6. Synchronous page-crossing write flush (sectors 510..515 across page 0 -> page 1) */
    uint8_t cross[6 * 512];
    for (uint32_t i = 0u; i < 6u; i++)
        memset(cross + (i * 512u), (int)(0xB0u + i), 512);
    g_phys_writes = 0u;
    assert(usb9_fcache_rw(&st, drv, 510u, 6u, cross, 1u) == 0);
    assert(st.fcache.dirty_count == 6u);
    assert(usb9_fcache_flush(&st, drv, 0u) == 0);
    assert(st.fcache.dirty_count == 0u);
    assert(g_phys_writes == 1u);
    assert(g_last_write_lba == 510u);
    assert(g_last_write_cnt == 6u);
    for (uint32_t i = 0u; i < 6u; i++)
        assert(g_disk[(510u + i) * 512u] == (uint8_t)(0xB0u + i));

    printf("PASS: test_floppy_cache (read-ahead, 256KB page crossing, write-back coalescing OK)\n");
    return 0;
}
