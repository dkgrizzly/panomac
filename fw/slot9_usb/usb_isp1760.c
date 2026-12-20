/* SPDX-License-Identifier: GPL-3.0-or-later */
/* 68020 Position-Independent NXP ISP1760BE + USB2513 Host Controller Driver */

#include "usb9_state.h"

#define ISP_USBCMD         0x0020u
#define ISP_CONFIGFLAG     0x0060u
#define ISP_PORTSC1        0x0064u
#define ISP_ISO_SKIP       0x0134u
#define ISP_INT_DONE       0x0140u
#define ISP_INT_SKIP       0x0144u
#define ISP_INT_LAST       0x0148u
#define ISP_ATL_DONE       0x0150u
#define ISP_ATL_SKIP       0x0154u
#define ISP_ATL_LAST       0x0158u
#define ISP_HW_MODE_CTRL   0x0300u
#define ISP_CHIP_ID        0x0304u
#define ISP_SCRATCH        0x0308u
#define ISP_SW_RESET       0x030Cu
#define ISP_BUFFER_STATUS  0x0334u
#define ISP_MEMORY_REG     0x033Cu
#define ISP_PORT1_CTRL     0x0374u

#define USB_BRIDGE_STATUS  0x40004u
#define USB_BRIDGE_DCM_OK  (1u << 0)
#define UHUB_I2C_OUT       0x40008u
#define UHUB_I2C_SCL_OE_N  (1u << 0)
#define UHUB_I2C_SDA_OE_N  (1u << 1)

#define SYS_TIME_US_OFF    0x001Cu

#define GPIO_OUT_OFF       0x0000u
#define GPIO_USB_RST_N     (1u << 4)
#define GPIO_UHUB_RST_N    (1u << 5)
#define GPIO_ETH_RST_N     (1u << 6)

#define ISP_INT_PTD0_OFF   0x0800u
#define ISP_ATL_PTD0_OFF   0x0C00u
#define ISP_ATL_PAY_OFF    0x1000u
#define ISP_INT_PAY_OFF    0x2000u

#define TOK_OUT            0u
#define TOK_IN             1u
#define TOK_SETUP          2u

#define EPT_CTRL           0u
#define EPT_BULK           2u
#define EPT_INT            3u

static inline uint32_t isp_rd32(uint32_t off)
{
    return *(volatile uint32_t *)(usb9_usb_base() + off);
}

static inline void isp_wr32(uint32_t off, uint32_t val)
{
    *(volatile uint32_t *)(usb9_usb_base() + off) = val;
}

static inline uint32_t time_us(void)
{
    return *(volatile uint32_t *)(usb9_sys_base() + SYS_TIME_US_OFF);
}

static void delay_us(uint32_t us)
{
    uint32_t t0 = time_us();
    while ((uint32_t)(time_us() - t0) < us) {
    }
}

static void delay_ms(uint32_t ms)
{
    delay_us(ms * 1000u);
}

static void mem_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    for (uint32_t i = 0u; i < n; i++)
        p[i] = 0u;
}

static void isp_ptd_write(uint16_t off, const uint32_t *ptd, uint32_t nwords)
{
    for (uint32_t i = 0u; i < nwords; i++)
        isp_wr32(off + i * 4u, ptd[i]);
}

static void isp_ptd_read(uint16_t off, uint32_t *ptd, uint32_t nwords)
{
    isp_wr32(ISP_MEMORY_REG, (uint32_t)(off & ~7u));
    delay_us(2u);
    for (uint32_t i = 0u; i < nwords; i++)
        ptd[i] = isp_rd32(off + i * 4u);
}

static void isp_mem_write(uint16_t off, const void *src, uint32_t len)
{
    const uint8_t *p = (const uint8_t *)src;
    for (uint32_t i = 0u; i < len; i += 4u) {
        uint32_t w = 0u;
        for (uint32_t b = 0u; b < 4u && (i + b) < len; b++)
            w |= ((uint32_t)p[i + b]) << (b * 8u);
        isp_wr32(off + i, w);
    }
}

static void isp_mem_read(uint16_t off, void *dst, uint32_t len)
{
    uint8_t *p    = (uint8_t *)dst;
    uint16_t base = (uint16_t)(off & ~7u);
    uint32_t end  = (uint32_t)off + len;
    isp_wr32(ISP_MEMORY_REG, (uint32_t)base);
    delay_us(2u);
    for (uint32_t cur = base; cur < end; cur += 4u) {
        uint32_t w = isp_rd32(cur);
        for (uint32_t b = 0u; b < 4u; b++) {
            uint32_t pos = cur + b;
            if (pos >= off && pos < end)
                p[pos - off] = (uint8_t)(w >> (b * 8u));
        }
    }
}

