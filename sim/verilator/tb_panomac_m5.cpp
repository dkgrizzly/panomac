// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM USB Hub + HID Keyboard & Mouse Verification (PanoMac M5)
// Boots unpatched 368CADFE Mac IIci ROM with packed Slot $9 .PanoUSB9 driver,
// models ISP1760BE + USB2513 3-port Hub + USB HID Boot Keyboard + Boot Mouse,
// verifies hub & HID enumeration, and injects mouse & keyboard reports over VBL
// checking Mac OS RawMouse, MBState, KeyMap, and KeyLast updates.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <queue>
#include <string>
#include <vector>

#include "Vpanomac_sim_top.h"
#include "verilated.h"

namespace {

constexpr size_t kLpddrWords = (32u * 1024u * 1024u) / 4u;
constexpr size_t kSpiBytes = 1024u * 1024u;
constexpr uint32_t kUartBitTicks = 217u; // 25 MHz / 115200 baud

struct SpiFlashModel {
    std::vector<uint8_t> mem;
    uint8_t prev_cs_n = 1;
    uint8_t prev_clk = 0;
    uint32_t bit_pos = 0;
    uint8_t cmd = 0;
    uint32_t addr = 0;
    uint8_t tx_byte = 0xFF;

    explicit SpiFlashModel(const char *path) : mem(kSpiBytes, 0xFF) {
        std::ifstream ifs(path, std::ios::binary);
        if (!ifs) {
            std::fprintf(stderr, "ERROR: cannot open SPI flash image %s\n", path);
            std::exit(2);
        }
        ifs.read(reinterpret_cast<char *>(mem.data()), static_cast<std::streamsize>(mem.size()));
    }

    uint8_t step(uint8_t cs_n, uint8_t sclk, uint8_t mosi) {
        if (cs_n) {
            prev_cs_n = 1;
            prev_clk = sclk;
            bit_pos = 0;
            cmd = 0;
            addr = 0;
            tx_byte = 0xFF;
            return 1;
        }
        if (prev_cs_n && !cs_n) {
            bit_pos = 0;
            cmd = 0;
            addr = 0;
            tx_byte = 0xFF;
        }
        if (!prev_clk && sclk) {
            if (bit_pos < 8) {
                cmd = static_cast<uint8_t>((cmd << 1) | (mosi & 1u));
            } else if (bit_pos < 32) {
                addr = ((addr << 1) | (mosi & 1u)) & 0x00FFFFFFu;
            }
            bit_pos++;
        } else if (prev_clk && !sclk) {
            if (bit_pos >= 32 && (bit_pos % 8u) == 0u && cmd == 0x03) {
                tx_byte = mem[addr % kSpiBytes];
                addr = (addr + 1u) & 0x00FFFFFFu;
            } else {
                tx_byte = static_cast<uint8_t>((tx_byte << 1) | 1u);
            }
        }
        prev_cs_n = cs_n;
        prev_clk = sclk;
        return (bit_pos >= 32 && cmd == 0x03) ? ((tx_byte >> 7) & 1u) : 1u;
    }
};

struct Isp1760UsbModel {
    uint32_t hc_hw_mode = 0;
    uint32_t hc_chip_id = 0x00011761u;
    uint32_t hc_scratch = 0;
    uint32_t usbcmd = 0;
    uint32_t configflag = 0;
    uint32_t portsc1 = 0x00001801u; // Root USB2513 hub connected (CCS=1)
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

    // USB bus simulation state (Dev 0=Hub, Port 1=Boot Keyboard, Port 2=Boot Mouse)
    uint8_t addr0_role = 0; // 0=hub, 1=kbd, 2=mouse
    uint8_t hub_addr = 0;
    uint8_t kbd_addr = 0;
    uint8_t mouse_addr = 0;
    uint16_t hub_port_stat[4] = {0, 0x0201u, 0x0001u, 0x0000u};
    uint16_t hub_port_chg[4] = {0, 0x0001u, 0x0001u, 0x0000u};
    bool kbd_set_proto_done = false;
    bool mouse_set_proto_done = false;
    bool kbd_int_armed = false;
    bool mouse_int_armed = false;
    std::vector<uint8_t> ctrl_data;
    std::queue<std::array<uint8_t, 8>> kbd_reports;
    std::queue<std::array<uint8_t, 4>> mouse_reports;

