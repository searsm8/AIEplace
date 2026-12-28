# sw_flat (#45): the one parse and the software placer. Targets grow with the plan's steps. Meow.
#
#   make check-database   FlatDatabase vs sw_only's DataBase and the legacy packer reader on all 44
#                         designs (test/flat_database_check.sh); exits non-zero on any difference. ~2 min.
#   make check-layout     the whole-design slot layout (slot_layout.hpp) and fillers on all 44 designs
#                         (test/slot_layout_check.sh): invariants, fillers bit-equal to DataBase's. ~3 min.
#   make netlists        the packer's Netlist file for each of the 44 designs, in build/netlists/
#                         (<suite>_<name>.netlist), for pl/test and model/. Use -j4. Rebuilt when
#                         export_netlist (so the parser or flat_netlist.hpp) changes.
#   make placer          build/sw_flat_place, the CPU phase-1 placer (placer/, step 5).
#   make check-placer     sw_flat_place vs sw_only on the D6 configs (test/placer_check.sh): the
#                         schedule traces must be identical text. Builds sw_only first. ~1 min.
#   make check-bin-density  bin_density_CU (pl/src/modules) vs sw_flat's fixed-point deposit (deposit =
#                         "fixed", 18.18) on the 44 designs at grid <= 1024, 30 iterations in, B' on: rho,
#                         the overflow excess and the overflow bit for bit, also in a shuffled slot order
#                         (test/bin_density_check.sh). Use JOBS=n.
#   make check-overflow-map  #48 option B': the overflow reduced from the solver's map before the fillers,
#                         over an exact fixed base, vs sw_only's separate metric, 44 designs
#                         (test/overflow_map_check.sh). Use JOBS=n, ITERATIONS=n.
#   make lane-model       build/lane_model: #48's lane load-balance model (bands vs strips) on a real run.
#   make check-separable-force  #48: force_sum = "separable" vs the bin-by-bin sum, within rounding, 3 designs.
#   make bank-fifo-model  build/bank_fifo_model: #48, a FIFO in front of every bank (Mark), on a real run.
#   make check-density-force  #48 step 3: density_force_CU vs separable_force, bit for bit, both axes, on the 44
#                         designs at grid <= 1024, 30 iterations in, with mutants (test/density_force_check.sh). JOBS=n.
#   make check-efield     #45: efield_CU (field solve on the PL, AIE FFT stood in by software) vs Placer::field_solve
#                         at grid 1024 on mgc_fft_a, adaptec1, bigblue4, rel_rms bounds (test/efield_check.sh).
#   make check-efield-aie #45: efield_aie_CU (PL moves data, AIE lane math) vs Placer::field_solve, + x86sim (EFIELD_MATH_X86SIM)
#   make check-geert-field  #45: Geert's 96-lane field solve (origin/geert v4, his PL code unchanged, AIE FFT stood
#                         in by software) vs Placer::field_solve, same designs (test/geert_field_check.sh). Meow.
#   make geert-card       #45: Geert's field solve on synthetic rho (test/geert_card.sh): offline, his PL code with a
#                         float FFT is the device; XCLBIN=<xclbin> runs it on the card (pl/synth/geert_field/). Meow.
#   make gather-read-model  #48 step 2: the force gather's field reads from the 64 dual-port banks, cells per
#                         cycle at 2/4/8 lanes, in-order vs out-of-order issue, 4 designs (model/gather_read_model.sh).
#   make check-wa-fixed   the fixed-point WA model (placer/wa_fixed.cpp) vs a double reference on mgc_fft_a: 32-bit
#                         words meet it in both frames, the recommended widths stay at or below float's error, no
#                         intermediate overflows (test/wa_fixed_check.sh). ~30 s.
#   make gradient-bench   build/gradient_bench: the WA gradient with std::exp vs the PL's table, timed.
#   The device-arithmetic checks below run the R24n36 gradient CU and wa_arith = "fixed" by default (Mark, 2026-11-19);
#   each has a -float target for the float CU.
#   make check-record-stream  sw_flat's record-stream gradient and HPWL (placer/record_stream.cpp) vs
#                         hpwl_gradient_CU on the same positions, bit for bit, 5 designs, plus 3 device mutants
#                         (test/record_stream_check.sh); check-record-stream-float the float CU on 6 designs.
#   make check-aie-gradient  hpwl_gradient_aie_CU (the AIE WA gradient: PL pump + tile model) vs sw_flat: gradient
#                         and HPWL at iteration 30, then 30-iteration trajectories, CU-substituted as the control
#                         (test/aie_gradient_check.sh). 3 designs.
#   make card-aie-gradient XCLBIN=<xclbin>  the same on the VCK5000 (on vck), + card == tile model bit for bit.
#   make check-iteration-update  iteration_update_CU's two calls vs Placer::iteration_update, bit for bit, 3 iterations
#                         on 5 designs, two chunked (test/iteration_update_check.sh).
#   make check-top        pl/src/top.cpp vs sw_flat with field = "off" (STEP, HPWL, COMBINE; no density path),
#                         bit for bit, 4 launches on 5 designs, two chunked (test/top_check.sh); check-top-float.
#   make check-top-full   the full top with the field ON (DEPOSIT, host field solve, GATHER), R24n36, bit for bit,
#                         30 launches on 5 ISPD designs, plus host mutants (FIELD=on test/top_check.sh);
#                         check-top-full-float the same with the float gradient CU.
#   make check-update-traffic  the DDR reductions proposed for iteration_update_CU give the same bits,
#                         44 designs, 30 iterations (test/update_traffic_check.sh).
#   make hpwl-gradient-xrt  hpwl_gradient_CU through XRT (pl/'s `make xclbin`) vs the same CU in g++, bit for
#                         bit (test/hpwl_gradient_xrt.sh). Needs `source ../../setup_env.sh`; TARGET=sw_emu
#                         (default) | hw_emu | hw picks the xclbin and the emulation mode.
#   make check-device-loop  the device-resident loop (device_loop.cpp: data stays on the device, only scalars cross
#                         per iteration) vs Placer, bit for bit: the schedule trace and the device state after
#                         ITERATIONS (12) iterations including initialization, and host mutants that must fail
#                         (test/device_loop_check.sh). BACKEND=xrt (default) runs the `top` kernel through XRT:
#                         TARGET=sw_emu (default) | hw_emu | hw; XCLBIN defaults to ../../pl/build/$(TARGET)_top/top.xclbin
#                         (`make -C ../../pl xclbin KERNEL=top`); needs `source ../../setup_env.sh`. BACKEND=model
#                         runs top() in g++, no Vitis. DESIGNS="suite/name ..." overrides the designs. WA_ARITH=float
#                         (or check-device-loop-float) runs the float CU, XCLBIN from build/$(TARGET)_top_float/.
#   make device           build/sw_flat_device (top() in g++) and build/sw_flat_device_xrt (XRT): the placer
#                         driver for the device loop (device_main.cpp).
#   make clean

