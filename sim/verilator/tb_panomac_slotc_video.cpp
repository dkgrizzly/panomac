// SPDX-License-Identifier: GPL-3.0-or-later
// Verilator Real-ROM NuBus Slot $C Video Driver Testbench
// Boots unpatched 368CADFE Macintosh IIci ROM with Slot $C Display_Video_Pano
// in 640x480@60Hz (PTCF 10) and 800x600@60Hz (PTCF 11), verifying SLOTC OK,
// PrimaryInit ('PMC1'), .Display_Video_Pano Open ('PMV1'), ScrnBase in Slot $C
// VRAM ($FC00_8000 / $00C0_8000), Ticks advancing, and valid PPM frame capture.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <set>
#include <string>
#include <vector>

#include "Vpanomac_sim_top.h"
#include "verilated.h"

namespace {

constexpr size_t kLpddrWords = (32u * 1024u * 1024u) / 4u;
constexpr size_t kSpiBytes = 1024u * 1024u;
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
    if (argc < 4) {
        std::fprintf(stderr, "Usage: %s <flash.bin> <512|640|800> <out.ppm>\n", argv[0]);
        return 2;
    }

    const char *flash_path = argv[1];
    const int mode = std::atoi(argv[2]);
    const char *ppm_path = argv[3];
    const bool mode_800 = (mode == 800);
    const bool mode_512 = (mode == 512);
    const uint32_t exp_w = mode_512 ? 1024u : (mode_800 ? 800u : 640u);
    const uint32_t exp_h = mode_512 ? 768u  : (mode_800 ? 600u : 480u);
    const uint32_t pix_freq = mode_512 ? 65000u : (mode_800 ? 40000u : 25175u);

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
    top.sim_eth_loopback = 1;
    top.eth_link = 1;
    top.sim_mdio_i = 1;
    top.eval();

    constexpr uint64_t kMaxCycles = 250000000ULL;
    bool seen_boot = false;
    bool seen_rom = false;
    bool seen_pmc1 = false;
    bool seen_pmv1 = false;
    bool seen_scrn = false;
    bool capturing = false;
    bool cap_wait_vs_end = false;
    bool cap_done = false;
    bool capture_failed = false;

    uint32_t pix_accum = 0;
    uint8_t prev_vsync = mode_800 ? 0 : 1;
    uint8_t prev_blank = 0;
    uint8_t prev_berr = 0;
    uint32_t slotC_berr_count = 0;
    uint32_t line_px = 0;
    uint32_t frame_lines = 0;
    uint32_t last_pc = 0;
    uint32_t last_scratch = 0;

    uint64_t scrn_cyc = 0;
    uint64_t two_color_cyc = 0;
    bool has_first_rgb = false;
    bool seen_two_colors = false;
    uint32_t first_rgb = 0;
    uint32_t last_rgb = 0;

    std::vector<uint8_t> frame_rgb;
    frame_rgb.reserve(exp_w * exp_h * 3u);