    Isp1760UsbModel() : sram(16384u, 0) {}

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
        if (dev_addr == mouse_addr) return 2;
        return -1;
    }

    void fill_descriptor(int role, uint16_t wValue, uint16_t wIndex) {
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

        static const uint8_t k_mouse_dev[18] = {
            18, 1, 0x10, 0x01, 0x00, 0x00, 0x00, 8, 0x6D, 0x04, 0x77, 0xC0, 0x00, 0x01, 0, 0, 0, 1
        };
        static const uint8_t k_mouse_cfg[34] = {
            9, 2, 34, 0, 1, 1, 0, 0xA0, 50,
            9, 4, 0, 0, 1, 0x03, 0x01, 0x02, 0,
            9, 0x21, 0x11, 0x01, 0, 1, 0x22, 52, 0,
            7, 5, 0x81, 3, 4, 0, 10
        };

        ctrl_data.clear();
        uint8_t dtype = static_cast<uint8_t>(wValue >> 8);
        if (dtype == 0x01u) {
            const uint8_t *p = (role == 0) ? k_hub_dev : (role == 1 ? k_kbd_dev : k_mouse_dev);
            ctrl_data.assign(p, p + 18);
        } else if (dtype == 0x02u) {
            const uint8_t *p = (role == 0) ? k_hub_cfg : (role == 1 ? k_kbd_cfg : k_mouse_cfg);
            size_t len = (role == 0) ? sizeof(k_hub_cfg) : 34u;
            ctrl_data.assign(p, p + len);
        } else if (dtype == 0x29u && role == 0) {
            ctrl_data.assign(k_hub_desc, k_hub_desc + sizeof(k_hub_desc));
        }
        (void)wIndex;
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

        if (!stall && token == 2u) { // SETUP
            uint8_t setup[8] = {0};
            sram_rd_bytes(pay_off, setup, 8);
            uint8_t bmReq = setup[0];
            uint8_t bReq = setup[1];
            uint16_t wVal = static_cast<uint16_t>(setup[2]) | (static_cast<uint16_t>(setup[3]) << 8);
            uint16_t wIdx = static_cast<uint16_t>(setup[4]) | (static_cast<uint16_t>(setup[5]) << 8);
            uint16_t wLen = static_cast<uint16_t>(setup[6]) | (static_cast<uint16_t>(setup[7]) << 8);

            ctrl_data.clear();
            if (bmReq == 0x80u && bReq == 0x06u) {
                fill_descriptor(role, wVal, wIdx);
            } else if (bmReq == 0xA0u && bReq == 0x06u && role == 0) {
                fill_descriptor(role, wVal, wIdx);
            } else if (bmReq == 0x00u && bReq == 0x05u) {
                uint8_t na = static_cast<uint8_t>(wVal & 0x7Fu);
                if (role == 0) hub_addr = na;
                else if (role == 1) kbd_addr = na;
                else if (role == 2) mouse_addr = na;
            } else if (bmReq == 0xA3u && bReq == 0x00u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                ctrl_data = {
                    static_cast<uint8_t>(hub_port_stat[wIdx] & 0xFFu),
                    static_cast<uint8_t>(hub_port_stat[wIdx] >> 8),
                    static_cast<uint8_t>(hub_port_chg[wIdx] & 0xFFu),
                    static_cast<uint8_t>(hub_port_chg[wIdx] >> 8)
                };
            } else if (bmReq == 0x23u && bReq == 0x03u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                if (wVal == 8u) hub_port_stat[wIdx] |= 0x01u; // PP + CCS
                if (wVal == 4u && (hub_port_stat[wIdx] & 0x01u)) {
                    hub_port_stat[wIdx] |= 0x02u; // PE
                    hub_port_chg[wIdx] |= 0x10u;  // C_PR
                    addr0_role = static_cast<uint8_t>(wIdx);
                }
            } else if (bmReq == 0x23u && bReq == 0x01u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                if (wVal == 16u) hub_port_chg[wIdx] &= ~0x01u;
                if (wVal == 20u) hub_port_chg[wIdx] &= ~0x10u;
            } else if (bmReq == 0x21u && bReq == 0x0Bu) {
                if (role == 1) kbd_set_proto_done = true;
                if (role == 2) mouse_set_proto_done = true;
            }
            if (ctrl_data.size() > wLen)
                ctrl_data.resize(wLen);
            xferred = 8u;
            dt = 1u;
        } else if (!stall && token == 1u) { // IN data or status
            uint16_t n = len;
            if (n > ctrl_data.size())
                n = static_cast<uint16_t>(ctrl_data.size());
            if (n > 0u) {
                sram_wr_bytes(pay_off, ctrl_data.data(), n);
                ctrl_data.erase(ctrl_data.begin(), ctrl_data.begin() + n);
            }
            xferred = n;
            dt ^= 1u;
        } else if (!stall && token == 0u) { // OUT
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
            if (role == 2) mouse_int_armed = true;

            uint16_t pay_off = static_cast<uint16_t>((((dw2 >> 8) & 0xFFFFu) << 3) + 0x0400u);
            uint8_t dt = static_cast<uint8_t>((dw3 >> 25) & 1u);

            if (role == 1 && !kbd_reports.empty()) {
                auto rep = kbd_reports.front();
                kbd_reports.pop();
                sram_wr_bytes(pay_off, rep.data(), rep.size());
                sram_wr(ptd_off, dw0 & ~1u);
                sram_wr(ptd_off + 12u, (static_cast<uint32_t>(dt ^ 1u) << 25) | 8u);
                int_done |= mask;
            } else if (role == 2 && !mouse_reports.empty()) {
                auto rep = mouse_reports.front();
                mouse_reports.pop();
                sram_wr_bytes(pay_off, rep.data(), rep.size());
                sram_wr(ptd_off, dw0 & ~1u);
                sram_wr(ptd_off + 12u, (static_cast<uint32_t>(dt ^ 1u) << 25) | 4u);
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
        if (reg_off == 0x0020u && hi) usbcmd &= ~2u; // self-clear HCRESET
        if (reg_off == 0x0064u && hi) {
            portsc1 |= 0x00001801u;
            if ((portsc1 & (1u << 8)) == 0u)
                portsc1 |= (1u << 2); // Root Hub Port Enable after PR clears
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

struct UartRx {
    enum State { IDLE, START_WAIT, DATA_BITS, STOP_BIT };
    State st = IDLE;
    uint32_t cnt = 0;
    uint8_t bit_idx = 0;
    uint8_t shift = 0;
    std::string log;

    void step(uint8_t txd) {
        switch (st) {
            case IDLE:
                if (txd == 0) {
                    st = START_WAIT;
                    cnt = kUartBitTicks + (kUartBitTicks / 2u);
                    bit_idx = 0;
                    shift = 0;
                }
                break;
            case START_WAIT:
                if (--cnt == 0) {
                    shift |= static_cast<uint8_t>((txd & 1u) << bit_idx);
                    bit_idx++;
                    cnt = kUartBitTicks;
                    st = DATA_BITS;
                }
                break;
            case DATA_BITS:
                if (--cnt == 0) {
                    shift |= static_cast<uint8_t>((txd & 1u) << bit_idx);
                    if (++bit_idx == 8) st = STOP_BIT;
                    cnt = kUartBitTicks;
                }
                break;
            case STOP_BIT:
                if (--cnt == 0) {
                    char ch = static_cast<char>(shift);
                    log.push_back(ch);
                    std::putchar(ch);
                    std::fflush(stdout);
                    st = IDLE;
                }
                break;
        }
    }
};

inline uint8_t read_u8_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    uint32_t w = ram[(byte_addr >> 2) % kLpddrWords];
    uint32_t shift = (3u - (byte_addr & 3u)) * 8u;
    return static_cast<uint8_t>((w >> shift) & 0xFFu);
}

inline uint16_t read_u16_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    uint32_t w = ram[(byte_addr >> 2) % kLpddrWords];
    return (byte_addr & 2u) ? static_cast<uint16_t>(w & 0xFFFFu)
                            : static_cast<uint16_t>(w >> 16);
}

inline uint32_t read_u32_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    if ((byte_addr & 2u) == 0u)
        return ram[(byte_addr >> 2) % kLpddrWords];
    return (static_cast<uint32_t>(read_u16_be(ram, byte_addr)) << 16) |
           static_cast<uint32_t>(read_u16_be(ram, byte_addr + 2u));
}

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash_m4.bin";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
    Isp1760UsbModel usb;
    UartRx uart;
    std::vector<uint32_t> lpddr(kLpddrWords, 0);

    bool mem_busy = false, mem_we = false, mem_burst = false;
    uint32_t mem_waddr = 0;
    uint32_t mem_wdata[4] = {0, 0, 0, 0};
    uint8_t mem_wstrb[4] = {0, 0, 0, 0};
    int wait_cycles = 0, burst_idx = 0;

    top.clk_25 = 0; top.pix_clk = 0; top.rst_n = 0;
    top.lpddr_init_done = 0; top.mem_rdata = 0; top.mem_rvalid = 0; top.mem_ready = 0;
    top.button = 0; top.uart_rxd = 1; top.spi_miso = 1;
    top.usb_irq = 1; top.uhub_hs_ind = 1; top.sim_usb_d_i = 0;
    top.sim_uhub_scl_i = 1; top.sim_uhub_sda_i = 1;
    top.eval();

    constexpr uint64_t kMaxCycles = 300000000ULL;
    uint32_t berr_count = 0, slot9_berr_count = 0;
    uint8_t prev_berr = 0;
    uint32_t last_pc = 0, last_scratch = 0;
    bool seen_boot_done = false, seen_rom_entry = false, seen_primary = false, seen_drvr_open = false, seen_scrn = false;

    // HID test state machine
    enum HidStage {
        STAGE_WAIT_ENUM = 0,
        STAGE_MOUSE_PRESS_SENT,
        STAGE_MOUSE_REL_SENT,
        STAGE_KEY_PRESS_SENT,
        STAGE_KEY_REL_SENT,
        STAGE_DONE
    } stage = STAGE_WAIT_ENUM;

    uint64_t stage_cyc = 0;
    int16_t m_x0 = 0, m_y0 = 0;
    bool passed = false;

    for (uint64_t cyc = 0; cyc < kMaxCycles; cyc++) {
        if (cyc == 10) top.rst_n = 1;
        top.lpddr_init_done = (cyc >= 25) ? 1 : 0;

        uint8_t next_rvalid = 0;
        uint32_t next_rdata = 0;
        uint8_t next_ready = top.lpddr_init_done ? 1 : 0;

        if (!mem_busy) {
            if (top.lpddr_init_done && top.mem_req && top.mem_ready) {
                mem_busy = true;
                mem_we = (top.mem_we != 0);
                mem_burst = (top.mem_burst != 0);
                mem_waddr = top.mem_addr;
                mem_wdata[0] = top.mem_wdata;
                mem_wdata[1] = top.mem_wdata1;
                mem_wdata[2] = top.mem_wdata2;
                mem_wdata[3] = top.mem_wdata3;
                mem_wstrb[0] = top.mem_wstrb;
                mem_wstrb[1] = top.mem_wstrb1;
                mem_wstrb[2] = top.mem_wstrb2;
                mem_wstrb[3] = top.mem_wstrb3;
                wait_cycles = (top.lpddr_rd_tap == 4u) ? 0 : (mem_we ? 1 : 2);
                burst_idx = 0;
                next_ready = 0;
            }
        } else {
            next_ready = 0;
            if (wait_cycles > 0) {
                wait_cycles--;
            } else if (mem_we) {
                uint32_t beats = mem_burst ? 4u : 1u;
                for (uint32_t b = 0; b < beats; b++) {
                    uint32_t widx = mem_burst ? ((mem_waddr & ~3u) | b) : mem_waddr;
                    uint32_t cur = lpddr[widx % kLpddrWords];
                    uint32_t nxt = cur;
                    if (mem_wstrb[b] & 0x1) nxt = (nxt & 0xFFFFFF00u) | (mem_wdata[b] & 0x000000FFu);
                    if (mem_wstrb[b] & 0x2) nxt = (nxt & 0xFFFF00FFu) | (mem_wdata[b] & 0x0000FF00u);
                    if (mem_wstrb[b] & 0x4) nxt = (nxt & 0xFF00FFFFu) | (mem_wdata[b] & 0x00FF0000u);
                    if (mem_wstrb[b] & 0x8) nxt = (nxt & 0x00FFFFFFu) | (mem_wdata[b] & 0xFF000000u);
                    lpddr[widx % kLpddrWords] = nxt;
                }
                mem_busy = false;
                next_ready = 1;
            } else {
                uint32_t ridx = mem_burst ? ((mem_waddr & ~3u) | ((mem_waddr + static_cast<uint32_t>(burst_idx)) & 3u)) : mem_waddr;
                uint32_t val = lpddr[ridx % kLpddrWords];
                if (top.lpddr_rd_tap < 2 || top.lpddr_rd_tap > 6)
                    val ^= 0xA5A5A5A5u;
                next_rvalid = 1;
                next_rdata = val;
                if (!mem_burst || burst_idx == 3) {
                    mem_busy = false;
                    next_ready = 1;
                } else {
                    burst_idx++;
                }
            }
        }

        top.clk_25 = 1;
        top.pix_clk = 1;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.sim_usb_d_i = usb.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.sim_uhub_scl_i = top.sim_uhub_scl_oe_n ? 1 : 0;
        top.sim_uhub_sda_i = top.sim_uhub_sda_oe_n ? 1 : 0;
        top.eval();
        uart.step(top.uart_txd);

        if ((cyc & 0x3FFu) == 0u)
            usb.tick_int_ptds();

        if (top.dbg_berr && !prev_berr) {
            berr_count++;
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xF9000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00900000u))
                slot9_berr_count++;
        }
        prev_berr = top.dbg_berr;

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[M5 cyc=%llu] SYS_SCRATCH=0x%08X (HC_SCRATCH=0x%08X) pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), last_scratch,
                        usb.hc_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D3931u) seen_primary = true;
            if (last_scratch == 0x504D394Fu) seen_drvr_open = true;
        }

        top.clk_25 = 0;
        top.pix_clk = 0;
        top.mem_rvalid = next_rvalid;
        top.mem_rdata = next_rdata;
        top.mem_ready = next_ready;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.sim_usb_d_i = usb.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.eval();

        if (top.dbg_cpu_fetch)
            last_pc = top.dbg_cpu_addr;

        if (!seen_boot_done && uart.log.find("ROM OK") != std::string::npos) {
            seen_boot_done = true;
            std::printf("[M5 cyc=%llu] Bootloader finished\n", static_cast<unsigned long long>(cyc));
            std::fflush(stdout);
        }
        if (seen_boot_done && !seen_rom_entry && top.dbg_cpu_fetch &&
            top.dbg_cpu_addr >= 0x40800000u && top.dbg_cpu_addr < 0x40880000u)
            seen_rom_entry = true;
        if (seen_rom_entry && top.dbg_cpu_fetch && top.dbg_cpu_addr == 0x40843DD4u) {
            std::fprintf(stderr, "FAIL: Sad Mac reached at cyc=%llu pc=0x%08X\n",
                         static_cast<unsigned long long>(cyc), last_pc);
            return 1;
        }

        if ((cyc & 0xFFFFu) == 0u && seen_rom_entry) {
            uint32_t scrn_base = read_u32_be(lpddr, 0x01000824u);
            uint16_t rom85 = read_u16_be(lpddr, 0x0100028Eu);
            if (!seen_scrn && (scrn_base == 0xFBB08000u || scrn_base == 0x00B08000u) && rom85 == 0x3FFFu) {
                seen_scrn = true;
                std::printf("[M5 cyc=%llu] ScrnBase=0x%08X berr=%u slot9_berr=%u\n",
                            static_cast<unsigned long long>(cyc), scrn_base, berr_count, slot9_berr_count);
                std::fflush(stdout);
            }

            if (seen_scrn && seen_primary && seen_drvr_open) {
                bool enum_ok = (usb.hub_addr != 0u) && (usb.kbd_addr != 0u) && (usb.mouse_addr != 0u) &&
                               usb.kbd_set_proto_done && usb.mouse_set_proto_done &&
                               usb.kbd_int_armed && usb.mouse_int_armed;

                int16_t rm_v = static_cast<int16_t>(read_u16_be(lpddr, 0x0100082Cu));
                int16_t rm_h = static_cast<int16_t>(read_u16_be(lpddr, 0x0100082Eu));
                uint8_t mb_state = read_u8_be(lpddr, 0x01000172u);
                uint8_t km0 = read_u8_be(lpddr, 0x01000174u);
                uint8_t km7 = read_u8_be(lpddr, 0x0100017Bu);
                uint16_t key_last = read_u16_be(lpddr, 0x01000184u);

                if (stage == STAGE_WAIT_ENUM && enum_ok) {
                    m_x0 = rm_h;
                    m_y0 = rm_v;
                    usb.mouse_reports.push({0x01u, 40u, 30u, 0x00u});
                    stage = STAGE_MOUSE_PRESS_SENT;
                    stage_cyc = cyc;
                    std::printf("[M5 cyc=%llu] USB enum OK (hub=%u kbd=%u mouse=%u), base mouse=(%d,%d)\n",
                                static_cast<unsigned long long>(cyc), usb.hub_addr, usb.kbd_addr, usb.mouse_addr, m_x0, m_y0);
                    std::fflush(stdout);
                } else if (stage == STAGE_MOUSE_PRESS_SENT) {
                    if (rm_h == m_x0 + 40 && rm_v == m_y0 + 30 && mb_state == 0x00u) {
                        std::printf("[M5 cyc=%llu] Mouse press OK: RawMouse=(%d,%d) MBState=0x%02X\n",
                                    static_cast<unsigned long long>(cyc), rm_h, rm_v, mb_state);
                        usb.mouse_reports.push({0x00u, 0u, 0u, 0x00u});
                        stage = STAGE_MOUSE_REL_SENT;
                        stage_cyc = cyc;
                    } else if (cyc - stage_cyc > 6000000ULL) {
                        std::fprintf(stderr, "FAIL: mouse press timeout rm=(%d,%d) mb=0x%02X\n", rm_h, rm_v, mb_state);
                        return 1;
                    }
                } else if (stage == STAGE_MOUSE_REL_SENT) {
                    if (mb_state == 0x80u) {
                        std::printf("[M5 cyc=%llu] Mouse release OK: MBState=0x%02X\n",
                                    static_cast<unsigned long long>(cyc), mb_state);
                        usb.kbd_reports.push({0x02u, 0x00u, 0x04u, 0, 0, 0, 0, 0}); // LShift + 'a'
                        stage = STAGE_KEY_PRESS_SENT;
                        stage_cyc = cyc;
                    } else if (cyc - stage_cyc > 6000000ULL) {
                        std::fprintf(stderr, "FAIL: mouse release timeout mb=0x%02X\n", mb_state);
                        return 1;
                    }
                } else if (stage == STAGE_KEY_PRESS_SENT) {
                    if ((km0 & 0x01u) && (km7 & 0x01u) && key_last == 0x0041u) {
                        std::printf("[M5 cyc=%llu] Key press OK: KeyMap[0]=0x%02X KeyMap[7]=0x%02X KeyLast=0x%04X\n",
                                    static_cast<unsigned long long>(cyc), km0, km7, key_last);
                        usb.kbd_reports.push({0, 0, 0, 0, 0, 0, 0, 0});
                        stage = STAGE_KEY_REL_SENT;
                        stage_cyc = cyc;
                    } else if (cyc - stage_cyc > 6000000ULL) {
                        std::fprintf(stderr, "FAIL: key press timeout km0=0x%02X km7=0x%02X KeyLast=0x%04X\n", km0, km7, key_last);
                        return 1;
                    }
                } else if (stage == STAGE_KEY_REL_SENT) {
                    if ((km0 & 0x01u) == 0u && (km7 & 0x01u) == 0u && key_last == 0x0000u) {
                        std::printf("[M5 cyc=%llu] Key release OK: KeyMap[0]=0x%02X KeyMap[7]=0x%02X KeyLast=0x%04X\n",
                                    static_cast<unsigned long long>(cyc), km0, km7, key_last);
                        stage = STAGE_DONE;
                        passed = (slot9_berr_count == 0u);
                        break;
                    } else if (cyc - stage_cyc > 6000000ULL) {
                        std::fprintf(stderr, "FAIL: key release timeout km0=0x%02X km7=0x%02X KeyLast=0x%04X\n",
                                     km0, km7, key_last);
                        return 1;
                    }
                }
            }
        }
    }

    if (!passed || uart.log.find("SLOT9 OK") == std::string::npos) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_m5 (stage=%d primary=%d drvrOpen=%d hub=%u kbd=%u mouse=%u slot9_berr=%u pc=0x%08X)\n",
                     static_cast<int>(stage), seen_primary ? 1 : 0, seen_drvr_open ? 1 : 0,
                     usb.hub_addr, usb.kbd_addr, usb.mouse_addr, slot9_berr_count, last_pc);
        return 1;
    }

    std::printf("PASS: tb_panomac_m5 (hub=%u kbd=%u mouse=%u RawMouse+MBState+KeyMap+KeyLast OK, slot9_berr=0)\n",
                usb.hub_addr, usb.kbd_addr, usb.mouse_addr);
    return 0;
}
