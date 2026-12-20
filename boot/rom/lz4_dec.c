/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Clean-room raw LZ4 block decompressor for PanoMac 68020 boot stub */

#include <stdint.h>

int lz4_decompress_block(const uint8_t *src, uint32_t src_len,
                         uint8_t *dst, uint32_t max_dst_len)
{
    const uint8_t *sp = src;
    const uint8_t *send = src + src_len;
    uint8_t *dp = dst;
    uint8_t *dend = dst + max_dst_len;

    while (sp < send) {
        uint8_t tok = *sp++;
        uint32_t lit_len = (uint32_t)(tok >> 4);

        if (lit_len == 15U) {
            uint8_t extra;
            do {
                if (sp >= send)
                    return -1;
                extra = *sp++;
                lit_len += extra;
            } while (extra == 255U);
        }

        if ((uint32_t)(send - sp) < lit_len || (uint32_t)(dend - dp) < lit_len)
            return -1;

        while (lit_len-- > 0U)
            *dp++ = *sp++;

        if (sp >= send)
            break;

        if ((uint32_t)(send - sp) < 2U)
            return -1;

        uint32_t offset = (uint32_t)sp[0] | ((uint32_t)sp[1] << 8);
        sp += 2;
        if (offset == 0U || offset > (uint32_t)(dp - dst))
            return -1;

        uint32_t match_len = (uint32_t)(tok & 0x0FU) + 4U;
        if ((tok & 0x0FU) == 15U) {
            uint8_t extra;
            do {
                if (sp >= send)
                    return -1;
                extra = *sp++;
                match_len += extra;
            } while (extra == 255U);
        }

        if ((uint32_t)(dend - dp) < match_len)
            return -1;

        const uint8_t *mp = dp - offset;
        while (match_len-- > 0U)
            *dp++ = *mp++;
    }

    return (int)(dp - dst);
}
