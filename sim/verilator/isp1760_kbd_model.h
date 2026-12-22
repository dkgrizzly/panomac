// SPDX-License-Identifier: GPL-3.0-or-later
// Shared Verilator ISP1760BE + USB2513 3-Port Hub + Boot HID Keyboard Model

#ifndef PANOMAC_ISP1760_KBD_MODEL_H
#define PANOMAC_ISP1760_KBD_MODEL_H

#include <array>
#include <cstdint>
#include <queue>
#include <vector>

struct Isp1760KbdModel {
    uint32_t hc_hw_mode = 0;
    uint32_t hc_chip_id = 0x00011761u;
    uint32_t hc_scratch = 0;
    uint32_t usbcmd = 0;
    uint32_t configflag = 0;
    uint32_t portsc1 = 0x00001801u;
    uint32_t port1_ctrl = 0;
    uint32_t buf_stat = 0;
    uint32_t mem_reg = 0;
    uint32_t atl_done = 0;
    uint32_t atl_skip = 0xFFFFFFFFu;
    uint32_t atl_last = 1u;
    uint32_t int_done = 0;
    uint32_t int_skip = 0xFFFFFFFFu;
    uint32_t int_last = 1u;
    uint32_t iso_skip = 0xFFFFFFFFu;
    std::vector<uint32_t> sram;
    uint8_t prev_wr_n = 1;
    uint8_t prev_rd_n = 1;

    // USB bus simulation state (Dev 0=Hub, Port 1=Boot Keyboard)
    uint8_t addr0_role = 0;
    uint8_t hub_addr = 0;
    uint8_t kbd_addr = 0;
    uint16_t hub_port_stat[4] = {0, 0x0201u, 0x0000u, 0x0000u};
    uint16_t hub_port_chg[4] = {0, 0x0001u, 0x0000u, 0x0000u};
    bool key_r_held = false;
    bool kbd_int_armed = false;
    std::vector<uint8_t> ctrl_data;
    std::queue<std::array<uint8_t, 8>> kbd_reports;

    Isp1760KbdModel() : sram(16384u, 0) {}

    void set_key_r(bool held) { key_r_held = held; }

    void push_key_report(uint8_t usage) {
        std::array<uint8_t, 8> r = {0u, 0u, usage, 0u, 0u, 0u, 0u, 0u};
        kbd_reports.push(r);
    }

    uint32_t sram_rd(uint32_t reg_off) const {
        if (reg_off < 0x0400u) return 0u;
        return sram[((reg_off - 0x0400u) >> 2) % sram.size()];
    }

    void sram_wr(uint32_t reg_off, uint32_t v) {
        if (reg_off < 0x0400u) return;
        sram[((reg_off - 0x0400u) >> 2) % sram.size()] = v;
    }

    void sram_wr_bytes(uint32_t reg_off, const uint8_t *src, size_t len) {
        for (size_t i = 0; i < len; i += 4u) {
            uint32_t w = 0;
            for (size_t b = 0; b < 4u && (i + b) < len; b++)
                w |= static_cast<uint32_t>(src[i + b]) << (b * 8u);
            sram_wr(reg_off + static_cast<uint32_t>(i), w);
        }
    }

    void sram_rd_bytes(uint32_t reg_off, uint8_t *dst, size_t len) const {
        for (size_t i = 0; i < len; i += 4u) {
            uint32_t w = sram_rd(reg_off + static_cast<uint32_t>(i));
            for (size_t b = 0; b < 4u && (i + b) < len; b++)
                dst[i + b] = static_cast<uint8_t>(w >> (b * 8u));
        }
    }

    int resolve_role(uint8_t dev_addr) const {
        if (dev_addr == 0u) return static_cast<int>(addr0_role);
        if (dev_addr == hub_addr) return 0;
        if (dev_addr == kbd_addr) return 1;
        return -1;
    }