REPO     := ../..
COMMON   := $(REPO)/host/src/common
BUILD    := build

CXX      ?= g++
CXXFLAGS  = -std=c++2a -O2 -g -fopenmp -MMD -MP
CPPFLAGS  = -I. -I$(REPO)/pl/src -I$(COMMON)/include -I$(REPO)/third_party/tabulate/include \
            -I$(REPO)/host/src/sw_only/include
LDFLAGS   = -fopenmp -no-pie
LDLIBS    = -lstdc++fs -ldl

COMMON_SRCS = DataBase.cpp DesignReader.cpp Grid.cpp Net.cpp Logger.cpp Common.cpp
COMMON_OBJS = $(addprefix $(BUILD)/, $(COMMON_SRCS:.cpp=.o))
vpath %.cpp . test model $(COMMON)/src placer $(REPO)/host/src/sw_only/src

# DCT.cpp is sw_only's own transform, linked rather than copied: the field must round the same. Meow.
PLACER_SRCS = placer.cpp setup.cpp wirelength.cpp record_stream.cpp wa_fixed.cpp density.cpp step.cpp schedule.cpp def_writer.cpp main.cpp DCT.cpp
PLACER_OBJS = $(addprefix $(BUILD)/, $(PLACER_SRCS:.cpp=.o))
PLACER_LIB  = $(filter-out $(BUILD)/main.o, $(PLACER_OBJS))

# The 44 designs, as "<suite>/<name>"; a netlist file is named <suite>_<name> (no suite has a '_'). Meow.
DESIGNS      = $(shell cd $(REPO)/vck5000/tools && python3 -c 'import benchmarks; print(" ".join(sorted(benchmarks.BENCHMARKS)))')
NETLIST_DIR  = $(BUILD)/netlists
NETLISTS     = $(foreach d,$(DESIGNS),$(NETLIST_DIR)/$(subst /,_,$(d)).netlist)
suite_of     = $(firstword $(subst _, ,$(1)))

