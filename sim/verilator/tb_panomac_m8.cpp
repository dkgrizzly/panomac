// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM NuBus Slot $A .ENET Discovery & MII Loopback Testbench (PanoMac M8)
// Boots unpatched 368CADFE Macintosh IIci ROM with packed Slot $9 + Slot $A Decl ROMs,
// verifying Slot Manager detection, Slot $A PrimaryInit ('PMA1'), OpenAtStart .ENET
// MII loopback self-test ('PMAR'), 0 Slot $9 / Slot $A BERRs, and clean boot.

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
constexpr size_t kSpiBytes = 4u * 1024u * 1024u;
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

struct Isp1760Model {
    uint32_t hc_scratch = 0;
    uint32_t hc_hw_mode = 0;
    uint32_t hc_chip_id = 0x00011761u;
    std::vector<uint32_t> sram;
    uint8_t prev_wr_n = 1;

    Isp1760Model() : sram(16384u, 0) {}

    uint16_t read_half(uint32_t usb_a) const {
        uint32_t byte_off = (usb_a & 0x1FFFFu) << 1;
        uint32_t reg_off = byte_off & ~3u;
        bool hi = (byte_off & 2u) != 0u;
        uint32_t val = 0;
        if (reg_off == 0x0300u) val = hc_hw_mode;
        else if (reg_off == 0x0304u) val = hc_chip_id;
        else if (reg_off == 0x0308u) val = hc_scratch;
        else if (reg_off >= 0x0400u) val = sram[((reg_off - 0x0400u) >> 2) % sram.size()];
        return hi ? static_cast<uint16_t>(val >> 16) : static_cast<uint16_t>(val & 0xFFFFu);
    }

    void write_half(uint32_t usb_a, uint16_t d) {
        uint32_t byte_off = (usb_a & 0x1FFFFu) << 1;
        uint32_t reg_off = byte_off & ~3u;
        bool hi = (byte_off & 2u) != 0u;
        uint32_t *dst = nullptr;
        if (reg_off == 0x0300u) dst = &hc_hw_mode;
        else if (reg_off == 0x0308u) dst = &hc_scratch;
        else if (reg_off >= 0x0400u) dst = &sram[((reg_off - 0x0400u) >> 2) % sram.size()];
        if (dst) {
            if (hi) *dst = (*dst & 0x0000FFFFu) | (static_cast<uint32_t>(d) << 16);
            else    *dst = (*dst & 0xFFFF0000u) | static_cast<uint32_t>(d);
        }
    }