    void fill_descriptor(int role, uint16_t wValue) {
        static const uint8_t k_hub_dev[18] = {
            18, 1, 0x00, 0x02, 0x09, 0x00, 0x01, 64, 0x24, 0x04, 0x13, 0x25, 0x00, 0x01, 0, 0, 0, 1
        };
        static const uint8_t k_hub_cfg[25] = {
            9, 2, 25, 0, 1, 1, 0, 0xE0, 1,
            9, 4, 0, 0, 1, 0x09, 0x00, 0x00, 0,
            7, 5, 0x81, 3, 1, 0, 12
        };
        static const uint8_t k_hub_desc[9] = {9, 0x29, 3, 0x00, 0x00, 5, 0, 0x00, 0xFF};

        static const uint8_t k_kbd_dev[18] = {
            18, 1, 0x10, 0x01, 0x00, 0x00, 0x00, 8, 0x6D, 0x04, 0x1C, 0xC3, 0x00, 0x01, 0, 0, 0, 1
        };
        static const uint8_t k_kbd_cfg[34] = {
            9, 2, 34, 0, 1, 1, 0, 0xA0, 50,
            9, 4, 0, 0, 1, 0x03, 0x01, 0x01, 0,
            9, 0x21, 0x11, 0x01, 0, 1, 0x22, 63, 0,
            7, 5, 0x81, 3, 8, 0, 10
        };

        ctrl_data.clear();
        uint8_t dtype = static_cast<uint8_t>(wValue >> 8);
        if (dtype == 0x01u) {
            const uint8_t *p = (role == 0) ? k_hub_dev : k_kbd_dev;
            ctrl_data.assign(p, p + 18);
        } else if (dtype == 0x02u) {
            const uint8_t *p = (role == 0) ? k_hub_cfg : k_kbd_cfg;
            size_t len = (role == 0) ? sizeof(k_hub_cfg) : 34u;
            ctrl_data.assign(p, p + len);
        } else if (dtype == 0x29u && role == 0) {
            ctrl_data.assign(k_hub_desc, k_hub_desc + sizeof(k_hub_desc));
        }
    }

    void process_atl_ptd() {
        if ((buf_stat & 1u) == 0u || (atl_skip & 1u) != 0u) return;
        uint32_t dw0 = sram_rd(0x0C00u);
        uint32_t dw1 = sram_rd(0x0C04u);
        uint32_t dw2 = sram_rd(0x0C08u);
        uint32_t dw3 = sram_rd(0x0C0Cu);
        if ((dw0 & 1u) == 0u || (dw3 & 0x80000000u) == 0u) return;

        uint16_t len = static_cast<uint16_t>((dw0 >> 3) & 0x7FFFu);
        uint8_t dev_addr = static_cast<uint8_t>((dw1 >> 3) & 0x7Fu);
        uint8_t token = static_cast<uint8_t>((dw1 >> 10) & 3u);
        uint16_t pay_off = static_cast<uint16_t>((((dw2 >> 8) & 0xFFFFu) << 3) + 0x0400u);
        uint8_t dt = static_cast<uint8_t>((dw3 >> 25) & 1u);

        int role = resolve_role(dev_addr);
        uint32_t xferred = 0;
        bool stall = (role < 0);

        if (!stall && token == 2u) {
            uint8_t setup[8] = {0};
            sram_rd_bytes(pay_off, setup, 8);
            uint8_t bmReq = setup[0];
            uint8_t bReq = setup[1];
            uint16_t wVal = static_cast<uint16_t>(setup[2]) | (static_cast<uint16_t>(setup[3]) << 8);
            uint16_t wIdx = static_cast<uint16_t>(setup[4]) | (static_cast<uint16_t>(setup[5]) << 8);
            uint16_t wLen = static_cast<uint16_t>(setup[6]) | (static_cast<uint16_t>(setup[7]) << 8);

            ctrl_data.clear();
            if (bmReq == 0x80u && bReq == 0x06u) {
                fill_descriptor(role, wVal);
            } else if (bmReq == 0xA0u && bReq == 0x06u && role == 0) {
                fill_descriptor(role, wVal);
            } else if (bmReq == 0x00u && bReq == 0x05u) {
                uint8_t na = static_cast<uint8_t>(wVal & 0x7Fu);
                if (role == 0) hub_addr = na;
                else if (role == 1) kbd_addr = na;
            } else if (bmReq == 0xA3u && bReq == 0x00u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                ctrl_data = {
                    static_cast<uint8_t>(hub_port_stat[wIdx] & 0xFFu),
                    static_cast<uint8_t>(hub_port_stat[wIdx] >> 8),
                    static_cast<uint8_t>(hub_port_chg[wIdx] & 0xFFu),
                    static_cast<uint8_t>(hub_port_chg[wIdx] >> 8)
                };
            } else if (bmReq == 0x23u && bReq == 0x03u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                if (wVal == 8u) hub_port_stat[wIdx] |= 0x01u;
                if (wVal == 4u && (hub_port_stat[wIdx] & 0x01u)) {
                    hub_port_stat[wIdx] |= 0x02u;
                    hub_port_chg[wIdx] |= 0x10u;
                    addr0_role = static_cast<uint8_t>(wIdx);
                }
            } else if (bmReq == 0x23u && bReq == 0x01u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                if (wVal == 16u) hub_port_chg[wIdx] &= ~0x01u;
                if (wVal == 20u) hub_port_chg[wIdx] &= ~0x10u;
            } else if (bmReq == 0xA1u && bReq == 0x01u && role == 1) {
                ctrl_data.assign(8, 0u);
                if (key_r_held) ctrl_data[2] = 0x15u;
            } else if (bmReq == 0x81u && bReq == 0x06u && role == 1) {
                stall = true;
            }
            if (ctrl_data.size() > wLen)
                ctrl_data.resize(wLen);
            xferred = 8u;
            dt = 1u;
        } else if (!stall && token == 1u) {
            uint16_t n = len;
            if (n > ctrl_data.size())
                n = static_cast<uint16_t>(ctrl_data.size());
            if (n > 0u) {
                sram_wr_bytes(pay_off, ctrl_data.data(), n);
                ctrl_data.erase(ctrl_data.begin(), ctrl_data.begin() + n);
            }
            xferred = n;
            dt ^= 1u;
        } else if (!stall && token == 0u) {
            xferred = len;
            dt ^= 1u;
        }

        sram_wr(0x0C00u, dw0 & ~1u);
        uint32_t next_dw3 = (static_cast<uint32_t>(dt) << 25) | (xferred & 0x7FFFu);
        if (stall)
            next_dw3 |= (1u << 30);
        sram_wr(0x0C0Cu, next_dw3);
        atl_done |= 1u;
    }

