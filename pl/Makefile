# AIEplace hardware (pl/). Targets grow as modules land (synth, cosim, hw); see README.md. Meow.
#
#   make test     tier-1: every harness in test/Makefile's HARNESSES, plain g++, seconds
#   make xclbin   hpwl_gradient_CU as a Vitis kernel: v++ -c -> -l -> -p, into build/$(TARGET)/.
#                 TARGET = sw_emu (default, minutes) | hw_emu | hw. Needs Vitis + XRT in the
#                 environment:  source ../setup_env.sh  (PATH is stripped of /mnt/ below).
#                 The gradient CU is R24n36 fixed point (-DPL_WA_FIXED) unless WA_FLOAT=1, which builds the
#                 float CU into build/$(TARGET)[_top]_float/.
#                 COUNTERS=1 builds the cycle counters in (modules/hpwl_gradient/cycle_counters.hpp; float CU
#                 only), into build/$(TARGET)_counters/. SAVE_TEMPS=1 keeps v++'s intermediates (the link's
#                 .local/dr.bd.tcl names the NoC ports).
#                 The host that drives it is host/sw_flat's `make hpwl-gradient-xrt`.
#                 KERNEL=top builds the unified kernel src/top.cpp instead, into build/$(TARGET)_top/; its host
#                 is host/sw_flat's device loop (`make check-device-loop`, `sw_flat_device_xrt`).

.PHONY: test clean xclbin clean-xclbin
test:
	$(MAKE) -C test test

clean:
	$(MAKE) -C test clean

# --- Vitis kernel build -------------------------------------------------------------------------
PLATFORM       ?= xilinx_vck5000_gen4x8_qdma_2_202220_1
TARGET         ?= sw_emu
# The link (kernel) clock: the fastest that has closed routing and passed on the card (250 MHz, build H,
# WNS 0.000 ns, 2026-10-29; 556 endpoints under 0.1 ns). Build H was linked without the no_bufg hook
# below, so a rebuild here is not guaranteed the same route. 230 MHz is the fallback. Meow.
KERNEL_FREQ_HZ ?= 250000000
# HLS schedules for a faster clock than the link: deeper FP and mux pipelines, every loop still II=1.
# At a 250 MHz link, HLS at 400 MHz routed WNS -0.234 ns vs -0.378 ns at HLS = link (2026-10-26). Meow.
HLS_FREQ_HZ    ?= 400000000
# opt_design otherwise promotes a high-fanout pipeline enable to a BUFG, which the platform's
# dynamic-region Pblock cannot place (DRC HDPR-18; synth/hpwl_gradient_CU/no_bufg.tcl). Meow.
LINK_OPTS_hw    = --vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$(abspath synth/hpwl_gradient_CU/no_bufg.tcl)
# Request the NoC bandwidth each port actually streams; v++ alone asks ~459 MB/s best-effort on records
# (build K, bigblue4 -2.2 %, REPORT_45_hpwl_ddr_speed_20261104). The overlay finds each NoC slave from the
# m_axi bundle wired to it, so it survives renumbering; a renamed bundle needs the overlay edited. Meow.
LINK_OPTS_hw   += --advanced.param compiler.userPostSysLinkOverlayTcl=$(abspath synth/hpwl_gradient_CU/noc_qos.tcl)

KERNEL  ?= hpwl_gradient_CU_top
ifeq ($(KERNEL),top)
KERNEL_SRC = src/top.cpp
# The flow the card's top.xclbin was linked with (scratch_45/link_top_split_nofrp_20261109.sh, 91efad1): routed
# WNS -0.015 ns at 250 MHz, accepted because the card run is bit-exact, so v++ must not rescale the clock. Meow.
LINK_OPTS_hw = --vivado.prop run.impl_1.STEPS.OPT_DESIGN.TCL.PRE=$(abspath synth/top/no_bufg.tcl) \
               --advanced.param compiler.skipTimingCheckAndFrequencyScaling=1
else
KERNEL_SRC = synth/hpwl_gradient_CU/$(KERNEL).cpp
endif
# hpwl_gradient_CU is the R24n36 fixed-point datapath by default (-DPL_WA_FIXED, #45; Mark, 2026-11-19); WA_FLOAT=1
# builds the float CU into build/..._float/. The cycle counters exist only on the float CU, so COUNTERS=1 builds float.
# Its host sends the fixed tables and scalars (host/sw_flat/wa_fixed_device.hpp, device_loop.cpp). Meow.
WA_FLOAT ?=
KERNEL_DEFINES = $(if $(COUNTERS),-DPL_HPWL_COUNTERS,$(if $(WA_FLOAT),,-DPL_WA_FIXED))
HW_DIR   = build/$(TARGET)$(if $(filter top,$(KERNEL)),_top)$(if $(COUNTERS),_counters,$(if $(WA_FLOAT),_float))
# sw_emu (2022.2) cannot pass a by-value struct argument, so top.cpp takes every scalar as its own argument
# (#45 full top, 2026-11-17): sw_emu and hw build the same source. Meow.
XO       = $(HW_DIR)/$(KERNEL).xo
XSA      = $(HW_DIR)/$(KERNEL).xsa
XCLBIN   = $(HW_DIR)/$(KERNEL).xclbin

# v++ -p dies under WSL when the Windows PATH (spaces) leaks into its scripts (noteToSelf). Meow.
VPP_ENV  = PATH="$$(echo "$$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)"
VPP      = $(VPP_ENV) v++ -t $(TARGET) --platform $(PLATFORM) --temp_dir $(HW_DIR)/_x --log_dir $(HW_DIR)/logs \
           --report_dir $(HW_DIR)/reports $(if $(SAVE_TEMPS),--save-temps)

xclbin: $(XCLBIN) $(HW_DIR)/emconfig.json

# A build directory made before the flip holds a float .xo under the now-fixed name; the defines stamp rebuilds it. Meow.
$(HW_DIR)/defines.txt: FORCE
	@mkdir -p $(HW_DIR)
	@echo '$(KERNEL_DEFINES)' | cmp -s - $@ || echo '$(KERNEL_DEFINES)' > $@
.PHONY: FORCE

$(XO): $(KERNEL_SRC) $(shell find src -name '*.hpp') $(HW_DIR)/defines.txt
	@mkdir -p $(HW_DIR)
	$(VPP) -c -k $(KERNEL) -Isrc $(KERNEL_DEFINES) --hls.clock $(HLS_FREQ_HZ):$(KERNEL) $< -o $@

$(XSA): $(XO)
	$(VPP) -l $(LINK_OPTS_$(TARGET)) --clock.freqHz $(KERNEL_FREQ_HZ):$(KERNEL)_1 $< -o $@

$(XCLBIN): $(XSA)
	$(VPP) -p --package.out_dir $(HW_DIR) $< -o $@

$(HW_DIR)/emconfig.json:
	@mkdir -p $(HW_DIR)
	cd $(HW_DIR) && emconfigutil --platform $(PLATFORM) --nd 1

clean-xclbin:
	rm -rf $(HW_DIR)
