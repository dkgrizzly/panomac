// SPDX-License-Identifier: GPL-3.0-or-later
// PanoMac M10 Verilator On-Demand ROM Disk Testbench ('?' Prompt + 'R' Key Boot -> PM9R)

#include "Vpanomac_sim_top.h"
#include "verilated.h"
#include "isp1760_kbd_model.h"

#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kUartBitTicks = 217u;
constexpr uint32_t kLpddrWords = 8u * 1024u * 1024u;

struct SpiFlashModel {
    std::vector<uint8_t> mem;
    uint8_t prev_cs_n = 1, prev_clk = 0;
    enum State { ST_CMD, ST_A2, ST_A1, ST_A0, ST_DATA } st = ST_CMD;
    uint8_t cmd = 0, rx_shift = 0, tx_shift = 0;
    int rx_bits = 0, tx_bits = 0;
    uint32_t addr = 0;

    explicit SpiFlashModel(const char *path) : mem(4u * 1024u * 1024u, 0xFFu) {
        std::ifstream f(path, std::ios::binary);
        if (f) {
            f.read(reinterpret_cast<char *>(mem.data()), static_cast<std::streamsize>(mem.size()));
        }
    }

    uint8_t step(uint8_t cs_n, uint8_t clk, uint8_t mosi) {
        if (cs_n) {
            st = ST_CMD; rx_bits = 0; tx_bits = 0; tx_shift = 0xFFu;
            prev_cs_n = 1; prev_clk = clk;
            return 1u;
        }
        if (prev_cs_n) {
            st = ST_CMD; rx_bits = 0; tx_bits = 0; tx_shift = 0xFFu;
        }
        if (!prev_clk && clk) {
            rx_shift = static_cast<uint8_t>((rx_shift << 1) | (mosi & 1u));
            if (++rx_bits == 8) {
                uint8_t b = rx_shift;
                rx_bits = 0;
                if (st == ST_CMD) { cmd = b; addr = 0; st = (cmd == 0x03u) ? ST_A2 : ST_DATA; }
                else if (st == ST_A2) { addr = static_cast<uint32_t>(b) << 16; st = ST_A1; }
                else if (st == ST_A1) { addr |= static_cast<uint32_t>(b) << 8; st = ST_A0; }
                else if (st == ST_A0) { addr |= static_cast<uint32_t>(b); st = ST_DATA; }
            }
        } else if (prev_clk && !clk) {
            if (st == ST_DATA && cmd == 0x03u) {
                if (tx_bits == 0) { tx_shift = mem[addr % mem.size()]; addr++; tx_bits = 8; }
                else tx_shift <<= 1;
                tx_bits--;
            } else if (st == ST_DATA && cmd == 0x9Fu) {
                if (tx_bits == 0) {
                    static const uint8_t jedec[3] = {0xC2u, 0x20u, 0x16u};
                    tx_shift = (addr < 3u) ? jedec[addr++] : 0xFFu;
                    tx_bits = 8;
                } else tx_shift <<= 1;
                tx_bits--;
            } else {
                tx_shift = 0xFFu;
            }
        }
        prev_cs_n = cs_n;
        prev_clk = clk;
        return static_cast<uint8_t>((tx_shift >> 7) & 1u);
    }
};

struct UartRx {
    enum State { IDLE, START_WAIT, DATA_BITS, STOP_BIT };
    State st = IDLE;
    uint32_t cnt = 0;
    uint8_t bit_idx = 0, shift = 0;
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

inline uint32_t read_u32_be(const std::vector<uint32_t> &ram, uint32_t byte_addr) {
    return ram[(byte_addr >> 2) % kLpddrWords];
}

// Checks whether the centered 176x24 prompt box (x=232..407, y=272..295 @ 640x480)
// across 1/2/4/8 bpp has its 1px black border, white interior margins, and glyph pixels.
bool check_prompt_box_rendered(const std::vector<uint32_t> &ram) {
    for (uint32_t dshift = 0u; dshift < 4u; dshift++) {
        uint32_t rb = 80u << dshift;
        uint32_t x0 = 32u << dshift; // x=256 (32-bit word aligned at every depth)
        uint32_t x1 = 48u << dshift; // x=384
        bool ok = true;
        for (uint32_t a = 272u * rb + x0; a < 272u * rb + x1; a += 4u) {
            if (read_u32_be(ram, a) != 0xFFFFFFFFu) { ok = false; break; }
        }
        if (!ok) continue;
        for (uint32_t a = 295u * rb + x0; a < 295u * rb + x1; a += 4u) {
            if (read_u32_be(ram, a) != 0xFFFFFFFFu) { ok = false; break; }
        }
        if (!ok) continue;
        for (uint32_t a = 274u * rb + x0; a < 274u * rb + x1; a += 4u) {
            if (read_u32_be(ram, a) != 0x00000000u) { ok = false; break; }
        }
        if (!ok) continue;
        uint32_t text_or = 0u;
        for (uint32_t a = 284u * rb + (36u << dshift); a < 284u * rb + (44u << dshift); a += 4u)
            text_or |= read_u32_be(ram, a);
        if (text_or != 0u)
            return true;
    }
    return false;
}

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash_romdisk.bin";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
    Isp1760KbdModel usb;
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
    uint32_t last_pc = 0, last_scratch = 0, bad_scratch = 0;
    int bad_delay = -1;
    bool seen_boot_done = false, seen_rom_entry = false, seen_pm9o = false;
    bool seen_prompt = false, sent_r_key = false, passed = false;
    uint64_t next_diag_cyc = 0;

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