    uint16_t step(uint8_t cs_n, uint8_t rd_n, uint8_t wr_n, uint32_t usb_a, uint16_t d_out, uint8_t d_oe) {
        if (!prev_wr_n && wr_n && !cs_n) {
            write_half(usb_a, d_out);
        }
        prev_wr_n = wr_n;
        if (!cs_n && !rd_n && !d_oe) {
            return read_half(usb_a);
        }
        return 0;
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
    const char *flash_path = (argc > 1) ? argv[1] : "build/mac_iici_flash_m8.bin";

    Vpanomac_sim_top top;
    SpiFlashModel flash(flash_path);
    Isp1760Model isp;
    UartRx uart;
    std::vector<uint32_t> lpddr(kLpddrWords, 0);

    bool mem_busy = false;
    bool mem_we = false;
    bool mem_burst = false;
    uint32_t mem_waddr = 0;
    uint32_t mem_wdata = 0;
    uint8_t mem_wstrb = 0;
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

    constexpr uint64_t kMaxCycles = 250000000;
    uint32_t berr_count = 0;
    uint32_t slot9_berr_count = 0;
    uint32_t slotA_berr_count = 0;
    uint8_t prev_berr = 0;

    bool seen_boot_done = false;
    bool seen_rom_entry = false;
    bool seen_startinit = false;
    bool seen_slot9_primary = false;
    bool seen_slotA_primary = false;
    bool seen_slot9_open = false;
    bool seen_slotA_loopback = false;
    bool seen_slotA_no_link = false;
    bool seen_m8_boot_ok = false;
    bool seen_m8_boot_fail = false;
    bool seen_scrn = false;
    uint64_t scrn_cyc = 0;
    uint32_t last_pc = 0;
    uint32_t last_scratch = 0;
    bool passed = false;

    uint8_t tx_prev_en = 0;
    uint8_t tx_nib = 0;
    uint8_t tx_cur_b = 0;
    std::vector<uint8_t> tx_frame;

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
                mem_wdata = top.mem_wdata;
                mem_wstrb = top.mem_wstrb;
                wait_cycles = (top.lpddr_rd_tap == 4u) ? 0 : (mem_we ? 1 : 2);
                burst_idx = 0;
                next_ready = 0;
            }
        } else {
            next_ready = 0;
            if (wait_cycles > 0) {
                wait_cycles--;
            } else if (mem_we) {
                uint32_t cur = lpddr[mem_waddr % kLpddrWords];
                uint32_t nxt = cur;
                if (mem_wstrb & 0x1) nxt = (nxt & 0xFFFFFF00u) | (mem_wdata & 0x000000FFu);
                if (mem_wstrb & 0x2) nxt = (nxt & 0xFFFF00FFu) | (mem_wdata & 0x0000FF00u);
                if (mem_wstrb & 0x4) nxt = (nxt & 0xFF00FFFFu) | (mem_wdata & 0x00FF0000u);
                if (mem_wstrb & 0x8) nxt = (nxt & 0x00FFFFFFu) | (mem_wdata & 0xFF000000u);
                lpddr[mem_waddr % kLpddrWords] = nxt;
                mem_busy = false;
                next_ready = 1;
            } else {
                uint32_t ridx = mem_burst ? ((mem_waddr & ~3u) | static_cast<uint32_t>(burst_idx))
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

        if (top.eth_txen) {
            if (!tx_prev_en) {
                tx_nib = 0;
                tx_frame.clear();
            }
            if ((tx_nib & 1u) == 0u) {
                tx_cur_b = static_cast<uint8_t>(top.eth_txd & 0xFu);
            } else {
                tx_cur_b |= static_cast<uint8_t>((top.eth_txd & 0xFu) << 4);
                tx_frame.push_back(tx_cur_b);
            }
            tx_nib++;
        } else if (tx_prev_en && !tx_frame.empty()) {
            std::printf("[M8 cyc=%llu] TX MII frame bytes=%zu:",
                        static_cast<unsigned long long>(cyc), tx_frame.size());
            for (size_t i = 0; i < tx_frame.size() && i < 32; i++)
                std::printf(" %02X", tx_frame[i]);
            std::printf("\n");
            std::fflush(stdout);
        }
        tx_prev_en = top.eth_txen;

        if (top.dbg_berr && !prev_berr) {
            berr_count++;
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xF9000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00900000u))
                slot9_berr_count++;
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xFA000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00A00000u))
                slotA_berr_count++;
            if (seen_startinit && berr_count <= 25u) {
                std::printf("[M8 cyc=%llu] BERR #%u at pc=0x%08X addr=0x%08X\n",
                            static_cast<unsigned long long>(cyc), berr_count,
                            last_pc, top.dbg_cpu_addr);
                std::fflush(stdout);
            }
            if (berr_count > 200u) {
                std::printf("[M8 cyc=%llu] Excessive BERR (%u) - aborting\n",
                            static_cast<unsigned long long>(cyc), berr_count);
                break;
            }
        }
        prev_berr = top.dbg_berr;

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[M8 cyc=%llu] SYS_SCRATCH=0x%08X (HC_SCRATCH=0x%08X) pc=0x%08X\n",
                        static_cast<unsigned long long>(cyc), last_scratch,
                        isp.hc_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D3931u)
                seen_slot9_primary = true;
            if (last_scratch == 0x504D4131u)
                seen_slotA_primary = true;
            if (last_scratch == 0x504D394Fu)
                seen_slot9_open = true;
            if (last_scratch == 0x504D4152u)
                seen_slotA_loopback = true;
            if (last_scratch == 0x504D414Fu)
                seen_slotA_no_link = true;
            if (last_scratch == 0x504D4138u)
                seen_m8_boot_ok = true;
            if ((last_scratch & 0xFFFF0000u) == 0xBADA0000u)
                seen_m8_boot_fail = true;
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
            std::printf("[M8 cyc=%llu] Bootloader finished (SLOT9 + SLOTA + ROM OK)\n",
                        static_cast<unsigned long long>(cyc));
            std::fflush(stdout);
        }
        if (seen_boot_done && !seen_rom_entry && top.dbg_cpu_fetch &&
            top.dbg_cpu_addr >= 0x40800000u && top.dbg_cpu_addr < 0x40880000u) {
            seen_rom_entry = true;
        }
        if (seen_rom_entry && top.dbg_cpu_fetch) {
            if (!seen_startinit && top.dbg_cpu_addr == 0x408000B8u) {
                seen_startinit = true;
            }
            if (top.dbg_cpu_addr == 0x40843DD4u) {
                std::fprintf(stderr, "FAIL: Sad Mac reached at cyc=%llu pc=0x%08X\n",
                             static_cast<unsigned long long>(cyc), last_pc);
                return 1;
            }
        }

        if ((cyc & 0xFFFFFu) == 0u && seen_rom_entry) {
            uint32_t scrn_base = read_u32_be(lpddr, 0x01000824u);
            uint32_t ticks = read_u32_be(lpddr, 0x0100016Au);
            uint16_t rom85 = read_u16_be(lpddr, 0x0100028Eu);
            if (!seen_scrn && (scrn_base == 0xFBB08000u || scrn_base == 0x00B08000u) && rom85 == 0x3FFFu) {
                seen_scrn = true;
                scrn_cyc = cyc;
                std::printf("[M8 cyc=%llu] ScrnBase=0x%08X Ticks=%u berr=%u slot9_berr=%u slotA_berr=%u\n",
                            static_cast<unsigned long long>(cyc), scrn_base, ticks,
                            berr_count, slot9_berr_count, slotA_berr_count);
                std::fflush(stdout);
            }
            bool all_seen = seen_slot9_primary && seen_slotA_primary &&
                            seen_slot9_open && seen_slotA_loopback && seen_m8_boot_ok;
            if (seen_scrn && (all_seen || seen_slotA_no_link || seen_m8_boot_fail || cyc >= scrn_cyc + 80000000ULL)) {
                passed = all_seen && !seen_slotA_no_link && !seen_m8_boot_fail &&
                         (slot9_berr_count == 0u) && (slotA_berr_count == 0u) &&
                         (uart.log.find("SLOT9 OK") != std::string::npos) &&
                         (uart.log.find("SLOTA OK") != std::string::npos) &&
                         (uart.log.find("ROMDISK OK") != std::string::npos);
                break;
            }
        }
    }

    if (!passed) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_m8 (s9_init=%d sA_init=%d s9_open=%d sA_lb=%d m8_ok=%d m8_fail=%d sA_nolink=%d sys_scratch=0x%08X berr=%u slot9_berr=%u slotA_berr=%u pc=0x%08X)\n",
                     seen_slot9_primary ? 1 : 0, seen_slotA_primary ? 1 : 0,
                     seen_slot9_open ? 1 : 0, seen_slotA_loopback ? 1 : 0,
                     seen_m8_boot_ok ? 1 : 0, seen_m8_boot_fail ? 1 : 0,
                     seen_slotA_no_link ? 1 : 0, top.dbg_sys_scratch,
                     berr_count, slot9_berr_count, slotA_berr_count, last_pc);
        return 1;
    }

    std::printf("PASS: tb_panomac_m8 (Primary9=PM91 PrimaryA=PMA1 Open9=PM9O LoopbackA=PMAR BootA=PMA8 berr=%u slot9_berr=%u slotA_berr=%u)\n",
                berr_count, slot9_berr_count, slotA_berr_count);
    return 0;
}
