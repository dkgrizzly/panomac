/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Macintosh OS Device Manager, VBL, HID, and Block/Floppy Shim for Slot $9 */

#include "usb9_state.h"
#include "usb_hid.h"
#include "usb_msc.h"
#include "usb_ramdisk.h"

#define USB9_STATE_MAGIC   0x504D3956u /* 'PM9V' */
#define PM91_MAGIC         0x504D3931u /* 'PM91' */
#define PM9O_MAGIC         0x504D394Fu /* 'PM9O' */
#define ISP_SCRATCH_OFF    0x0308u
#define SYS_SCRATCH_OFF    0x000Cu
#define PTCF_MAGIC         0x50544346u /* 'PTCF' */
#define PMCF_MAGIC         0x504D4346u /* 'PMCF' */
#define FLASH_CFG_OFF_4MB  0x003F0000u

#define PANOMAC_CS_GET_CFG   0x5001u
#define PANOMAC_CS_SET_SENSE 0x5002u
#define PANOMAC_CS_SAVE_PRAM 0x5003u
#define PANOMAC_CS_SET_DBG   0x5004u

#define SD_POWER_OFF       1u
#define SD_RESTART         2u
#define SD_INSTALL         3u
#define SD_REMOVE          4u

#define SYS_PRAM_ADDR      (*(volatile uint32_t *)(usb9_sys_base() + 0x0010u))
#define SYS_PRAM_DATA      (*(volatile uint32_t *)(usb9_sys_base() + 0x0014u))
#define SYS_VIDEO_REG      (*(volatile uint32_t *)(usb9_sys_base() + 0x0018u))
#define SYS_TIME_US_REG    (*(volatile uint32_t *)(usb9_sys_base() + 0x001Cu))
#define SYS_PWR            (*(volatile uint32_t *)(usb9_sys_base() + 0x0028u))
#define SPI_CTRL_REG       (*(volatile uint32_t *)(usb9_sys_base() + 0x2000u))
#define SPI_STAT_REG       (*(volatile uint32_t *)(usb9_sys_base() + 0x2004u))
#define SPI_XFER8_REG      (*(volatile uint32_t *)(usb9_sys_base() + 0x2008u))
#define SPI_XFER32_REG     (*(volatile uint32_t *)(usb9_sys_base() + 0x200Cu))

#define MAC_SYS_EVT_BUF    (*(volatile uint32_t *)0x0146u)
#define MAC_TICKS          (*(volatile uint32_t *)0x016Au)
#define MAC_MB_TICKS       (*(volatile uint32_t *)0x016Eu)
#define MAC_MB_STATE       (*(volatile uint8_t  *)0x0172u)
#define MAC_KEY_MAP        ((volatile uint8_t   *)0x0174u)
#define MAC_KEY_LAST       (*(volatile uint16_t *)0x0184u)
#define MAC_KEY_TIME       (*(volatile uint32_t *)0x0186u)
#define MAC_KEY_REP_TIME   (*(volatile uint32_t *)0x018Au)
#define MAC_KEY_THRESH     (*(volatile int16_t  *)0x018Eu)
#define MAC_KEY_REP_THRESH (*(volatile int16_t  *)0x0190u)
#define MAC_DRV_QHDR_HEAD  (*(volatile uint32_t *)0x030Au)
#define MAC_VCB_QHDR_HEAD  (*(volatile uint32_t *)0x0358u)

#define MAC_MTEMP_V        (*(volatile int16_t  *)0x0828u)
#define MAC_MTEMP_H        (*(volatile int16_t  *)0x082Au)
#define MAC_RAW_MOUSE_V    (*(volatile int16_t  *)0x082Cu)
#define MAC_RAW_MOUSE_H    (*(volatile int16_t  *)0x082Eu)
#define MAC_CRSR_PIN_TOP   (*(volatile int16_t  *)0x0834u)
#define MAC_CRSR_PIN_LEFT  (*(volatile int16_t  *)0x0836u)
#define MAC_CRSR_PIN_BOT   (*(volatile int16_t  *)0x0838u)
#define MAC_CRSR_PIN_RIGHT (*(volatile int16_t  *)0x083Au)
#define MAC_CRSR_BUSY      (*(volatile uint8_t  *)0x08CDu)
#define MAC_CRSR_NEW       (*(volatile uint8_t  *)0x08CEu)
#define MAC_CRSR_COUPLE    (*(volatile uint8_t  *)0x08CFu)
#define MAC_JCRSR_TASK     (*(volatile uint32_t *)0x08EEu)
#define MAC_JGNE_FILTER    (*(volatile uint32_t *)0x029Au)
#define MAC_SD_QHDR        (*(volatile uint32_t *)0x0BBCu)

#define EVT_MOUSE_DOWN     1u
#define EVT_MOUSE_UP       2u
#define EVT_KEY_DOWN       3u
#define EVT_KEY_UP         4u
#define EVT_AUTO_KEY       5u
#define EVT_DISK_INSERT    7u

extern void usb9_scsi_install(usb9_state_t *st, void *tramp_fn);
extern void usb9_scsi_ensure_trap(usb9_state_t *st);
extern void usb9_scsi_uninstall(usb9_state_t *st);

uint32_t usb9_sys_base(void)
{
    return usb9_mmu32() ? 0x50FF0000u : 0x00FF0000u;
}

uint32_t usb9_gpio_base(void)
{
    return usb9_sys_base() + 0x1000u;
}

uint8_t usb9_vol_mounted(void)
{
    uint32_t vcb = MAC_VCB_QHDR_HEAD;
    if (vcb == 0u || vcb == 0xFFFFFFFFu)
        return 0u;
    if ((*(volatile uint16_t *)0x03F6u) == 0xFFFFu) /* FSFCBLen before _InitFS */
        return 0u;
    return ((vcb & 0x00FFFFFFu) != 0u) ? 1u : 0u;
}

static inline void *clean_mac_ptr(void *p)
{
    uintptr_t a = (uintptr_t)p;
    if ((a & 0xE0000000u) != 0u)
        a &= 0x00FFFFFFu;
    return (void *)a;
}