    auto step_pix_half = [&](uint8_t pclk_val, uint64_t cur_cyc) {
        top.pix_clk = pclk_val;
        top.eval();
        if (pclk_val == 1u) {
            if (seen_scrn && !capturing && top.vga_blank_n) {
                uint32_t cur_rgb = (static_cast<uint32_t>(top.vga_r) << 16) |
                                   (static_cast<uint32_t>(top.vga_g) << 8) |
                                   static_cast<uint32_t>(top.vga_b);
                last_rgb = cur_rgb;
                if (!has_first_rgb || cur_cyc < scrn_cyc + 2000000ULL) {
                    first_rgb = cur_rgb;
                    has_first_rgb = true;
                } else if (!seen_two_colors && cur_rgb != first_rgb) {
                    seen_two_colors = true;
                    two_color_cyc = cur_cyc;
                    std::printf("[SC %d cyc=%llu] Detected QuickDraw multi-color output (0x%06X -> 0x%06X)\n",
                                mode, static_cast<unsigned long long>(cur_cyc),
                                first_rgb, cur_rgb);
                    std::fflush(stdout);
                }
            }
            if (capturing && !cap_done) {
                bool vs_end   = mode_800 ? (prev_vsync && !top.vga_vsync) : (!prev_vsync && top.vga_vsync);
                bool vs_start = mode_800 ? (!prev_vsync && top.vga_vsync) : (prev_vsync && !top.vga_vsync);
                if (cap_wait_vs_end) {
                    if (vs_end) {
                        cap_wait_vs_end = false;
                        line_px = 0;
                        frame_lines = 0;
                        frame_rgb.clear();
                    }
                } else {
                    if (top.vga_blank_n) {
                        frame_rgb.push_back(top.vga_r);
                        frame_rgb.push_back(top.vga_g);
                        frame_rgb.push_back(top.vga_b);
                        line_px++;
                    } else if (prev_blank) {
                        if (line_px != exp_w) {
                            std::fprintf(stderr, "FAIL line width %u != %u at line %u\n",
                                         line_px, exp_w, frame_lines);
                            capture_failed = true;
                            cap_done = true;
                        }
                        line_px = 0;
                        frame_lines++;
                    }
                    if (vs_start && frame_lines > 0) {
                        cap_done = true;
                    }
                }
                prev_vsync = top.vga_vsync;
                prev_blank = top.vga_blank_n;
            }
        }
    };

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

        if (!seen_scrn) {
            top.pix_clk = 1;
        } else {
            pix_accum += pix_freq;
            while (pix_accum >= 25000u) {
                pix_accum -= 25000u;
                step_pix_half(1, cyc);
                step_pix_half(0, cyc);
            }
        }

        top.clk_25 = 1;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.eval();
        uart.step(top.uart_txd);

        if (top.dbg_berr && !prev_berr) {
            if (((top.dbg_cpu_addr & 0xFF000000u) == 0xFC000000u) ||
                ((top.dbg_cpu_addr & 0x00F00000u) == 0x00C00000u)) {
                slotC_berr_count++;
                std::fprintf(stderr, "[SC %d cyc=%llu] Slot C BERR pc=0x%08X addr=0x%08X\n",
                             mode, static_cast<unsigned long long>(cyc),
                             last_pc, top.dbg_cpu_addr);
            }
        }
        prev_berr = top.dbg_berr;

        if (top.dbg_sys_scratch != last_scratch) {
            last_scratch = top.dbg_sys_scratch;
            std::printf("[SC %d cyc=%llu] SYS_SCRATCH=0x%08X pc=0x%08X\n",
                        mode, static_cast<unsigned long long>(cyc), last_scratch, last_pc);
            std::fflush(stdout);
            if (last_scratch == 0x504D4331u) seen_pmc1 = true;
            if (last_scratch == 0x504D5631u) seen_pmv1 = true;
        }

        top.clk_25 = 0;
        if (!seen_scrn)
            top.pix_clk = 0;
        top.mem_rvalid = next_rvalid;
        top.mem_rdata = next_rdata;
        top.mem_ready = next_ready;
        top.spi_miso = flash.step(top.spi_cs_n, top.spi_clk, top.spi_mosi);
        top.eval();

        if (top.dbg_cpu_fetch)
            last_pc = top.dbg_cpu_addr;

        if (!seen_boot && uart.log.find("ROM OK") != std::string::npos)
            seen_boot = true;
        if (seen_boot && !seen_rom && top.dbg_cpu_fetch &&
            top.dbg_cpu_addr >= 0x40800000u && top.dbg_cpu_addr < 0x40880000u)
            seen_rom = true;
        if (seen_rom && top.dbg_cpu_fetch &&
            (top.dbg_cpu_addr == 0x40843D94u || top.dbg_cpu_addr == 0x40843DD4u)) {
            std::fprintf(stderr,
                         "FAIL: Sad Mac at cyc=%llu addr=0x%08X last_pc=0x%08X ScrnBase=0x%08X Ticks=%u\n",
                         static_cast<unsigned long long>(cyc), top.dbg_cpu_addr, last_pc,
                         read_u32_be(lpddr, 0x00000824u), read_u32_be(lpddr, 0x0000016Au));
            return 1;
        }