    void tick_int_ptds() {
        if ((buf_stat & 2u) == 0u) return;
        for (uint8_t s = 0; s < 8u; s++) {
            uint32_t mask = (1u << s);
            if (int_skip & mask) continue;
            uint32_t ptd_off = 0x0800u + static_cast<uint32_t>(s) * 32u;
            uint32_t dw0 = sram_rd(ptd_off);
            uint32_t dw1 = sram_rd(ptd_off + 4u);
            uint32_t dw2 = sram_rd(ptd_off + 8u);
            uint32_t dw3 = sram_rd(ptd_off + 12u);
            if ((dw0 & 1u) == 0u || (dw3 & 0x80000000u) == 0u) continue;

            uint8_t dev_addr = static_cast<uint8_t>((dw1 >> 3) & 0x7Fu);
            int role = resolve_role(dev_addr);
            if (role == 1) kbd_int_armed = true;

            uint16_t pay_off = static_cast<uint16_t>((((dw2 >> 8) & 0xFFFFu) << 3) + 0x0400u);
            uint8_t dt = static_cast<uint8_t>((dw3 >> 25) & 1u);

            if (role == 1 && !kbd_reports.empty()) {
                auto rep = kbd_reports.front();
                kbd_reports.pop();
                sram_wr_bytes(pay_off, rep.data(), rep.size());
                sram_wr(ptd_off, dw0 & ~1u);
                sram_wr(ptd_off + 12u, (static_cast<uint32_t>(dt ^ 1u) << 25) | 8u);
                int_done |= mask;
            }
        }
    }