static inline void **mac_new_handle_sys_clear(uint32_t bytes)
{
    register uint32_t d0 __asm__("d0") = bytes;
    register uint32_t a0 __asm__("a0");
    __asm__ volatile (
        ".short 0xA722\n\t"
        : "=a"(a0), "+d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return 0;
    return (void **)a0;
}

static inline void mac_hlock(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA029\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_dispos_handle(void **h)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)h;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA023\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_vinstall(usb9_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA033\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_vremove(usb9_vbl_task_t *vbl)
{
    register uint32_t a0 __asm__("a0") = (uint32_t)vbl;
    register uint32_t d0 __asm__("d0");
    __asm__ volatile (
        ".short 0xA034\n\t"
        : "+a"(a0), "=d"(d0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_call_jcrsr_task(void)
{
    uint32_t fn = MAC_JCRSR_TASK;
    if (fn == 0u || MAC_CRSR_NEW == 0u || MAC_CRSR_BUSY != 0u)
        return;
    if (MAC_CRSR_PIN_RIGHT <= MAC_CRSR_PIN_LEFT + 64 ||
        MAC_CRSR_PIN_BOT <= MAC_CRSR_PIN_TOP + 64)
        return;
    register uint32_t a0 __asm__("a0") = fn;
    __asm__ volatile (
        "move.w %%sr, -(%%sp)\n\t"
        "ori.w  #0x0200, %%sr\n\t"
        "movem.l %%d0-%%d7/%%a0-%%a6, -(%%sp)\n\t"
        "jsr    (%%a0)\n\t"
        "movem.l (%%sp)+, %%d0-%%d7/%%a0-%%a6\n\t"
        "move.w (%%sp)+, %%sr\n\t"
        : "+a"(a0)
        :
        : "cc", "memory"
    );
}

static inline void mac_post_event(uint16_t evt_code, uint32_t evt_msg)
{
    if (MAC_SYS_EVT_BUF == 0u)
        return;
    register uint32_t d0 __asm__("d0") = evt_msg;
    register uint32_t a0 __asm__("a0") = (uint32_t)evt_code;
    __asm__ volatile (
        ".short 0xA02F\n\t"
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static inline void mac_add_drive(void *drvr_qel_ptr, int16_t drv_num, int16_t ref_num)
{
    register uint32_t d0 __asm__("d0") = (((uint32_t)(uint16_t)drv_num) << 16) |
                                          (uint16_t)ref_num;
    register uint32_t a0 __asm__("a0") = (uint32_t)drvr_qel_ptr;
    __asm__ volatile (
        ".short 0xA04E\n\t" /* _AddDrive */
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

static uint16_t mac_get_sys_version(void)
{
    uint8_t rec[16];
    for (uint32_t i = 0u; i < 16u; i++)
        rec[i] = 0u;
    register uint32_t d0 __asm__("d0") = 1u;
    register uint32_t a0 __asm__("a0") = (uint32_t)(uintptr_t)rec;
    __asm__ volatile (
        ".short 0xA090\n\t" /* _SysEnvirons */
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return 0x0600u;
    return *(uint16_t *)(rec + 4u);
}

static inline void mac_shutdown(uint16_t selector)
{
    register uint16_t sel __asm__("d0") = selector;
    __asm__ volatile (
        "move.w %0, -(%%sp)\n\t"
        ".short 0xA895\n\t" /* _ShutDown */
        :
        : "r"(sel)
        : "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void spi_wait_idle(void)
{
    while ((SPI_STAT_REG & 1u) != 0u) {
    }
}

uint8_t usb9_spi_xfer8(uint8_t v)
{
    spi_wait_idle();
    SPI_XFER8_REG = (uint32_t)v;
    spi_wait_idle();
    return (uint8_t)(SPI_XFER8_REG & 0xFFu);
}

uint32_t usb9_spi_xfer32(uint32_t v)
{
    spi_wait_idle();
    SPI_XFER32_REG = v;
    spi_wait_idle();
    return SPI_XFER32_REG;
}

uint8_t usb9_spi_read_jedec_4mb(void)
{
    volatile uint32_t *spi_ctrl = &SPI_CTRL_REG;
    *spi_ctrl = 0x0101u; /* CS asserted, clk_div=1 */
    usb9_spi_xfer8(0x9Fu);
    uint8_t mfr = usb9_spi_xfer8(0x00u);
    (void)usb9_spi_xfer8(0x00u);
    uint8_t cap = usb9_spi_xfer8(0x00u);
    *spi_ctrl = 0x0100u;
    return (mfr != 0x00u && mfr != 0xFFu && cap >= 0x16u && cap != 0xFFu) ? 1u : 0u;
}

static uint32_t spi_cfg_checksum(const uint32_t *w)
{
    uint32_t sum = w[0] + w[1] + w[2];
    if ((w[2] & 1u) != 0u) {
        for (uint32_t i = 4u; i < 68u; i++)
            sum += w[i];
    }
    return sum;
}

void usb9_spi_read_words(uint32_t flash_off, uint32_t *dst, uint32_t nwords)
{
    volatile uint32_t *spi_ctrl = &SPI_CTRL_REG;
    *spi_ctrl = 0x0101u;
    (void)usb9_spi_xfer32((0x03u << 24) | (flash_off & 0x00FFFFFFu));
    for (uint32_t i = 0u; i < nwords; i++)
        dst[i] = usb9_spi_xfer32(0xFFFFFFFFu);
    *spi_ctrl = 0x0100u;
}

static int spi_wait_wip(uint32_t timeout_us)
{
    volatile uint32_t *spi_ctrl = &SPI_CTRL_REG;
    volatile uint32_t *time_us  = &SYS_TIME_US_REG;
    uint32_t t0 = *time_us;
    for (;;) {
        *spi_ctrl = 0x0101u;
        usb9_spi_xfer8(0x05u);
        uint8_t sr = usb9_spi_xfer8(0x00u);
        *spi_ctrl = 0x0100u;
        if ((sr & 1u) == 0u)
            return 0;
        if ((*time_us - t0) >= timeout_us)
            return -1;
    }
}

static uint8_t valid_disp_mode(uint8_t m)
{
    return (m == 2u || m == 6u || m == 10u || m == 11u || m == 12u) ? 1u : 0u;
}

static uint8_t active_disp_mode(void)
{
    uint32_t sv = SYS_VIDEO_REG;
    if ((sv & (1u << 8)) != 0u)
        return (sv & (1u << 11)) ? 12u : ((sv & (1u << 9)) ? 11u : 10u);
    return (uint8_t)(sv & 7u);
}

static uint8_t spi_cfg_read(usb9_state_t *st, uint8_t *saved_sense, uint8_t *has_cfg)
{
    uint32_t buf[68];
    uint8_t active = active_disp_mode();
    st->in_poll = 1u;
    uint8_t flash_ok = usb9_spi_read_jedec_4mb();
    if (flash_ok)
        usb9_spi_read_words(FLASH_CFG_OFF_4MB, buf, 68u);
    st->in_poll = 0u;

    if (flash_ok && buf[0] == PTCF_MAGIC && valid_disp_mode((uint8_t)buf[1]) &&
        buf[3] == spi_cfg_checksum(buf)) {
        *saved_sense = (uint8_t)buf[1];
        *has_cfg     = 1u;
    } else {
        *saved_sense = valid_disp_mode(active) ? active : 6u;
        *has_cfg     = 0u;
    }
    return flash_ok;
}

static int spi_cfg_write(usb9_state_t *st, uint8_t sense)
{
    uint32_t buf[68];
    uint8_t *pram = (uint8_t *)(&buf[4]);
    volatile uint32_t *spi_ctrl  = &SPI_CTRL_REG;
    volatile uint32_t *pram_addr = &SYS_PRAM_ADDR;
    volatile uint32_t *pram_data = &SYS_PRAM_DATA;

    st->in_poll = 1u;
    if (!usb9_spi_read_jedec_4mb()) {
        st->in_poll = 0u;
        return -20;
    }

    uint16_t sr;
    __asm__ volatile (
        "move.w %%sr, %0\n\t"
        "ori.w  #0x0700, %%sr"
        : "=d"(sr)
        :
        : "cc", "memory"
    );
    for (uint32_t i = 0u; i < 256u; i++) {
        *pram_addr = i;
        pram[i] = (uint8_t)(*pram_data & 0xFFu);
    }
    __asm__ volatile ("move.w %0, %%sr" : : "d"(sr) : "cc", "memory");

    buf[0] = PTCF_MAGIC;
    buf[1] = (uint32_t)sense;
    buf[2] = 1u;
    buf[3] = spi_cfg_checksum(buf);

    /* WREN + 64 KB sector erase at 0x3F0000 */
    *spi_ctrl = 0x0101u;
    usb9_spi_xfer8(0x06u);
    *spi_ctrl = 0x0100u;

    *spi_ctrl = 0x0101u;
    (void)usb9_spi_xfer32((0xD8u << 24) | FLASH_CFG_OFF_4MB);
    *spi_ctrl = 0x0100u;
    if (spi_wait_wip(3000000u) != 0) {
        st->in_poll = 0u;
        return -20;
    }

    /* Program page 0 (64 words = 256 B) and page 1 (4 words = 16 B) */
    for (uint32_t off = 0u; off < 68u; off += 64u) {
        uint32_t chunk = (68u - off > 64u) ? 64u : (68u - off);
        *spi_ctrl = 0x0101u;
        usb9_spi_xfer8(0x06u);
        *spi_ctrl = 0x0100u;

        *spi_ctrl = 0x0101u;
        (void)usb9_spi_xfer32((0x02u << 24) | (FLASH_CFG_OFF_4MB + (off << 2)));
        for (uint32_t w = 0u; w < chunk; w++)
            (void)usb9_spi_xfer32(buf[off + w]);
        *spi_ctrl = 0x0100u;
        if (spi_wait_wip(50000u) != 0) {
            st->in_poll = 0u;
            return -20;
        }
    }

    /* Readback verify */
    int mismatch = 0;
    *spi_ctrl = 0x0101u;
    (void)usb9_spi_xfer32((0x03u << 24) | FLASH_CFG_OFF_4MB);
    for (uint32_t i = 0u; i < 68u; i++) {
        if (usb9_spi_xfer32(0xFFFFFFFFu) != buf[i])
            mismatch = 1;
    }
    *spi_ctrl = 0x0100u;

    if (!mismatch) {
        *pram_addr = (1u << 16); /* clear pram_dirty */
        st->pram_sw_dirty = 0u;
    }
    st->in_poll = 0u;
    return mismatch ? -20 : 0;
}

static int spi_cfg_save_pram(usb9_state_t *st)
{
    uint8_t saved_sense = 6u;
    uint8_t has_cfg = 0u;
    spi_cfg_read(st, &saved_sense, &has_cfg);
    int rc = spi_cfg_write(st, saved_sense);
    if (rc == 0)
        st->pram_save_tick = 0u;
    return rc;
}

static void usb9_pram_auto_save(usb9_state_t *st)
{
    if (((SYS_PRAM_ADDR & (1u << 16)) == 0u) && !st->pram_sw_dirty) {
        st->pram_save_tick = 0u;
        return;
    }
    int rc = spi_cfg_save_pram(st);
    if (rc != 0) {
        st->pram_save_tick = st->poll_count + 300u;
        usb_uart_puts("PRAM err\r\n");
    } else {
        usb_uart_puts("PRAM ok\r\n");
    }
}

static void usb9_gne_ensure_filter(usb9_state_t *st)
{
    if (!st || st->gne_stub[0] == 0u)
        return;
    uint32_t stub = (uint32_t)(uintptr_t)&st->gne_stub[0];
    uint32_t cur  = MAC_JGNE_FILTER;
    if (cur == stub)
        return;
    if (cur == 0u || cur == 0xFFFFFFFFu ||
        (cur >= 0x40800000u && cur < 0x40900000u) ||
        (st->orig_gne != 0u && cur == st->orig_gne)) {
        st->orig_gne    = (cur == 0xFFFFFFFFu) ? 0u : cur;
        MAC_JGNE_FILTER = stub;
    }
}

static void get_screen_bounds(int16_t *min_x, int16_t *min_y, int16_t *max_x, int16_t *max_y)
{
    int16_t t = MAC_CRSR_PIN_TOP;
    int16_t l = MAC_CRSR_PIN_LEFT;
    int16_t b = MAC_CRSR_PIN_BOT;
    int16_t r = MAC_CRSR_PIN_RIGHT;
    if (r > l + 64 && b > t + 64) {
        *min_x = l;
        *min_y = t;
        *max_x = (int16_t)(r - 1);
        *max_y = (int16_t)(b - 1);
    } else {
        *min_x = 0;
        *min_y = 0;
        *max_x = 639;
        *max_y = 479;
    }
}

static void attach_hid_endpoints(usb9_state_t *st)
{
    st->hid_ctx_count = 0u;
    st->held_valid    = 0u;
    MAC_KEY_LAST      = 0u;
    for (uint32_t i = 0u; i < 16u; i++)
        MAC_KEY_MAP[i] = 0u;
    usb_int_in_clear_slots(st);

    int16_t lx, ty, rx, by;
    get_screen_bounds(&lx, &ty, &rx, &by);
    uint16_t sw = (uint16_t)(rx - lx + 1);
    uint16_t sh = (uint16_t)(by - ty + 1);

    for (uint8_t d = 0u; d < USB_MAX_DEVS; d++) {
        usb_device_t *dev = &st->bus.devs[d];
        if (dev->addr == 0u || !dev->has_hid)
            continue;
        for (uint8_t e = 0u; e < dev->hid_ep_count && st->hid_ctx_count < USB9_MAX_HID_CTXS; e++) {
            usb_hid_ep_t *ep = &dev->hid_eps[e];
            hid_device_caps_t caps;
            uint8_t have_caps = 0u;

            if (ep->subclass == 1u)
                (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Bu, 1u, ep->iface, 0, 0u);
            (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Au, 0u, ep->iface, 0, 0u);

            uint16_t req_len = (ep->rdesc_len > 0u && ep->rdesc_len <= (uint16_t)sizeof(st->sec_buf))
                             ? ep->rdesc_len
                             : (uint16_t)sizeof(st->sec_buf);
            int rlen = usb_ctrl_xfer(st, dev, 0x81u, 0x06u, 0x2200u, ep->iface, st->sec_buf, req_len);
            if (rlen <= 0) {
                usb_delay_ms(5u);
                rlen = usb_ctrl_xfer(st, dev, 0x81u, 0x06u, 0x2200u, ep->iface, st->sec_buf, req_len);
            }
            if (rlen > 0 && hid_parse_report_descriptor(st->sec_buf, (uint16_t)rlen, &caps) == 0)
                have_caps = 1u;

            if (!have_caps && ep->subclass == 1u) {
                if (ep->proto == 1u) {
                    (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Bu, 0u, ep->iface, 0, 0u);
                    hid_init_boot_keyboard(&caps);
                    have_caps = 1u;
                } else if (ep->proto == 2u) {
                    (void)usb_ctrl_xfer(st, dev, 0x21u, 0x0Bu, 0u, ep->iface, 0, 0u);
                    hid_init_boot_mouse(&caps);
                    have_caps = 1u;
                }
            }
            if (!have_caps)
                continue;

            uint8_t slot = st->hid_ctx_count;
            usb9_hid_ctx_t *ctx = &st->hid_ctxs[slot];
            ctx->active  = 1u;
            ctx->dev_idx = d;
            ctx->ep_idx  = e;
            ctx->slot    = slot;
            hid_input_state_init(&ctx->hid, &caps, sw, sh);

            if (usb_int_in_arm_slot(st, dev, e, slot) == 0)
                st->hid_ctx_count++;
            else
                ctx->active = 0u;
        }
    }
}

static int drive_num_in_use(const usb9_state_t *st, int16_t drv_num)
{
    for (uint8_t i = 0u; i < st->drive_count && i < USB9_MAX_DRIVES; i++) {
        if (st->drives[i].active && st->drives[i].drv_num == drv_num)
            return 1;
    }
    const uint8_t *q = (const uint8_t *)(uintptr_t)MAC_DRV_QHDR_HEAD;
    for (uint32_t steps = 0u; q != 0 && steps < 32u; steps++) {
        int16_t qd = *(const int16_t *)(q + 6u);
        if (qd == drv_num)
            return 1;
        q = (const uint8_t *)(uintptr_t)(*(const uint32_t *)q);
    }
    return 0;
}

static int drive_is_mounted(int16_t drv_num)
{
    if (!usb9_vol_mounted())
        return 0;
    const uint8_t *v = (const uint8_t *)(uintptr_t)MAC_VCB_QHDR_HEAD;
    for (uint32_t steps = 0u; v != 0 && steps < 32u; steps++) {
        v = (const uint8_t *)clean_mac_ptr((void *)(uintptr_t)v);
        if (!v)
            break;
        int16_t vdrv = *(const int16_t *)(v + 72u); /* vcbDrvNum @ +0x48 */
        if (vdrv == drv_num)
            return 1;
        v = (const uint8_t *)(uintptr_t)(*(const uint32_t *)v);
    }
    return 0;
}

uint8_t usb9_drive_is_mounted(int16_t drv_num)
{
    return drive_is_mounted(drv_num) ? 1u : 0u;
}

#if PANOMAC_UART_DEBUG
static void uart_put_s16(int16_t v)
{
    if (v < 0) {
        usb_uart_puts("-");
        usb_uart_dec((uint32_t)(-(int32_t)v));
    } else {
        usb_uart_dec((uint32_t)v);
    }
}
#else
#define uart_put_s16(v) ((void)0)
#endif

static int16_t alloc_free_drive_num(const usb9_state_t *st, uint8_t is_ufi)
{
    int16_t cand = is_ufi ? 3 : 5;
    for (int16_t off = 0; off < 32; off++) {
        int16_t n = (int16_t)(cand + off);
        if (!drive_num_in_use(st, n))
            return n;
    }
    return (int16_t)(8 + st->drive_count);
}

static void install_drive_dqe(usb9_state_t *st, usb_msc_drive_t *drv, uint8_t *next_scsi_id)
{
    drv->drv_num = alloc_free_drive_num(st, drv->is_ufi);
    if (drv->is_ufi || drv->has_scsi_driver || !next_scsi_id || *next_scsi_id >= 7u) {
        drv->scsi_id = 0xFFu;
    } else {
        drv->scsi_id = (*next_scsi_id)++;
    }

    drv->dqe.write_prot  = drv->write_prot ? 0x80u : 0x00u;
    drv->dqe.disk_in_plc = drv->is_ufi ? (drv->media_present ? 0x01u : 0x00u) : 0x08u;
    drv->dqe.drv_inst    = 0x01u;
    drv->dqe.two_side    = drv->is_ufi ? 0x80u : 0x00u;
    drv->dqe.qLink       = 0u;
    drv->dqe.qType       = 1;
    drv->dqe.dQDrive     = drv->drv_num;
    drv->dqe.dQRefNum    = st->driver_refnum;
    drv->dqe.dQFSID      = 0;
    drv->dqe.dQDrvSz     = (uint16_t)(drv->part_blocks & 0xFFFFu);
    drv->dqe.dQDrvSz2    = (uint16_t)(drv->part_blocks >> 16);

    mac_add_drive(&drv->dqe.qLink, drv->drv_num, st->driver_refnum);
    st->drive_count++;
}

static void register_usb_drive(usb9_state_t *st, uint8_t dev_idx,
                               uint8_t *next_scsi_id, uint8_t is_boot)
{
    if (st->drive_count >= USB9_MAX_DRIVES)
        return;

    usb_apm_part_t parts[USB9_MAX_APM_PARTS];
    uint8_t part_cnt = 0u;
    usb_msc_drive_t *drv = &st->drives[st->drive_count];
    if (usb_msc_init_drive(st, drv, dev_idx, parts, USB9_MAX_APM_PARTS, &part_cnt) != 0)
        return;

    if ((is_boot || !usb9_vol_mounted()) && !drv->is_ufi && drv->has_scsi_driver) {
        drv->part_index = 0u;
        drv->drv_num    = 0;
        if (!next_scsi_id || *next_scsi_id >= 7u)
            drv->scsi_id = 0xFFu;
        else
            drv->scsi_id = (*next_scsi_id)++;
        st->drive_count++;
        return;
    }

    drv->part_index = 0u;
    install_drive_dqe(st, drv, next_scsi_id);

    if (!drv->is_ufi && part_cnt > 1u) {
        for (uint8_t k = 1u; k < part_cnt && st->drive_count < USB9_MAX_DRIVES; k++) {
            usb_msc_drive_t *child = &st->drives[st->drive_count];
            const uint8_t *src = (const uint8_t *)drv;
            uint8_t *dst = (uint8_t *)child;
            for (uint32_t i = 0u; i < (uint32_t)sizeof(*child); i++)
                dst[i] = src[i];
            child->part_index  = k;
            child->part_lba    = parts[k].start_lba;
            child->part_blocks = parts[k].block_count;
            install_drive_dqe(st, child, 0);
        }
    }
}

usb_msc_drive_t *usb9_register_romdisk_drive(usb9_state_t *st, uint32_t rd_blocks)
{
    if (!st || st->drive_count >= USB9_MAX_DRIVES ||
        rd_blocks == 0u || rd_blocks > SYS_RD_MAX_BLOCKS)
        return 0;

    usb_msc_drive_t *drv = &st->drives[st->drive_count];
    uint8_t *p = (uint8_t *)drv;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(*drv); i++)
        p[i] = 0u;

    drv->active        = 1u;
    drv->is_romdisk    = 1u;
    drv->ready         = 1u;
    drv->media_present = 1u;
    drv->block_count   = rd_blocks;
    drv->block_size    = 512u;
    drv->part_lba      = 0u;
    drv->part_blocks   = rd_blocks;
    install_drive_dqe(st, drv, 0);
    st->rd_registered  = 1u;
    return drv;
}

int usb9_romdisk_rw(uint32_t lba, uint32_t blocks, void *buf, uint8_t is_write)
{
    uint32_t sys_base  = usb9_sys_base();
    uint32_t rd_blocks = (*(volatile uint32_t *)(sys_base + 0x0020u)) & SYS_RD_BLKS_MASK;
    if (!buf || lba + blocks > rd_blocks)
        return -1;

    uint8_t *ptr = (uint8_t *)buf;
    for (uint32_t b = 0u; b < blocks; b++) {
        uint32_t cur = lba + b;
        *(volatile uint32_t *)(sys_base + 0x0024u) = (cur >> 6);
        uint32_t win_addr = sys_base + 0x8000u + ((cur & 63u) << 9);
        if ((((uintptr_t)ptr) & 3u) == 0u) {
            volatile uint32_t *w32 = (volatile uint32_t *)win_addr;
            uint32_t *b32 = (uint32_t *)ptr;
            if (is_write) {
                for (uint32_t w = 0u; w < 128u; w++)
                    w32[w] = b32[w];
            } else {
                for (uint32_t w = 0u; w < 128u; w++)
                    b32[w] = w32[w];
            }
        } else {
            volatile uint8_t *w8 = (volatile uint8_t *)win_addr;
            if (is_write) {
                for (uint32_t k = 0u; k < 512u; k++)
                    w8[k] = ptr[k];
            } else {
                for (uint32_t k = 0u; k < 512u; k++)
                    ptr[k] = w8[k];
            }
        }
        ptr += 512u;
    }
    return 0;
}


static void attach_storage_drives(usb9_state_t *st)
{
    uint8_t next_scsi_id = 0u;
    st->drive_count = 0u;
    st->rd_registered = 0u;
    st->rd_prompt_drawn = 0u;
    st->rd_idle_vbls = 0u;
    st->scsi_boot_misses = 0u;
    st->last_scsi_misses = 0u;
    st->scsi.rd_boot_defer_scsi = 0u;

    uint32_t rd_reg  = *(volatile uint32_t *)(usb9_sys_base() + 0x0020u);
    uint32_t rd_blks = rd_reg & SYS_RD_BLKS_MASK;
    uint32_t pwr     = *(volatile uint32_t *)(usb9_sys_base() + 0x0028u);
    uint8_t  r_held  = (rd_blks > 0u) ? usb9_check_r_key_startup(st) : 0u;
    uint8_t  warm_auto = ((pwr & (1u << 16)) != 0u) &&
                         ((rd_reg & SYS_RD_FLAG_LOADED) != 0u) &&
                         ((rd_reg & SYS_RD_FLAG_ACTIVE) != 0u) &&
                         (rd_blks > 0u) &&
                         usb9_ramdisk_has_hfs(st);

    if (r_held) {
        if ((rd_reg & SYS_RD_FLAG_LOADED) == 0u && (rd_reg & SYS_RD_FLAG_FLASH) != 0u) {
            if (usb9_ramdisk_load_from_flash(st) == 0) {
                rd_reg  = *(volatile uint32_t *)(usb9_sys_base() + 0x0020u);
                rd_blks = rd_reg & SYS_RD_BLKS_MASK;
            } else {
                r_held = 0u;
            }
        }
        if (r_held) {
            *(volatile uint32_t *)(usb9_sys_base() + 0x0020u) = rd_reg | SYS_RD_FLAG_ACTIVE;
            (void)usb9_register_romdisk_drive(st, rd_blks);
            st->scsi.rd_boot_defer_scsi = 1u;
            usb_uart_puts("R->RD\r\n");
        }
    }

    /* Order: fixed USB BOT HDs -> (warm-persistent RAMDisk) -> USB UFI floppies */
    for (uint8_t ufi_pass = 0u; ufi_pass < 2u; ufi_pass++) {
        if (st->usb_ready) {
            for (uint8_t d = 0u; d < USB_MAX_DEVS && st->drive_count < USB9_MAX_DRIVES; d++) {
                const usb_device_t *dev = &st->bus.devs[d];
                if (dev->addr == 0u || !dev->has_msc)
                    continue;
                uint8_t is_ufi = (dev->msc_subclass == 0x04u) ? 1u : 0u;
                if (is_ufi != ufi_pass)
                    continue;
                register_usb_drive(st, d, &next_scsi_id, 1u);
            }
        }
        if (ufi_pass == 0u && !r_held && warm_auto)
            (void)usb9_register_romdisk_drive(st, rd_blks);
    }
}

static usb_msc_drive_t *find_drive_by_vref(usb9_state_t *st, int16_t vref)
{
    if (!st || vref <= 0)
        return 0;
    for (uint8_t i = 0u; i < st->drive_count && i < USB9_MAX_DRIVES; i++) {
        if (st->drives[i].active && st->drives[i].drv_num == vref)
            return &st->drives[i];
    }
    return 0;
}

void usb9_inject_mouse_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    int16_t min_x, min_y, max_x, max_y;
    get_screen_bounds(&min_x, &min_y, &max_x, &max_y);

    if (ev->has_motion) {
        int32_t x = ev->is_abs ? (int32_t)ev->dx : ((int32_t)MAC_RAW_MOUSE_H + (int32_t)ev->dx);
        int32_t y = ev->is_abs ? (int32_t)ev->dy : ((int32_t)MAC_RAW_MOUSE_V + (int32_t)ev->dy);
        if (x < min_x) x = min_x;
        if (x > max_x) x = max_x;
        if (y < min_y) y = min_y;
        if (y > max_y) y = max_y;

        MAC_MTEMP_H     = (int16_t)x;
        MAC_MTEMP_V     = (int16_t)y;
        MAC_RAW_MOUSE_H = (int16_t)x;
        MAC_RAW_MOUSE_V = (int16_t)y;
        MAC_CRSR_NEW    = MAC_CRSR_COUPLE ? MAC_CRSR_COUPLE : 0xFFu;
    }

    if (ev->has_buttons) {
        uint8_t btn_down = (ev->buttons & 1u) ? 1u : 0u;
        if (btn_down != st->mouse_btn_down) {
            st->mouse_btn_down = btn_down;
            MAC_MB_STATE = btn_down ? 0x00u : 0x80u;
            MAC_MB_TICKS = MAC_TICKS;
            mac_post_event(btn_down ? EVT_MOUSE_DOWN : EVT_MOUSE_UP, 0u);
        }
    }
}

void usb9_inject_key_evt(usb9_state_t *st, const usb_hid_mac_evt_t *ev)
{
    uint8_t vk = ev->mac_vk;
    if (ev->is_mod) {
        if (vk < 128u) {
            uint8_t byte_idx = (uint8_t)(vk >> 3);
            uint8_t bit_mask = (uint8_t)(1u << (vk & 7u));
            uint8_t pair_mask = 0u;
            if (vk == 0x3Bu)      pair_mask = 0x11u; /* Control */
            else if (vk == 0x38u) pair_mask = 0x22u; /* Shift */
            else if (vk == 0x3Au) pair_mask = 0x44u; /* Option */
            else if (vk == 0x37u) pair_mask = 0x88u; /* Command */

            if (pair_mask != 0u ? ((ev->mods & pair_mask) != 0u) : (ev->down != 0u))
                MAC_KEY_MAP[byte_idx] |= bit_mask;
            else
                MAC_KEY_MAP[byte_idx] &= (uint8_t)~bit_mask;
        }
        return;
    }

    if (vk < 128u) {
        uint8_t byte_idx = (uint8_t)(vk >> 3);
        uint8_t bit_mask = (uint8_t)(1u << (vk & 7u));
        if (ev->down)
            MAC_KEY_MAP[byte_idx] |= bit_mask;
        else
            MAC_KEY_MAP[byte_idx] &= (uint8_t)~bit_mask;
    }

    uint32_t msg = (((uint32_t)vk & 0x7Fu) << 8) | (uint32_t)ev->ascii;
    if (ev->down) {
        uint32_t now = MAC_TICKS;
        if (vk != 0x39u) {
            MAC_KEY_LAST     = (uint16_t)msg;
            MAC_KEY_TIME     = now;
            MAC_KEY_REP_TIME = now;
            st->held_usage   = ev->usage;
            st->held_vk      = vk;
            st->held_ascii   = ev->ascii;
            st->held_valid   = 1u;
        }
        mac_post_event(EVT_KEY_DOWN, msg);
    } else {
        if (((MAC_KEY_LAST >> 8) & 0x7Fu) == (vk & 0x7Fu) ||
            (st->held_valid && st->held_usage == ev->usage)) {
            MAC_KEY_LAST   = 0u;
            st->held_valid = 0u;
        }
        mac_post_event(EVT_KEY_UP, msg);
    }
    usb9_ramdisk_on_key(st, ev->usage, ev->down);
}

static inline void mac_sd_install(void *proc_ptr, uint16_t flags)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        "move.w %2, -(%%sp)\n\t"
        ".short 0xA895\n\t" /* _ShutDown(SDInstall) */
        :
        : "r"(proc_ptr), "r"(flags), "i"(SD_INSTALL)
        : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static inline void mac_sd_remove(void *proc_ptr)
{
    __asm__ volatile (
        "move.l %0, -(%%sp)\n\t"
        "move.w %1, -(%%sp)\n\t"
        ".short 0xA895\n\t" /* _ShutDown(SDRemove) */
        :
        : "r"(proc_ptr), "i"(SD_REMOVE)
        : "d0", "d1", "d2", "a0", "a1", "cc", "memory"
    );
}

static void flush_all_fcache(usb9_state_t *st)
{
    if (!st || !st->fcache.hw_ok || st->fcache.dirty_count == 0u)
        return;
    int8_t idx = st->fcache.drive_idx;
    if (idx < 0 || (uint8_t)idx >= USB9_MAX_DRIVES)
        return;
    usb_msc_drive_t *drv = &st->drives[(uint8_t)idx];
    if (drv->active && drv->media_present && drv->is_ufi) {
        st->in_poll = 1u;
        (void)usb9_fcache_flush(st, drv, 0u);
        st->in_poll = 0u;
    }
}

void usb9_shutdown_flush(usb9_state_t *st)
{
    if (!st || st->magic != USB9_STATE_MAGIC)
        return;
    flush_all_fcache(st);
    usb9_pram_auto_save(st);
}

static void open_panofpu_card(void)
{
    uint8_t name_buf[256];
    uint8_t local_se[24];
    uint8_t sp_blk[56];
    uint8_t io_pb[56];

    for (uint32_t i = 0u; i < (uint32_t)sizeof(name_buf); i++)
        name_buf[i] = 0u;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(local_se); i++)
        local_se[i] = 0u;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(sp_blk); i++)
        sp_blk[i] = 0u;
    for (uint32_t i = 0u; i < (uint32_t)sizeof(io_pb); i++)
        io_pb[i] = 0u;

    /* Discover .PanoFPU dynamically (cat=1, ctype=0, drSW=0x0103, drHW=0x0103). */
    *(uint16_t *)(sp_blk + 40u) = 0x0001u; /* spCategory */
    *(uint16_t *)(sp_blk + 42u) = 0x0000u; /* spCType */
    *(uint16_t *)(sp_blk + 44u) = 0x0103u; /* spDrvrSW */
    *(uint16_t *)(sp_blk + 46u) = 0x0103u; /* spDrvrHW */

    register uint32_t d0 __asm__("d0") = 21u; /* _SGetTypeSRsrc */
    register void *a0 __asm__("a0") = sp_blk;
    __asm__ volatile (
        ".short 0xA06E\n\t"
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return;

    *(uint32_t *)(sp_blk + 0u) = (uint32_t)(uintptr_t)name_buf; /* spResult */
    d0 = 25u; /* _SReadDrvrName */
    a0 = sp_blk;
    __asm__ volatile (
        ".short 0xA06E\n\t"
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
    if ((int16_t)d0 != 0)
        return;

    local_se[0] = sp_blk[49]; /* seSlot */
    local_se[1] = sp_blk[50]; /* seRsrcId */
    *(uint32_t *)(local_se + 12u) = (uint32_t)(uintptr_t)name_buf; /* seDevice */

    *(uint32_t *)(io_pb + 18u) = (uint32_t)(uintptr_t)name_buf; /* ioNamePtr */
    *(uint16_t *)(io_pb + 32u) = 0x0001u; /* ioFlags = fMulti */
    *(uint32_t *)(io_pb + 34u) = (uint32_t)(uintptr_t)local_se; /* ioSEBlkPtr */

    a0 = io_pb;
    __asm__ volatile (
        ".short 0xA200\n\t" /* _OpenSlot */
        : "+d"(d0), "+a"(a0)
        :
        : "d1", "d2", "a1", "cc", "memory"
    );
}

int16_t usb9_driver_open(void *dce_ptr, void *vbl_fn, void *scsi_fn, void *gne_fn, void *sd_fn)
{
    uint8_t *dce = (uint8_t *)dce_ptr;
    void **h = *(void ***)((uint8_t *)dce + 20u);
    if (!h) {
        h = mac_new_handle_sys_clear((uint32_t)sizeof(usb9_state_t));
        if (!h)
            return -108; /* memFullErr */
        mac_hlock(h);
        *(void ***)((uint8_t *)dce + 20u) = h;
    } else {
        mac_hlock(h);
    }

    uint8_t slot = *(const uint8_t *)(dce + 40u); /* AuxDCE.dCtlSlot */
    if (slot < 0x09u || slot > 0x0Eu)
        return -23; /* openErr */

    usb9_state_t *st = (usb9_state_t *)clean_mac_ptr(*h);
    if (!st)
        return -108;

    if (st->open_ok)
        return 0;

    st->slot          = slot;
    st->driver_refnum = *(int16_t *)(dce + 24u);

    uint32_t usb_base = usb9_slot_base(st->slot);
    volatile uint32_t *hc_scratch  = (volatile uint32_t *)(usb_base + ISP_SCRATCH_OFF);
    volatile uint32_t *sys_scratch = (volatile uint32_t *)(usb9_sys_base() + SYS_SCRATCH_OFF);

    uint32_t rd_blocks = (*(volatile uint32_t *)(usb9_sys_base() + 0x0020u)) & SYS_RD_BLKS_MASK;
    uint8_t  usb_hw_ok = (*hc_scratch == PM91_MAGIC || st->open_ok) ? 1u : 0u;
    if (!usb_hw_ok && (*(volatile uint32_t *)(usb_base + 0x40004u) & 1u) != 0u) {
        *(volatile uint32_t *)(usb_base + 0x0300u) = 0u; /* 16-bit bus mode */
        uint16_t id16 = (uint16_t)(*(volatile uint32_t *)(usb_base + 0x0304u) & 0xFFFFu);
        if (id16 == 0x1760u || id16 == 0x1761u)
            usb_hw_ok = 1u;
    }
    if (!usb_hw_ok && rd_blocks == 0u) {
        *sys_scratch = 0xBAD90002u;
        return -1;
    }

    st->magic          = USB9_STATE_MAGIC;
    st->mouse_btn_down = 0u;
    MAC_MB_STATE       = 0x80u;

    if (usb_hw_ok) {
        int rc = usb_isp1760_init(st);
        if (rc >= 0) {
            st->usb_ready = 1u;
            attach_hid_endpoints(st);
        }
    }
    usb9_ramdisk_cold_init();
    usb9_fcache_probe(st);
    attach_storage_drives(st);
    usb9_scsi_install(st, clean_mac_ptr(scsi_fn));

    if (sd_fn && st->sd_stub[0] == 0u) {
        uint32_t fn = (uint32_t)(uintptr_t)clean_mac_ptr(sd_fn);
        uint32_t st_a = (uint32_t)(uintptr_t)st;
        st->sd_stub[0] = 0x2F3Cu;
        st->sd_stub[1] = (uint16_t)(st_a >> 16);
        st->sd_stub[2] = (uint16_t)(st_a & 0xFFFFu);
        st->sd_stub[3] = 0x4EF9u;
        st->sd_stub[4] = (uint16_t)(fn >> 16);
        st->sd_stub[5] = (uint16_t)(fn & 0xFFFFu);
    }

    if (gne_fn && st->gne_stub[0] == 0u) {
        uint32_t fn = (uint32_t)(uintptr_t)clean_mac_ptr(gne_fn);
        uint32_t st_a = (uint32_t)(uintptr_t)st;
        st->orig_gne = MAC_JGNE_FILTER;
        st->gne_stub[0] = 0x2F3Cu;
        st->gne_stub[1] = (uint16_t)(st_a >> 16);
        st->gne_stub[2] = (uint16_t)(st_a & 0xFFFFu);
        st->gne_stub[3] = 0x4EF9u;
        st->gne_stub[4] = (uint16_t)(fn >> 16);
        st->gne_stub[5] = (uint16_t)(fn & 0xFFFFu);
        MAC_JGNE_FILTER = (uint32_t)(uintptr_t)&st->gne_stub[0];
    }

    if (usb_hw_ok) {
        *hc_scratch = PM9O_MAGIC;
        if (*hc_scratch != PM9O_MAGIC && rd_blocks == 0u) {
            *sys_scratch = 0xBAD90002u;
            return -1;
        }
    }
    *sys_scratch = PM9O_MAGIC;
    st->open_ok  = 1u;

    vbl_fn = clean_mac_ptr(vbl_fn);
    if (st->vbl.vblAddr != (uint32_t)vbl_fn) {
        st->vbl.qLink    = 0u;
        st->vbl.qType    = 1;
        st->vbl.vblAddr  = (uint32_t)vbl_fn;
        st->vbl.vblCount = 1;
        st->vbl.vblPhase = 0;
        st->vbl.st       = st;
        mac_vinstall(&st->vbl);
    }

    open_panofpu_card();
    return 0;
}

uint32_t usb9_gne_poll(usb9_state_t *st)
{
    if (!st || st->magic != USB9_STATE_MAGIC || st->in_gne)
        return 0u;

    st->in_gne       = 1u;

    usb9_scsi_ensure_trap(st);
    if (!st->in_poll) {
        usb9_uart_kvm_poll(st, 0u);
        mac_call_jcrsr_task();
    }

    if (!st->sd_installed && st->sd_stub[0] != 0u &&
        usb9_vol_mounted() &&
        MAC_SD_QHDR != 0u && MAC_SD_QHDR != 0xFFFFFFFFu) {
        st->sd_installed = 1u;
        mac_sd_install(&st->sd_stub[0], 0x0003u);
    }

    if (st->pwr_btn_pending) {
        st->pwr_btn_pending = 0u;
        flush_all_fcache(st);
        usb9_pram_auto_save(st);
        uint16_t sys_ver = mac_get_sys_version();
        if (sys_ver >= 0x0750u) {
            SYS_PWR = (1u << 2); /* Trigger ADB Power-Key (0x7F 0x7F) */
        } else {
            usb_uart_puts("PwrOff\r\n");
            mac_shutdown(SD_POWER_OFF);
        }
    }

    if (((SYS_PRAM_ADDR & (1u << 16)) != 0u) || st->pram_sw_dirty) {
        if (st->pram_save_tick == 0u) {
            st->pram_save_tick = st->poll_count + 300u;
        } else if ((int32_t)(st->poll_count - st->pram_save_tick) >= 0 &&
                   st->scsi_led_ticks == 0u) {
            usb9_pram_auto_save(st);
        }
    } else {
        st->pram_save_tick = 0u;
    }

    uint32_t next = st->orig_gne;
    if (next == (uint32_t)(uintptr_t)&st->gne_stub[0])
        next = 0u;
    st->in_gne = 0u;
    return next;
}

static void poll_hid_reports(usb9_state_t *st, uint8_t mouse_only)
{
    usb9_uart_kvm_poll(st, mouse_only);

    for (uint8_t i = 0u; i < st->hid_ctx_count && i < USB9_MAX_HID_CTXS; i++) {
        usb9_hid_ctx_t *ctx = &st->hid_ctxs[i];
        if (!ctx->active || ctx->dev_idx >= USB_MAX_DEVS)
            continue;
        if (mouse_only &&
            (ctx->hid.caps.cap_flags & (HID_CAP_MOUSE_REL | HID_CAP_TABLET_ABS)) == 0u)
            continue;
        usb_device_t *dev = &st->bus.devs[ctx->dev_idx];
        if (dev->addr == 0u)
            continue;

        for (uint8_t burst = 0u; burst < 4u; burst++) {
            int rlen = usb_int_in_poll_slot(st, dev, ctx->ep_idx, ctx->slot,
                                            st->rx_buf, (uint16_t)sizeof(st->rx_buf));
            if (rlen <= 0)
                break;
            usb_hid_mac_evt_t evts[16];
            uint32_t n = usb_hid_decode_report(&ctx->hid, st->rx_buf, (uint16_t)rlen, evts, 16u);
            for (uint32_t k = 0u; k < n; k++) {
                if (evts[k].type == USB_HID_EVT_MOUSE)
                    usb9_inject_mouse_evt(st, &evts[k]);
                else if (!mouse_only && evts[k].type == USB_HID_EVT_KEY)
                    usb9_inject_key_evt(st, &evts[k]);
            }
        }
    }
    mac_call_jcrsr_task();
}

void usb9_led_scsi_io(usb9_state_t *st, uint8_t is_write)
{
    volatile uint32_t *gpio_out = (volatile uint32_t *)(uintptr_t)(usb9_gpio_base() + 0x0000u);
    uint32_t resets = *gpio_out & 0x70u; /* preserve usb_rst_n / uhub_rst_n / eth_rst_n */
    *gpio_out = resets | (is_write ? 0x01u : 0x04u); /* Red on write, Blue on read, Green OFF */
    if (st)
        st->scsi_led_ticks = USB9_SCSI_LED_HOLD_TICKS;
}

void usb9_poll_mouse_now(usb9_state_t *st)
{
    usb9_uart_kvm_poll(st, 1u);
    if (!st || !st->usb_ready)
        return;
    poll_hid_reports(st, 1u);
}

void usb9_vbl_poll(usb9_state_t *st)
{
    if (!st || st->magic != USB9_STATE_MAGIC || st->in_poll)
        return;

    st->in_poll = 1u;
    st->poll_count++;
    usb9_scsi_ensure_trap(st);
    if (!st->in_poll) {
        usb9_uart_kvm_poll(st, 0u);
        mac_call_jcrsr_task();
    }
    usb9_gne_ensure_filter(st);

    if (st->scsi_led_ticks > 0u) {
        if (--st->scsi_led_ticks == 0u) {
            volatile uint32_t *gpio_out = (volatile uint32_t *)(usb9_gpio_base() + 0x0000u);
            *gpio_out = (*gpio_out & 0x70u) | 0x02u; /* steady Green idle */
        }
    }

    if (st->usb_ready) {
        poll_hid_reports(st, 0u);

        if ((SYS_PWR & 1u) != 0u) {
            SYS_PWR = 1u;
            st->pwr_btn_pending = 1u;
        }

        if (st->poll_count >= 120u &&
            MAC_SYS_EVT_BUF != 0u && MAC_CRSR_PIN_RIGHT > MAC_CRSR_PIN_LEFT + 64) {
            if (st->boot_mount_div > 0u) {
                st->boot_mount_div--;
            } else {
                while (st->boot_mount_idx < st->drive_count &&
                       st->boot_mount_idx < USB9_MAX_DRIVES) {
                    usb_msc_drive_t *drv = &st->drives[st->boot_mount_idx++];
                    if (!drv->active || drv->is_romdisk || !drv->media_present || drv->drv_num <= 0)
                        continue;
                    if (drive_is_mounted(drv->drv_num))
                        continue;
                    mac_post_event(EVT_DISK_INSERT, (uint32_t)(uint16_t)drv->drv_num);
                    st->boot_mount_div = 10u;
                    break;
                }
            }
        }

        usb9_fcache_vbl_tick(st);

        if (++st->hotplug_div >= 15u) {
            st->hotplug_div = 0u;
            if (usb_poll_hotplug(st) > 0) {
                attach_hid_endpoints(st);
                if (st->fcache.drive_idx >= 0 &&
                    (uint8_t)st->fcache.drive_idx < USB9_MAX_DRIVES) {
                    uint8_t fd = st->drives[(uint8_t)st->fcache.drive_idx].dev_idx;
                    if (fd >= USB_MAX_DEVS || st->bus.devs[fd].addr == 0u)
                        usb9_fcache_invalidate(st, 1u);
                }
                uint8_t next_id = 0u;
                for (uint8_t j = 0u; j < st->drive_count && j < USB9_MAX_DRIVES; j++) {
                    if (st->drives[j].active && st->drives[j].scsi_id < 7u &&
                        (uint8_t)(st->drives[j].scsi_id + 1u) > next_id) {
                        next_id = (uint8_t)(st->drives[j].scsi_id + 1u);
                    }
                }
                for (uint8_t d = 0u; d < USB_MAX_DEVS && st->drive_count < USB9_MAX_DRIVES; d++) {
                    usb_device_t *dev = &st->bus.devs[d];
                    if (dev->addr == 0u || !dev->has_msc)
                        continue;
                    uint8_t already = 0u;
                    for (uint8_t j = 0u; j < st->drive_count; j++) {
                        if (st->drives[j].active && !st->drives[j].is_romdisk &&
                            st->drives[j].dev_idx == d &&
                            st->bus.devs[d].addr != 0u &&
                            st->drives[j].vid == dev->vid &&
                            st->drives[j].pid == dev->pid)
                            already = 1u;
                    }
                    if (already)
                        continue;

                    int old_dev = -1;
                    for (uint8_t j = 0u; j < st->drive_count; j++) {
                        usb_msc_drive_t *old = &st->drives[j];
                        if (!old->active || old->is_romdisk || old->dev_idx >= USB_MAX_DEVS)
                            continue;
                        if (st->bus.devs[old->dev_idx].addr != 0u)
                            continue;
                        if ((old->vid == dev->vid && old->pid == dev->pid) ||
                            (old->parent_addr == dev->parent_addr && old->parent_port == dev->parent_port)) {
                            old_dev = (int)old->dev_idx;
                            break;
                        }
                    }
                    if (old_dev >= 0) {
                        usb_msc_drive_t *rebound_drv = 0;
                        for (uint8_t j = 0u; j < st->drive_count; j++) {
                            if (st->drives[j].active && !st->drives[j].is_romdisk &&
                                st->drives[j].dev_idx == (uint8_t)old_dev) {
                                st->drives[j].dev_idx = d;
                                if (!rebound_drv)
                                    rebound_drv = &st->drives[j];
                            }
                        }
                        if (rebound_drv) {
                            uint8_t cdb_tur[6] = { 0u, 0u, 0u, 0u, 0u, 0u };
                            uint8_t sense[18];
                            uint8_t cdb_rs[6] = { 0x03u, 0u, 0u, 0u, 18u, 0u };
                            (void)usb_msc_scsi_cmd(st, rebound_drv, cdb_tur, 6u, 0, 0u, 0u);
                            (void)usb_msc_scsi_cmd(st, rebound_drv, cdb_rs, 6u, sense, 18u, 1u);
                        }
                        usb_uart_puts("rebound ");
                        usb_uart_dec((uint32_t)dev->addr);
                        usb_uart_puts("\r\n");
                        continue;
                    }

                    uint8_t prev = st->drive_count;
                    register_usb_drive(st, d, &next_id, 0u);
                    for (uint8_t j = prev; j < st->drive_count && j < USB9_MAX_DRIVES; j++) {
                        if (st->drives[j].active && st->drives[j].media_present && st->drives[j].drv_num > 0)
                            mac_post_event(EVT_DISK_INSERT, (uint32_t)(uint16_t)st->drives[j].drv_num);
                    }
                }
            }
        }

        if (++st->ufi_poll_div >= 180u) {
            st->ufi_poll_div = 0u;
            if (st->scsi_led_ticks == 0u) {
                for (uint8_t j = 0u; j < st->drive_count && j < USB9_MAX_DRIVES; j++) {
                    usb_msc_drive_t *drv = &st->drives[j];
                    if (!drv->active || !drv->is_ufi)
                        continue;
                    if (st->fcache.hw_ok && st->fcache.drive_idx == (int8_t)j &&
                        st->fcache.dirty_count > 0u && st->fcache.idle_ticks < 60u)
                        continue;
                    int mrc = usb_msc_poll_ufi_media(st, drv);
                    if (mrc > 0) {
                        if (st->fcache.drive_idx == (int8_t)j)
                            usb9_fcache_invalidate(st, 0u);
                        usb_uart_puts("UFI +");
                        uart_put_s16(drv->drv_num);
                        usb_uart_puts(" ");
                        usb_uart_dec(drv->block_count);
                        usb_uart_puts("\r\n");
                        mac_post_event(EVT_DISK_INSERT, (uint32_t)(uint16_t)drv->drv_num);
                    } else if (mrc < 0) {
                        if (st->fcache.drive_idx == (int8_t)j)
                            usb9_fcache_invalidate(st, 1u);
                        usb_uart_puts("UFI -");
                        uart_put_s16(drv->drv_num);
                        usb_uart_puts("\r\n");
                    }
                }
            }
        }
    } else {
        usb9_uart_kvm_poll(st, 0u);
        mac_call_jcrsr_task();
    }

    usb9_ramdisk_vbl_prompt(st);
    st->in_poll = 0u;
}

static usb9_state_t *state_from_dce(void *dce_ptr)
{
    if (!dce_ptr)
        return 0;
    void **h = *(void ***)((uint8_t *)dce_ptr + 20u);
    if (!h)
        return 0;
    usb9_state_t *st = (usb9_state_t *)clean_mac_ptr(*h);
    if (!st || st->magic != USB9_STATE_MAGIC)
        return 0;
    return st;
}

static int prime_xfer_blocks(usb9_state_t *st, usb_msc_drive_t *drv,
                             uint32_t lba, uint32_t blocks, uint8_t *buf, uint8_t is_write)
{
    if (drv->is_romdisk)
        return usb9_romdisk_rw(lba, blocks, buf, is_write);

    st->in_poll = 1u;
    if (!drv->is_ufi)
        usb9_led_scsi_io(st, is_write);
    int xrc = drv->is_ufi ? usb9_fcache_rw(st, drv, lba, blocks, buf, is_write)
                          : usb_msc_rw_blocks(st, drv, lba, blocks, buf, is_write ? 0u : 1u);
    if (!drv->is_ufi)
        st->scsi_led_ticks = USB9_SCSI_LED_HOLD_TICKS;
    st->in_poll = 0u;
    return xrc;
}

int16_t usb9_driver_prime(void *pb_ptr, void *dce_ptr)
{
    usb9_state_t *st = state_from_dce(dce_ptr);
    if (!st || !pb_ptr)
        return -17;

    uint8_t *pb   = (uint8_t *)pb_ptr;
    uint8_t *dce  = (uint8_t *)dce_ptr;
    uint16_t trap = *(uint16_t *)(pb + 6u);
    int16_t  vref = *(int16_t *)(pb + 22u);
    uint8_t *buf  = (uint8_t *)(uintptr_t)(*(uint32_t *)(pb + 32u));
    uint32_t req  = *(uint32_t *)(pb + 36u);
    uint32_t pos  = *(uint32_t *)(dce + 16u); /* dCtlPosition */

    *(uint32_t *)(pb + 40u) = 0u; /* ioActCount */

    usb_msc_drive_t *drv = find_drive_by_vref(st, vref);
    int16_t err = 0;
    uint8_t is_write = ((trap & 0x00FFu) == 0x03u) ? 1u : 0u;
    uint8_t rd_verify = (!is_write && ((*(uint16_t *)(pb + 44u) & 0x0040u) != 0u)) ? 1u : 0u;
    uint32_t rel_lba = pos >> 9;
    uint32_t blocks  = (req >> 9);
    uint32_t lba     = 0u;

    if (!drv || !drv->ready) {
        err = -56; /* nsDrvErr */
    } else if (!drv->media_present) {
        err = -65; /* offLinErr */
    } else if ((!buf && !rd_verify) || (req & 511u) != 0u || (pos & 511u) != 0u) {
        err = -50; /* paramErr */
    } else if (is_write && drv->write_prot) {
        err = -44; /* wPrErr */
    } else if (rel_lba > drv->part_blocks || blocks > (drv->part_blocks - rel_lba)) {
        err = -50;
    } else if (blocks > 0u) {
        lba = drv->part_lba + rel_lba;
        int xrc = 0;
        if (rd_verify) {
            for (uint32_t b = 0u; b < blocks && xrc == 0; b++) {
                xrc = prime_xfer_blocks(st, drv, lba + b, 1u, st->sec_buf, 0u);
                if (xrc == 0 && buf) {
                    const uint8_t *cmp = buf + (b << 9);
                    for (uint32_t k = 0u; k < 512u; k++) {
                        if (st->sec_buf[k] != cmp[k]) {
                            xrc = -84;
                            break;
                        }
                    }
                }
            }
        } else {
            xrc = prime_xfer_blocks(st, drv, lba, blocks, buf, is_write);
        }
        if (xrc == -84)
            err = -84;
        else if (xrc != 0)
            err = is_write ? -20 : -19; /* writErr / readErr */
    }

    if (err != 0)
        return err;

    *(uint32_t *)(pb + 40u)  = req;
    *(uint32_t *)(dce + 16u) = pos + req;
    return 0;
}

int16_t usb9_driver_ctl(void *pb_ptr, void *dce_ptr)
{
    usb9_state_t *st = state_from_dce(dce_ptr);
    if (!st || !pb_ptr)
        return -17;

    uint8_t *pb   = (uint8_t *)pb_ptr;
    int16_t  vref = *(int16_t *)(pb + 22u);
    uint16_t cs   = *(uint16_t *)(pb + 26u);

    if (cs == 65u) /* AccRun */
        return 0;

    if (cs == PANOMAC_CS_SET_SENSE) {
        uint8_t new_sense = pb[28];
        uint8_t active = active_disp_mode();
        if (!valid_disp_mode(new_sense))
            return -50;
        if (spi_cfg_write(st, new_sense) != 0)
            return -20;
        st->pram_save_tick = 0u;
        if (new_sense != active) {
            SYS_PWR = (1u << 1); /* cold reset on next Restart */
            pb[29] = 1u;
        } else {
            pb[29] = 0u;
        }
        return 0;
    }

    if (cs == PANOMAC_CS_SAVE_PRAM)
        return (spi_cfg_save_pram(st) == 0) ? 0 : -20;

    if (cs == PANOMAC_CS_SET_DBG) {
#if PANOMAC_UART_DEBUG
        pm_dbg_set(usb9_sys_base(), pb[28] ? 1u : 0u);
        st->pram_sw_dirty = 1u;
        return 0;
#else
        return -17;
#endif
    }

    if (cs >= PANOMAC_CS_RD_INFO && cs <= PANOMAC_CS_RD_RELOAD)
        return usb9_ramdisk_ctl_cs(st, cs, pb);

    usb_msc_drive_t *drv = find_drive_by_vref(st, vref);

    switch (cs) {
    case 1u:  /* KillIO */
    case 8u:  /* SetTagBuffer */
        return 0;
    case 5u:  /* Verify */
        if (drv && drv->is_ufi) {
            st->in_poll = 1u;
            int frc = usb9_fcache_flush(st, drv, 0u);
            st->in_poll = 0u;
            if (frc < 0)
                return -20;
        }
        return 0;
    case 6u:  /* Format */
        if (drv && drv->is_ufi) {
            st->in_poll = 1u;
            (void)usb9_fcache_flush(st, drv, 0u);
            usb9_fcache_invalidate(st, 0u);
            st->in_poll = 0u;
        } else if (drv && drv->is_romdisk) {
            uint32_t sys_base = usb9_sys_base();
            uint32_t pages = (drv->part_blocks + 63u) >> 6;
            for (uint32_t p = 0u; p < pages; p++) {
                *(volatile uint32_t *)(sys_base + 0x0024u) = p;
                volatile uint32_t *w32 = (volatile uint32_t *)(sys_base + 0x8000u);
                uint32_t rem = drv->part_blocks - (p << 6);
                uint32_t words = (rem >= 64u) ? 8192u : (rem << 7);
                for (uint32_t w = 0u; w < words; w++)
                    w32[w] = 0u;
            }
            *(volatile uint32_t *)(sys_base + 0x0024u) = 0u;
        }
        return 0;
    case 7u:  /* Eject */
        if (drv && drv->is_ufi) {
            st->in_poll = 1u;
            (void)usb9_fcache_flush(st, drv, 0u);
            usb9_fcache_invalidate(st, 0u);
            st->in_poll = 0u;
            drv->media_present   = 0u;
            drv->ejected         = 1u;
            drv->dqe.disk_in_plc = 0u;
        }
        return 0;
    case 23u: /* ReturnDriveInfo */
        if (!drv)
            return -56;
        *(uint32_t *)(pb + 28u) = drv->is_ufi ? 0x00000004u : 0x00000401u;
        return 0;
    case 21u: /* DriveIcon */
    case 22u: /* MediaIcon */
        if (drv && drv->is_romdisk) {
            if ((uint8_t)(st->rd_icon[64] >> 24) == 0u)
                usb9_ramdisk_init_icon(st->rd_icon);
            *(uint32_t *)(pb + 28u) = (uint32_t)(uintptr_t)st->rd_icon;
            return 0;
        }
        return -17;
    default:
        return -17; /* controlErr */
    }
}

int16_t usb9_driver_status(void *pb_ptr, void *dce_ptr)
{
    usb9_state_t *st = state_from_dce(dce_ptr);
    if (!st || !pb_ptr)
        return -21; /* statusErr */

    uint8_t *pb   = (uint8_t *)pb_ptr;
    int16_t  vref = *(int16_t *)(pb + 22u);
    uint16_t cs   = *(uint16_t *)(pb + 26u);

    if (cs == PANOMAC_CS_GET_CFG) {
        uint8_t saved_sense = 6u;
        uint8_t has_cfg = 0u;
        uint8_t flash_ok = spi_cfg_read(st, &saved_sense, &has_cfg);

        *(uint32_t *)(pb + 28u) = PMCF_MAGIC;
        pb[32] = active_disp_mode();
        pb[33] = saved_sense;
        pb[34] = (uint8_t)((((*(volatile uint32_t *)(usb9_sys_base() + 0x0010u) >> 16) & 1u) != 0u) ||
                           st->pram_sw_dirty);
        pb[35] = flash_ok;
        *(uint32_t *)(pb + 36u) = (1u << 11) | (1u << 10) | (1u << 6) | (1u << 2);
        pb[40] = has_cfg;
        pb[41] = PANOMAC_UART_DEBUG ? pm_dbg_enabled(usb9_sys_base()) : 0xFFu;
        return 0;
    }

    if (cs == PANOMAC_CS_RD_INFO)
        return usb9_ramdisk_status_cs(st, cs, pb);

    usb_msc_drive_t *drv = find_drive_by_vref(st, vref);
    if (!drv)
        return -56;

    if (cs == 8u) { /* DriveStatus (22 bytes DrvSts at pb + 28) */
        *(uint16_t *)(pb + 28u) = 0u;
        const uint8_t *src = (const uint8_t *)&drv->dqe;
        uint8_t *dst = pb + 30u;
        for (uint32_t i = 0u; i < 20u; i++)
            dst[i] = src[i];
        return 0;
    }

    if (cs == 6u && drv->is_ufi) { /* ReturnFormatList (floppy only) */
        uint16_t req_cnt = *(uint16_t *)(pb + 28u);
        uint32_t *flist  = (uint32_t *)(uintptr_t)(*(uint32_t *)(pb + 30u));
        if (!flist || req_cnt == 0u)
            return -50;
        *(uint16_t *)(pb + 28u) = 1u;
        flist[0] = drv->part_blocks;
        flist[1] = (drv->part_blocks >= 2880u) ? 0xD2000000u : 0x92000000u;
        return 0;
    }

    return -18; /* statusErr */
}

int16_t usb9_driver_close(void *dce_ptr)
{
    uint8_t *dce = (uint8_t *)dce_ptr;
    void **h = *(void ***)((uint8_t *)dce + 20u);
    if (h) {
        usb9_state_t *st = (usb9_state_t *)clean_mac_ptr(*h);
        if (st && st->magic == USB9_STATE_MAGIC) {
            if (st->vbl.vblAddr)
                mac_vremove(&st->vbl);
            if (st->sd_installed) {
                flush_all_fcache(st);
                if (MAC_SD_QHDR != 0u && MAC_SD_QHDR != 0xFFFFFFFFu)
                    mac_sd_remove(&st->sd_stub[0]);
                st->sd_installed = 0u;
            }
            if (st->orig_gne != 0u) {
                MAC_JGNE_FILTER = st->orig_gne;
                st->orig_gne = 0u;
            }
            usb9_scsi_uninstall(st);
            usb_int_in_clear_slots(st);
        }
        mac_dispos_handle(h);
        *(void ***)((uint8_t *)dce + 20u) = 0;
    }
    return 0;
}