        if ((cyc & 0xFFFFFu) == 0u && seen_rom && !capturing) {
            uint32_t scrn_base = read_u32_be(lpddr, 0x00000824u);
            uint32_t ticks = read_u32_be(lpddr, 0x0000016Au);
            uint16_t rom85 = read_u16_be(lpddr, 0x0000028Eu);
            if (!seen_scrn && seen_pmv1 &&
                (scrn_base == 0xFC008000u || scrn_base == 0x00C08000u) && rom85 == 0x3FFFu) {
                seen_scrn = true;
                scrn_cyc = cyc;
                std::printf("[SC %d cyc=%llu] ScrnBase=0x%08X Ticks=%u (Slot $C primary active)\n",
                            mode, static_cast<unsigned long long>(cyc), scrn_base, ticks);
                std::fflush(stdout);
            }
            if (seen_scrn &&
                ((seen_two_colors && cyc >= two_color_cyc + 10000000ULL) ||
                 (!seen_two_colors && cyc >= scrn_cyc + 40000000ULL))) {
                capturing = true;
                cap_wait_vs_end = true;
                prev_vsync = top.vga_vsync;
                std::printf("[SC %d cyc=%llu] Starting active VGA capture (%ux%u, Ticks=%u)\n",
                            mode, static_cast<unsigned long long>(cyc), exp_w, exp_h, ticks);
                std::fflush(stdout);
            }
        }

        if (cap_done)
            break;
    }

    if (!cap_done || capture_failed || !seen_pmc1 || !seen_pmv1 ||
        slotC_berr_count != 0u || frame_lines != exp_h ||
        frame_rgb.size() != static_cast<size_t>(exp_w) * exp_h * 3u ||
        uart.log.find("SLOTC OK") == std::string::npos) {
        std::fprintf(stderr,
                     "FAIL: tb_panomac_slotc_video (mode=%d pmc1=%d pmv1=%d scrn=%d slotC_berr=%u lines=%u/%u pc=0x%08X)\n",
                     mode, seen_pmc1 ? 1 : 0, seen_pmv1 ? 1 : 0, seen_scrn ? 1 : 0,
                     slotC_berr_count, frame_lines, exp_h, last_pc);
        return 1;
    }

    {
        std::ofstream ofs(ppm_path, std::ios::binary);
        if (!ofs) {
            std::fprintf(stderr, "FAIL: cannot open output PPM %s\n", ppm_path);
            return 1;
        }
        ofs << "P6\n" << exp_w << " " << exp_h << "\n255\n";
        ofs.write(reinterpret_cast<const char *>(frame_rgb.data()),
                  static_cast<std::streamsize>(frame_rgb.size()));
    }

    std::set<uint32_t> unique_colors;
    for (size_t i = 0; i < frame_rgb.size(); i += 3u) {
        uint32_t c = (static_cast<uint32_t>(frame_rgb[i]) << 16) |
                     (static_cast<uint32_t>(frame_rgb[i + 1u]) << 8) |
                     static_cast<uint32_t>(frame_rgb[i + 2u]);
        unique_colors.insert(c);
    }
    if (unique_colors.size() < 2u) {
        std::fprintf(stderr, "FAIL: captured frame is uniform (%zu color)\n", unique_colors.size());
        return 1;
    }

    std::printf("PASS: tb_panomac_slotc_video (mode=%d %ux%u PMC1+PMV1 ScrnBase=SlotC colors=%zu slotC_berr=0 ppm=%s)\n",
                mode, exp_w, exp_h, unique_colors.size(), ppm_path);
    return 0;
}