.PHONY: check-density-chain density-chain-xrt check-efield check-efield-aie check-geert-field geert-card check-wa-fixed check-device-loop device check-iteration-update check-top check-update-traffic check-database check-layout netlists placer check-placer check-bin-density check-overflow-map gradient-bench lane-model bank-fifo-model gather-read-model check-density-force check-separable-force check-record-stream hpwl-gradient-xrt clean check-top-full check-top-full-float check-aie-gradient card-aie-gradient
check-wa-fixed: $(BUILD)/sw_flat_place
	bash test/wa_fixed_check.sh

check-database: $(BUILD)/flat_database_check
	bash test/flat_database_check.sh

check-layout: $(BUILD)/slot_layout_check
	bash test/slot_layout_check.sh

netlists: $(NETLISTS)

placer: $(BUILD)/sw_flat_place

gradient-bench: $(BUILD)/gradient_bench

lane-model: $(BUILD)/lane_model

check-density-force: $(BUILD)/density_force_check
	bash test/density_force_check.sh

$(BUILD)/density_force_check.o: CPPFLAGS += -Ipacker
$(BUILD)/density_force_check: $(BUILD)/flat_database.o $(BUILD)/density_force_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# efield_CU's AXIS beat needs Vitis HLS's headers (header-only); its AIE stand-in is pl/test's. Meow.
check-efield: $(BUILD)/efield_check
	bash test/efield_check.sh

$(BUILD)/efield_check.o: CPPFLAGS += -I$(REPO)/pl/test -isystem $(HLS_INC) -Wno-unknown-pragmas -Wno-unused-label
$(BUILD)/efield_check: $(BUILD)/flat_database.o $(BUILD)/efield_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# #45: efield_aie_CU (the PL only moves data; aie/efield_math does the math) vs Placer::field_solve, the AIE lane in
# C++ and, with EFIELD_MATH_X86SIM set, the AIE graph in x86sim (test/efield_aie_check.sh). Meow.
check-efield-aie: $(BUILD)/efield_aie_check
	bash test/efield_aie_check.sh

$(BUILD)/efield_aie_check.o: CPPFLAGS += -I$(REPO)/pl/test -isystem $(HLS_INC) -Wno-unknown-pragmas -Wno-unused-label
$(BUILD)/efield_aie_check: $(BUILD)/flat_database.o $(BUILD)/efield_aie_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# #45: deposit -> field -> gather as one chain (test/density_chain.cpp), the kernel tops in g++ vs sw_flat at grid
# 1024, with a mutant per interface. density-chain-xrt builds the same checks as the card host (-DCHAIN_XRT). Meow.
check-density-chain: $(BUILD)/density_chain
	bash test/density_chain.sh

CHAIN_FLAGS = -Ipacker -I$(REPO)/pl/test -isystem $(HLS_INC) -Wno-unknown-pragmas -Wno-unused-label
$(BUILD)/density_chain.o: CPPFLAGS += $(CHAIN_FLAGS)
$(BUILD)/density_chain: $(BUILD)/flat_database.o $(BUILD)/density_chain.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

density-chain-xrt: $(BUILD)/density_chain_xrt
$(BUILD)/density_chain_xrt.o: test/density_chain.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CHAIN_FLAGS) -I$(XILINX_XRT)/include -DCHAIN_XRT $(CXXFLAGS) -c $< -o $@
$(BUILD)/density_chain_xrt: $(BUILD)/flat_database.o $(BUILD)/density_chain_xrt.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) -L$(XILINX_XRT)/lib -lxrt_coreutil -luuid -pthread

check-geert-field: $(PLACER_LIB) $(COMMON_OBJS) $(BUILD)/flat_database.o
	bash test/geert_field_check.sh

geert-card:
	bash test/geert_card.sh $(XCLBIN) $(if $(XCLBIN),$(RUNS))

gather-read-model: $(BUILD)/gather_read_model
	bash model/gather_read_model.sh

$(BUILD)/gather_read_model: $(BUILD)/flat_database.o $(BUILD)/gather_read_model.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-separable-force: $(BUILD)/separable_force_check
	bash test/separable_force_check.sh

