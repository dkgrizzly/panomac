/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Classic Mac OS Control Panel ('cdev') entry wrapper for PanoMac Display & PRAM */

#include "panomac_ui.h"

#define CDEV_INIT_DEV    0
#define CDEV_HIT_DEV     1
#define CDEV_CLOSE_DEV   2
#define CDEV_NUL_DEV     3
#define CDEV_UPDATE_DEV  4
#define CDEV_ACTIV_DEV   5
#define CDEV_DEACTIV_DEV 6
#define CDEV_KEY_DEV     7
#define CDEV_MAC_DEV     8

#define CDEV_MEM_ERR     0

int32_t cdev_main(int32_t message, int32_t item, int32_t num_items, int32_t cp_id,
                  void *the_event, int32_t cdev_val, void *cp_dialog)
{
    (void)cp_id;

    if (message == CDEV_MAC_DEV)
        return 1;

    if (message == CDEV_INIT_DEV) {
        void **sh = mac_new_handle_clear((uint32_t)sizeof(pcd_state_t));
        if (!sh)
            return CDEV_MEM_ERR;

        mac_hlock(sh);
        pcd_state_t *st = (pcd_state_t *)(*sh);
        pm_ui_init(st, cp_dialog, (int16_t)num_items);
        mac_hunlock(sh);
        return (int32_t)(uintptr_t)sh;
    }

    if ((uint32_t)cdev_val <= 0x100u)
        return cdev_val;

    void **sh = (void **)(uintptr_t)cdev_val;
    mac_hlock(sh);
    pcd_state_t *st = (pcd_state_t *)(*sh);

    if (message == CDEV_HIT_DEV) {
        pm_ui_hit(st, (int16_t)(item - st->num_items), the_event);
    } else if (message == CDEV_UPDATE_DEV) {
        pm_ui_update(st);
    } else if (message == CDEV_ACTIV_DEV) {
        pm_ui_activate(st, 1u);
    } else if (message == CDEV_DEACTIV_DEV) {
        pm_ui_activate(st, 0u);
    } else if (message == CDEV_CLOSE_DEV) {
        pm_ui_close(st);
        mac_hunlock(sh);
        mac_dispos_handle(sh);
        return 0;
    }

    mac_hunlock(sh);
    return cdev_val;
}