static void build_ptd(uint32_t ptd[8], const usb_device_t *dev,
                      uint8_t ep, uint8_t token, uint8_t ep_type,
                      uint16_t mps, uint16_t len, uint8_t dt,
                      uint8_t ping, uint16_t pay_off, uint8_t uframe, uint8_t rl)
{
    uint32_t split = (dev->speed != USB_SPEED_HIGH) ? 1u : 0u;
    uint32_t se    = (dev->speed == USB_SPEED_LOW) ? 2u : 0u;
    uint16_t dsa   = (uint16_t)((pay_off - 0x0400u) >> 3);

    ptd[0] = 1u |
             (((uint32_t)len & 0x7FFFu) << 3) |
             (((uint32_t)mps & 0x7FFu) << 18) |
             (1u << 29) |
             (((uint32_t)ep & 1u) << 31);

    ptd[1] = (((uint32_t)ep >> 1) & 7u) |
             (((uint32_t)dev->addr & 0x7Fu) << 3) |
             (((uint32_t)token & 3u) << 10) |
             (((uint32_t)ep_type & 3u) << 12);
    if (split) {
        ptd[1] |= (1u << 14) |
                  ((se & 3u) << 16) |
                  (((uint32_t)dev->tt_port & 0x7Fu) << 18) |
                  (((uint32_t)dev->tt_hub & 0x7Fu) << 25);
    }

    ptd[2] = ((uint32_t)uframe & 0xFFu) |
             (((uint32_t)dsa & 0xFFFFu) << 8) |
             (((uint32_t)rl & 0xFu) << 25);

    ptd[3] = (1u << 31) |
             (((dev->speed == USB_SPEED_HIGH && token == TOK_OUT) ? ((uint32_t)(ping & 1u) << 26) : 0u)) |
             (((uint32_t)dt & 1u) << 25) |
             (3u << 23) |
             (((uint32_t)rl & 0xFu) << 19);

    ptd[4] = (ep_type == EPT_INT) ? 0x01u : 0u;
    ptd[5] = (split && ep_type == EPT_INT) ? 0xFFu : 0u;
    ptd[6] = 0u;
    ptd[7] = 0u;
}

static int isp_run_atl(usb9_state_t *st, const usb_device_t *dev,
                       uint8_t ep, uint8_t token, uint8_t ep_type,
                       uint16_t mps, uint8_t *dt_io, void *data, uint16_t len)
{
    uint8_t  rl   = (dev->speed == USB_SPEED_HIGH) ? 15u : 0u;
    uint8_t  dt   = dt_io ? *dt_io : 0u;
    uint8_t  ping = 0u;
    uint16_t done = 0u;
    uint16_t rem  = len;
    uint8_t *buf  = (uint8_t *)data;
    uint32_t t_start = time_us();

    for (;;) {
        uint32_t ptd[8];
        build_ptd(ptd, dev, ep, token, ep_type, mps, rem, dt, ping, ISP_ATL_PAY_OFF, 0u, rl);

        if (rem > 0u && token != TOK_IN)
            isp_mem_write(ISP_ATL_PAY_OFF, buf + done, rem);

        (void)isp_rd32(ISP_ATL_DONE);
        isp_ptd_write(ISP_ATL_PTD0_OFF + 4u, &ptd[1], 7u);
        isp_wr32(ISP_ATL_PTD0_OFF, ptd[0]);
        isp_wr32(ISP_ATL_SKIP, 0xFFFFFFFEu);
        isp_wr32(ISP_BUFFER_STATUS, isp_rd32(ISP_BUFFER_STATUS) | 0x01u);

        uint32_t ptd_rb[4] = {0u, 0u, 0u, 0u};
        uint32_t t0        = time_us();
        uint32_t polls     = 0u;
        int      timed_out = 0;

        while ((isp_rd32(ISP_ATL_DONE) & 1u) == 0u) {
            delay_us(20u);
            if ((++polls & 3u) == 0u) {
                isp_ptd_read(ISP_ATL_PTD0_OFF, ptd_rb, 4u);
                if ((ptd_rb[0] & 1u) == 0u || (ptd_rb[3] & 0x80000000u) == 0u)
                    break;
            }
            if ((uint32_t)(time_us() - t0) > 250000u) {
                timed_out = 1;
                break;
            }
        }

        isp_ptd_read(ISP_ATL_PTD0_OFF, ptd_rb, 4u);
        (void)isp_rd32(ISP_ATL_DONE);
        uint32_t dw3 = ptd_rb[3];
        st->bus.last_dw3 = dw3;
        isp_wr32(ISP_ATL_SKIP, 0xFFFFFFFFu);
        isp_wr32(ISP_ATL_PTD0_OFF, 0u);
        isp_wr32(ISP_BUFFER_STATUS, isp_rd32(ISP_BUFFER_STATUS) & ~0x01u);

        dt   = (uint8_t)((dw3 >> 25) & 1u);
        ping = (uint8_t)((dw3 >> 26) & 1u);
        if (timed_out) {
            if (dt_io) *dt_io = dt;
            return -1;
        }
        if (dw3 & (1u << 30)) {
            if (dt_io) *dt_io = dt;
            return -2;
        }
        if (dw3 & ((1u << 29) | (1u << 28))) {
            if (dt_io) *dt_io = dt;
            return -3;
        }

        uint16_t xferred = (uint16_t)(dw3 & 0x7FFFu);
        if (xferred > rem)
            xferred = rem;
        if (xferred > 0u && token == TOK_IN)
            isp_mem_read(ISP_ATL_PAY_OFF, buf + done, xferred);
        done = (uint16_t)(done + xferred);
        rem  = (uint16_t)(rem - xferred);

        if ((dw3 & (1u << 31)) == 0u || (len > 0u && rem == 0u))
            break;
        if ((uint32_t)(time_us() - t_start) > 1000000u) {
            if (dt_io) *dt_io = dt;
            return -1;
        }
        delay_us(50u);
    }

    if (dt_io) *dt_io = dt;
    return (int)done;
}