$(BUILD)/separable_force_check: $(BUILD)/flat_database.o $(BUILD)/separable_force_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

bank-fifo-model: $(BUILD)/bank_fifo_model

$(BUILD)/bank_fifo_model: $(BUILD)/flat_database.o $(BUILD)/bank_fifo_model.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/lane_model: $(BUILD)/flat_database.o $(BUILD)/lane_model.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-bin-density: $(BUILD)/bin_density_check
	bash test/bin_density_check.sh

$(BUILD)/bin_density_check: $(BUILD)/flat_database.o $(BUILD)/bin_density_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-overflow-map: $(BUILD)/overflow_map_check
	bash test/overflow_map_check.sh

$(BUILD)/overflow_map_check: $(BUILD)/flat_database.o $(BUILD)/overflow_map_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/gradient_bench: $(BUILD)/flat_database.o $(BUILD)/gradient_bench.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-record-stream-float: $(BUILD)/record_stream_check
	WA_ARITH=float bash test/record_stream_check.sh

$(BUILD)/record_stream_check: $(BUILD)/flat_database.o $(BUILD)/record_stream_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# The R24 fixed-point CU (-DPL_WA_FIXED) vs sw_flat wa_arith = "fixed" at R24, and two device mutants
# (_m1: positions rounded, not floored; _m2: gradients truncated, not rounded) that must fail. ap_int.h from
# Vitis HLS's include directory (header-only; no Vitis tool runs). Meow.
HLS_INC     ?= /tools/Xilinx/Vitis_HLS/2022.2/include
FIXED_FLAGS  = -DPL_WA_FIXED -isystem $(HLS_INC) -Wno-unknown-pragmas
FIXED_CHECKS = $(BUILD)/record_stream_check_fixed $(BUILD)/record_stream_check_fixed_m1 $(BUILD)/record_stream_check_fixed_m2
check-record-stream: $(FIXED_CHECKS)
	WA_ARITH=fixed bash test/record_stream_check.sh

$(BUILD)/record_stream_check_fixed.o: test/record_stream_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
# Explicit, not a _m% pattern: a pattern also matches the .d files the -include below asks make to remake. Meow.
$(BUILD)/record_stream_check_fixed_m1.o: test/record_stream_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FIXED_FLAGS) -DPL_WA_FIXED_MUTANT=1 $(CXXFLAGS) -c $< -o $@
$(BUILD)/record_stream_check_fixed_m2.o: test/record_stream_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FIXED_FLAGS) -DPL_WA_FIXED_MUTANT=2 $(CXXFLAGS) -c $< -o $@
$(FIXED_CHECKS): $(BUILD)/record_stream_check_fixed%: $(BUILD)/flat_database.o $(BUILD)/record_stream_check_fixed%.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-aie-gradient: $(BUILD)/aie_gradient_check
	bash test/aie_gradient_check.sh

# The AIE pump runs threaded against the tile model (pl/test/wa_aie_model.hpp), which must round like the tile. Meow.
$(BUILD)/aie_gradient_check.o: CPPFLAGS += -Ipacker -I$(REPO)/aie/wa_group/src
$(BUILD)/aie_gradient_check.o: CXXFLAGS += -pthread -ffp-contract=off
$(BUILD)/aie_gradient_check: $(BUILD)/flat_database.o $(BUILD)/aie_gradient_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) -pthread $^ -o $@ $(LDLIBS)

# #45: the AIE gradient's cycle budget, a cycle-stepped model of the pump and the tiles on the real record stream,
# against the card's time per launch (test/aie_pump_sim.sh). Meow.
aie-pump-sim: $(BUILD)/aie_pump_sim
	bash test/aie_pump_sim.sh

$(BUILD)/aie_pump_sim.o: CPPFLAGS += -Ipacker
$(BUILD)/aie_pump_sim: $(BUILD)/flat_database.o $(BUILD)/aie_pump_sim.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# The same check on the card (vck): the gradient from hpwl_gradient_aie_CU_top and the wa_group graph through XRT,
# plus [5] card == tile model bit for bit. XCLBIN=<xclbin with both>; XRT_DEVICE_BDF picks the card. Meow.
card-aie-gradient: $(BUILD)/aie_gradient_card
	CHECK=$(abspath $(BUILD)/aie_gradient_card) AIE_GRADIENT_XCLBIN=$(abspath $(XCLBIN)) bash test/aie_gradient_check.sh

