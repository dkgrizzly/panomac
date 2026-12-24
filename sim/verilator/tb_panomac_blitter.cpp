// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM NuBus Slot $C QuickDraw Blitter & Coherence Testbench
// Boots unpatched 368CADFE Macintosh IIci ROM with Slot $9 + $A + $C Decl ROMs,
// verifying SLOTC OK, PrimaryInit ('PMC1'), .PanoQD discovery, hardware OP_FILL +
// OP_EXPAND, CPU L1/WCB coherence ('PMCB'), and 0 unexpected BERRs.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

#include "Vpanomac_sim_top.h"
#include "verilated.h"
#include "isp1760_kbd_model.h"

namespace {

constexpr size_t kLpddrWords = (32u * 1024u * 1024u) / 4u;
constexpr size_t kSpiBytes = 4u * 1024u * 1024u;
constexpr uint32_t kUartBitTicks = 217u;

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
            } else if (bit_pos >= 8 && (bit_pos % 8u) == 0u && cmd == 0x9F) {
                static const uint8_t jedec[3] = {0xC2u, 0x20u, 0x16u};
                uint32_t idx = (bit_pos - 8u) >> 3;
                tx_byte = (idx < 3u) ? jedec[idx] : 0xFFu;
            } else {
                tx_byte = static_cast<uint8_t>((tx_byte << 1) | 1u);
            }
        }
        prev_cs_n = cs_n;
        prev_clk = sclk;
        return ((bit_pos >= 32 && cmd == 0x03) || (bit_pos >= 8 && cmd == 0x9F)) ? ((tx_byte >> 7) & 1u) : 1u;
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

} // namespace

int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash_blitter.bin";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
    Isp1760KbdModel isp;
    isp.set_key_r(true);
    UartRx uart;
    std::vector<uint32_t> lpddr(kLpddrWords, 0);

    bool mem_busy = false;
    bool mem_we = false;
    bool mem_burst = false;
    uint32_t mem_waddr = 0;
    uint32_t mem_wdata[4] = {0, 0, 0, 0};
    uint8_t mem_wstrb[4] = {0, 0, 0, 0};
    int wait_cycles = 0;
    int burst_idx = 0;

    top.clk_25 = 0;
    top.pix_clk = 0;
    top.rst_n = 0;
    top.lpddr_init_done = 0;
    top.mem_rdata = 0;
    top.mem_rvalid = 0;
    top.mem_ready = 0;
    top.button = 0;
    top.uart_rxd = 1;
    top.spi_miso = 1;
    top.usb_irq = 1;
    top.uhub_hs_ind = 1;
    top.sim_usb_d_i = 0;
    top.sim_uhub_scl_i = 1;
    top.sim_uhub_sda_i = 1;
    top.sim_eth_loopback = 1;
    top.eth_link = 1;
    top.sim_mdio_i = 1;
    top.eval();

    constexpr uint64_t kMaxCycles = 250000000ULL;
    uint32_t berr_count = 0;
    uint32_t slotC_berr_count = 0;
    uint8_t prev_berr = 0;

    bool seen_boot_done = false;
    bool seen_slotC_primary = false;
    bool seen_pmcb_ok = false;
    bool seen_fail = false;
    uint32_t last_pc = 0;
    uint32_t last_scratch = 0;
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
                uint32_t ridx = mem_burst ? ((mem_waddr & ~3u) | ((mem_waddr + static_cast<uint32_t>(burst_idx)) & 3u))
                                          : mem_waddr;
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
        top.sim_usb_d_i = isp.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.sim_uhub_scl_i = top.sim_uhub_scl_oe_n ? 1 : 0;
        top.sim_uhub_sda_i = top.sim_uhub_sda_oe_n ? 1 : 0;
        top.eval();
        uart.step(top.uart_txd);

        if (top.dbg_berr && !prev_berr) {
            berr_count++;
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xFC000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00C00000u))
                slotC_berr_count++;
        }
        prev_berr = top.dbg_berr;

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[BLT cyc=%llu] SYS_SCRATCH=0x%08X pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), last_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D4331u)
                seen_slotC_primary = true;
            if (last_scratch == 0x504D4342u)
                seen_pmcb_ok = true;
            if ((last_scratch & 0xFFFF0000u) == 0xBADC0000u)
                seen_fail = true;
        }

        top.clk_25 = 0;
        top.pix_clk = 0;
        top.mem_rvalid = next_rvalid;
        top.mem_rdata = next_rdata;
        top.mem_ready = next_ready;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.sim_usb_d_i = isp.step(top.usb_cs_n, top.usb_rd_n, top.usb_wr_n,
                                   top.usb_a, top.sim_usb_d_o, top.sim_usb_d_oe);
        top.eval();

        if (top.dbg_cpu_fetch)
            last_pc = top.dbg_cpu_addr;

        if (!seen_boot_done && uart.log.find("ROM OK") != std::string::npos) {
            seen_boot_done = true;
        }
        if (seen_boot_done && top.dbg_cpu_fetch && top.dbg_cpu_addr == 0x40843DD4u) {
            std::fprintf(stderr, "FAIL: Sad Mac reached at cyc=%llu pc=0x%08X\n",
                         static_cast<unsigned long long>(cyc), last_pc);
            return 1;
        }

        if ((cyc & 0xFFFFu) == 0u && seen_boot_done) {
            if (seen_pmcb_ok && seen_slotC_primary) {
                passed = (slotC_berr_count == 0u) &&
                         (uart.log.find("SLOT9 OK") != std::string::npos) &&
                         (uart.log.find("SLOTA OK") != std::string::npos) &&
                         (uart.log.find("SLOTC OK") != std::string::npos);
                break;
            }
            if (seen_fail)
                break;
        }
    }

    if (!passed) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_blitter (sC_init=%d pmcb=%d fail=%d scratch=0x%08X slotC_berr=%u pc=0x%08X)\n",
                     seen_slotC_primary ? 1 : 0, seen_pmcb_ok ? 1 : 0, seen_fail ? 1 : 0,
                     top.dbg_sys_scratch, slotC_berr_count, last_pc);
        return 1;
    }

    std::printf("PASS: tb_panomac_blitter (SLOTC OK, PrimaryC=PMC1, .PanoQD + Blitter Coherence=PMCB, slotC_berr=%u, berr=%u)\n",
                slotC_berr_count, berr_count);
    return 0;
}