static int ctrl_xfer_once(usb9_state_t *st, const usb_device_t *dev,
                          uint8_t bmRequestType, uint8_t bRequest,
                          uint16_t wValue, uint16_t wIndex,
                          void *data, uint16_t wLength)
{
    uint8_t setup[8];
    setup[0] = bmRequestType;
    setup[1] = bRequest;
    setup[2] = (uint8_t)(wValue & 0xFFu);
    setup[3] = (uint8_t)(wValue >> 8);
    setup[4] = (uint8_t)(wIndex & 0xFFu);
    setup[5] = (uint8_t)(wIndex >> 8);
    setup[6] = (uint8_t)(wLength & 0xFFu);
    setup[7] = (uint8_t)(wLength >> 8);

    uint8_t dt = 0u;
    int rc = isp_run_atl(st, dev, 0u, TOK_SETUP, EPT_CTRL, dev->ep0_mps, &dt, setup, 8u);
    if (rc < 0)
        return rc;

    uint16_t max_chunk = (dev->speed != USB_SPEED_HIGH && dev->ep0_mps > 0u)
                         ? (uint16_t)dev->ep0_mps : 512u;
    uint16_t rem    = wLength;
    uint8_t *p      = (uint8_t *)data;
    uint8_t  dir_in = (bmRequestType & 0x80u) ? 1u : 0u;
    dt = 1u;
    while (rem > 0u) {
        uint16_t chunk = (rem > max_chunk) ? max_chunk : rem;
        rc = isp_run_atl(st, dev, 0u, dir_in ? TOK_IN : TOK_OUT, EPT_CTRL,
                         dev->ep0_mps, &dt, p, chunk);
        if (rc < 0)
            return rc;
        p   += rc;
        rem -= (uint16_t)rc;
        if ((uint16_t)rc < chunk)
            break;
    }

    uint8_t st_dt = 1u;
    rc = isp_run_atl(st, dev, 0u, dir_in ? TOK_OUT : TOK_IN, EPT_CTRL,
                     dev->ep0_mps, &st_dt, 0, 0u);
    if (rc < 0)
        return rc;
    return (int)(p - (uint8_t *)data);
}

int usb_ctrl_xfer(usb9_state_t *st, const usb_device_t *dev,
                  uint8_t bmRequestType, uint8_t bRequest,
                  uint16_t wValue, uint16_t wIndex,
                  void *data, uint16_t wLength)
{
    int rc = -1;
    for (int attempt = 0; attempt < 3; attempt++) {
        rc = ctrl_xfer_once(st, dev, bmRequestType, bRequest, wValue, wIndex, data, wLength);
        if (rc >= 0)
            return rc;
        delay_ms(2u);
    }
    return rc;
}

