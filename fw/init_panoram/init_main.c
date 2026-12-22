/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS System 6/7 'INIT' Extension: Enables & Formats 4 MB PanoRAM Disk */

#include "../common/mac_rd_client.h"

void panoram_init_main(void)
{
    static const uint8_t drv_name[10] = {
        9, '.', 'P', 'a', 'n', 'o', 'U', 'S', 'B', '9'
    };
    int16_t ref_num = 0;
    if (mac_pb_open(drv_name, &ref_num) != 0)
        return;

    mac_rd_info_t info;
    if (mac_rd_query_info(ref_num, &info) != 0)
        return;
    if ((info.flags & RD_FLG_MOUNTED) != 0u)
        return;

    (void)mac_rd_mount_or_format(ref_num, 0u, 0u);
}
