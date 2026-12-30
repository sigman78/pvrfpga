# Top-level build. Every tool comes from .tools/ and .venv/ (`make bootstrap`).
SHELL := bash
.DEFAULT_GOAL := help

ROOT  := $(CURDIR)
TOOLS := $(ROOT)/.tools

# .venv/bin goes first: oss-cad-suite ships its own python3, which would
# otherwise shadow the venv and break cocotb. Keep in sync with scripts/env.sh.
export PATH := $(ROOT)/.venv/bin:$(TOOLS)/bin:$(TOOLS)/oss-cad-suite/bin:$(PATH)
export UV_CACHE_DIR := $(TOOLS)/cache/uv
export UV_PYTHON_INSTALL_DIR := $(TOOLS)/python
export UV_PYTHON_PREFERENCE := only-managed

# FAST=1: yosys and nextpnr of ecp5-fast-tools (https://github.com/sigman78/ecp5-fast-tools), in one folder for all projects of this PC.
# The number is their version. Everything else still comes from .tools/.
ECP5_FAST := $(HOME)/.local/share/ecp5-fast/1
ifdef FAST
  ifeq ($(wildcard $(ECP5_FAST)/bin/nextpnr-ecp5),)
    $(error FAST=1 needs the tools in $(ECP5_FAST): https://github.com/sigman78/ecp5-fast-tools)
  endif
  export PATH := $(ROOT)/.venv/bin:$(ECP5_FAST)/bin:$(PATH)
  PNR_FAST := --router fast --parallel-refine
endif

BUILD     := build
TOP       := top_ulx3s
LPF       := boards/ulx3s/ulx3s_v20.lpf
FT_LPF    := boards/ulx3s/ft245.lpf
# The pins of the FT232H link (docs/ft232h-link.md), and its test design (`make loop`), a top of its own.
LOOP_TOP  := top_ft245_loop
LOOP_RTL  := boards/ulx3s/$(LOOP_TOP).sv boards/ulx3s/ft245_pads.sv boards/ulx3s/pll_sys.sv
BOARD_RTL := $(filter-out boards/ulx3s/$(LOOP_TOP).sv,$(sort $(wildcard boards/ulx3s/*.sv)))
RTL       := $(shell find rtl -name '*.sv' | sort)

# Port declarations of the ECP5 primitives (PLL, DDR cells), for lint only.
ECP5_CELLS := $(TOOLS)/oss-cad-suite/share/yosys/ecp5/cells_bb.v

# ULX3S 85F: LFE5U-85F-6BG381C
NEXTPNR_DEVICE := --85k --package CABGA381 --speed 6
# Where the block RAMs of the frame's memories go (the file says why).
FLOORPLAN ?= scripts/ram_floorplan.py

# Baud rate of the USB serial link: 3 Mbaud is the most the board's USB chip does. To try
# another: make -B bit UART_BAUD=1000000, and --baud 1000000 for the programs in sw/host.
UART_BAUD ?= 3000000
# System clock: 500 MHz / SYS_DIV. 6 is 83.3 MHz, 5 is 100 MHz, 8 is 62.5 MHz (boards/ulx3s/pll_sys.sv).
# The SDRAM pin timing below belongs to this choice and has to be measured again for another.
# 83.3 MHz since the tile renderer is in: with it the design places at 84 to 98 MHz (16 seeds,
# none at 100; docs/hist/2026-12-20-renderer-in-the-design.md). Without the renderer 100 MHz
# was met and run on the board: make bit SYS_DIV=5 SDRAM_PHASE_DEG=234.
SYS_DIV ?= 6
# SDRAM pin timing, see boards/ulx3s/sdram_pads.sv and scripts/sdram_scan.py.
SDRAM_PHASE_DEG  ?= 255
SDRAM_READ_DELAY ?= 6
# Place and route starts from a random arrangement, and the clock frequency it
# reaches varies by several percent with the seed of that randomness. If a
# build misses the clock frequency by a little, another seed may well meet it:
#   make bit SEED=1
# (With batches of tiles in, the first 16 all meet 83.33 MHz with the suite's tools, 84.9 to 93.6; 3 gives 88.6: docs/hist/2026-12-30-batches-of-tiles.md.
# Not placed with FAST=1 since; before, 7 of 8 did, and 4 did not.)
SEED ?= 3

# Delay on the FT232H link's inputs, in steps of about 25 ps, 0 to 127 (boards/ulx3s/ft245_pads.sv).
# On the board 0 to 96 work and 127 does not.
FT_DELAY ?= 32

# The FPGA takes a byte from the FT232H every so many clocks of 60 MHz (rtl/host/ft245_bus.sv; a power of two).
# 4: 14.8 MB/s. With 2 bytes are lost, with 1 the FT232H hangs, on this breakout and these wires.
FT_READ_CLOCKS ?= 4

# The FT232H link in the main design: 1 with it, 0 without (its pins then do nothing).
#   make -B bit FT_LINK=0
FT_LINK ?= 1

# How many lint runs, test files and formal jobs to run side by side.
JOBS ?= $(shell nproc)

.PHONY: help bootstrap docs diagrams lint synth pnr seeds bit prog flash loop loop-prog sim sim-render view ref live test formal check clean

# A recipe that fails leaves no target behind. Without this, place and route
# that misses the clock frequency still writes its result, and the next
# `make bit` would pack that into a bitstream without a word.
.DELETE_ON_ERROR:

help:
	@echo "setup:   bootstrap  docs (vendor PDFs into docs/vendor/)"
	@echo "         diagrams (render docs/diagrams/*.mmd, see scripts/bootstrap_diagrams.sh)"
	@echo "checks:  lint  sim  ref  test  formal  check (= all five); run side by side, JOBS=N to limit"
	@echo "         ref builds the reference model (build/ref/pvr_ref) and runs its own checks"
	@echo "         test and formal pass over what has not changed since it passed; FRESH=1 runs all"
	@echo "view:    live window showing the simulated video output (needs libsdl2-dev)"
	@echo "build:   synth  pnr  bit;  seeds (place with 8 seeds, print each one's worst path)"
	@echo "         FAST=1 with any of them: patched yosys and nextpnr, less time (see ECP5_FAST in the Makefile)"
	@echo "board:   prog (load into SRAM, lost at power-off)  flash (write SPI flash)"
	@echo "FT232H:  loop (the link's test design, 4 seeds, pin cells checked)  loop-prog (load it)"
	@echo "drawing: live (build/ref/pvr_live, the showcase through the graphics API: hostlink.py live shows it)"
	@echo "other:   clean"

bootstrap:
	./scripts/bootstrap.sh

docs:
	./scripts/fetch_docs.sh

# Block diagrams: Mermaid sources rendered to SVG. The SVG files are committed;
# the renderer is only needed to change one (scripts/bootstrap_diagrams.sh).
MMDC     := $(TOOLS)/mermaid/node_modules/.bin/mmdc
DIAGRAMS := $(patsubst %.mmd,%.svg,$(sort $(wildcard docs/diagrams/*.mmd)))

diagrams: $(DIAGRAMS)

docs/diagrams/%.svg: docs/diagrams/%.mmd docs/diagrams/mermaid.json
	@test -x $(MMDC) || { echo "Mermaid renderer not installed: run scripts/bootstrap_diagrams.sh"; exit 1; }
	PATH="$(TOOLS)/node/bin:$$PATH" PUPPETEER_CACHE_DIR=$(TOOLS)/cache/puppeteer \
	    $(MMDC) -q -c docs/diagrams/mermaid.json -b white -i $< -o $@
	@# Labels are plain SVG text (htmlLabels off in mermaid.json), one element
	@# per word with the space in front. Viewers other than browsers drop that
	@# space unless the file asks for white space to be kept.
	sed -i '0,/<svg /s//<svg xml:space="preserve" /' $@

# --- host-side checks ---------------------------------------------------------

# Lints the board top, then every rtl/ module on its own, with and without the
# formal properties (JOBS at a time). Relies on one module per file, named
# after the file. Vendor files are waived in boards/ulx3s/lint.vlt.
lint:
	verilator --lint-only -Wall --top-module $(TOP) boards/ulx3s/lint.vlt \
	    $(BOARD_RTL) $(RTL) -v $(ECP5_CELLS)
	verilator --lint-only -Wall --top-module $(LOOP_TOP) boards/ulx3s/lint.vlt \
	    $(LOOP_RTL) $(RTL) -v $(ECP5_CELLS)
	@for f in $(RTL); do echo "$$f"; echo "$$f -DFORMAL"; done | xargs -P $(JOBS) -L 1 bash -c \
	    'verilator --lint-only -Wall $$1 --top-module $$(basename $$0 .sv) $(RTL) || { echo "lint failed: $$0 $$1"; exit 1; }'
	@echo "lint: $(words $(RTL)) modules, each with and without FORMAL"
	verilator --lint-only -Wall --top-module top_sim sim/verilator/top_sim.sv $(RTL)

# With the graphics API and the showcase drawn through it (sw/pvr/), which is one of the model's scenes too.
LIVE_MAIN := sw/pvr/live.cpp
REF_SRC := $(sort $(wildcard sim/ref_model/*.cpp)) $(filter-out $(LIVE_MAIN),$(sort $(wildcard sw/pvr/*.cpp)))
REF_HDR := $(sort $(wildcard sim/ref_model/*.hpp sw/pvr/*.hpp))
REF_INC := -Isim/ref_model -Isw/pvr

# The video simulator is built twice from the same sources: headless for
# `make sim`, and with the SDL2 window for `make view`.
SIM_VIDEO_SRC  := sim/verilator/top_sim.sv $(RTL) sim/verilator/main_sdl.cpp
VERILATE_VIDEO := verilator --cc --exe --build -j 0 -Wall -O3 --top-module top_sim -o sim_video

sim:
	@mkdir -p $(BUILD)/sim/video
	$(VERILATE_VIDEO) -Mdir $(BUILD)/sim/video -CFLAGS "-O2" $(SIM_VIDEO_SRC)
	$(BUILD)/sim/video/sim_video --headless --frames 2 --dump $(BUILD)/sim/video/frame.ppm
	$(MAKE) sim-render

# The tile renderer's hardware against the reference model, whole frames
# (sim/verilator/tb_render.cpp). RENDER_SCENES are the frames `make sim` draws.
RENDER_SCENES ?= empty:1 blocks:1 plain:1 plain:2 small:1 town:1 street:1 street:2 halls:1 halls:28 random:2 demo:100 switches:1 live:30 mesh:1 fine:1 large:1 looks:1 odd:3 decals:1 decals:2 wraps:1 levels:1 glass:1 glass:2 overlays:1 overlays:2 sprites:1 sprites:2 leaves:1 leaves:2 leaves:3 forest:1 forest:20 pairs:1 pairs:5 pairs:6 halls:41 halls:61 combines:1 combines:5 combines:6 fades:1 corners:1 tilts:1 tilts:2
# and these once more with another reader taking three quarters of the memory's time.
RENDER_LOADED ?= plain:1 demo:100 town:1 street:3 halls:4 live:7 mesh:2 glass:3 overlays:3 sprites:3 leaves:4 pairs:7 halls:44 combines:7 corners:1
# and these with the display's reads while the PC sends the next frame, as hostlink.py live does.
RENDER_LIVE ?= lagoon:310 lagoon:530
# and these cut into batches of tiles, by columns with the display's reads and the PC sending, and by rows. Some begin and end in the middle of a
# column or row, some with translucent triangles; the first has frames drawn into textures before it.
RENDER_BATCHES ?= live:30 lagoon:310 glass:1 overlays:1 sprites:1 leaves:2 forest:1 pairs:5 town:1 mesh:1 plain:1
RENDER_SRC := sim/verilator/tb_render.sv $(RTL) sim/models/sdram_model.sv sim/verilator/tb_render.cpp \
              $(filter-out sim/ref_model/main.cpp sim/ref_model/test.cpp,$(REF_SRC))

$(BUILD)/sim/render/tb_render: $(RENDER_SRC) $(REF_HDR) Makefile
	@mkdir -p $(BUILD)/sim/render
	verilator --cc --exe --build -j 0 -Wall -Wno-fatal -O3 --assert --public-flat-rw --timescale 1ns/1ps --top-module tb_render \
	    -Mdir $(BUILD)/sim/render -o tb_render -CFLAGS "-O2 -std=c++20 -I$(CURDIR)/sim/ref_model -I$(CURDIR)/sw/pvr" \
	    $(abspath $(RENDER_SRC)) > $(BUILD)/sim/render/build.log 2>&1 || { tail -40 $(BUILD)/sim/render/build.log; exit 1; }

# (scripts/render_parts.sh: in parts that run side by side)
define RENDER_LINES
$(RENDER_SCENES) -o $(BUILD)/sim/render
$(RENDER_LOADED) -load 2
$(RENDER_LIVE) -load 1 -upload 24000
$(RENDER_BATCHES) -batches 700 -columns -load 1 -upload 24000
$(RENDER_BATCHES) -batches 600
endef
export RENDER_LINES

sim-render: $(BUILD)/sim/render/tb_render
	@echo "$$RENDER_LINES" | scripts/render_parts.sh $< $(BUILD)/sim/render $(JOBS)

view:
	@pkg-config --exists sdl2 || \
	    { echo "SDL2 development files not found: sudo apt install libsdl2-dev"; exit 1; }
	@mkdir -p $(BUILD)/sim/view
	$(VERILATE_VIDEO) -Mdir $(BUILD)/sim/view \
	    -CFLAGS "-O2 -DHAVE_SDL $$(pkg-config --cflags sdl2)" \
	    -LDFLAGS "$$(pkg-config --libs sdl2)" $(SIM_VIDEO_SRC)
	$(BUILD)/sim/view/sim_video

# Each test file builds in its own directory, so they can run side by side.
# A test file is passed over while nothing it reads has changed since it last
# passed (sim/cocotb/conftest.py keeps the list); FRESH=1 runs them all.
FRESH ?=

# (test_gl.py draws on the reference model. worksteal: a worker that has nothing left takes from the others, or the core's parts wait behind each other.)
test: $(BUILD)/ref/pvr_ref
	pytest -n $(JOBS) --dist worksteal $(if $(FRESH),--fresh)

# One proof job per .sby file, JOBS at a time; sby runs the tasks inside a file
# side by side too. It is started without make's MAKEFLAGS: with them it takes
# itself for a part of this make's job pool, which a plain recipe line has no
# way into, and runs its tasks one after another. A job that passes leaves build/formal/<name>.ok behind and is
# passed over until its .sby file, a file in its [files] section or the
# toolchain changes. A job that fails makes the target fail once all have
# finished.
#   make formal SBY=formal/pipe_reg.sby      one file only
#   make formal FRESH=1                      all of them, changed or not
SBY ?= $(sort $(wildcard formal/*.sby))
FORMAL_OK := $(patsubst formal/%.sby,$(BUILD)/formal/%.ok,$(SBY))
sby_files  = $(shell awk '/^\[files\]/ {f=1; next} /^\[/ {f=0} f && NF && substr($$1,1,1) != "\#" {print $$NF}' $(1))

define formal_needs
$(BUILD)/formal/$(1).ok: formal/$(1).sby $(call sby_files,formal/$(1).sby) $(wildcard $(TOOLS)/oss-cad-suite/VERSION)
endef
$(foreach s,$(SBY),$(eval $(call formal_needs,$(basename $(notdir $(s))))))

$(BUILD)/formal/%.ok:
	@echo "$*" >> $(BUILD)/formal/ran
	@set -o pipefail; env -u MAKEFLAGS -u MFLAGS sby -f --prefix $(BUILD)/formal/$* formal/$*.sby \
	    | grep --line-buffered -E "DONE|reached cover|failed assertion|ERROR"
	@touch $@

formal:
	@mkdir -p $(BUILD)/formal
	@: > $(BUILD)/formal/ran
	@$(MAKE) -s -k -j $(JOBS) $(if $(FRESH),-B) $(FORMAL_OK)
	@echo "formal: pass, $(words $(SBY)) job files; run now: $$(sort $(BUILD)/formal/ran | xargs echo | sed 's/^$$/none (nothing they read has changed)/')"

# The reference model of the renderer (sim/ref_model/): built with the host's
# compiler, then its own checks. `build/ref/pvr_ref list` shows its scenes,
# `build/ref/pvr_ref run boxes -o boxes.ppm` draws one and prints what it cost.

REF_CXX := $(CXX) -std=c++20 -O2 -Wall -Wextra -Wpedantic $(REF_INC)
REF_OBJ := $(patsubst %.cpp,$(BUILD)/ref/obj/%.o,$(REF_SRC))
$(BUILD)/ref/obj/%.o: %.cpp $(REF_HDR)
	@mkdir -p $(dir $@)
	$(REF_CXX) -c -o $@ $<

$(BUILD)/ref/pvr_ref: $(REF_OBJ)
	$(REF_CXX) -o $@ $^

# The showcase live, through the graphics API (docs/graphics-api.md): hostlink.py live runs it.
$(BUILD)/ref/pvr_live: $(filter-out %/main.o %/test.o,$(REF_OBJ)) $(BUILD)/ref/obj/$(LIVE_MAIN:.cpp=.o)
	$(REF_CXX) -o $@ $^

live: $(BUILD)/ref/pvr_live

ref: $(BUILD)/ref/pvr_ref sim/ref_model/golden/pixel_vectors.txt
	$< test sim/ref_model/golden/pixel_vectors.txt

check: lint sim ref test formal

# --- bitstream ----------------------------------------------------------------

synth: $(BUILD)/$(TOP).json
pnr:   $(BUILD)/$(TOP).config
bit:   $(BUILD)/$(TOP).bit

$(BUILD)/$(TOP).json: $(BOARD_RTL) $(RTL)
	@mkdir -p $(BUILD)
	yosys -m slang -q -l $(BUILD)/yosys.log \
	    -p "read_slang --top $(TOP) -G SYS_DIV=$(SYS_DIV) -G UART_BAUD=$(UART_BAUD) -G SDRAM_PHASE_DEG=$(SDRAM_PHASE_DEG) -G SDRAM_READ_DELAY=$(SDRAM_READ_DELAY) -G FT_LINK=$(FT_LINK) -G FT_DELAY=$(FT_DELAY) -G FT_READ_CLOCKS=$(FT_READ_CLOCKS) $^ $(ECP5_CELLS); \
	        synth_ecp5 -top $(TOP) -json $@"

# Place and route with several seeds side by side, and print each one's worst
# path on the system clock, then the registers where the slow paths end over
# all the seeds (scripts/seed_table.py): how much of the timing is the design
# and how much the luck of one placement.
#   make seeds            make seeds SEEDS="1 2 3"
# A placement that takes longer than SEED_LIMIT is stopped and left out: the placer has been seen to hang.
SEEDS ?= 1 2 3 4 5 6 7 8
SEED_LIMIT ?= 15m

seeds: $(BUILD)/$(TOP).json $(LPF) $(FT_LPF) $(FLOORPLAN)
	@mkdir -p $(BUILD)/seeds
	@for n in $(SEEDS); do \
	    timeout $(SEED_LIMIT) nextpnr-ecp5 $(NEXTPNR_DEVICE) $(PNR_FAST) --json $< --lpf $(LPF) --lpf $(FT_LPF) --seed $$n --pre-place $(FLOORPLAN) \
	        --textcfg $(BUILD)/seeds/$$n.config --report $(BUILD)/seeds/$$n.json --detailed-timing-report \
	        -q -l $(BUILD)/seeds/$$n.log > /dev/null 2>&1 & \
	done; wait
	@python scripts/seed_table.py $(patsubst %,$(BUILD)/seeds/%.log,$(SEEDS))

$(BUILD)/$(TOP).config: $(BUILD)/$(TOP).json $(LPF) $(FT_LPF) $(FLOORPLAN) scripts/ft245_pins.py
	timeout $(SEED_LIMIT) nextpnr-ecp5 $(NEXTPNR_DEVICE) $(PNR_FAST) --json $< --lpf $(LPF) --lpf $(FT_LPF) --seed $(SEED) --pre-place $(FLOORPLAN) \
	    --textcfg $@ --report $(BUILD)/$(TOP).report.json -q -l $(BUILD)/nextpnr.log
	@grep -E "TRELLIS_(FF|COMB|IO):|DP16KD:|MULT18X18D:|EHXPLLL:" $(BUILD)/nextpnr.log | tail -n 6
	@grep -E "Max frequency" $(BUILD)/nextpnr.log | tail -n 4
	$(if $(filter 1,$(FT_LINK)),python scripts/ft245_pins.py --lpf $(FT_LPF) --delay $(FT_DELAY) $@)

$(BUILD)/$(TOP).bit: $(BUILD)/$(TOP).config
	ecppack --compress $< $@

# The board is shared with other projects: `fpga-lease` says who has it, and stops this if it is somebody else (`fpga-lease --help`).
BOARD_IS_OURS = ! command -v fpga-lease > /dev/null || fpga-lease guard

prog: $(BUILD)/$(TOP).bit
	@$(BOARD_IS_OURS)
	openFPGALoader -b ulx3s $<

flash: $(BUILD)/$(TOP).bit
	@$(BOARD_IS_OURS)
	openFPGALoader -b ulx3s -f $<

# The FT232H link's test design (docs/ft232h-link.md, step 4). Its registers
# sit in the pin cells, so the pins' timing is the same for every seed and in
# every design that has the link; scripts/ft245_pins.py checks that they do and
# prints the arithmetic. The seeds are for the logic behind them. The bitstream
# is seed 1's.
LOOP_SEEDS ?= 1 2 3 4

loop: $(BUILD)/$(LOOP_TOP).bit

$(BUILD)/$(LOOP_TOP).json: $(LOOP_RTL) $(RTL)
	@mkdir -p $(BUILD)
	yosys -m slang -q -l $(BUILD)/loop_yosys.log \
	    -p "read_slang --top $(LOOP_TOP) -G SYS_DIV=$(SYS_DIV) -G UART_BAUD=$(UART_BAUD) -G FT_DELAY=$(FT_DELAY) -G FT_READ_CLOCKS=$(FT_READ_CLOCKS) $^ $(ECP5_CELLS); \
	        synth_ecp5 -top $(LOOP_TOP) -json $@"

$(BUILD)/$(LOOP_TOP).config: $(BUILD)/$(LOOP_TOP).json $(LPF) $(FT_LPF) scripts/ft245_pins.py
	@mkdir -p $(BUILD)/loop
	@pids=; for n in $(LOOP_SEEDS); do \
	    nextpnr-ecp5 $(NEXTPNR_DEVICE) $(PNR_FAST) --json $< --lpf $(LPF) --lpf $(FT_LPF) --seed $$n \
	        --textcfg $(BUILD)/loop/$$n.config -q -l $(BUILD)/loop/$$n.log & pids="$$pids $$!"; \
	done; for p in $$pids; do wait $$p || exit 1; done
	python scripts/ft245_pins.py --lpf $(FT_LPF) --delay $(FT_DELAY) $(patsubst %,$(BUILD)/loop/%.config,$(LOOP_SEEDS))
	cp $(BUILD)/loop/$(firstword $(LOOP_SEEDS)).config $@

$(BUILD)/$(LOOP_TOP).bit: $(BUILD)/$(LOOP_TOP).config
	ecppack --compress $< $@

loop-prog: $(BUILD)/$(LOOP_TOP).bit
	@$(BOARD_IS_OURS)
	openFPGALoader -b ulx3s $<

clean:
	rm -rf $(BUILD)