int usb_bulk_xfer(usb9_state_t *st, usb_device_t *dev, uint8_t ep, uint8_t dir_in,
                  uint16_t mps, uint8_t *dt_io, void *data, uint32_t len)
{
    uint8_t *p   = (uint8_t *)data;
    uint32_t done = 0u;
    while (done < len) {
        uint16_t chunk = (uint16_t)((len - done > 4096u) ? 4096u : (len - done));
        int rc = isp_run_atl(st, dev, ep & 0x0Fu, dir_in ? TOK_IN : TOK_OUT,
                             EPT_BULK, mps, dt_io, p + done, chunk);
        if (rc < 0)
            return rc;
        done += (uint32_t)rc;
        if ((uint16_t)rc < chunk)
            break;
    }
    return (int)done;
}

static uint8_t calc_int_uframe(const usb_device_t *dev, uint8_t interval)
{
    if (dev->speed == USB_SPEED_HIGH)
        return 0x08u;
    if (interval >= 16u)
        return 0x40u;
    if (interval >= 8u)
        return 0x20u;
    return 0x08u;
}

static uint32_t highest_set_bit_mask(uint32_t mask)
{
    uint32_t last = 1u;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (mask & (1u << i))
            last = (1u << i);
    }
    return last;
}

int usb_int_in_arm_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot)
{
    if (!st || !dev || slot >= 8u || ep_idx >= dev->hid_ep_count)
        return -1;
    const usb_hid_ep_t *ep = &dev->hid_eps[ep_idx];

    uint16_t mps = ep->mps_in ? ep->mps_in : 8u;
    if (mps > 64u)
        mps = 64u;
    uint16_t ptd_off = (uint16_t)(ISP_INT_PTD0_OFF + (uint16_t)slot * 32u);
    uint16_t pay_off = (uint16_t)(ISP_INT_PAY_OFF + (uint16_t)slot * 64u);
    uint8_t  uframe  = calc_int_uframe(dev, ep->interval);

    uint32_t ptd[8];
    build_ptd(ptd, dev, ep->ep_in & 0x0Fu, TOK_IN, EPT_INT,
              mps, mps, ep->dt_in, 0u, pay_off, uframe, 0u);
    isp_ptd_write((uint16_t)(ptd_off + 4u), &ptd[1], 7u);
    isp_wr32(ptd_off, ptd[0]);

    st->bus.int_active_mask |= (1u << slot);
    isp_wr32(ISP_INT_LAST, highest_set_bit_mask(st->bus.int_active_mask));
    isp_wr32(ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(ISP_BUFFER_STATUS, isp_rd32(ISP_BUFFER_STATUS) | 0x02u);
    return 0;
}

int usb_int_in_poll_slot(usb9_state_t *st, usb_device_t *dev, uint8_t ep_idx, uint8_t slot,
                         void *buf, uint16_t max_len)
{
    if (!st || !dev || slot >= 8u || ep_idx >= dev->hid_ep_count)
        return -1;

    uint32_t mask    = (1u << slot);
    uint16_t ptd_off = (uint16_t)(ISP_INT_PTD0_OFF + (uint16_t)slot * 32u);
    uint16_t pay_off = (uint16_t)(ISP_INT_PAY_OFF + (uint16_t)slot * 64u);

    st->bus.int_done_latch |= isp_rd32(ISP_INT_DONE);
    uint32_t ptd_rb[4] = {0u, 0u, 0u, 0u};
    int done = ((st->bus.int_done_latch & mask) != 0u);
    if (!done) {
        isp_ptd_read(ptd_off, ptd_rb, 4u);
        if ((ptd_rb[0] & 1u) == 0u || (ptd_rb[3] & 0x80000000u) == 0u)
            done = 1;
    }
    if (!done)
        return 0;

    st->bus.int_done_latch &= ~mask;
    isp_ptd_read(ptd_off, ptd_rb, 4u);
    uint32_t dw3 = ptd_rb[3];

    st->bus.int_active_mask &= ~mask;
    isp_wr32(ISP_INT_SKIP, ~st->bus.int_active_mask);
    isp_wr32(ptd_off, 0u);

    dev->hid_eps[ep_idx].dt_in = (uint8_t)((dw3 >> 25) & 1u);

    int out_len = 0;
    if (dw3 & (1u << 30)) {
        out_len = -2;
    } else if (!(dw3 & ((1u << 29) | (1u << 28)))) {
        uint16_t n = (uint16_t)(dw3 & 0x7FFFu);
        if (n > max_len)
            n = max_len;
        if (n > 0u && buf)
            isp_mem_read(pay_off, buf, n);
        out_len = (int)n;
    }
    (void)usb_int_in_arm_slot(st, dev, ep_idx, slot);
    return out_len;
}

void usb_int_in_clear_slots(usb9_state_t *st)
{
    st->bus.int_active_mask = 0u;
    st->bus.int_done_latch  = 0u;
    isp_wr32(ISP_INT_SKIP, 0xFFFFFFFFu);
    isp_wr32(ISP_BUFFER_STATUS, isp_rd32(ISP_BUFFER_STATUS) & ~0x02u);
}

static int alloc_dev_slot(const usb_bus_state_t *bus)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr == 0u)
            return (int)i;
    }
    return -1;
}

