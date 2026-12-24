// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM Bootable USB BOT + CBI UFI Floppy + _SCSIDispatch Verification (PanoMac M6)
// Boots unpatched 368CADFE Mac IIci ROM from a USB BOT Apple Partition Map disk image,
// alongside a USB CBI UFI 1.44 MB floppy image and USB HID keyboard on a simulated USB2513 hub.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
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
            prev_cs_n = 1; prev_clk = sclk; bit_pos = 0; cmd = 0; addr = 0; tx_byte = 0xFF;
            return 1;
        }
        if (prev_cs_n && !cs_n) {
            bit_pos = 0; cmd = 0; addr = 0; tx_byte = 0xFF;
        }
        if (!prev_clk && sclk) {
            if (bit_pos < 8) cmd = static_cast<uint8_t>((cmd << 1) | (mosi & 1u));
            else if (bit_pos < 32) addr = ((addr << 1) | (mosi & 1u)) & 0x00FFFFFFu;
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

struct Isp1760StorageModel {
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

    // Roles: 0=Hub, 1=Port1 BOT HD, 2=Port2 CBI UFI Floppy, 3=Port3 HID Keyboard
    uint8_t addr0_role = 0;
    uint8_t hub_addr = 0;
    uint8_t hd_addr = 0;
    uint8_t ufi_addr = 0;
    uint8_t kbd_addr = 0;
    uint16_t hub_port_stat[4] = {0, 0x0401u, 0x0001u, 0x0201u}; // HS BOT HD, FS UFI, LS KBD
    uint16_t hub_port_chg[4]  = {0, 0x0001u, 0x0001u, 0x0001u};

    std::vector<uint8_t> hd_img;
    std::vector<uint8_t> fl_img;

    std::vector<uint8_t> ctrl_in;
    std::vector<uint8_t> ctrl_out;
    bool expect_ctrl_adsc = false;
    int ctrl_role = -1;

    struct BulkState {
        std::vector<uint8_t> in_buf;
        std::vector<uint8_t> out_buf;
        bool expecting_write_data = false;
        bool is_bot = true;
        uint32_t write_lba = 0;
        uint32_t write_bytes = 0;
        uint32_t cbw_tag = 0;
        bool append_csw = false;
    };
    BulkState bot_st;
    BulkState ufi_st;

    Isp1760StorageModel(const char *hd_path, const char *fl_path) : sram(16384u, 0) {
        bot_st.is_bot = true;
        ufi_st.is_bot = false;
        load_img(hd_path, hd_img);
        load_img(fl_path, fl_img);
    }

    static void load_img(const char *path, std::vector<uint8_t> &dst) {
        std::ifstream ifs(path, std::ios::binary | std::ios::ate);
        if (!ifs) {
            std::fprintf(stderr, "ERROR: cannot open disk image %s\n", path);
            std::exit(2);
        }
        auto sz = ifs.tellg();
        ifs.seekg(0);
        dst.resize(static_cast<size_t>(sz));
        ifs.read(reinterpret_cast<char *>(dst.data()), sz);
    }

    uint32_t sram_rd(uint32_t reg_off) const {
        return (reg_off < 0x0400u) ? 0u : sram[((reg_off - 0x0400u) >> 2) % sram.size()];
    }

    void sram_wr(uint32_t reg_off, uint32_t v) {
        if (reg_off >= 0x0400u)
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
        if (dev_addr == hd_addr) return 1;
        if (dev_addr == ufi_addr) return 2;
        if (dev_addr == kbd_addr) return 3;
        return -1;
    }

    void fill_descriptor(int role, uint16_t wValue) {
        static const uint8_t k_hub_dev[18] = {18,1,0,2,9,0,1,64,0x24,0x04,0x13,0x25,0,1,0,0,0,1};
        static const uint8_t k_hub_cfg[25] = {9,2,25,0,1,1,0,0xE0,1, 9,4,0,0,1,9,0,0,0, 7,5,0x81,3,1,0,12};
        static const uint8_t k_hub_dsc[9]  = {9,0x29,3,0,0,5,0,0,0xFF};

        static const uint8_t k_hd_dev[18]  = {18,1,0,2,0,0,0,64,0xFE,0xCA,0x01,0x06,0,1,0,0,0,1};
        static const uint8_t k_hd_cfg[32]  = {
            9,2,32,0,1,1,0,0x80,50,
            9,4,0,0,2,0x08,0x06,0x50,0,
            7,5,0x81,2,0x00,0x02,0,
            7,5,0x02,2,0x00,0x02,0
        };

        static const uint8_t k_ufi_dev[18] = {18,1,0x10,0x01,0,0,0,8,0xFE,0xCA,0x02,0x06,0,1,0,0,0,1};
        static const uint8_t k_ufi_cfg[32] = {
            9,2,32,0,1,1,0,0x80,50,
            9,4,0,0,2,0x08,0x04,0x01,0,
            7,5,0x81,2,64,0,0,
            7,5,0x02,2,64,0,0
        };

        static const uint8_t k_kbd_dev[18] = {18,1,0x10,0x01,0,0,0,8,0x6D,0x04,0x1C,0xC3,0,1,0,0,0,1};
        static const uint8_t k_kbd_cfg[34] = {
            9,2,34,0,1,1,0,0xA0,50,
            9,4,0,0,1,0x03,0x01,0x01,0,
            9,0x21,0x11,0x01,0,1,0x22,63,0,
            7,5,0x81,3,8,0,10
        };

        ctrl_in.clear();
        uint8_t dtype = static_cast<uint8_t>(wValue >> 8);
        if (dtype == 0x01u) {
            const uint8_t *p = (role == 0) ? k_hub_dev : (role == 1 ? k_hd_dev : (role == 2 ? k_ufi_dev : k_kbd_dev));
            ctrl_in.assign(p, p + 18);
        } else if (dtype == 0x02u) {
            if (role == 0) ctrl_in.assign(k_hub_cfg, k_hub_cfg + sizeof(k_hub_cfg));
            else if (role == 1) ctrl_in.assign(k_hd_cfg, k_hd_cfg + sizeof(k_hd_cfg));
            else if (role == 2) ctrl_in.assign(k_ufi_cfg, k_ufi_cfg + sizeof(k_ufi_cfg));
            else ctrl_in.assign(k_kbd_cfg, k_kbd_cfg + sizeof(k_kbd_cfg));
        } else if (dtype == 0x29u && role == 0) {
            ctrl_in.assign(k_hub_dsc, k_hub_dsc + sizeof(k_hub_dsc));
        }
    }

    static uint32_t be32(const uint8_t *p) {
        return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
               (static_cast<uint32_t>(p[2]) << 8) | p[3];
    }

    void handle_scsi_cdb(int role, const uint8_t *cdb) {
        std::vector<uint8_t> &img = (role == 1) ? hd_img : fl_img;
        BulkState &bs = (role == 1) ? bot_st : ufi_st;
        bs.in_buf.clear();
        bs.expecting_write_data = false;

        uint8_t op = cdb[0];
        if (op == 0x12u) { // INQUIRY
            bs.in_buf.assign(36u, 0);
            bs.in_buf[0] = 0x00u;
            bs.in_buf[1] = (role == 2) ? 0x80u : 0x00u;
            bs.in_buf[2] = 0x02u;
            bs.in_buf[4] = 31u;
            const char *vend = "PANOMAC ";
            const char *prod = (role == 1) ? "USB BOT HD      " : "USB UFI FLOPPY  ";
            std::memcpy(&bs.in_buf[8], vend, 8);
            std::memcpy(&bs.in_buf[16], prod, 16);
        } else if (op == 0x00u) { // TEST UNIT READY
            // Ready
        } else if (op == 0x03u) { // REQUEST SENSE
            bs.in_buf.assign(18u, 0);
            bs.in_buf[0] = 0x70u;
        } else if (op == 0x25u) { // READ CAPACITY(10)
            uint32_t last_lba = static_cast<uint32_t>((img.size() / 512u) - 1u);
            bs.in_buf = {
                static_cast<uint8_t>(last_lba >> 24), static_cast<uint8_t>(last_lba >> 16),
                static_cast<uint8_t>(last_lba >> 8),  static_cast<uint8_t>(last_lba),
                0x00u, 0x00u, 0x02u, 0x00u
            };
        } else if (op == 0x23u) { // READ FORMAT CAPACITIES
            uint32_t blks = static_cast<uint32_t>(img.size() / 512u);
            bs.in_buf = {
                0, 0, 0, 8,
                static_cast<uint8_t>(blks >> 24), static_cast<uint8_t>(blks >> 16),
                static_cast<uint8_t>(blks >> 8),  static_cast<uint8_t>(blks),
                0x02u, 0x00u, 0x02u, 0x00u
            };
        } else if (op == 0x28u) { // READ(10)
            uint32_t lba = be32(cdb + 2);
            uint32_t cnt = (static_cast<uint32_t>(cdb[7]) << 8) | cdb[8];
            size_t off = static_cast<size_t>(lba) * 512u;
            size_t len = static_cast<size_t>(cnt) * 512u;
            if (off + len <= img.size())
                bs.in_buf.assign(img.begin() + off, img.begin() + off + len);
        } else if (op == 0x2Au) { // WRITE(10)
            uint32_t lba = be32(cdb + 2);
            uint32_t cnt = (static_cast<uint32_t>(cdb[7]) << 8) | cdb[8];
            bs.expecting_write_data = true;
            bs.write_lba = lba;
            bs.write_bytes = cnt * 512u;
            bs.out_buf.clear();
        }
    }

    void push_bot_csw(uint32_t tag, uint8_t status) {
        bot_st.in_buf.push_back(0x55u);
        bot_st.in_buf.push_back(0x53u);
        bot_st.in_buf.push_back(0x42u);
        bot_st.in_buf.push_back(0x53u);
        bot_st.in_buf.push_back(static_cast<uint8_t>(tag & 0xFFu));
        bot_st.in_buf.push_back(static_cast<uint8_t>((tag >> 8) & 0xFFu));
        bot_st.in_buf.push_back(static_cast<uint8_t>((tag >> 16) & 0xFFu));
        bot_st.in_buf.push_back(static_cast<uint8_t>((tag >> 24) & 0xFFu));
        for (int i = 0; i < 4; i++) bot_st.in_buf.push_back(0u);
        bot_st.in_buf.push_back(status);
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
        uint8_t ep_type = static_cast<uint8_t>((dw1 >> 12) & 3u);
        uint16_t pay_off = static_cast<uint16_t>((((dw2 >> 8) & 0xFFFFu) << 3) + 0x0400u);
        uint8_t dt = static_cast<uint8_t>((dw3 >> 25) & 1u);

        int role = resolve_role(dev_addr);
        uint32_t xferred = 0;
        bool stall = (role < 0);

        if (!stall && ep_type == 0u) { // CTRL
            if (token == 2u) {
                uint8_t setup[8] = {0};
                sram_rd_bytes(pay_off, setup, 8);
                uint8_t bmReq = setup[0], bReq = setup[1];
                uint16_t wVal = static_cast<uint16_t>(setup[2]) | (static_cast<uint16_t>(setup[3]) << 8);
                uint16_t wIdx = static_cast<uint16_t>(setup[4]) | (static_cast<uint16_t>(setup[5]) << 8);
                uint16_t wLen = static_cast<uint16_t>(setup[6]) | (static_cast<uint16_t>(setup[7]) << 8);

                ctrl_in.clear();
                ctrl_out.clear();
                expect_ctrl_adsc = false;
                ctrl_role = role;
                if ((bmReq == 0x80u || bmReq == 0xA0u) && bReq == 0x06u) {
                    fill_descriptor(role, wVal);
                } else if (bmReq == 0x00u && bReq == 0x05u) {
                    uint8_t na = static_cast<uint8_t>(wVal & 0x7Fu);
                    if (role == 0) hub_addr = na;
                    else if (role == 1) hd_addr = na;
                    else if (role == 2) ufi_addr = na;
                    else if (role == 3) kbd_addr = na;
                } else if (bmReq == 0xA3u && bReq == 0x00u && role == 0 && wIdx >= 1u && wIdx <= 3u) {
                    ctrl_in = {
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
                } else if (bmReq == 0x21u && bReq == 0x00u && role == 2) {
                    expect_ctrl_adsc = true;
                }
                if (ctrl_in.size() > wLen) ctrl_in.resize(wLen);
                xferred = 8u;
                dt = 1u;
            } else if (token == 1u) {
                uint16_t n = std::min<uint16_t>(len, static_cast<uint16_t>(ctrl_in.size()));
                if (n > 0u) {
                    sram_wr_bytes(pay_off, ctrl_in.data(), n);
                    ctrl_in.erase(ctrl_in.begin(), ctrl_in.begin() + n);
                }
                xferred = n;
                dt ^= 1u;
            } else if (token == 0u) {
                if (expect_ctrl_adsc && len > 0u) {
                    size_t base = ctrl_out.size();
                    ctrl_out.resize(base + len);
                    sram_rd_bytes(pay_off, ctrl_out.data() + base, len);
                    if (ctrl_out.size() >= 12u) {
                        handle_scsi_cdb(ctrl_role, ctrl_out.data());
                        expect_ctrl_adsc = false;
                    }
                }
                xferred = len;
                dt ^= 1u;
            }
        } else if (!stall && ep_type == 2u && (role == 1 || role == 2)) { // BULK
            BulkState &bs = (role == 1) ? bot_st : ufi_st;
            std::vector<uint8_t> &img = (role == 1) ? hd_img : fl_img;
            if (token == 0u) { // OUT
                std::vector<uint8_t> tmp(len);
                if (len > 0u) sram_rd_bytes(pay_off, tmp.data(), len);
                if (role == 1 && !bs.expecting_write_data && len == 31u &&
                    tmp[0] == 0x55u && tmp[1] == 0x53u && tmp[2] == 0x42u && tmp[3] == 0x43u) {
                    bs.cbw_tag = static_cast<uint32_t>(tmp[4]) | (static_cast<uint32_t>(tmp[5]) << 8) |
                                 (static_cast<uint32_t>(tmp[6]) << 16) | (static_cast<uint32_t>(tmp[7]) << 24);
                    handle_scsi_cdb(1, &tmp[15]);
                    if (!bs.expecting_write_data && bs.in_buf.empty())
                        push_bot_csw(bs.cbw_tag, 0u);
                    else if (!bs.expecting_write_data)
                        bs.append_csw = true;
                } else if (bs.expecting_write_data) {
                    bs.out_buf.insert(bs.out_buf.end(), tmp.begin(), tmp.end());
                    if (bs.out_buf.size() >= bs.write_bytes) {
                        size_t off = static_cast<size_t>(bs.write_lba) * 512u;
                        if (off + bs.write_bytes <= img.size())
                            std::memcpy(img.data() + off, bs.out_buf.data(), bs.write_bytes);
                        bs.expecting_write_data = false;
                        bs.out_buf.clear();
                        if (bs.is_bot) push_bot_csw(bs.cbw_tag, 0u);
                    }
                }
                xferred = len;
                dt ^= 1u;
            } else if (token == 1u) { // IN
                if (role == 1 && bs.append_csw && bs.in_buf.empty()) {
                    bs.append_csw = false;
                    push_bot_csw(bs.cbw_tag, 0u);
                }
                uint16_t n = std::min<uint16_t>(len, static_cast<uint16_t>(bs.in_buf.size()));
                if (n > 0u) {
                    sram_wr_bytes(pay_off, bs.in_buf.data(), n);
                    bs.in_buf.erase(bs.in_buf.begin(), bs.in_buf.begin() + n);
                }
                if (role == 1 && bs.append_csw && bs.in_buf.empty()) {
                    bs.append_csw = false;
                    push_bot_csw(bs.cbw_tag, 0u);
                }
                xferred = n;
                dt ^= 1u;
            }
        }

        sram_wr(0x0C00u, dw0 & ~1u);
        uint32_t next_dw3 = (static_cast<uint32_t>(dt) << 25) | (xferred & 0x7FFFu);
        if (stall) next_dw3 |= (1u << 30);
        sram_wr(0x0C0Cu, next_dw3);
        atl_done |= 1u;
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
            usbcmd = 0; buf_stat = 0; atl_done = 0; int_done = 0;
            return;
        }
        if (dst) {
            if (hi) *dst = (*dst & 0x0000FFFFu) | (static_cast<uint32_t>(d) << 16);
            else    *dst = (*dst & 0xFFFF0000u) | static_cast<uint32_t>(d);
        }
        if (reg_off == 0x0020u && hi) usbcmd &= ~2u;
        if (reg_off == 0x0064u && hi) {
            portsc1 |= 0x00001801u;
            if ((portsc1 & (1u << 8)) == 0u) portsc1 |= (1u << 2);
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
                if (txd == 0) { st = START_WAIT; cnt = kUartBitTicks + (kUartBitTicks / 2u); bit_idx = 0; shift = 0; }
                break;
            case START_WAIT:
                if (--cnt == 0) { shift |= static_cast<uint8_t>((txd & 1u) << bit_idx); bit_idx++; cnt = kUartBitTicks; st = DATA_BITS; }
                break;
            case DATA_BITS:
                if (--cnt == 0) { shift |= static_cast<uint8_t>((txd & 1u) << bit_idx); if (++bit_idx == 8) st = STOP_BIT; cnt = kUartBitTicks; }
                break;
            case STOP_BIT:
                if (--cnt == 0) { char ch = static_cast<char>(shift); log.push_back(ch); std::putchar(ch); std::fflush(stdout); st = IDLE; }
                break;
        }
    }
};

inline uint16_t read_u16_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    uint32_t w = ram[(byte_addr >> 2) % kLpddrWords];
    return (byte_addr & 2u) ? static_cast<uint16_t>(w & 0xFFFFu) : static_cast<uint16_t>(w >> 16);
}