        top.clk_25 = 1; top.pix_clk = 1;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.sim_usb_d_i = usb.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.sim_uhub_scl_i = top.sim_uhub_scl_oe_n ? 1 : 0;
        top.sim_uhub_sda_i = top.sim_uhub_sda_oe_n ? 1 : 0;
        top.eval();
        uart.step(top.uart_txd);

        if ((cyc & 0x3FFu) == 0u)
            usb.tick_int_ptds();

        if (seen_pm9o && !seen_prompt && (cyc & 0xFFFFu) == 0u) {
            if (next_diag_cyc == 0)
                next_diag_cyc = cyc + 15000000ULL;
            if (cyc >= next_diag_cyc) {
                next_diag_cyc = cyc + 15000000ULL;
                std::printf("[RD diag cyc=%llu] pc=0x%08X vcb=0x%08X ticks=0x%08X scrn=0x%08X v1=0x%08X.%08X v8=0x%08X\n",
                            static_cast<unsigned long long>(cyc), last_pc,
                            read_u32_be(lpddr, 0x01000358u),
                            read_u32_be(lpddr, 0x0100016Au),
                            read_u32_be(lpddr, 0x01000824u),
                            read_u32_be(lpddr, 224u * 80u + 36u),
                            read_u32_be(lpddr, 224u * 80u + 40u),
                            read_u32_be(lpddr, 224u * 640u + 304u));
                std::fflush(stdout);
            }
            if (check_prompt_box_rendered(lpddr)) {
                seen_prompt = true;
                std::printf("[RD cyc=%llu] Detected 'Press R for ROM Disk' prompt on '?' screen\n",
                            static_cast<unsigned long long>(cyc));
                std::fflush(stdout);
                if (!sent_r_key && usb.kbd_int_armed) {
                    usb.push_key_report(0x15u); // Press 'R'
                    usb.push_key_report(0x00u); // Release
                    sent_r_key = true;
                    std::printf("[RD cyc=%llu] Injected USB HID 'R' keypress\n",
                                static_cast<unsigned long long>(cyc));
                    std::fflush(stdout);
                }
            }
        } else if (seen_prompt && !sent_r_key && usb.kbd_int_armed) {
            usb.push_key_report(0x15u);
            usb.push_key_report(0x00u);
            sent_r_key = true;
        }

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[RD cyc=%llu] SYS_SCRATCH=0x%08X pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), last_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D394Fu) seen_pm9o = true;
            if ((last_scratch & 0xFFF00000u) == 0xBAD00000u) {
                bad_scratch = last_scratch;
                if (bad_delay < 0) bad_delay = 16;
            }
            if (last_scratch == 0x504D3952u) {
                passed = seen_pm9o && seen_prompt && sent_r_key;
                break;
            }
        }
        if (bad_delay > 0) {
            bad_delay--;
        } else if (bad_delay == 0) {
            std::fprintf(stderr, "FAIL: ROMDISK test signaled 0x%08X\n", bad_scratch);
            return 1;
        }

        top.clk_25 = 0; top.pix_clk = 0;
        top.mem_rvalid = next_rvalid; top.mem_rdata = next_rdata; top.mem_ready = next_ready;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.sim_usb_d_i = usb.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.eval();

        if (top.dbg_cpu_fetch) last_pc = top.dbg_cpu_addr;
        if (!seen_boot_done && uart.log.find("ROM OK") != std::string::npos) {
            seen_boot_done = true;
        }
        if (seen_boot_done && !seen_rom_entry && top.dbg_cpu_fetch &&
            top.dbg_cpu_addr >= 0x40800000u && top.dbg_cpu_addr < 0x40880000u)
            seen_rom_entry = true;
        if (seen_rom_entry && top.dbg_cpu_fetch && top.dbg_cpu_addr == 0x40843DD4u) {
            std::fprintf(stderr, "FAIL: Sad Mac reached at cyc=%llu pc=0x%08X\n",
                         static_cast<unsigned long long>(cyc), last_pc);
            return 1;
        }
    }

    if (!passed || uart.log.find("SLOT9 OK") == std::string::npos ||
        uart.log.find("ROMDISK OK") == std::string::npos) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_romdisk (pm9o=%d prompt=%d sent_r=%d scratch=0x%08X pc=0x%08X)\n",
                     seen_pm9o ? 1 : 0, seen_prompt ? 1 : 0, sent_r_key ? 1 : 0,
                     last_scratch, last_pc);
        return 1;
    }

    std::printf("PASS: tb_panomac_romdisk (ROMDISK OK, SLOT9 OK, '?' prompt rendered, 'R' boot -> PM9R)\n");
    return 0;
}