$(BUILD)/aie_gradient_card.o: test/aie_gradient_check.cpp
	$(CXX) $(CXXFLAGS) -pthread -ffp-contract=off $(CPPFLAGS) -Ipacker -I$(REPO)/aie/wa_group/src -DAIE_GRADIENT_XRT \
	    -I$(XILINX_XRT)/include -c $< -o $@
$(BUILD)/aie_gradient_card: $(BUILD)/flat_database.o $(BUILD)/aie_gradient_card.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) -pthread $^ -o $@ $(LDLIBS) -L$(XILINX_XRT)/lib -lxrt_coreutil -luuid

check-iteration-update: $(BUILD)/iteration_update_check
	bash test/iteration_update_check.sh

check-top-float: $(BUILD)/top_check
	WA_ARITH=float bash test/top_check.sh

$(BUILD)/top_check.o: CPPFLAGS += -Ipacker
$(BUILD)/top_check: $(BUILD)/flat_database.o $(BUILD)/top_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

# top.cpp with the R24 hpwl_gradient_CU vs sw_flat wa_arith = "fixed" at R24 (FIXED_FLAGS: below). Meow.
check-top: $(BUILD)/top_check_fixed
	WA_ARITH=fixed bash test/top_check.sh

# The full top (#45): DEPOSIT, the host's field solve, GATHER, with the field on, 30 launches + host mutants.
# check-top-full is the R24n36 build (the routed one), check-top-full-float the float gradient CU. Meow.
# TOP_DESIGNS="suite/name ..." picks the designs (default: the five in top_check.sh). Meow.
check-top-full: $(BUILD)/top_check_fixed
	WA_ARITH=fixed FIELD=on bash test/top_check.sh $(TOP_DESIGNS)
check-top-full-float: $(BUILD)/top_check
	WA_ARITH=float FIELD=on bash test/top_check.sh $(TOP_DESIGNS)

$(BUILD)/top_check_fixed.o: test/top_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/top_check_fixed: $(BUILD)/flat_database.o $(BUILD)/top_check_fixed.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

check-update-traffic: $(BUILD)/update_traffic_check
	bash test/update_traffic_check.sh

$(BUILD)/update_traffic_check: $(BUILD)/flat_database.o $(BUILD)/update_traffic_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/iteration_update_check.o: CPPFLAGS += -Ipacker
$(BUILD)/iteration_update_check: $(BUILD)/flat_database.o $(BUILD)/iteration_update_check.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

TARGET     ?= sw_emu
XILINX_XRT ?= /opt/xilinx/xrt
hpwl-gradient-xrt: $(BUILD)/hpwl_gradient_xrt
	TARGET=$(TARGET) bash test/hpwl_gradient_xrt.sh

$(BUILD)/hpwl_gradient_xrt.o: CPPFLAGS += -I$(XILINX_XRT)/include -Ipacker
$(BUILD)/hpwl_gradient_xrt: $(BUILD)/flat_database.o $(BUILD)/hpwl_gradient_xrt.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) -L$(XILINX_XRT)/lib -lxrt_coreutil -luuid -pthread

# The device loop: device_loop.cpp compiled twice, without XRT (top() in g++ only) and with it. Meow.
BACKEND ?= xrt
DEVICE_XRT_LIBS = -L$(XILINX_XRT)/lib -lxrt_coreutil -luuid -pthread
# WA_ARITH=fixed: the R24n36 builds (_fixed); FIELD=on: the full top (the field solve on the host between launches). Meow.
WA_ARITH ?= fixed
DEVICE_SUFFIX = $(if $(filter fixed,$(WA_ARITH)),_fixed)$(if $(filter xrt,$(BACKEND)),_xrt)
check-device-loop: $(BUILD)/device_loop_check$(DEVICE_SUFFIX)
	BACKEND=$(BACKEND) TARGET=$(TARGET) WA_ARITH=$(WA_ARITH) FIELD=$(FIELD) bash test/device_loop_check.sh $(DESIGNS)
check-device-loop-float:
	$(MAKE) check-device-loop WA_ARITH=float

device: $(BUILD)/sw_flat_device $(BUILD)/sw_flat_device_xrt

