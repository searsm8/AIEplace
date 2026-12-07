# pl/card/Makefile -- run a field solve on the VCK5000 by hand, and read back its resources, runtime and energy. Meow.
#
#   make run-vck  DESIGN=geert|efield [RUNS=3] [LOOP_S=30] [PROFILE=1] [XCLBIN=<path in kit>]
#   make report   [DESIGNS="geert efield"]   resources, runtime and energy per field solve, side by side
#   make analyzer DESIGN=...     vitis_analyzer on the build summaries + the newest run's run_summary
#   make log      DESIGN=...     the newest run's log;  make runs DESIGN=...  lists all runs
#   make kit      DESIGN=...     (cluster, once) copy the built kit from SHARED_KITS into ~/<kit>
#   make publish-kit DESIGN=...  (Mark) refresh SHARED_KITS/<kit> from ~/<kit>
#
# Works from WSL and from the cluster. On the cluster (hostname hacc-*) the commands run there directly; from anywhere
# else they go over ssh (CARD_HOST for the run, FILES_HOST for reading files; both share the NFS home), and report and
# analyzer first copy what they read into build/card/<design>/ (analyzer then opens in WSLg, so no X forwarding). Meow.
#
# The xclbins are built and staged by pl/synth/<geert_field|efield_card>/{stage,build}.sh into a kit: the xclbin plus
# the source tree it was built from, so the card host matches it. This file only runs and reads them. Runs write into
# the kit, so each user runs from their own copy in KIT_HOME (default $HOME); `make kit` makes it from the
# world-readable SHARED_KITS (Mark's home is private). From WSL, run-vck first copies this checkout's card hosts
# (host/sw_flat/test) into the kit; on the cluster the kit's own are used. Meow.

SHELL := /bin/bash
DESIGN ?= geert
DESIGNS ?= geert efield
RUNS ?= 3
LOOP_S ?= 30
PROFILE ?= 1
XCLBIN ?=
CARD_HOST ?= vck
FILES_HOST ?= build
KIT_HOME ?= $(HOME)
SHARED_KITS ?= /pub/scratch/msears/card_kits
VITIS ?= /tools/Xilinx/Vitis/2022.2

ifeq ($(DESIGN),geert)
KIT ?= geert_card
CARD_SCRIPT := pl/synth/geert_field/run_card.sh
HW := build/geert_field/hw
XCLBIN_FILE := $(HW)/geert_field.xclbin
AIE_WORK := /pub/scratch/msears/geert_field/Work
SUMMARIES := geert_field.xsa.link_summary density_accelerator.xo.compile_summary $(AIE_WORK)/TopGraph.aiecompile_summary
else ifeq ($(DESIGN),efield)
# 8820653, the final efield_CU (2.69 ms, REPORT_45_efield_CU_final_20261125.md). ~/efield_card holds older builds
# whose default xclbin has 2 DDR ports, not the 4 this host binds: XRT segfaults in set_arg on that pair. Meow.
KIT ?= efield_card_v7
CARD_SCRIPT := pl/synth/efield_card/run_card.sh
HW := build/efield_card/hw
XCLBIN_FILE := $(HW)/efield_card.xclbin
# v++ link and AIE compile both ran in /pub/scratch; the routed reports were copied into the kit. Meow.
AIE_WORK := /pub/scratch/msears/efield_card_v7/Work
SUMMARIES := /pub/scratch/msears/efield_card_v7/efield_card.xsa.link_summary efield_CU_top.xo.compile_summary \
    $(AIE_WORK)/efield_graph.aiecompile_summary
else
$(error DESIGN must be geert or efield, not '$(DESIGN)')
endif

KIT_DIR := $(KIT_HOME)/$(KIT)
HERE := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))
REPO := $(abspath $(HERE)/../..)
LOCAL_OUT := $(REPO)/build/card/$(DESIGN)
HOSTNAME := $(shell hostname)
ON_CLUSTER := $(filter hacc-%,$(HOSTNAME))
# The cards sit in hacc-gpu-u55c-01 (ssh alias vck); device 0 there is a U55C, run_card.sh picks the VCK5000. Meow.
ON_CARD_HOST := $(filter hacc-gpu-u55c-01%,$(HOSTNAME))
# Where this host sees the kit's files: the kit itself on the cluster, fetch.sh's mirror of it elsewhere. Meow.
ROOT := $(if $(ON_CLUSTER),,$(LOCAL_OUT)/mirror)
SSH := ssh -o BatchMode=yes
CARD_HOSTS_SRC := $(addprefix $(REPO)/host/sw_flat/test/,geert_card.cpp efield_card.cpp card_bench.hpp)
# Strips Windows paths with spaces that WSL appends, which break Vitis tools. Meow.
CLEAN_PATH = PATH=$$(echo "$$PATH" | tr ':' '\n' | grep -v '^/mnt/' | paste -sd:)
RUN_ARGS = $(KIT_DIR) $(CARD_SCRIPT) $(RUNS) $(PROFILE) $(LOOP_S) $(XCLBIN)
# What a run needs, without runs, logs and what only a relink would read; set -f keeps the patterns literal. Meow.
PUBLISH_CMD = set -f; mkdir -p $(SHARED_KITS)/$(KIT) && rsync -a --delete --delete-excluded --exclude=runs/ --exclude=*.log \
    --exclude=*.out --exclude=scratch/ --exclude=.ipcache/ --exclude=.Xil/ --exclude=host/sw_flat/build/ --exclude=*.xsa --exclude=libadf.a \
    $(KIT_DIR)/ $(SHARED_KITS)/$(KIT)/ && chmod -R a+rX $(SHARED_KITS) && du -sh $(SHARED_KITS)/$(KIT)

