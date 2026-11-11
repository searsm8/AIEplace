# pl/synth/hpwl_fixed -- fixed-point WA beat-loop prototype (#45, REPORT_45_wa_fixed_hardware_20261110.md).
#
#   make check            the HLS C vs host/sw_flat/placer/wa_fixed.cpp, bit for bit (check.sh: 4 designs)
#   make csynth           C-synthesis of every variant at 4.0 and 3.33 ns (synth.sh; needs Vitis HLS)
#
# The harness links sw_flat's placer objects, built by its own Makefile, minus wa_fixed.o: the model is
# compiled here instead, through model_capture.cpp. Meow.

REPO    := ../../..
SW_FLAT := $(REPO)/host/sw_flat
BUILD   := build
HLS_INC ?= /tools/Xilinx/Vitis_HLS/2022.2/include

CXX      ?= g++
CPPFLAGS  = -I. -I$(SW_FLAT) -I$(REPO)/pl/src -I$(REPO)/host/src/common/include -I$(REPO)/third_party/tabulate/include \
            -I$(REPO)/host/src/sw_only/include -isystem $(HLS_INC)
CXXFLAGS  = -std=c++2a -O2 -g -MMD -MP -Wno-unknown-pragmas

SW_FLAT_OBJS = $(addprefix $(SW_FLAT)/build/, flat_database.o placer.o setup.o wirelength.o record_stream.o density.o step.o \
               schedule.o DCT.o DataBase.o DesignReader.o Grid.o Net.o Logger.o Common.o)

.PHONY: check csynth clean
check: $(BUILD)/wa_fixed_check
	bash check.sh

$(SW_FLAT_OBJS) &:
	$(MAKE) -C $(SW_FLAT) $(patsubst $(SW_FLAT)/%,%,$(SW_FLAT_OBJS))

$(BUILD)/%.o: %.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -fopenmp -c $< -o $@

# Serial on purpose: the capture order is the model's loop order. Meow.
$(BUILD)/model_capture.o: model_capture.cpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@

$(BUILD)/wa_fixed_check: $(BUILD)/wa_fixed_check.o $(BUILD)/model_capture.o $(SW_FLAT_OBJS)
	$(CXX) -fopenmp -no-pie $^ -o $@ -lstdc++fs -ldl

$(BUILD):
	mkdir -p $@

csynth:
	bash synth.sh

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/*.d)
