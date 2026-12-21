/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host unit testbench for fw/slot9_usb/usb_msc.c (CBW/CSW, APM, SCSI TIB) */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>

#ifndef HOST_UNIT_TEST
#define HOST_UNIT_TEST
#endif
#include "../../fw/slot9_usb/usb_msc.h"

static void wr16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void wr32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

typedef struct {
    uint8_t blocks[10][512];
} mock_apm_disk_t;

static void make_apm_entry(uint8_t blk[512], uint32_t map_entries,
                           uint32_t start, uint32_t count, const char *type)
{
    memset(blk, 0, 512u);
    wr16be(blk + 0u, 0x504Du); /* 'PM' */
    wr32be(blk + 4u, map_entries);
    wr32be(blk + 8u, start);
    wr32be(blk + 12u, count);
    strcpy((char *)(blk + 48u), type);
}

static int mock_apm_read(void *ctx, uint32_t lba, uint8_t buf[512])
{
    const mock_apm_disk_t *d = (const mock_apm_disk_t *)ctx;
    if (!d || lba >= 10u)
        return -1;
    memcpy(buf, d->blocks[lba], 512u);
    return 0;
}

int main(void)
{
    /* 1. BOT CBW / CSW tests */
    uint8_t cbw[31];
    const uint8_t cdb[10] = {0x28u, 0u, 0u, 0u, 0u, 4u, 0u, 0u, 1u, 0u};
    usb_msc_build_cbw(cbw, 0x11223344u, 512u, 1u, cdb, 10u);
    assert(cbw[0] == 0x55u && cbw[1] == 0x53u && cbw[2] == 0x42u && cbw[3] == 0x43u);
    assert(cbw[4] == 0x44u && cbw[5] == 0x33u && cbw[6] == 0x22u && cbw[7] == 0x11u);
    assert(cbw[8] == 0x00u && cbw[9] == 0x02u && cbw[12] == 0x80u && cbw[14] == 10u);
    assert(cbw[15] == 0x28u && cbw[20] == 4u);

    uint8_t csw[13] = {0x55u, 0x53u, 0x42u, 0x53u, 0x44u, 0x33u, 0x22u, 0x11u, 0, 0, 0, 0, 0};
    assert(usb_msc_check_csw(csw, 0x11223344u) == 0);
    csw[12] = 1u;
    assert(usb_msc_check_csw(csw, 0x11223344u) == -101);
    csw[12] = 2u;
    assert(usb_msc_check_csw(csw, 0x11223344u) == -1);

    /* 2. Apple Partition Map parser tests */
    uint8_t blk[512];
    memset(blk, 0, sizeof(blk));
    wr16be(blk + 0u, 0x504Du); /* 'PM' */
    wr32be(blk + 4u, 3u);
    wr32be(blk + 8u, 64u);
    wr32be(blk + 12u, 1024u);
    strcpy((char *)(blk + 48u), "Apple_partition_map");
    uint32_t st = 0u, cnt = 0u, me = 0u;
    assert(usb_msc_parse_apm_entry(blk, &st, &cnt, &me) == 0);
    assert(me == 3u && st == 64u && cnt == 1024u);

    strcpy((char *)(blk + 48u), "Apple_HFS");
    assert(usb_msc_parse_apm_entry(blk, &st, &cnt, &me) == 1);
    assert(st == 64u && cnt == 1024u);

    blk[0] = 0u;
    assert(usb_msc_parse_apm_entry(blk, &st, &cnt, &me) == -1);

    /* 3. SCSI TIB interpreter (scInc + scAdd + scStop) in <4GB mmap arena */
    uint8_t *arena = (uint8_t *)mmap(NULL, 4096u, PROT_READ | PROT_WRITE,
                                     MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(arena != MAP_FAILED);
    uint8_t *dst = arena + 0;
    uint8_t *src = arena + 64;
    uint8_t *tib = arena + 128;

    for (uint32_t i = 0u; i < 64u; i++) {
        src[i] = (uint8_t)(0xA0u + i);
        dst[i] = 0u;
    }

    memset(tib, 0, 30u);
    wr16be(tib + 0u, 1u); /* scInc */
    wr32be(tib + 2u, (uint32_t)(uintptr_t)dst);
    wr32be(tib + 6u, 16u);
    wr16be(tib + 10u, 3u); /* scAdd(tib[2], 16) */
    wr32be(tib + 12u, (uint32_t)(uintptr_t)(tib + 2u));
    wr32be(tib + 16u, 16u);
    wr16be(tib + 20u, 7u); /* scStop */
    uint32_t ob = 0u;
    assert(usb_scsi_run_tib(tib, src, 64u, 0u, &ob) == 0);
    assert(ob == 16u);
    assert(memcmp(dst, src, 16u) == 0);
    assert(dst[16] == 0u);

    /* Write mode via TIB */
    memset(tib, 0, 30u);
    wr16be(tib + 0u, 1u); /* scInc */
    wr32be(tib + 2u, (uint32_t)(uintptr_t)src);
    wr32be(tib + 6u, 32u);
    wr16be(tib + 10u, 7u); /* scStop */
    memset(dst, 0, 64u);
    assert(usb_scsi_run_tib(tib, dst, 64u, 1u, &ob) == 0);
    assert(ob == 32u);
    assert(memcmp(dst, src, 32u) == 0);

    /* 4. Multi-sector scLoop measurement & streaming (3 * 512 B = 1536 B) without scAdd */
    uint8_t *big_arena = (uint8_t *)mmap(NULL, 8192u, PROT_READ | PROT_WRITE,
                                         MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    assert(big_arena != MAP_FAILED);
    uint8_t *big_dst = big_arena;
    uint8_t *big_tib = big_arena + 4096u;
    for (uint32_t i = 0u; i < 1536u; i++)
        big_dst[i] = 0u;

    memset(big_tib, 0, 30u);
    wr16be(big_tib + 0u, 1u); /* scInc(512) */
    wr32be(big_tib + 2u, (uint32_t)(uintptr_t)big_dst);
    wr32be(big_tib + 6u, 512u);
    wr16be(big_tib + 10u, 5u); /* scLoop(-10, 3) */
    wr32be(big_tib + 12u, (uint32_t)-10);
    wr32be(big_tib + 16u, 3u);
    wr16be(big_tib + 20u, 7u); /* scStop */
    assert(usb_scsi_tib_measure(big_tib) == 1536u);
    /* Measure must not mutate the TIB */
    assert((uint32_t)(uintptr_t)big_dst ==
           (((uint32_t)big_tib[2] << 24) | ((uint32_t)big_tib[3] << 16) |
            ((uint32_t)big_tib[4] << 8)  | (uint32_t)big_tib[5]));

    usb_tib_cursor_t cur;
    usb_scsi_tib_init(&cur, big_tib);
    uint8_t sec[512];
    for (int s = 0; s < 3; s++) {
        memset(sec, 0x30 + s, sizeof(sec));
        int rc = usb_scsi_tib_step(&cur, sec, 512u, 0u, &ob);
        assert(ob == 512u);
        assert(rc == (s < 2 ? 1 : 0));
    }
    for (int s = 0; s < 3; s++) {
        for (uint32_t i = 0u; i < 512u; i++)
            assert(big_dst[s * 512 + i] == (uint8_t)(0x30 + s));
    }
    uint32_t end_ptr = ((uint32_t)big_tib[2] << 24) | ((uint32_t)big_tib[3] << 16) |
                       ((uint32_t)big_tib[4] << 8)  | (uint32_t)big_tib[5];
    uint32_t end_cnt = ((uint32_t)big_tib[16] << 24) | ((uint32_t)big_tib[17] << 16) |
                       ((uint32_t)big_tib[18] << 8)  | (uint32_t)big_tib[19];
    assert(end_ptr == (uint32_t)(uintptr_t)(big_dst + 1536u));
    assert(end_cnt == 0u);

    /* 4b. Byte-loop [scInc(dst, 1), scLoop(-10, 36), scStop] */
    memset(dst, 0, 64u);
    memset(tib, 0, 30u);
    wr16be(tib + 0u, 1u); /* scInc(dst, 1) */
    wr32be(tib + 2u, (uint32_t)(uintptr_t)dst);
    wr32be(tib + 6u, 1u);
    wr16be(tib + 10u, 5u); /* scLoop(-10, 36) */
    wr32be(tib + 12u, (uint32_t)-10);
    wr32be(tib + 16u, 36u);
    wr16be(tib + 20u, 7u); /* scStop */
    assert(usb_scsi_tib_measure(tib) == 36u);
    assert(usb_scsi_run_tib(tib, src, 36u, 0u, &ob) == 0);
    assert(ob == 36u && memcmp(dst, src, 36u) == 0);
    end_ptr = ((uint32_t)tib[2] << 24) | ((uint32_t)tib[3] << 16) |
              ((uint32_t)tib[4] << 8)  | (uint32_t)tib[5];
    end_cnt = ((uint32_t)tib[16] << 24) | ((uint32_t)tib[17] << 16) |
              ((uint32_t)tib[18] << 8)  | (uint32_t)tib[19];
    assert(end_ptr == (uint32_t)(uintptr_t)(dst + 36u));
    assert(end_cnt == 0u);

    /* 4c. Short buffered read: [scInc(dst, 255), scStop] with 36 bytes available */
    memset(dst, 0, 64u);
    memset(tib, 0, 20u);
    wr16be(tib + 0u, 1u);
    wr32be(tib + 2u, (uint32_t)(uintptr_t)dst);
    wr32be(tib + 6u, 255u);
    wr16be(tib + 10u, 7u);
    usb_scsi_tib_init(&cur, tib);
    assert(usb_scsi_tib_step(&cur, src, 36u, 0u, &ob) == 1);
    assert(ob == 36u && memcmp(dst, src, 36u) == 0);
    end_ptr = ((uint32_t)tib[2] << 24) | ((uint32_t)tib[3] << 16) |
              ((uint32_t)tib[4] << 8)  | (uint32_t)tib[5];
    assert(end_ptr == (uint32_t)(uintptr_t)(dst + 36u));

    /* 5. scNoInc sequential transfer without mutating scParam1 */
    memset(dst, 0, 64u);
    memset(tib, 0, 20u);
    wr16be(tib + 0u, 2u); /* scNoInc */
    wr32be(tib + 2u, (uint32_t)(uintptr_t)dst);
    wr32be(tib + 6u, 8u);
    wr16be(tib + 10u, 7u); /* scStop */
    assert(usb_scsi_run_tib(tib, src, 8u, 0u, &ob) == 0);
    assert(ob == 8u && memcmp(dst, src, 8u) == 0 && dst[8] == 0u);
    end_ptr = ((uint32_t)tib[2] << 24) | ((uint32_t)tib[3] << 16) |
              ((uint32_t)tib[4] << 8)  | (uint32_t)tib[5];
    assert(end_ptr == (uint32_t)(uintptr_t)dst);

    /* Streaming scNoInc(big_dst, 512) in two 256-byte calls */
    memset(big_dst, 0, 512u);
    memset(big_tib, 0, 20u);
    wr16be(big_tib + 0u, 2u); /* scNoInc */
    wr32be(big_tib + 2u, (uint32_t)(uintptr_t)big_dst);
    wr32be(big_tib + 6u, 512u);
    wr16be(big_tib + 10u, 7u); /* scStop */
    for (uint32_t i = 0u; i < 512u; i++)
        sec[i] = (uint8_t)(i ^ 0x5Au);
    usb_scsi_tib_init(&cur, big_tib);
    assert(usb_scsi_tib_step(&cur, sec, 256u, 0u, &ob) == 1 && ob == 256u);
    assert(usb_scsi_tib_step(&cur, sec + 256u, 256u, 0u, &ob) == 0 && ob == 256u);
    assert(memcmp(big_dst, sec, 512u) == 0);
    end_ptr = ((uint32_t)big_tib[2] << 24) | ((uint32_t)big_tib[3] << 16) |
              ((uint32_t)big_tib[4] << 8)  | (uint32_t)big_tib[5];
    assert(end_ptr == (uint32_t)(uintptr_t)big_dst);

    munmap(big_arena, 8192u);
    munmap(arena, 4096u);

    /* 6. Multi-partition APM collection on a simulated 16 GB (31,250,000 blk) disk */
    mock_apm_disk_t apm_disk;
    memset(&apm_disk, 0, sizeof(apm_disk));
    make_apm_entry(apm_disk.blocks[1], 7u, 1u, 63u, "Apple_partition_map");
    make_apm_entry(apm_disk.blocks[2], 7u, 64u, 54u, "Apple_Driver43");
    make_apm_entry(apm_disk.blocks[3], 7u, 128u, 4000000u, "Apple_HFS");
    make_apm_entry(apm_disk.blocks[4], 7u, 4000128u, 4000000u, "Apple_HFS");
    make_apm_entry(apm_disk.blocks[5], 7u, 8000128u, 1000000u, "Apple_HFSX"); /* not HFS */
    make_apm_entry(apm_disk.blocks[6], 7u, 17000000u, 4000000u, "Apple_HFS"); /* >8 GiB LBA */
    make_apm_entry(apm_disk.blocks[7], 7u, 30000000u, 2000000u, "Apple_HFS"); /* OOB skipped */

    uint8_t sec_scratch[512];
    usb_apm_part_t parts[USB9_MAX_APM_PARTS];
    uint8_t found = usb_msc_collect_apm_parts(mock_apm_read, &apm_disk, sec_scratch,
                                              31250000u, parts, USB9_MAX_APM_PARTS);
    assert(found == 3u);
    assert(parts[0].start_lba == 128u && parts[0].block_count == 4000000u);
    assert(parts[1].start_lba == 4000128u && parts[1].block_count == 4000000u);
    assert(parts[2].start_lba == 17000000u && parts[2].block_count == 4000000u);

    /* max_parts limit respected */
    found = usb_msc_collect_apm_parts(mock_apm_read, &apm_disk, sec_scratch,
                                      31250000u, parts, 2u);
    assert(found == 2u);
    assert(parts[0].start_lba == 128u && parts[1].start_lba == 4000128u);

    /* Missing APM signature returns 0 */
    apm_disk.blocks[1][0] = 0u;
    found = usb_msc_collect_apm_parts(mock_apm_read, &apm_disk, sec_scratch,
                                      31250000u, parts, USB9_MAX_APM_PARTS);
    assert(found == 0u);

    /* 7. Driver Descriptor Map (DDM) SCSI driver detection */
    uint8_t ddm[512];
    memset(ddm, 0, sizeof(ddm));
    wr16be(ddm + 0u, 0x4552u); /* 'ER' */
    wr16be(ddm + 2u, 512u);
    wr32be(ddm + 4u, 7831552u);
    wr16be(ddm + 16u, 1u);     /* drv_cnt = 1 (Lido style) */
    wr32be(ddm + 18u, 64u);    /* ddBlock */
    wr16be(ddm + 22u, 18u);    /* ddSize */
    wr16be(ddm + 24u, 0x0001u);/* Mac SCSI driver */
    assert(usb_msc_has_ddm_driver(ddm, 7831552u) == 1u);

    /* Out-of-bounds ddBlock -> 0 */
    wr32be(ddm + 18u, 7831550u);
    assert(usb_msc_has_ddm_driver(ddm, 7831552u) == 0u);

    /* Unsupported ddType -> 0 */
    wr32be(ddm + 18u, 64u);
    wr16be(ddm + 24u, 0x0701u);
    assert(usb_msc_has_ddm_driver(ddm, 7831552u) == 0u);

    /* m6_usb_hd.img style (drv_cnt = 0) -> 0 */
    wr16be(ddm + 16u, 0u);
    assert(usb_msc_has_ddm_driver(ddm, 256u) == 0u);

    /* Raw / non-ER block 0 -> 0 */
    ddm[0] = 0u;
    assert(usb_msc_has_ddm_driver(ddm, 7831552u) == 0u);

    printf("PASS: test_usb_msc (BOT CBW/CSW, APM PM multi-part, DDM, SCSI TIB + streaming)\n");
    return 0;
}