static int port_has_child(const usb_bus_state_t *bus, uint8_t hub_addr, uint8_t port)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr != 0u &&
            bus->devs[i].parent_addr == hub_addr &&
            bus->devs[i].parent_port == port)
            return 1;
    }
    return 0;
}

static void remove_dev_idx(usb_bus_state_t *bus, uint8_t idx)
{
    uint8_t addr   = bus->devs[idx].addr;
    uint8_t is_hub = bus->devs[idx].is_hub;
    mem_zero(&bus->devs[idx], (uint32_t)sizeof(bus->devs[idx]));
    if (is_hub && addr != 0u) {
        for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
            if (bus->devs[i].addr != 0u && bus->devs[i].parent_addr == addr)
                remove_dev_idx(bus, i);
        }
    }
}

static void remove_port_subtree(usb_bus_state_t *bus, uint8_t parent_addr, uint8_t parent_port)
{
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr != 0u &&
            bus->devs[i].parent_addr == parent_addr &&
            bus->devs[i].parent_port == parent_port)
            remove_dev_idx(bus, i);
    }
    bus->msc_idx = -1;
    bus->hid_idx = -1;
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        if (bus->devs[i].addr == 0u)
            continue;
        if (bus->devs[i].has_msc && bus->msc_idx < 0)
            bus->msc_idx = (int8_t)i;
        if (bus->devs[i].has_hid && bus->hid_idx < 0)
            bus->hid_idx = (int8_t)i;
    }
}