$(BUILD)/device_loop.o $(BUILD)/device_loop_check.o $(BUILD)/device_main.o: CPPFLAGS += -Ipacker
$(BUILD)/device_loop_xrt.o: device_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker -I$(XILINX_XRT)/include -DDEVICE_LOOP_XRT $(CXXFLAGS) -c $< -o $@
$(BUILD)/device_loop_check: $(BUILD)/flat_database.o $(BUILD)/device_loop_check.o $(BUILD)/device_loop.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
$(BUILD)/device_loop_check_xrt: $(BUILD)/flat_database.o $(BUILD)/device_loop_check.o $(BUILD)/device_loop_xrt.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)
$(BUILD)/sw_flat_device: $(BUILD)/flat_database.o $(BUILD)/device_main.o $(BUILD)/device_loop.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
$(BUILD)/sw_flat_device_xrt: $(BUILD)/flat_database.o $(BUILD)/device_main.o $(BUILD)/device_loop_xrt.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)
# The same four objects with the R24n36 gradient CU (FIXED_FLAGS). Meow.
$(BUILD)/device_loop_fixed.o: device_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/device_loop_fixed_xrt.o: device_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker -I$(XILINX_XRT)/include -DDEVICE_LOOP_XRT $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/device_loop_check_fixed.o: test/device_loop_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/device_loop_check_fixed: $(BUILD)/flat_database.o $(BUILD)/device_loop_check_fixed.o $(BUILD)/device_loop_fixed.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
$(BUILD)/device_loop_check_fixed_xrt: $(BUILD)/flat_database.o $(BUILD)/device_loop_check_fixed.o $(BUILD)/device_loop_fixed_xrt.o $(PLACER_LIB) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)

# placer_pl (#45): the three-kernel xclbin's loop (placer_pl_loop.cpp), R24n36 only. Without XRT the kernels run as
# their g++ models; efield_model.o is efield_CU on the AIE stand-in, in a unit of its own (real HLS headers).
#   make check-placer-pl [BACKEND=model|xrt] [FIELD=device|host] [DESIGNS=...]   test/placer_pl_check.sh
#   make placer-pl-host                                                          build/placer_pl_host[_xrt]
# Meow.
.PHONY: check-placer-pl placer-pl-host
PLACER_PL_SUFFIX = $(if $(filter xrt,$(BACKEND)),_xrt)
check-placer-pl: $(BUILD)/placer_pl_check$(PLACER_PL_SUFFIX)
	BACKEND=$(BACKEND) TARGET=$(TARGET) FIELD=$(FIELD) bash test/placer_pl_check.sh $(DESIGNS)
