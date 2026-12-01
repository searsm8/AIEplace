# wa_group -- the WA-gradient math of hpwl_gradient_CU on an AI Engine tile (prototype, #45).
#
#   make test        tier 1: scalar float model vs the double golden (g++ only, seconds)
#   make streams     writes build/sim/{input,expected}.dat for the simulators
#   make x86sim      aiecompiler x86sim + run, then compare against expected.dat
#   make aiesim      aiecompiler hw + aiesimulator, then compare + cycle counts
#
# Source first: /tools/Xilinx/Vitis/2022.2/settings64.sh (aiecompiler, simulators). Meow.

XILINX_VITIS ?= /tools/Xilinx/Vitis/2022.2
CXX      ?= g++
# -ffp-contract=off: the model must round after every multiply, as the kernel does.
CXXFLAGS ?= -std=c++17 -O2 -Wall -ffp-contract=off
INCLUDES  = -Isrc -I../../pl/src -I../../pl/test -I../../host/sw_flat/packer -I../../host/sw_flat
BUILD     = build
NETLIST  ?=
SAMPLE   ?= 300
SIM_IDS  ?= 0,1

.PHONY: test streams clean
test: $(BUILD)/wa_group_model_test
	$(BUILD)/wa_group_model_test

$(BUILD)/wa_group_model_test: test/wa_group_model_test.cpp src/wa_group_model.hpp ../../pl/src/format/wa_group_format.hpp
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $< -o $@

streams: $(BUILD)/wa_group_model_test
	@mkdir -p $(BUILD)/sim
	$(BUILD)/wa_group_model_test $(if $(NETLIST),--netlist $(NETLIST)) --sample $(SAMPLE) --ids $(SIM_IDS) --emit $(BUILD)/sim

PLATFORM_REPO ?= $(HOME)/xilinx_local/opt/xilinx/platforms
PLATFORM      ?= $(PLATFORM_REPO)/xilinx_vck5000_gen4x8_qdma_2_202220_1/xilinx_vck5000_gen4x8_qdma_2_202220_1.xpfm
MAX_ULP       ?= 0
# --stacksize: the kernel's frames sum to ~1056 B (map file) against the default 1024 B. x86sim does not model the
# stack; the cycle-accurate simulator overran it and every group came out wrong (11-20). The hw build needs the same flag. Meow.
AIE_FLAGS      = --include=$(CURDIR)/src --include=$(CURDIR)/../../pl/src --include=$(XILINX_VITIS)/aietools/include --stacksize=4096

# One recipe per simulator: compile the graph, run it from a directory holding data/input.dat, compare.
define SIM_RULE
$(BUILD)/$(1)/Work/.built: src/graph.cpp src/wa_group_kernel.cpp src/wa_group_kernel.h ../../pl/src/format/wa_group_format.hpp
	@mkdir -p $(BUILD)/$(1)
	aiecompiler --target=$(2) --platform=$(PLATFORM) $(AIE_FLAGS) --workdir=$(BUILD)/$(1)/Work src/graph.cpp
	touch $$@
endef
$(eval $(call SIM_RULE,x86sim,x86sim))
$(eval $(call SIM_RULE,aiesim,hw))

.PHONY: x86sim aiesim
x86sim: $(BUILD)/x86sim/Work/.built
	@mkdir -p $(BUILD)/x86sim/run/data && cp $(BUILD)/sim/input.dat $(BUILD)/x86sim/run/data/
	cd $(BUILD)/x86sim/run && x86simulator --pkg-dir=../Work --output-dir=out
	python3 test/compare_streams.py $(BUILD)/sim/expected.dat $(BUILD)/x86sim/run/out/output.dat --max-ulp $(MAX_ULP)

aiesim: $(BUILD)/aiesim/Work/.built
	@mkdir -p $(BUILD)/aiesim/run/data && cp $(BUILD)/sim/input.dat $(BUILD)/aiesim/run/data/
	cd $(BUILD)/aiesim/run && aiesimulator --pkg-dir=../Work --output-dir=out --profile
	python3 test/compare_streams.py $(BUILD)/sim/expected.dat $(BUILD)/aiesim/run/out/output.dat --max-ulp $(MAX_ULP)

clean:
	rm -rf $(BUILD)