static int enum_usb_dev(usb9_state_t *st, uint8_t speed,
                        uint8_t parent_addr, uint8_t parent_port,
                        uint8_t tt_hub, uint8_t tt_port, uint8_t depth)
{
    if (depth > 3u)
        return 0;

    int slot_idx = alloc_dev_slot(&st->bus);
    if (slot_idx < 0)
        return 0;

    uint8_t idx = (uint8_t)slot_idx;
    usb_device_t *dev = &st->bus.devs[idx];
    mem_zero(dev, (uint32_t)sizeof(*dev));
    dev->speed       = speed;
    dev->parent_addr = parent_addr;
    dev->parent_port = parent_port;
    dev->tt_hub      = tt_hub;
    dev->tt_port     = tt_port;
    dev->ep0_mps     = (speed == USB_SPEED_HIGH) ? 64u : 8u;

    uint8_t ddesc[18];
    mem_zero(ddesc, (uint32_t)sizeof(ddesc));
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0100u, 0u, ddesc, 8u) < 8)
        return -1;
    if (ddesc[7] >= 8u && ddesc[7] <= 64u)
        dev->ep0_mps = ddesc[7];

    uint8_t new_addr = (uint8_t)(idx + 1u);
    if (usb_ctrl_xfer(st, dev, 0x00u, 0x05u, new_addr, 0u, 0, 0u) < 0)
        return -1;
    delay_ms(2u);
    dev->addr = new_addr;
    if ((uint8_t)(idx + 1u) > st->bus.dev_count)
        st->bus.dev_count = (uint8_t)(idx + 1u);

    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0100u, 0u, ddesc, 18u) >= 18) {
        dev->vid = (uint16_t)ddesc[8] | ((uint16_t)ddesc[9] << 8);
        dev->pid = (uint16_t)ddesc[10] | ((uint16_t)ddesc[11] << 8);
        if (ddesc[4] == 0x09u)
            dev->is_hub = 1u;
    }

    uint8_t cfg[256];
    mem_zero(cfg, (uint32_t)sizeof(cfg));
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0200u, 0u, cfg, 9u) < 9)
        return 0;
    uint16_t tot = (uint16_t)cfg[2] | ((uint16_t)cfg[3] << 8);
    if (tot > (uint16_t)sizeof(cfg))
        tot = (uint16_t)sizeof(cfg);
    if (usb_ctrl_xfer(st, dev, 0x80u, 0x06u, 0x0200u, 0u, cfg, tot) < (int)tot)
        return 0;

    uint8_t  cfg_val = cfg[5];
    uint8_t  cur_cls = 0u, cur_sub = 0u, cur_prt = 0u, cur_if = 0u, cur_alt = 0u;
    uint16_t cur_hid_rdesc_len = 0u;
    uint32_t pos = 0u;
    while ((pos + 2u) <= tot) {
        uint8_t dlen  = cfg[pos];
        uint8_t dtype = cfg[pos + 1u];
        if (dlen < 2u || (pos + dlen) > tot)
            break;
        if (dtype == 4u && dlen >= 9u) {
            cur_if  = cfg[pos + 2u];
            cur_alt = cfg[pos + 3u];
            cur_cls = cfg[pos + 5u];
            cur_sub = cfg[pos + 6u];
            cur_prt = cfg[pos + 7u];
            cur_hid_rdesc_len = 0u;
            if (cur_cls == 0x09u)
                dev->is_hub = 1u;
        } else if (dtype == 0x21u && dlen >= 9u && cur_cls == 0x03u && cur_alt == 0u) {
            uint8_t ndesc = cfg[pos + 5u];
            for (uint8_t d = 0u; d < ndesc && (6u + (uint16_t)d * 3u + 3u) <= dlen; d++) {
                uint32_t doff = pos + 6u + (uint32_t)d * 3u;
                if (cfg[doff] == 0x22u)
                    cur_hid_rdesc_len = (uint16_t)cfg[doff + 1u] | ((uint16_t)cfg[doff + 2u] << 8);
            }
        } else if (dtype == 5u && dlen >= 7u && cur_alt == 0u) {
            uint8_t  ep_addr = cfg[pos + 2u];
            uint8_t  bm_attr = cfg[pos + 3u] & 3u;
            uint16_t mps     = (uint16_t)cfg[pos + 4u] | ((uint16_t)(cfg[pos + 5u] & 7u) << 8);
            uint8_t  ivl     = cfg[pos + 6u];

            if (cur_cls == 0x08u && (cur_sub == 0x06u || cur_sub == 0x04u) &&
                (cur_prt == 0x50u || cur_prt == 0x00u || cur_prt == 0x01u) && bm_attr == 2u) {
                dev->has_msc      = 1u;
                dev->msc_iface    = cur_if;
                dev->msc_subclass = cur_sub;
                dev->msc_proto    = cur_prt;
                if (ep_addr & 0x80u) {
                    dev->msc_ep_in  = ep_addr;
                    dev->msc_mps_in = mps ? mps : 512u;
                } else {
                    dev->msc_ep_out  = ep_addr;
                    dev->msc_mps_out = mps ? mps : 512u;
                }
            } else if (cur_cls == 0x03u && bm_attr == 3u && (ep_addr & 0x80u)) {
                if (dev->hid_ep_count < USB_MAX_HID_EPS) {
                    usb_hid_ep_t *hep = &dev->hid_eps[dev->hid_ep_count++];
                    hep->iface     = cur_if;
                    hep->subclass  = cur_sub;
                    hep->proto     = cur_prt;
                    hep->ep_in     = ep_addr;
                    hep->interval  = ivl;
                    hep->dt_in     = 0u;
                    hep->mps_in    = mps ? mps : 8u;
                    hep->rdesc_len = cur_hid_rdesc_len;
                }
                dev->has_hid = 1u;
            }
        }
        pos += dlen;
    }

    (void)usb_ctrl_xfer(st, dev, 0x00u, 0x09u, cfg_val, 0u, 0, 0u);
    delay_ms(2u);

    if (dev->has_msc && st->bus.msc_idx < 0)
        st->bus.msc_idx = (int8_t)idx;
    if (dev->has_hid && st->bus.hid_idx < 0)
        st->bus.hid_idx = (int8_t)idx;

    if (dev->is_hub) {
        uint8_t hdesc[16];
        mem_zero(hdesc, (uint32_t)sizeof(hdesc));
        if (usb_ctrl_xfer(st, dev, 0xA0u, 0x06u, 0x2900u, 0u, hdesc, 9u) < 7)
            return 0;
        uint8_t  nports   = (hdesc[2] > 7u) ? 7u : hdesc[2];
        uint32_t pgood_ms = (uint32_t)hdesc[5] * 2u;
        if (pgood_ms < 20u)
            pgood_ms = 20u;
        dev->hub_ports = nports;

        for (uint8_t p = 1u; p <= nports; p++)
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 8u, p, 0, 0u); /* PORT_POWER */
        delay_ms(pgood_ms);

        for (uint8_t p = 1u; p <= nports; p++) {
            uint8_t pst[4] = {0, 0, 0, 0};
            if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) < 4)
                continue;
            uint16_t ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
            if ((ps & 1u) == 0u)
                continue;

            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 16u, p, 0, 0u);
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 4u, p, 0, 0u); /* PORT_RESET */
            delay_ms(20u);
            for (int t = 0; t < 10; t++) {
                if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) >= 4) {
                    ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
                    if ((ps & (1u << 4)) == 0u && (ps & (1u << 1)) != 0u)
                        break;
                }
                delay_ms(5u);
            }
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 20u, p, 0, 0u);

            uint8_t cspd = USB_SPEED_FULL;
            if (ps & (1u << 9))
                cspd = USB_SPEED_LOW;
            else if (ps & (1u << 10))
                cspd = USB_SPEED_HIGH;

            uint8_t c_hub  = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? dev->addr : dev->tt_hub;
            uint8_t c_port = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? p : dev->tt_port;
            (void)enum_usb_dev(st, cspd, dev->addr, p, c_hub, c_port, (uint8_t)(depth + 1u));
        }
    }
    return 0;
}