.PHONY: help run-vck push-hosts report report-args analyzer log runs fetch kit publish-kit

help:
	@grep -E '^#   make' $(firstword $(MAKEFILE_LIST)) | cut -c3-
	@echo "now: DESIGN=$(DESIGN) KIT=$(KIT_DIR) $(if $(ON_CLUSTER),on cluster ($(HOSTNAME)),via ssh $(CARD_HOST)/$(FILES_HOST))"

report-args:
	@echo "$(DESIGN)=$(ROOT)$(KIT_DIR)/$(HW),$(ROOT)$(AIE_WORK)/reports,$(ROOT)$(KIT_DIR)/runs"

report:
	@args=; for design in $(DESIGNS); do \
	    $(if $(ON_CLUSTER),,$(MAKE) -s fetch DESIGN=$$design > /dev/null || exit 1;) \
	    args="$$args $$($(MAKE) -s report-args DESIGN=$$design)"; \
	done; python3 $(HERE)report.py $$args

ifneq ($(ON_CARD_HOST),)
run-vck:
	bash $(HERE)run.sh $(RUN_ARGS)
else ifneq ($(ON_CLUSTER),)
run-vck:
	@echo "run-vck needs the card host: ssh $(CARD_HOST) and run make there"; exit 1
else
run-vck: push-hosts
	$(SSH) $(CARD_HOST) bash --noprofile --norc -s -- $(RUN_ARGS) < $(HERE)run.sh
push-hosts:
	scp -q -o BatchMode=yes $(CARD_HOSTS_SRC) $(FILES_HOST):$(KIT_DIR)/host/sw_flat/test/
endif

ifneq ($(ON_CLUSTER),)
kit:
	@if [[ -d $(KIT_DIR) ]]; then echo "$(KIT_DIR) exists already; delete it first to recopy"; \
	else rsync -a $(SHARED_KITS)/$(KIT)/ $(KIT_DIR)/ && echo "copied $(SHARED_KITS)/$(KIT) to $(KIT_DIR)"; fi
publish-kit:
	@$(PUBLISH_CMD)
NEWEST_RUN = $$(ls -d $(KIT_DIR)/runs/*/ | tail -1)
log:
	@cat $(NEWEST_RUN)run.log
runs:
	@ls -1 $(KIT_DIR)/runs/ 2>/dev/null | while read r; do echo "$$r  $$(grep -m1 -E '^(PASS|FAIL)' $(KIT_DIR)/runs/$$r/run.log)"; done
analyzer:
	$(CLEAN_PATH); source $(VITIS)/settings64.sh && vitis_analyzer $(foreach s,$(SUMMARIES),$(if $(filter /%,$(s)),$(s),$(KIT_DIR)/$(HW)/$(s))) \
	    $$(ls $(NEWEST_RUN)*summary 2>/dev/null) &
else
kit:
	@echo "make kit is for the cluster; from WSL the kits are already in ~ on the server"
publish-kit:
	@echo '$(PUBLISH_CMD)' | $(SSH) $(FILES_HOST) bash --noprofile --norc -s
log:
	@$(SSH) $(FILES_HOST) 'cat $$(ls -d $(KIT_DIR)/runs/*/ | tail -1)run.log'
runs:
	@$(SSH) $(FILES_HOST) 'cd $(KIT_DIR)/runs 2>/dev/null || { echo no runs yet; exit; }; for r in *; do echo "$$r  $$(grep -m1 -E "^(PASS|FAIL)" $$r/run.log)"; done'
fetch:
	@mkdir -p $(LOCAL_OUT) && FILES_HOST=$(FILES_HOST) bash $(HERE)fetch.sh $(KIT_DIR) $(HW) $(LOCAL_OUT) $(XCLBIN_FILE) $(SUMMARIES) > $(LOCAL_OUT).files
	@echo "fetched into $(LOCAL_OUT)/mirror:"; cat $(LOCAL_OUT).files
analyzer: fetch
	(cd $(LOCAL_OUT) && $(CLEAN_PATH); source $(VITIS)/settings64.sh && setsid vitis_analyzer $$(cat $(LOCAL_OUT).files)) \
	    > $(LOCAL_OUT)/analyzer.log 2>&1 < /dev/null &
	@echo "vitis_analyzer starting (~30 s); its log: $(LOCAL_OUT)/analyzer.log"
endif
