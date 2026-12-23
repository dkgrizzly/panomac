/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Shared Classic HFS Quick-Formatter (freestanding 68k + host testable) */

#include "hfs_fmt.h"

static void wr_u16be(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFFu);
}

static void wr_u32be(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)((v >> 16) & 0xFFu);
    p[2] = (uint8_t)((v >> 8) & 0xFFu);
    p[3] = (uint8_t)(v & 0xFFu);
}

static void zero_sec(uint8_t *sec)
{
    for (uint32_t i = 0u; i < 512u; i++)
        sec[i] = 0u;
}

static void init_btree_header(uint8_t *sec, uint16_t depth, uint32_t root,
                              uint32_t nrecs, uint32_t fnode, uint32_t lnode,
                              uint16_t keylen, uint32_t nnodes, uint32_t free_nodes,
                              uint32_t clumpsz, uint8_t map0)
{
    zero_sec(sec);
    /* Node descriptor (14 B) */
    sec[8]  = 0x01u; /* ndType = kBTHeaderNode */
    sec[11] = 3u;    /* ndNRecs = 3 */

    /* Record 0 (+14): BTHeaderRec (106 B) */
    wr_u16be(sec + 14u, depth);
    wr_u32be(sec + 16u, root);
    wr_u32be(sec + 20u, nrecs);
    wr_u32be(sec + 24u, fnode);
    wr_u32be(sec + 28u, lnode);
    wr_u16be(sec + 32u, 512u);    /* bthNodeSize */
    wr_u16be(sec + 34u, keylen);  /* bthKeyLen */
    wr_u32be(sec + 36u, nnodes);  /* bthNNodes */
    wr_u32be(sec + 40u, free_nodes);
    wr_u32be(sec + 46u, clumpsz); /* bthClpSiz */

    /* Record 2 (+248): Map record */
    sec[248] = map0;

    /* Record offset table at end of node (reverse order) */
    wr_u16be(sec + 504u, 504u);
    wr_u16be(sec + 506u, 248u);
    wr_u16be(sec + 508u, 120u);
    wr_u16be(sec + 510u, 14u);
}