int usb_scan_bus(usb9_state_t *st)
{
    usb_int_in_clear_slots(st);
    st->bus.dev_count = 0u;
    st->bus.msc_idx   = -1;
    st->bus.hid_idx   = -1;
    mem_zero(st->bus.devs, (uint32_t)sizeof(st->bus.devs));

    uint32_t psc = isp_rd32(ISP_PORTSC1);
    st->bus.portsc1        = psc;
    st->bus.root_connected = (uint8_t)(psc & 1u);
    st->bus.root_enabled   = 0u;
    if (!st->bus.root_connected)
        return 0;

    isp_wr32(ISP_PORTSC1, (psc & ~(1u << 2)) | (1u << 8)); /* PORT_RESET */
    delay_ms(20u);
    isp_wr32(ISP_PORTSC1, isp_rd32(ISP_PORTSC1) & ~(1u << 8));
    delay_ms(5u);

    for (int t = 0; t < 15; t++) {
        psc = isp_rd32(ISP_PORTSC1);
        if (psc & (1u << 2))
            break;
        delay_ms(2u);
    }
    st->bus.portsc1      = psc;
    st->bus.root_enabled = (uint8_t)((psc >> 2) & 1u);
    st->bus.root_speed   = USB_SPEED_HIGH;
    if (!st->bus.root_enabled)
        return -1;

    return enum_usb_dev(st, USB_SPEED_HIGH, 0u, 1u, 0u, 0u, 0u);
}

int usb_poll_hotplug(usb9_state_t *st)
{
    if (!st)
        return 0;
    if (!st->bus.root_connected || st->bus.dev_count == 0u) {
        if (isp_rd32(ISP_PORTSC1) & 1u) {
            (void)usb_scan_bus(st);
            return (st->bus.dev_count > 0u) ? 1 : 0;
        }
        return 0;
    }

    int changed = 0;
    for (uint8_t i = 0u; i < USB_MAX_DEVS; i++) {
        usb_device_t *dev = &st->bus.devs[i];
        if (dev->addr == 0u || !dev->is_hub || dev->hub_ports == 0u)
            continue;
        for (uint8_t p = 1u; p <= dev->hub_ports; p++) {
            uint8_t pst[4] = {0, 0, 0, 0};
            if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) < 4)
                continue;
            uint16_t ps   = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
            uint16_t pc   = (uint16_t)pst[2] | ((uint16_t)pst[3] << 8);
            int      conn = (ps & 1u) ? 1 : 0;
            int      had  = port_has_child(&st->bus, dev->addr, p);
            if ((pc & 1u) == 0u && conn == had)
                continue;

            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 16u, p, 0, 0u);
            (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 17u, p, 0, 0u);
            if (had) {
                remove_port_subtree(&st->bus, dev->addr, p);
                changed = 1;
            }
            if (conn) {
                delay_ms(10u);
                (void)usb_ctrl_xfer(st, dev, 0x23u, 0x03u, 4u, p, 0, 0u);
                delay_ms(20u);
                for (int t = 0; t < 10; t++) {
                    if (usb_ctrl_xfer(st, dev, 0xA3u, 0x00u, 0u, p, pst, 4u) >= 4) {
                        ps = (uint16_t)pst[0] | ((uint16_t)pst[1] << 8);
                        if ((ps & (1u << 4)) == 0u && (ps & (1u << 1)) != 0u)
                            break;
                    }
                    delay_ms(5u);
                }
                (void)usb_ctrl_xfer(st, dev, 0x23u, 0x01u, 20u, p, 0, 0u);

                uint8_t cspd = USB_SPEED_FULL;
                if (ps & (1u << 9))
                    cspd = USB_SPEED_LOW;
                else if (ps & (1u << 10))
                    cspd = USB_SPEED_HIGH;

                uint8_t c_hub  = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? dev->addr : dev->tt_hub;
                uint8_t c_port = (dev->speed == USB_SPEED_HIGH && cspd != USB_SPEED_HIGH) ? p : dev->tt_port;
                (void)enum_usb_dev(st, cspd, dev->addr, p, c_hub, c_port, 1u);
                changed = 1;
            }
        }
    }
    return changed;
}

