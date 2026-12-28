# Tier-1 harnesses for pl/: plain g++, no Vitis, no XRT. Each harness computes its own verdict and
# exits 0 (pass) / non-zero (fail).
#
#   make test          build + run every harness in HARNESSES; non-zero exit if any fails
#   make run-<name>    one harness
#   make clean
#
# HARNESSES is the ONLY list: `test` iterates it. vck5000/test's runner kept a second copy and
# silently skipped two harnesses for days (#42). Meow.

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall
# ../src: the modules and the format contract. host/sw_flat/packer: the encoder the record harnesses
# build their inputs with, and host/sw_flat: the software goldens (tests may include host/; pl/src/
# may not). Meow.
INCLUDES  = -I../src -I../../host/sw_flat/packer -I../../host/sw_flat -I../../aie/wa_group/src
BUILD     = build
# -MMD -MP: a header edit rebuilds exactly the harnesses that include it. Meow.
DEPFLAGS  = -MMD -MP

HARNESSES = pin_record_test hpwl_gradient_CU_test hpwl_gradient_CU_counters_test hpwl_gradient_CU_fixed_test bin_density_CU_test iteration_update_CU_test efield_CU_test efield_mutants efield_aie_CU_test hpwl_gradient_aie_CU_test hpwl_gradient_aie_CU_p16_test
BINS      = $(addprefix $(BUILD)/, $(HARNESSES))

.PHONY: test clean
test: $(BINS)
	@fail=0; \
	for h in $(HARNESSES); do \
		printf '\n=== %s ===\n' "$$h"; \
		$(BUILD)/$$h || fail=1; \
	done; \
	echo; \
	if [ $$fail -eq 0 ]; then echo "PASS: all $(words $(HARNESSES)) pl tier-1 harnesses passed."; \
	else echo "FAIL: at least one pl tier-1 harness failed (see above)."; fi; \
	exit $$fail

run-%: $(BUILD)/%
	$(BUILD)/$*

# hpwl_gradient_CU_test again with the cycle counters built in: same verdict, plus the log's checks. Meow.
$(BUILD)/hpwl_gradient_CU_counters_test: hpwl_gradient_CU_test.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(INCLUDES) -DPL_HPWL_COUNTERS -o $@ $<

# hpwl_gradient_CU_test again on the R24 fixed-point CU (-DPL_WA_FIXED). ap_int.h is header-only, from Vitis
# HLS's include directory; no Vitis tool runs. Meow.
HLS_INC ?= /tools/Xilinx/Vitis_HLS/2022.2/include
$(BUILD)/hpwl_gradient_CU_fixed_test: hpwl_gradient_CU_test.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(INCLUDES) -isystem $(HLS_INC) -Wno-unknown-pragmas -DPL_WA_FIXED -o $@ $<

# efield_CU_test: the AXIS beat type needs Vitis HLS's headers (header-only), and the reference is sw_only's own
# DCT.cpp, linked. EFIELD_SRC lets efield_mutants.sh put a patched module first on the include path. Meow.
EFIELD_INC = $(if $(EFIELD_SRC),-I$(EFIELD_SRC)) $(INCLUDES) -isystem $(HLS_INC) -Wno-unknown-pragmas -Wno-unused-label \
             -I../../host/src/common/include -I../../host/src/sw_only/include
$(BUILD)/efield_CU_test: efield_CU_test.cpp ../../host/src/sw_only/src/DCT.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(EFIELD_INC) -o $@ $^

# efield_aie_CU_test: efield_aie_CU (the PL as a data mover, the AIE lane's math in software) vs efield_CU. Meow.
$(BUILD)/efield_aie_CU_test: efield_aie_CU_test.cpp ../../host/src/sw_only/src/DCT.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(EFIELD_INC) -o $@ $^

# efield_mutants: three code mutants of efield_CU, each must make efield_CU_test fail. Meow.
$(BUILD)/efield_mutants: efield_mutants.sh
	@mkdir -p $(BUILD)
	@printf '#!/bin/bash\nexec bash %s\n' "$(abspath efield_mutants.sh)" > $@ && chmod +x $@

$(BUILD)/%: %.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(DEPFLAGS) $(INCLUDES) -o $@ $<

# The AIE pump harness runs its DATAFLOW processes and the tile model as threads (aie_tier1_stub.hpp);
# the model must round like the tile, so nothing may be fused. Meow.
$(BUILD)/hpwl_gradient_aie_CU_test: CXXFLAGS += -pthread -ffp-contract=off

# The same harness with 16 PLIO pairs of 2 tiles and 64-row FIFOs (the wide pump's shape, #45). Meow.
$(BUILD)/hpwl_gradient_aie_CU_p16_test: hpwl_gradient_aie_CU_test.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -pthread -ffp-contract=off $(DEPFLAGS) $(INCLUDES) -DPL_AIE_PLIOS=16 -DPL_AIE_TILES_PER_PLIO=2 \
	    -DPL_AIE_ROWS_DEPTH=64 -o $@ $<

clean:
	rm -rf $(BUILD)

-include $(BINS:=.d)