int hfs_quick_format(uint32_t total_blocks, const char *vol_name,
                     uint32_t mac_time, hfs_write_fn write_sec, void *ctx)
{
    if (!write_sec || total_blocks < 256u || total_blocks > 65535u)
        return -1;

    const char *vname = (vol_name && vol_name[0]) ? vol_name : "PanoRAM";
    uint8_t nlen = 0u;
    while (vname[nlen] != '\0' && nlen < 27u)
        nlen++;

    uint32_t alblk_sz   = 1024u;
    uint32_t num_alblks = (total_blocks - 5u) / 2u;
    uint32_t vbm_secs   = (num_alblks + 4095u) / 4096u;
    uint32_t alblk_st   = 3u + vbm_secs;
    num_alblks = (total_blocks - alblk_st - 2u) / 2u;

    uint16_t xt_alblks = 16u; /* 16 KB (32 nodes) Extents B-tree */
    uint16_t ct_alblks = 16u; /* 16 KB (32 nodes) Catalog B-tree */
    uint16_t used_al   = (uint16_t)(xt_alblks + ct_alblks);
    if (num_alblks <= used_al)
        return -1;

    uint8_t sec[512];

    /* Boot blocks (sectors 0..1) and last empty sector */
    zero_sec(sec);
    if (write_sec(0u, sec, ctx) != 0) return -1;
    if (write_sec(1u, sec, ctx) != 0) return -1;
    if (write_sec(total_blocks - 1u, sec, ctx) != 0) return -1;

    /* Volume Bitmap at sectors 3 .. 3 + vbm_secs - 1 */
    for (uint32_t s = 0u; s < vbm_secs; s++) {
        zero_sec(sec);
        for (uint16_t blk = 0u; blk < used_al; blk++) {
            if ((uint32_t)(blk >> 12) == s) {
                uint16_t in_sec = (uint16_t)(blk & 4095u);
                sec[in_sec >> 3] |= (uint8_t)(0x80u >> (in_sec & 7u));
            }
        }
        if (write_sec(3u + s, sec, ctx) != 0) return -1;
    }

    /* Extents B-tree (sectors alblk_st .. alblk_st + xt_alblks*2 - 1) */
    init_btree_header(sec, 0u, 0u, 0u, 0u, 0u, 7u,
                      (uint32_t)xt_alblks * 2u, (uint32_t)xt_alblks * 2u - 1u,
                      (uint32_t)xt_alblks * alblk_sz, 0x80u);
    if (write_sec(alblk_st, sec, ctx) != 0) return -1;

    zero_sec(sec);
    for (uint32_t i = 1u; i < (uint32_t)xt_alblks * 2u; i++) {
        if (write_sec(alblk_st + i, sec, ctx) != 0) return -1;
    }

    /* Catalog B-tree header (node 0) */
    uint32_t ct_sec = alblk_st + (uint32_t)xt_alblks * 2u;
    init_btree_header(sec, 1u, 1u, 2u, 1u, 1u, 37u,
                      (uint32_t)ct_alblks * 2u, (uint32_t)ct_alblks * 2u - 2u,
                      (uint32_t)ct_alblks * alblk_sz, 0xC0u);
    if (write_sec(ct_sec, sec, ctx) != 0) return -1;

    /* Catalog root leaf node (node 1): Root directory record + thread record */
    zero_sec(sec);
    sec[8] = 0xFFu; /* ndType = kBTLeafNode */
    sec[9] = 1u;    /* ndNHeight = 1 */
    wr_u16be(sec + 10u, 2u); /* ndNRecs = 2 */

    /* Record 0: Root Directory Record (parID = 1, name = vname) */
    uint16_t r0_off = 14u;
    uint8_t r0_klen = (uint8_t)(6u + nlen);
    sec[r0_off + 0u] = r0_klen;
    sec[r0_off + 1u] = 0u;
    wr_u32be(sec + r0_off + 2u, 1u); /* ckrParID = 1 */
    sec[r0_off + 6u] = nlen;
    for (uint8_t i = 0u; i < nlen; i++)
        sec[r0_off + 7u + i] = (uint8_t)vname[i];
    uint16_t r0_data = (uint16_t)(r0_off + (((1u + (uint32_t)r0_klen) + 1u) & ~1u));
    sec[r0_data + 0u] = 1u; /* cdrType = cdrDirRec (70 B) */
    wr_u32be(sec + r0_data + 6u, 2u); /* dirDirID = 2 */
    wr_u32be(sec + r0_data + 10u, mac_time); /* dirCrDat */
    wr_u32be(sec + r0_data + 14u, mac_time); /* dirMdDat */

    /* Record 1: Root Directory Thread Record (parID = 2, name = "") */
    uint16_t r1_off = (uint16_t)(r0_data + 70u);
    sec[r1_off + 0u] = 7u; /* ckrKeyLen = 7 */
    wr_u32be(sec + r1_off + 2u, 2u); /* ckrParID = 2 */
    uint16_t r1_data = (uint16_t)(r1_off + 8u);
    sec[r1_data + 0u] = 3u; /* cdrType = cdrThdRec (46 B) */
    wr_u32be(sec + r1_data + 10u, 1u); /* thdParID = 1 */
    sec[r1_data + 14u] = nlen;
    for (uint8_t i = 0u; i < nlen; i++)
        sec[r1_data + 15u + i] = (uint8_t)vname[i];

    /* Reverse record offset table at end of node */
    uint16_t free_off = (uint16_t)(r1_data + 46u);
    wr_u16be(sec + 506u, free_off);
    wr_u16be(sec + 508u, r1_off);
    wr_u16be(sec + 510u, r0_off);
    if (write_sec(ct_sec + 1u, sec, ctx) != 0) return -1;

    zero_sec(sec);
    for (uint32_t i = 2u; i < (uint32_t)ct_alblks * 2u; i++) {
        if (write_sec(ct_sec + i, sec, ctx) != 0) return -1;
    }

    /* Master Directory Block (Primary @ sector 2, Alternate @ total_blocks - 2) */
    zero_sec(sec);
    wr_u16be(sec + 0u, 0x4244u);  /* 'BD' */
    wr_u32be(sec + 2u, mac_time); /* drCrDate */
    wr_u32be(sec + 6u, mac_time); /* drLsMod */
    wr_u16be(sec + 10u, 0x0100u); /* drAtrb (unmounted cleanly) */
    wr_u16be(sec + 12u, 0u);      /* drNmFls */
    wr_u16be(sec + 14u, 3u);      /* drVBMSt */
    wr_u16be(sec + 16u, 0u);      /* drAllocPtr */
    wr_u16be(sec + 18u, (uint16_t)num_alblks);
    wr_u32be(sec + 20u, alblk_sz);
    wr_u32be(sec + 24u, (uint32_t)xt_alblks * alblk_sz); /* drClpSiz */
    wr_u16be(sec + 28u, (uint16_t)alblk_st);
    wr_u32be(sec + 30u, 16u);     /* drNxtCNID */
    wr_u16be(sec + 34u, (uint16_t)(num_alblks - used_al));
    sec[36] = nlen;
    for (uint8_t i = 0u; i < nlen; i++)
        sec[37u + i] = (uint8_t)vname[i];
    wr_u32be(sec + 70u, 1u); /* drWrCnt */
    wr_u32be(sec + 74u, (uint32_t)xt_alblks * alblk_sz); /* drXTClpSiz */
    wr_u32be(sec + 78u, (uint32_t)ct_alblks * alblk_sz); /* drCTClpSiz */
    wr_u32be(sec + 130u, (uint32_t)xt_alblks * alblk_sz); /* drXTFlSize */
    wr_u16be(sec + 134u, 0u);
    wr_u16be(sec + 136u, xt_alblks);
    wr_u32be(sec + 146u, (uint32_t)ct_alblks * alblk_sz); /* drCTFlSize */
    wr_u16be(sec + 150u, xt_alblks);
    wr_u16be(sec + 152u, ct_alblks);

    if (write_sec(2u, sec, ctx) != 0) return -1;
    if (write_sec(total_blocks - 2u, sec, ctx) != 0) return -1;
    return 0;
}