    uint16_t read_half(uint32_t usb_a) const {
        uint32_t byte_off = (usb_a & 0x1FFFFu) << 1;
        uint32_t reg_off = byte_off & ~3u;
        bool hi = (byte_off & 2u) != 0u;
        uint32_t val = 0;
        if (reg_off == 0x0020u) val = usbcmd;
        else if (reg_off == 0x0060u) val = configflag;
        else if (reg_off == 0x0064u) val = portsc1;
        else if (reg_off == 0x0140u) val = int_done;
        else if (reg_off == 0x0144u) val = int_skip;
        else if (reg_off == 0x0148u) val = int_last;
        else if (reg_off == 0x0150u) val = atl_done;
        else if (reg_off == 0x0154u) val = atl_skip;
        else if (reg_off == 0x0158u) val = atl_last;
        else if (reg_off == 0x0300u) val = hc_hw_mode;
        else if (reg_off == 0x0304u) val = hc_chip_id;
        else if (reg_off == 0x0308u) val = hc_scratch;
        else if (reg_off == 0x0334u) val = buf_stat;
        else if (reg_off == 0x033Cu) val = mem_reg;
        else if (reg_off == 0x0374u) val = port1_ctrl;
        else if (reg_off >= 0x0400u) val = sram_rd(reg_off);
        return hi ? static_cast<uint16_t>(val >> 16) : static_cast<uint16_t>(val & 0xFFFFu);
    }

    void write_half(uint32_t usb_a, uint16_t d) {
        uint32_t byte_off = (usb_a & 0x1FFFFu) << 1;
        uint32_t reg_off = byte_off & ~3u;
        bool hi = (byte_off & 2u) != 0u;
        uint32_t *dst = nullptr;
        if (reg_off == 0x0020u) dst = &usbcmd;
        else if (reg_off == 0x0060u) dst = &configflag;
        else if (reg_off == 0x0064u) dst = &portsc1;
        else if (reg_off == 0x0134u) dst = &iso_skip;
        else if (reg_off == 0x0144u) dst = &int_skip;
        else if (reg_off == 0x0148u) dst = &int_last;
        else if (reg_off == 0x0154u) dst = &atl_skip;
        else if (reg_off == 0x0158u) dst = &atl_last;
        else if (reg_off == 0x0300u) dst = &hc_hw_mode;
        else if (reg_off == 0x0308u) dst = &hc_scratch;
        else if (reg_off == 0x0334u) dst = &buf_stat;
        else if (reg_off == 0x033Cu) dst = &mem_reg;
        else if (reg_off == 0x0374u) dst = &port1_ctrl;
        else if (reg_off >= 0x0400u) dst = &sram[((reg_off - 0x0400u) >> 2) % sram.size()];

        if (reg_off == 0x030Cu && !hi && (d & 1u)) {
            usbcmd = 0;
            buf_stat = 0;
            atl_done = 0;
            int_done = 0;
            return;
        }
        if (dst) {
            if (hi) *dst = (*dst & 0x0000FFFFu) | (static_cast<uint32_t>(d) << 16);
            else    *dst = (*dst & 0xFFFF0000u) | static_cast<uint32_t>(d);
        }
        if (reg_off == 0x0020u && hi) usbcmd &= ~2u;
        if (reg_off == 0x0064u && hi) {
            portsc1 |= 0x00001801u;
            if ((portsc1 & (1u << 8)) == 0u)
                portsc1 |= (1u << 2);
        }
        if ((reg_off == 0x0154u || reg_off == 0x0334u) && hi)
            process_atl_ptd();
    }

    uint16_t step(uint8_t cs_n, uint8_t rd_n, uint8_t wr_n, uint32_t usb_a, uint16_t d_out, uint8_t d_oe) {
        if (!prev_wr_n && wr_n && !cs_n)
            write_half(usb_a, d_out);
        prev_wr_n = wr_n;

        uint16_t r = 0;
        if (!cs_n && !rd_n && !d_oe) {
            r = read_half(usb_a);
        } else if (!prev_rd_n && rd_n && !cs_n) {
            uint32_t byte_off = (usb_a & 0x1FFFFu) << 1;
            uint32_t reg_off = byte_off & ~3u;
            bool hi = (byte_off & 2u) != 0u;
            if (!hi && reg_off == 0x0140u) int_done = 0;
            if (!hi && reg_off == 0x0150u) atl_done = 0;
        }
        prev_rd_n = rd_n;
        return r;
    }
};

#endif // PANOMAC_ISP1760_KBD_MODEL_H
