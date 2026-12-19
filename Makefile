# SPDX-License-Identifier: GPL-3.0-or-later
# PanoMac — Top-Level Build & Verification Makefile

SHELL := /bin/bash

G1_PART      := xc3s1600e-5-fg320
ISE_SETTINGS ?= /opt/Xilinx/14.7/ISE_DS/settings64.sh
IVERILOG     ?= iverilog
VVP          ?= vvp
PYTHON       ?= python3
BUILD_DIR    := build
MAC_ROM      ?= $(BUILD_DIR)/mac_iici.rom

TG68K_VHDL_SRCS := \
	rtl/third_party/tg68k/TG68K_Pack.vhd \
	rtl/third_party/tg68k/TG68K_ALU.vhd \
	rtl/third_party/tg68k/TG68KdotC_Kernel.vhd

.PHONY: help check-rom check-licenses check-privacy test-smoke smoke-g1-bit tg68k-xst-check clean

help:
	@echo "PanoMac M0 Targets:"
	@echo "  make check-rom        - Verify build/mac_iici.rom (512 KB, warn on checksum mismatch)"
	@echo "  make test-smoke       - Run Icarus Verilog smoke testbench"
	@echo "  make check-licenses   - Verify SPDX GPL-3.0-or-later headers"
	@echo "  make check-privacy    - Verify no private LAN IPs or hardware MACs"
	@echo "  make smoke-g1-bit     - Build G1 XC3S1600E smoke bitstream via ISE XST"
	@echo "  make tg68k-xst-check  - Verify TG68K.C 68020 synthesis via ISE XST"
	@echo "  make clean            - Remove build artifacts"

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)/xst/projnav.tmp

check-rom:
	$(PYTHON) tools/check_rom.py $(MAC_ROM)

check-licenses:
	$(PYTHON) tools/check_licenses.py

check-privacy:
	$(PYTHON) tools/check_privacy.py

test-smoke: $(BUILD_DIR)
	$(IVERILOG) -g2012 -DSIMULATION -Wall -o $(BUILD_DIR)/tb_smoke.vvp \
		rtl/top/smoke_top.v sim/tb/tb_smoke.v
	$(VVP) $(BUILD_DIR)/tb_smoke.vvp

smoke-g1-bit: $(BUILD_DIR)
	@mkdir -p $(BUILD_DIR)/xst/projnav.tmp
	@printf "verilog work \"../rtl/top/smoke_top.v\"\n" > $(BUILD_DIR)/smoke_g1.prj
	@printf "set -tmpdir \"xst/projnav.tmp\"\nset -xsthdpdir \"xst\"\nrun -ifn smoke_g1.prj -ifmt mixed -ofn smoke_g1 -ofmt NGC -p $(G1_PART) -top smoke_top -opt_mode Speed -opt_level 1 -use_new_parser yes\n" > $(BUILD_DIR)/smoke_g1.xst
	set -e; source "$(ISE_SETTINGS)" >/dev/null 2>&1; \
	cd $(BUILD_DIR) && \
	xst -ifn smoke_g1.xst -ofn smoke_g1.syr && \
	ngdbuild -p $(G1_PART) -uc ../constraints/smoke_g1.ucf smoke_g1.ngc smoke_g1.ngd && \
	map -p $(G1_PART) -pr b -w -o smoke_g1_map.ncd smoke_g1.ngd smoke_g1.pcf && \
	par -w smoke_g1_map.ncd smoke_g1.ncd smoke_g1.pcf && \
	trce -v 3 -s 5 -n 3 -fastpaths smoke_g1.ncd smoke_g1.pcf -o smoke_g1.twr && \
	bitgen -w -g Binary:Yes -g StartupClk:Cclk -g Compress smoke_g1.ncd smoke_g1.bit smoke_g1.pcf && \
	$(PYTHON) ../tools/bit2bin.py smoke_g1.bit -o smoke_g1.bin && \
	bitgen -w -g StartupClk:JtagClk smoke_g1.ncd smoke_g1_jtag.bit smoke_g1.pcf
	@ls -lh $(BUILD_DIR)/smoke_g1.bit $(BUILD_DIR)/smoke_g1.bin $(BUILD_DIR)/smoke_g1_jtag.bit
	@grep -E "Timing errors:|0 errors" $(BUILD_DIR)/smoke_g1.twr | head -n 5 || true

tg68k-xst-check: $(BUILD_DIR)
	@mkdir -p $(BUILD_DIR)/xst/projnav.tmp
	@rm -f $(BUILD_DIR)/tg68k.prj $(BUILD_DIR)/tg68k_xst.xst
	@for f in $(TG68K_VHDL_SRCS); do echo "vhdl work \"../$$f\"" >> $(BUILD_DIR)/tg68k.prj; done
	@printf "set -tmpdir \"xst/projnav.tmp\"\nset -xsthdpdir \"xst\"\nrun -ifn tg68k.prj -ifmt mixed -ofn tg68k_xst -ofmt NGC -p $(G1_PART) -top TG68KdotC_Kernel -opt_mode Speed -opt_level 1 -use_new_parser yes -fsm_extract NO -iobuf NO -generics {SR_Read=1 VBR_Stackframe=1 extAddr_Mode=1 MUL_Mode=1 DIV_Mode=1 BitField=1 BarrelShifter=1 MUL_Hardware=1}\n" > $(BUILD_DIR)/tg68k_xst.xst
	set -e; source "$(ISE_SETTINGS)" >/dev/null 2>&1; \
	cd $(BUILD_DIR) && \
	xst -ifn tg68k_xst.xst -ofn tg68k_xst.syr
	@grep -E "ERROR|Number of Slices|Number of Slice Flip Flops|Number of 4 input LUTs|Number of MULT18X18SIOs|Maximum Frequency" $(BUILD_DIR)/tg68k_xst.syr || true

clean:
	rm -rf $(BUILD_DIR) obj_dir
