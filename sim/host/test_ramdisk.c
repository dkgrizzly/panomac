/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host Unit Tests for M10 4 MB HFS Quick-Formatter & Streaming Paged LZ4 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../fw/common/hfs_fmt.h"
#include "../../fw/slot9_usb/usb_ramdisk.h"

static uint16_t rd_u16be(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t rd_u32be(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | p[3];
}

typedef struct {
    uint8_t *img;
    uint32_t max_blocks;
} ram_disk_host_t;

static int host_write_sec(uint32_t lba, const void *buf512, void *ctx)
{
    ram_disk_host_t *d = (ram_disk_host_t *)ctx;
    if (lba >= d->max_blocks)
        return -1;
    memcpy(d->img + lba * 512u, buf512, 512u);
    return 0;
}

static void test_hfs_quick_format(void)
{
    uint32_t blocks = 8192u;
    uint8_t *img = (uint8_t *)calloc(blocks, 512u);
    ram_disk_host_t d = { img, blocks };

    if (hfs_quick_format(blocks, "PanoRAM", 0xA8123456u, host_write_sec, &d) != 0) {
        fprintf(stderr, "FAIL: hfs_quick_format returned error\n");
        exit(1);
    }

    const uint8_t *mdb = img + 2u * 512u;
    const uint8_t *alt = img + (blocks - 2u) * 512u;
    if (rd_u16be(mdb) != 0x4244u || memcmp(mdb, alt, 512u) != 0) {
        fprintf(stderr, "FAIL: MDB signature/alternate mismatch\n");
        exit(1);
    }
    if (rd_u32be(mdb + 2u) != 0xA8123456u || rd_u16be(mdb + 18u) != 4093u ||
        rd_u32be(mdb + 20u) != 1024u || rd_u16be(mdb + 28u) != 4u ||
        rd_u16be(mdb + 34u) != (4093u - 32u)) {
        fprintf(stderr, "FAIL: MDB geometry mismatch (alblks=%u free=%u)\n",
                rd_u16be(mdb + 18u), rd_u16be(mdb + 34u));
        exit(1);
    }
    if (mdb[36] != 7u || memcmp(mdb + 37, "PanoRAM", 7u) != 0) {
        fprintf(stderr, "FAIL: Volume name mismatch\n");
        exit(1);
    }
    if (rd_u32be(mdb + 70u) != 1u || rd_u32be(mdb + 74u) != 16384u ||
        rd_u32be(mdb + 78u) != 16384u || rd_u16be(mdb + 82u) != 0u ||
        rd_u32be(mdb + 84u) != 0u || rd_u32be(mdb + 88u) != 0u) {
        fprintf(stderr, "FAIL: MDB counts/clump offsets invalid\n");
        exit(1);
    }

    const uint8_t *vbm = img + 3u * 512u;
    if (vbm[0] != 0xFFu || vbm[1] != 0xFFu || vbm[2] != 0xFFu || vbm[3] != 0xFFu || vbm[4] != 0x00u) {
        fprintf(stderr, "FAIL: Volume bitmap alloc bits mismatch\n");
        exit(1);
    }

    const uint8_t *xt0 = img + 4u * 512u;
    if (xt0[8] != 0x01u || rd_u16be(xt0 + 32u) != 512u || rd_u16be(xt0 + 34u) != 7u ||
        rd_u32be(xt0 + 36u) != 32u || rd_u32be(xt0 + 40u) != 31u || xt0[248] != 0x80u) {
        fprintf(stderr, "FAIL: Extents B-tree header invalid\n");
        exit(1);
    }

    const uint8_t *ct0 = img + 36u * 512u;
    const uint8_t *ct1 = img + 37u * 512u;
    if (ct0[8] != 0x01u || rd_u16be(ct0 + 14u) != 1u || rd_u32be(ct0 + 16u) != 1u ||
        rd_u32be(ct0 + 20u) != 2u || rd_u16be(ct0 + 34u) != 37u || ct0[248] != 0xC0u) {
        fprintf(stderr, "FAIL: Catalog B-tree header invalid\n");
        exit(1);
    }
    if (ct1[8] != 0xFFu || rd_u16be(ct1 + 10u) != 2u ||
        rd_u16be(ct1 + 510u) != 14u || rd_u16be(ct1 + 508u) != 98u || rd_u16be(ct1 + 506u) != 152u ||
        ct1[14] != 13u || rd_u32be(ct1 + 16u) != 1u || ct1[20] != 7u ||
        memcmp(ct1 + 21u, "PanoRAM", 7u) != 0 || ct1[28] != 1u ||
        rd_u32be(ct1 + 34u) != 2u || rd_u32be(ct1 + 38u) != 0xA8123456u ||
        rd_u32be(ct1 + 42u) != 0xA8123456u ||
        ct1[98] != 7u || rd_u32be(ct1 + 100u) != 2u || ct1[106] != 3u ||
        rd_u32be(ct1 + 116u) != 1u || ct1[120] != 7u || memcmp(ct1 + 121u, "PanoRAM", 7u) != 0) {
        fprintf(stderr, "FAIL: Catalog root leaf records invalid\n");
        exit(1);
    }

    /* Even-length volume name key alignment check (nlen=6 -> 1+12=13 bytes padded to 14) */
    memset(img, 0, blocks * 512u);
    if (hfs_quick_format(blocks, "RAMDsk", 0xA8123456u, host_write_sec, &d) != 0) {
        fprintf(stderr, "FAIL: hfs_quick_format(RAMDsk) returned error\n");
        exit(1);
    }
    if (ct1[14] != 12u || rd_u16be(ct1 + 510u) != 14u ||
        rd_u16be(ct1 + 508u) != 98u || rd_u16be(ct1 + 506u) != 152u ||
        ct1[28] != 1u || ct1[98] != 7u || ct1[120] != 6u ||
        memcmp(ct1 + 121u, "RAMDsk", 6u) != 0) {
        fprintf(stderr, "FAIL: Even-length volume name catalog padding invalid\n");
        exit(1);
    }

    free(img);
}

typedef struct {
    const uint8_t *src;
    uint32_t       src_pos;
    uint32_t       src_len;
    uint8_t       *lpddr;
    uint32_t       lpddr_size;
    uint32_t       cur_page;
} stream_host_ctx_t;

static uint8_t host_src_next(void *ctx)
{
    stream_host_ctx_t *c = (stream_host_ctx_t *)ctx;
    if (c->src_pos >= c->src_len)
        return 0u;
    return c->src[c->src_pos++];
}

static uint8_t host_mem_rd(uint32_t pos, void *ctx)
{
    stream_host_ctx_t *c = (stream_host_ctx_t *)ctx;
    uint32_t page = pos >> 15;
    if (page != c->cur_page)
        c->cur_page = page;
    return c->lpddr[(c->cur_page << 15) | (pos & 0x7FFFu)];
}

static void host_mem_wr(uint32_t pos, uint8_t val, void *ctx)
{
    stream_host_ctx_t *c = (stream_host_ctx_t *)ctx;
    uint32_t page = pos >> 15;
    if (page != c->cur_page)
        c->cur_page = page;
    c->lpddr[(c->cur_page << 15) | (pos & 0x7FFFu)] = val;
}

static void test_lz4_stream_paged(void)
{
    /* Craft a >96 KB payload exercising cross-32KB and cross-64KB page references + RLE */
    const uint32_t raw_len = 100000u;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    for (uint32_t i = 0u; i < 40000u; i++)
        raw[i] = (uint8_t)((i * 37u + (i >> 7)) & 0xFFu);

    uint8_t *comp = (uint8_t *)malloc(raw_len * 2u);
    uint32_t cpos = 0u;

    /* Block 1: 40000 bytes literals (crosses 32 KB page 0 -> 1) */
    comp[cpos++] = 0xF0u;
    uint32_t rem = 40000u - 15u;
    while (rem >= 255u) {
        comp[cpos++] = 255u;
        rem -= 255u;
    }
    comp[cpos++] = (uint8_t)rem;
    memcpy(comp + cpos, raw, 40000u);
    cpos += 40000u;

    /* Match 1: copy 30000 bytes from offset 35000 (reads across page 0 -> page 1, writes into page 2) */
    uint32_t pos = 40000u;
    for (uint32_t i = 0u; i < 30000u; i++)
        raw[pos + i] = raw[pos - 35000u + i];
    pos += 30000u;
    cpos = 0u;
    comp[cpos++] = 0xFFu;
    rem = 40000u - 15u;
    while (rem >= 255u) { comp[cpos++] = 255u; rem -= 255u; }
    comp[cpos++] = (uint8_t)rem;
    memcpy(comp + cpos, raw, 40000u);
    cpos += 40000u;
    comp[cpos++] = (uint8_t)(35000u & 0xFFu);
    comp[cpos++] = (uint8_t)(35000u >> 8);
    uint32_t mrem = 30000u - 19u;
    while (mrem >= 255u) { comp[cpos++] = 255u; mrem -= 255u; }
    comp[cpos++] = (uint8_t)mrem;

    /* Sequence 2: 10 literal bytes + 29990 RLE match bytes at offset=1 (crosses 96 KB page 2 -> 3) */
    for (uint32_t i = 0u; i < 10u; i++)
        raw[pos + i] = (uint8_t)(0xA0u + i);
    for (uint32_t i = 0u; i < 29990u; i++)
        raw[pos + 10u + i] = raw[pos + 9u];
    comp[cpos++] = (10u << 4) | 15u;
    memcpy(comp + cpos, raw + pos, 10u);
    cpos += 10u;
    comp[cpos++] = 1u;
    comp[cpos++] = 0u;
    mrem = 29990u - 19u;
    while (mrem >= 255u) { comp[cpos++] = 255u; mrem -= 255u; }
    comp[cpos++] = (uint8_t)mrem;

    uint8_t *lpddr = (uint8_t *)calloc(128u * 1024u, 1u);
    stream_host_ctx_t ctx = { comp, 0u, cpos, lpddr, 128u * 1024u, 0xFFFFFFFFu };
    int dec = usb9_lz4_decompress_stream(cpos, raw_len,
                                          host_src_next, host_mem_rd, host_mem_wr, &ctx);
    if (dec != (int)raw_len || memcmp(raw, lpddr, raw_len) != 0) {
        fprintf(stderr, "FAIL: streamed paged LZ4 mismatch (dec=%d expected=%u)\n", dec, raw_len);
        exit(1);
    }

    free(lpddr);
    free(comp);
    free(raw);
}

int main(void)
{
    test_hfs_quick_format();
    test_lz4_stream_paged();
    printf("PASS: test_ramdisk (4MB HFS quick-format + 32KB paged streaming LZ4 OK)\n");
    return 0;
}