placer-pl-host: $(BUILD)/placer_pl_host $(BUILD)/placer_pl_host_xrt
$(BUILD)/efield_model.o: CPPFLAGS += $(CHAIN_FLAGS)
$(BUILD)/placer_pl_loop.o: placer_pl_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/placer_pl_loop_xrt.o: placer_pl_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker -I$(XILINX_XRT)/include -DPLACER_PL_XRT $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/placer_pl_check.o: test/placer_pl_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) -Ipacker $(FIXED_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/placer_pl_main.o: placer_pl_main.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
PLACER_PL_DEPS = $(BUILD)/flat_database.o $(BUILD)/efield_model.o $(PLACER_LIB) $(COMMON_OBJS)
$(BUILD)/placer_pl_check: $(BUILD)/placer_pl_check.o $(BUILD)/placer_pl_loop.o $(PLACER_PL_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
$(BUILD)/placer_pl_check_xrt: $(BUILD)/placer_pl_check.o $(BUILD)/placer_pl_loop_xrt.o $(PLACER_PL_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)
$(BUILD)/placer_pl_host: $(BUILD)/placer_pl_main.o $(BUILD)/placer_pl_loop.o $(PLACER_PL_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)
$(BUILD)/placer_pl_host_xrt: $(BUILD)/placer_pl_main.o $(BUILD)/placer_pl_loop_xrt.o $(PLACER_PL_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)

# full_card (#45): the same loop on full_card.xclbin (pl/synth/full_card, -DFULL_CARD): float, the field and the WL
# gradient on their AIE movers. wa_mover_model.o is the xclbin's own gradient kernel, from the commit its .xo was built
# at; WA_MOVER_SRC is that commit's tree (stage_host.sh sends it to a host without the git history).
#   make check-full-card [FULL_CARD_DESIGNS=ispd2005/adaptec1]   the offline gate, g++ models end to end: smoke, bit-exact
#                               loop, mutants (test/full_card_check.sh)
#   make full-card-xrt          build/full_card_{check,host}_xrt, the card's two programs
# Meow.
.PHONY: check-full-card full-card-xrt
WA_MOVER_REV  = af43960
WA_MOVER_SRC ?= $(BUILD)/wa_mover_src
WA_GIT_DIR   ?= /home/msears/phd/AIEplace/.git
check-full-card: $(BUILD)/full_card_check $(BUILD)/full_card_host
	bash test/full_card_check.sh $(FULL_CARD_DESIGNS)
full-card-xrt: $(BUILD)/full_card_check_xrt $(BUILD)/full_card_host_xrt
$(BUILD)/wa_mover_src/pl/test/wa_aie_model.hpp:
	@mkdir -p $(BUILD)/wa_mover_src
	git --git-dir=$(WA_GIT_DIR) archive $(WA_MOVER_REV) pl aie/wa_group/src | tar -xm -C $(BUILD)/wa_mover_src
FULL_CARD_FLAGS = -Ipacker -DFULL_CARD -Wno-unknown-pragmas
$(BUILD)/wa_mover_model.o: wa_mover_model.cpp $(WA_MOVER_SRC)/pl/test/wa_aie_model.hpp
	$(CXX) -I. -I$(WA_MOVER_SRC)/pl/src -I$(WA_MOVER_SRC)/pl/test -I$(WA_MOVER_SRC)/pl/synth/hpwl_gradient_aie_CU \
	    -I$(WA_MOVER_SRC)/aie/wa_group/src -DPL_AIE_TILES_PER_PLIO=28 $(CXXFLAGS) -ffp-contract=off -pthread -Wno-unknown-pragmas -c $< -o $@
$(BUILD)/full_card_field.o: efield_model.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CHAIN_FLAGS) -DFULL_CARD $(CXXFLAGS) -c $< -o $@
$(BUILD)/full_card_loop.o: placer_pl_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FULL_CARD_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/full_card_loop_xrt.o: placer_pl_loop.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FULL_CARD_FLAGS) -I$(XILINX_XRT)/include -DPLACER_PL_XRT $(CXXFLAGS) -c $< -o $@
$(BUILD)/full_card_check.o: test/placer_pl_check.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FULL_CARD_FLAGS) $(CXXFLAGS) -c $< -o $@
$(BUILD)/full_card_main.o: placer_pl_main.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(FULL_CARD_FLAGS) $(CXXFLAGS) -c $< -o $@
FULL_CARD_DEPS = $(BUILD)/flat_database.o $(BUILD)/full_card_field.o $(BUILD)/wa_mover_model.o $(PLACER_LIB) $(COMMON_OBJS)
$(BUILD)/full_card_check: $(BUILD)/full_card_check.o $(BUILD)/full_card_loop.o $(FULL_CARD_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) -pthread
$(BUILD)/full_card_host: $(BUILD)/full_card_main.o $(BUILD)/full_card_loop.o $(FULL_CARD_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) -pthread
$(BUILD)/full_card_check_xrt: $(BUILD)/full_card_check.o $(BUILD)/full_card_loop_xrt.o $(FULL_CARD_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)
$(BUILD)/full_card_host_xrt: $(BUILD)/full_card_main.o $(BUILD)/full_card_loop_xrt.o $(FULL_CARD_DEPS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS) $(DEVICE_XRT_LIBS)

check-placer: $(BUILD)/sw_flat_place
	bash test/placer_check.sh

$(BUILD)/sw_flat_place: $(BUILD)/flat_database.o $(PLACER_OBJS) $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(NETLIST_DIR)/%.netlist: $(BUILD)/export_netlist
	@mkdir -p $(NETLIST_DIR)
	$(BUILD)/export_netlist $(REPO)/host/benchmarks/$(call suite_of,$*)/$(patsubst $(call suite_of,$*)_%,%,$*) $@

$(BUILD)/flat_database_check: $(BUILD)/flat_database.o $(BUILD)/flat_database_check.o $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/slot_layout_check: $(BUILD)/flat_database.o $(BUILD)/slot_layout_check.o $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/export_netlist: $(BUILD)/flat_database.o $(BUILD)/export_netlist.o $(COMMON_OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/%.o: %.cpp
	@mkdir -p $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

-include $(wildcard $(BUILD)/*.d)

clean:
	rm -rf $(BUILD)
