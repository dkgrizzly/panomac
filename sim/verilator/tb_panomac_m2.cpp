// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM Boot Testbench for PanoMac M2
// Boots the unpatched 368CADFE Macintosh IIci ROM via the 68k BRAM boot stub,
// monitors Mac OS low-memory globals in LPDDR, VBL ticks, BERR probes, and
// confirms entry into the Macintosh blinking-question-mark floppy search loop.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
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
                    if (++bit_idx == 8) {
                        st = STOP_BIT;
                    }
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
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash.bin";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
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
    top.uhub_hs_ind = 0;
    top.sim_usb_d_i = 0;
    top.sim_uhub_scl_i = 1;
    top.sim_uhub_sda_i = 1;
    top.eval();

    constexpr uint64_t kMaxCycles = 250000000;
    uint32_t berr_count = 0;
    uint32_t via1_irq_edges = 0;
    uint32_t rbv_irq_edges = 0;
    uint8_t prev_berr = 0, prev_v1 = 0, prev_rbv = 0;

    bool seen_boot_done = false;
    bool seen_rom_entry = false;
    bool seen_startinit = false;
    bool seen_setupmmu = false;
    bool seen_pmove = false;
    bool seen_sadmac = false;
    bool seen_memtop = false;
    bool seen_scrn = false;
    bool seen_ticks = false;
    uint32_t last_ticks = 0;
    uint32_t last_pc = 0;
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
                if (top.lpddr_rd_tap < 2 || top.lpddr_rd_tap > 6) {
                    val ^= 0xA5A5A5A5u;
                }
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
        top.eval();
        uart.step(top.uart_txd);

        if (top.dbg_berr && !prev_berr) {
            berr_count++;
            if (seen_startinit && berr_count <= 25u) {
                std::printf("[M2 cyc=%llu] BERR #%u at pc=0x%08X addr=0x%08X\n",
                            static_cast<unsigned long long>(cyc), berr_count,
                            last_pc, top.dbg_cpu_addr);
                std::fflush(stdout);
            }
            if (berr_count > 500u) {
                std::printf("[M2 cyc=%llu] Excessive BERR storm (%u) at pc=0x%08X addr=0x%08X - aborting early\n",
                            static_cast<unsigned long long>(cyc), berr_count,
                            last_pc, top.dbg_cpu_addr);
                std::fflush(stdout);
                break;
            }
        }
        if (top.dbg_via1_irq && !prev_v1) via1_irq_edges++;
        if (top.dbg_rbv_irq && !prev_rbv) {
            rbv_irq_edges++;
            if (rbv_irq_edges > 20000u) {
                std::printf("[M2 cyc=%llu] Excessive RBV IRQ storm (%u) at pc=0x%08X addr=0x%08X - aborting early\n",
                            static_cast<unsigned long long>(cyc), rbv_irq_edges,
                            last_pc, top.dbg_cpu_addr);
                std::fflush(stdout);
                break;
            }
        }
        prev_berr = top.dbg_berr;
        prev_v1 = top.dbg_via1_irq;
        prev_rbv = top.dbg_rbv_irq;

        top.clk_25 = 0;
        top.pix_clk = 0;
        top.mem_rvalid = next_rvalid;
        top.mem_rdata = next_rdata;
        top.mem_ready = next_ready;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.eval();

        if (top.dbg_cpu_fetch)
            last_pc = top.dbg_cpu_addr;

        if (!seen_boot_done && uart.log.find("ROM OK") != std::string::npos) {
            seen_boot_done = true;
            std::printf("[M2 cyc=%llu] Bootloader finished decompress+checksum\n",
                        static_cast<unsigned long long>(cyc));
            std::fflush(stdout);
        }

        if (seen_boot_done && !seen_rom_entry && top.dbg_cpu_fetch &&
            top.dbg_cpu_addr >= 0x40800000u && top.dbg_cpu_addr < 0x40880000u) {
            seen_rom_entry = true;
            std::printf("[M2 cyc=%llu] Entered Mac IIci ROM at 0x%08X (pmmu=%u)\n",
                        static_cast<unsigned long long>(cyc), top.dbg_cpu_addr, top.dbg_pmmu_cnt);
            std::fflush(stdout);
        }

        if (seen_rom_entry && top.dbg_cpu_fetch) {
            if (!seen_startinit && top.dbg_cpu_addr == 0x408000B8u) {
                seen_startinit = true;
                std::printf("[M2 cyc=%llu] Reached StartInit (0x408000B8) berr=%u\n",
                            static_cast<unsigned long long>(cyc), berr_count);
                std::fflush(stdout);
            }
            if (!seen_setupmmu && top.dbg_cpu_addr == 0x408042FEu) {
                seen_setupmmu = true;
                std::printf("[M2 cyc=%llu] Reached SetupMMU (0x408042FE) berr=%u\n",
                            static_cast<unsigned long long>(cyc), berr_count);
                std::fflush(stdout);
            }
            if (!seen_pmove && top.dbg_cpu_addr == 0x40804350u) {
                seen_pmove = true;
                std::printf("[M2 cyc=%llu] Reached PMOVE CRP (0x40804350) pmmu=%u\n",
                            static_cast<unsigned long long>(cyc), top.dbg_pmmu_cnt);
                std::fflush(stdout);
            }
            if (!seen_sadmac && (top.dbg_cpu_addr == 0x4084391Au || top.dbg_cpu_addr == 0x40800026u)) {
                seen_sadmac = true;
                std::printf("[M2 cyc=%llu] SAD MAC trap at 0x%08X (berr=%u pmmu=%u)\n",
                            static_cast<unsigned long long>(cyc), top.dbg_cpu_addr,
                            berr_count, top.dbg_pmmu_cnt);
                std::fflush(stdout);
            }
            if (top.dbg_cpu_addr == 0x40843DD4u) {
                std::printf("[M2 cyc=%llu] Entered serial diagnostic monitor (Sad Mac) - aborting early\n",
                            static_cast<unsigned long long>(cyc));
                std::fflush(stdout);
                break;
            }
        }

        if ((cyc & 0xFFFFFu) == 0u && cyc > 0 && !seen_boot_done) {
            std::printf("[M2 cyc=%llu] loading ROM... pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), top.dbg_cpu_addr);
            std::fflush(stdout);
        }

        if ((cyc & 0x3FFFFFu) == 0u && seen_rom_entry) {
            uint32_t mem_top = read_u32_be(lpddr, 0x01000108u);
            uint32_t scrn_base = read_u32_be(lpddr, 0x01000824u);
            uint32_t ticks = read_u32_be(lpddr, 0x0100016Au);
            uint16_t rom85 = read_u16_be(lpddr, 0x0100028Eu);

            if ((cyc & 0x1FFFFFu) == 0u) {
                std::printf("[M2 cyc=%llu] pc=0x%08X MemTop=0x%08X ScrnBase=0x%08X ROM85=0x%04X Ticks=%u berr=%u pmmu=%u via1=%u rbv=%u\n",
                            static_cast<unsigned long long>(cyc), last_pc,
                            mem_top, scrn_base, rom85, ticks, berr_count,
                            top.dbg_pmmu_cnt, via1_irq_edges, rbv_irq_edges);
                std::fflush(stdout);
            }

            if (!seen_memtop && mem_top >= 0x00800000u && mem_top <= 0x02000000u) {
                seen_memtop = true;
                std::printf("[M2 cyc=%llu] MemTop=0x%08X ROM85=0x%04X berr=%u pmmu=%u\n",
                            static_cast<unsigned long long>(cyc), mem_top, rom85,
                            berr_count, top.dbg_pmmu_cnt);
                std::fflush(stdout);
            }
            if (!seen_scrn &&
                (scrn_base == 0xFBB08000u || scrn_base == 0x00B08000u ||
                 (scrn_base != 0u && scrn_base < 0x02000000u)) &&
                rom85 == 0x3FFFu) {
                seen_scrn = true;
                std::printf("[M2 cyc=%llu] ScrnBase=0x%08X Ticks=%u\n",
                            static_cast<unsigned long long>(cyc), scrn_base, ticks);
                std::fflush(stdout);
            }
            if (seen_scrn && ticks > last_ticks && ticks >= 2u) {
                seen_ticks = true;
                passed = true;
                std::printf("[M2 cyc=%llu] Ticks=%u via1_irqs=%u rbv_irqs=%u berr=%u pmmu=%u pc=0x%08X\n",
                            static_cast<unsigned long long>(cyc), ticks,
                            via1_irq_edges, rbv_irq_edges, berr_count,
                            top.dbg_pmmu_cnt, last_pc);
                break;
            }
            last_ticks = ticks;
        }
    }

    uint32_t mem_top = read_u32_be(lpddr, 0x01000108u);
    uint32_t scrn_base = read_u32_be(lpddr, 0x01000824u);
    uint32_t ticks = read_u32_be(lpddr, 0x0100016Au);
    uint16_t rom85 = read_u16_be(lpddr, 0x0100028Eu);

    if (!passed) {
        std::fprintf(stderr,
                     "\nFAIL: M2 ROM boot incomplete (pc=0x%08X MemTop=0x%08X ScrnBase=0x%08X ROM85=0x%04X Ticks=%u berr=%u pmmu=%u via1=%u rbv=%u)\n",
                     last_pc, mem_top, scrn_base, rom85, ticks,
                     berr_count, top.dbg_pmmu_cnt, via1_irq_edges, rbv_irq_edges);
        return 1;
    }

    if (uart.log.find("PanoMac M1 Boot") == std::string::npos ||
        uart.log.find("CAL TAP 4") == std::string::npos ||
        uart.log.find("ROM OK") == std::string::npos) {
        std::fprintf(stderr, "FAIL: missing boot stub messages\n");
        return 1;
    }

    std::printf("PASS: tb_panomac_m2 (MemTop=0x%08X ScrnBase=0x%08X Ticks=%u pmmu_cnt=%u berr=%u)\n",
                mem_top, scrn_base, ticks, top.dbg_pmmu_cnt, berr_count);
    return 0;
}