int usb_isp1760_init(usb9_state_t *st)
{
    if (!st)
        return -1;
    mem_zero(&st->bus, (uint32_t)sizeof(st->bus));

    st->bus.dcm_locked = (uint8_t)((isp_rd32(USB_BRIDGE_STATUS) & USB_BRIDGE_DCM_OK) != 0u);
    if (!st->bus.dcm_locked)
        return -1;

    /* Hardware default strapping reset for USB2513 + ISP1760 */
    volatile uint32_t *gpio_out = (volatile uint32_t *)(usb9_gpio_base() + GPIO_OUT_OFF);
    uint32_t keep = (*gpio_out & ~(GPIO_USB_RST_N | GPIO_UHUB_RST_N)) | GPIO_ETH_RST_N;
    isp_wr32(UHUB_I2C_OUT, 0u);
    *gpio_out = keep;
    delay_ms(5u);
    *gpio_out = keep | GPIO_UHUB_RST_N;
    delay_ms(4u);
    isp_wr32(UHUB_I2C_OUT, UHUB_I2C_SCL_OE_N | UHUB_I2C_SDA_OE_N);
    delay_ms(4u);
    *gpio_out = keep | GPIO_UHUB_RST_N | GPIO_USB_RST_N;
    delay_ms(5u);

    isp_wr32(ISP_HW_MODE_CTRL, 0u);
    st->bus.chip_id = isp_rd32(ISP_CHIP_ID);
    uint16_t id16   = (uint16_t)(st->bus.chip_id & 0xFFFFu);
    if (id16 != 0x1760u && id16 != 0x1761u)
        return -2;

    isp_wr32(ISP_SCRATCH, 0xA55A1234u);
    if (isp_rd32(ISP_SCRATCH) != 0xA55A1234u)
        return -3;

    isp_wr32(ISP_SW_RESET, 0x00000001u);
    delay_ms(5u);
    isp_wr32(ISP_HW_MODE_CTRL, 0u);
    isp_wr32(ISP_HW_MODE_CTRL, 0x80000000u);
    delay_ms(2u);
    isp_wr32(ISP_HW_MODE_CTRL, 0u);

    isp_wr32(ISP_PORT1_CTRL, 0xFFFF0000u);
    isp_wr32(ISP_PORT1_CTRL, 0x0000041Eu);

    isp_wr32(ISP_USBCMD, 0x00000002u);
    for (int t = 0; t < 20 && (isp_rd32(ISP_USBCMD) & 2u); t++)
        delay_ms(1u);
    isp_wr32(ISP_USBCMD, 0x00000001u);
    isp_wr32(ISP_CONFIGFLAG, 0x00000001u);
    isp_wr32(ISP_ISO_SKIP, 0xFFFFFFFFu);
    isp_wr32(ISP_INT_SKIP, 0xFFFFFFFFu);
    isp_wr32(ISP_ATL_SKIP, 0xFFFFFFFFu);
    isp_wr32(ISP_INT_LAST, 1u);
    isp_wr32(ISP_ATL_LAST, 1u);

    isp_wr32(ISP_PORTSC1, isp_rd32(ISP_PORTSC1) | (1u << 12));
    delay_ms(10u);

    return usb_scan_bus(st);
}