inline uint32_t read_u32_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    if ((byte_addr & 2u) == 0u) return ram[(byte_addr >> 2) % kLpddrWords];
    return (static_cast<uint32_t>(read_u16_be(ram, byte_addr)) << 16) |
           static_cast<uint32_t>(read_u16_be(ram, byte_addr + 2u));
}

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash_m4.bin";
    const char *hd_path    = (argc > 2) ? argv[2] : "build/m6_usb_hd.img";
    const char *fl_path    = (argc > 3) ? argv[3] : "build/m6_usb_floppy.img";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
    Isp1760StorageModel usb(hd_path, fl_path);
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

    constexpr uint64_t kMaxCycles = 350000000ULL;
    uint32_t berr_count = 0, slot9_berr_count = 0;
    uint8_t prev_berr = 0;
    uint32_t last_pc = 0, last_scratch = 0, bad_scratch = 0;
    int bad_delay = -1;
    bool seen_boot_done = false, seen_rom_entry = false, seen_primary = false, seen_drvr_open = false, seen_scrn = false, passed = false;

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
                if (top.lpddr_rd_tap < 2 || top.lpddr_rd_tap > 6) val ^= 0xA5A5A5A5u;
                next_rvalid = 1;
                next_rdata = val;
                if (!mem_burst || burst_idx == 3) { mem_busy = false; next_ready = 1; }
                else burst_idx++;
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

        if (top.dbg_berr && !prev_berr) {
            berr_count++;
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xF9000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00900000u))
                slot9_berr_count++;
        }
        prev_berr = top.dbg_berr;

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[M6 cyc=%llu] SYS_SCRATCH=0x%08X (HC_SCRATCH=0x%08X) pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), last_scratch,
                        usb.hc_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D3931u) seen_primary = true;
            if (last_scratch == 0x504D394Fu) seen_drvr_open = true;
            if ((last_scratch & 0xFFF00000u) == 0xBAD00000u) {
                bad_scratch = last_scratch;
                if (bad_delay < 0) bad_delay = 16;
            }
            if (last_scratch == 0x504D364Fu) {
                passed = seen_primary && seen_drvr_open && (slot9_berr_count == 0u) &&
                         (usb.hub_addr != 0u) && (usb.hd_addr != 0u) && (usb.ufi_addr != 0u);
                break;
            }
        }
        if (bad_delay > 0) {
            bad_delay--;
        } else if (bad_delay == 0) {
            std::fprintf(stderr, "FAIL: M6 firmware signaled 0x%08X\n", bad_scratch);
            return 1;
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

        if (top.dbg_cpu_fetch) last_pc = top.dbg_cpu_addr;
        if (!seen_boot_done && uart.log.find("ROM OK") != std::string::npos) {
            seen_boot_done = true;
            std::printf("[M6 cyc=%llu] Bootloader finished\n", static_cast<unsigned long long>(cyc));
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
        if ((cyc & 0xFFFFFu) == 0u && seen_rom_entry && !seen_scrn) {
            uint32_t scrn_base = read_u32_be(lpddr, 0x01000824u);
            uint16_t rom85 = read_u16_be(lpddr, 0x0100028Eu);
            if ((scrn_base == 0xFBB08000u || scrn_base == 0x00B08000u) && rom85 == 0x3FFFu) {
                seen_scrn = true;
                std::printf("[M6 cyc=%llu] ScrnBase=0x%08X berr=%u slot9_berr=%u\n",
                            static_cast<unsigned long long>(cyc), scrn_base, berr_count, slot9_berr_count);
                std::fflush(stdout);
            }
        }
    }

    if (!passed || uart.log.find("SLOT9 OK") == std::string::npos) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_m6 (primary=%d drvrOpen=%d hub=%u hd=%u ufi=%u kbd=%u scratch=0x%08X slot9_berr=%u pc=0x%08X)\n",
                     seen_primary ? 1 : 0, seen_drvr_open ? 1 : 0,
                     usb.hub_addr, usb.hd_addr, usb.ufi_addr, usb.kbd_addr,
                     last_scratch, slot9_berr_count, last_pc);
        return 1;
    }

    std::printf("PASS: tb_panomac_m6 (hub=%u hd=%u ufi=%u kbd=%u 32b/24b BOT+UFI+SCSI OK, PM6O, slot9_berr=0)\n",
                usb.hub_addr, usb.hd_addr, usb.ufi_addr, usb.kbd_addr);
    return 0;
}
