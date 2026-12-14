# ClearSweep builds and runs: host libraries and tests (gcc), QNX programs (qcc) and guest runs.

CC      := gcc
# -MMD -MP: while compiling, gcc also writes a .d file next to each output listing every
# project header that file includes, so editing a header rebuilds whatever uses it.
CFLAGS  := -std=c11 -Wall -Wextra -Werror -O2 -g -Iinclude -Itests -MMD -MP
LDLIBS  := -lm
BUILD   := build
RESULTS ?= results

# Every .c file under lib/ is compiled once and linked into every C test.
LIB_SRC  := $(wildcard lib/*/*.c)
LIB_OBJ  := $(patsubst %.c,$(BUILD)/%.o,$(LIB_SRC))

# Every tests/test_*.c is one test program.
TEST_SRC := $(wildcard tests/test_*.c)
TEST_BIN := $(patsubst tests/%.c,$(BUILD)/tests/%,$(TEST_SRC))

.PHONY: all test clean check-results neighbour-check neighbour-check-check m1 m1-check
.PHONY: analysis analysis-test
.PHONY: qnx qnx-test image guest-start guest-stop guest run-info deploy-frames fix-vmdk vmdk-check
.PHONY: bench bench-checks bench-summary bench-rerun
.PHONY: focusd-time focusd-time-summary focusd-time-rerun
.PHONY: scan-test
.PHONY: configs matrix matrix-dry matrix-collect
.PHONY: image-secpol secpol-start secpol-stop secpol-run-info secpol-demo secpol-httpd
.PHONY: secpol-dashboard secpol-dashboard-stop secpol-record secpol-test secpol-check

all: $(LIB_OBJ) $(TEST_BIN) $(BUILD)/libfocus.so

# The focus library as a shared library, so host Python tools call the real C metrics through
# ctypes. -fPIC: position-independent code, which a .so needs; -shared: make a .so.
$(BUILD)/libfocus.so: lib/focus/focus.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC -shared $< -o $@ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/tests/%: tests/%.c tests/test.h $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< $(LIB_OBJ) -o $@ $(LDLIBS)

# make test: each C test in turn (the first failure stops make), check_results.py on the CSVs
# test_stamp wrote to build/stamp-out/csv/ (emptied first), then the Python tests in tools/.
test: all
	@rm -rf $(BUILD)/stamp-out && mkdir -p $(BUILD)/stamp-out/csv
	@set -e; for t in $(TEST_BIN); do echo "== $$t"; ./$$t; done
	python3 tools/check_results.py --every-format $(BUILD)/stamp-out/csv
	python3 -m unittest discover -s tools -p "test_*.py"
	@if [ -d results/analysis ]; then $(MAKE) --no-print-directory readme-check; \
	else echo "readme-check: SKIPPED, results/analysis/ does not exist yet (make analysis-results)"; fi

# Every CSV under RESULTS (default results) against the published formats.
check-results:
	python3 tools/check_results.py $(RESULTS)

# Removes build/.
clean:
	rm -rf $(BUILD)

# The main checkout's `data` and `qnx-guest` links (from any worktree), overridable from the env
# and passed on relative to this folder, so no output carries the machine's folder names.
MAIN_DIR := $(patsubst %/,%,$(dir $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)))
ifeq ($(MAIN_DIR),)
MAIN_DIR := $(CURDIR)
endif
DATA_DIR  ?= $(shell realpath -s -m --relative-to=$(CURDIR) $(MAIN_DIR)/data)
GUEST_DIR ?= $(MAIN_DIR)/qnx-guest
export DATA_DIR GUEST_DIR

# Frames written by tools/convert.py; read only.
FRAMES ?= $(DATA_DIR)/frames

# Neighbouring blood tiles' focus -> results/neighbour_check.csv and .md (FRAMES= for input).
neighbour-check:
	python3 tools/neighbour_check.py --frames $(FRAMES) --out results

# Fixed input and no timing, so a rerun into build/neighbour/ must equal the committed .csv and
# .md except their git_commit lines.
NEIGHBOUR_FILES := neighbour_check.csv neighbour_check.md
neighbour-check-check:
	@mkdir -p $(BUILD)/neighbour && cd $(BUILD)/neighbour && rm -f $(NEIGHBOUR_FILES)
	python3 tools/neighbour_check.py --frames $(FRAMES) --out $(BUILD)/neighbour
	@set -e; bad=0; for f in $(NEIGHBOUR_FILES); do \
	    grep -v -E '^(# )?git_commit:' results/$$f > $(BUILD)/neighbour/committed-$$f.txt; \
	    grep -v -E '^(# )?git_commit:' $(BUILD)/neighbour/$$f > $(BUILD)/neighbour/rerun-$$f.txt; \
	    if diff -u $(BUILD)/neighbour/committed-$$f.txt $(BUILD)/neighbour/rerun-$$f.txt \
	        > $(BUILD)/neighbour/diff-$$f.txt; then \
	        echo "neighbour-check-check: $$f matches ($$(wc -l < $(BUILD)/neighbour/rerun-$$f.txt) lines compared, git_commit line ignored)"; \
	    else echo "neighbour-check-check: $$f DIFFERS from results/$$f; first differences:"; \
	        head -n 20 $(BUILD)/neighbour/diff-$$f.txt; bad=1; fi; \
	done; exit $$bad

# m1: test_focus also writes its rows to results/m1-metrics.csv, stamped with HEAD (-dirty if
# changed, which check_results.py refuses, so it is rerun from a clean commit).
m1: $(BUILD)/tests/test_focus
	./$(BUILD)/tests/test_focus --csv results/m1-metrics.csv \
	    --commit "$$(git rev-parse HEAD)$$(test -z "$$(git --no-optional-locks status --porcelain)" || echo -dirty)"

# m1-check: fixed seeds, so a rerun into build/m1/ must equal results/m1-metrics.csv except the
# git_commit line: the file is real program output, unchanged by later code.
m1-check: $(BUILD)/tests/test_focus
	@mkdir -p $(BUILD)/m1
	./$(BUILD)/tests/test_focus --csv $(BUILD)/m1/m1-metrics.csv --commit "$$(git rev-parse HEAD)"
	@grep -v '^# git_commit:' results/m1-metrics.csv > $(BUILD)/m1/committed.txt
	@grep -v '^# git_commit:' $(BUILD)/m1/m1-metrics.csv > $(BUILD)/m1/rerun.txt
	@if diff -u $(BUILD)/m1/committed.txt $(BUILD)/m1/rerun.txt > $(BUILD)/m1/diff.txt; then \
	    echo "m1-check: rerun matches results/m1-metrics.csv ($$(grep -vc '^#' $(BUILD)/m1/rerun.txt) lines, git_commit line ignored)"; \
	else \
	    echo "m1-check: rerun DIFFERS from results/m1-metrics.csv; first differences:"; \
	    head -n 20 $(BUILD)/m1/diff.txt; exit 1; \
	fi

# analysis: tables, plots and claims for measurements 2 to 5 from RESULTS into build/analysis/;
# every CSV is checked first, and nothing is written under results/.
REFERENCE ?= results/reference-focus.csv

analysis:
	python3 tools/analyse.py --results $(RESULTS) --frames $(FRAMES) --reference $(REFERENCE) \
	    --out $(BUILD)/analysis

# analysis-test: the same on made-up TEST DATA, written fresh into build/analysis-test/.
analysis-test:
	@rm -rf $(BUILD)/analysis-test
	python3 tools/test_analyse.py --write $(BUILD)/analysis-test
	python3 tools/analyse.py --results $(BUILD)/analysis-test/results \
	    --frames $(BUILD)/analysis-test/frames \
	    --reference $(BUILD)/analysis-test/reference-focus.csv --out $(BUILD)/analysis-test/out

# ---- The frozen measurement batches: results/matrix/final.tar.xz and MANIFEST.txt
.PHONY: freeze unfreeze freeze-check
# The main checkout's build/matrix/, relative to this folder, where make matrix collects batches.
MATRIX_DIR ?= $(shell realpath -s -m --relative-to=$(CURDIR) $(MAIN_DIR)/build/matrix)
FROZEN     := results/matrix/final.tar.xz
UNFROZEN   := $(BUILD)/results-matrix

# The final batches (and the stopped m3 scans) into one archive; refuses, writing nothing under
# results/, unless every config is there once, every CSV checks and all share one commit.
freeze:
	python3 tools/freeze.py freeze --done $(MATRIX_DIR)/final --done $(MATRIX_DIR)/finalb \
	    --stopped $(MATRIX_DIR)/final-failed --configs configs --work $(BUILD)/freeze \
	    --out results/matrix

unfreeze:
	python3 tools/freeze.py unfreeze --archive $(FROZEN) --out $(UNFROZEN)

# Unpacks into build/freeze-check/ and recomputes the manifest, which must equal the committed one.
freeze-check:
	python3 tools/freeze.py check --archive $(FROZEN) --manifest results/matrix/MANIFEST.txt \
	    --work $(BUILD)/freeze-check

# Builds the archive again from the batches into build/freeze-same/; it must equal the committed
# one byte for byte (needs the batches in the main checkout's build/matrix/).
freeze-same:
	python3 tools/freeze.py freeze --done $(MATRIX_DIR)/final --done $(MATRIX_DIR)/finalb \
	    --stopped $(MATRIX_DIR)/final-failed --configs configs --work $(BUILD)/freeze \
	    --out $(BUILD)/freeze-same
	cmp $(BUILD)/freeze-same/final.tar.xz $(FROZEN)
	cmp $(BUILD)/freeze-same/MANIFEST.txt results/matrix/MANIFEST.txt
	@echo "freeze-same: the rebuilt archive and manifest equal the committed ones"

# ---- The committed analysis: results/analysis/ and docs/images/results/, from the unpacked archive
.PHONY: freeze-same analysis-results analysis-results-check
ANALYSIS_FILES := summary.csv tables.md claims.md
PLOTS_DIR      := docs/images/results
# Every plot analyse.py writes, from its own list; '=' so it is read only when a target needs it.
ANALYSIS_PLOTS = $(shell python3 -c "import sys; sys.path.insert(0, 'tools'); import analyse; print(' '.join(analyse.PLOT_FILES))")

# From a clean worktree, so the stamp names the code; nothing is copied unless analyse.py passed.
analysis-results: unfreeze
	@[ -z "$$(git status --porcelain)" ] || { echo "analysis-results: commit first; the worktree has changes"; exit 1; }
	@rm -rf $(BUILD)/analysis-results
	python3 tools/analyse.py --results $(UNFROZEN) --frames $(FRAMES) --reference $(REFERENCE) \
	    --out $(BUILD)/analysis-results
	@missing=""; for f in $(ANALYSIS_FILES) $(ANALYSIS_PLOTS); do \
	    [ -f $(BUILD)/analysis-results/$$f ] || missing="$$missing $$f"; done; \
	if [ -n "$$missing" ]; then echo "analysis-results: STOPPED, analyse.py did not write:$$missing;" \
	    "nothing under results/analysis/ or $(PLOTS_DIR)/ was changed"; exit 1; fi
	@mkdir -p results/analysis $(PLOTS_DIR) && rm -f $(PLOTS_DIR)/*.png
	cp $(addprefix $(BUILD)/analysis-results/,$(ANALYSIS_FILES)) results/analysis/
	cp $(addprefix $(BUILD)/analysis-results/,$(ANALYSIS_PLOTS)) $(PLOTS_DIR)/
	@echo "analysis-results: wrote results/analysis/ and $(PLOTS_DIR)/"

# Fixed input and no timing: a rerun into build/analysis-check/ must equal the committed files
# except their git_commit lines, and the plots byte for byte.
analysis-results-check: unfreeze
	@rm -rf $(BUILD)/analysis-check
	python3 tools/analyse.py --results $(UNFROZEN) --frames $(FRAMES) --reference $(REFERENCE) \
	    --out $(BUILD)/analysis-check
	@set -e; bad=0; for f in $(ANALYSIS_FILES); do \
	    grep -v -E '^(# )?git_commit:' results/analysis/$$f > $(BUILD)/analysis-check/committed-$$f.txt || true; \
	    grep -v -E '^(# )?git_commit:' $(BUILD)/analysis-check/$$f > $(BUILD)/analysis-check/rerun-$$f.txt || true; \
	    if diff -u $(BUILD)/analysis-check/committed-$$f.txt $(BUILD)/analysis-check/rerun-$$f.txt \
	        > $(BUILD)/analysis-check/diff-$$f.txt; then \
	        echo "analysis-results-check: $$f matches ($$(wc -l < $(BUILD)/analysis-check/rerun-$$f.txt) lines, git_commit line ignored)"; \
	    else echo "analysis-results-check: $$f DIFFERS; first differences:"; \
	        head -n 20 $(BUILD)/analysis-check/diff-$$f.txt; bad=1; fi; \
	done; \
	for p in $(BUILD)/analysis-check/*.png; do n=$$(basename $$p); \
	    if cmp -s $$p $(PLOTS_DIR)/$$n; then echo "analysis-results-check: $$n matches"; \
	    else echo "analysis-results-check: $$n DIFFERS from $(PLOTS_DIR)/$$n"; bad=1; fi; \
	done; \
	[ "$$(ls $(PLOTS_DIR)/*.png | wc -l)" = "$$(ls $(BUILD)/analysis-check/*.png | wc -l)" ] || \
	    { echo "analysis-results-check: $(PLOTS_DIR)/ holds a different number of plots"; bad=1; }; \
	exit $$bad

# ---- The README's results block, built from results/ by tools/readme_results.py
.PHONY: readme readme-check
# Replaces only the text between README.md's results markers; refuses on bad markers.
readme:
	python3 tools/readme_results.py write --readme README.md

# Builds the block again into build/readme/ and fails, showing the first difference, if the
# README's block differs (a hand edit, or results changed without make readme).
readme-check:
	@python3 tools/readme_results.py check --readme README.md --out $(BUILD)/readme/block.md

# ---- Measurement 6, offline half (host only): m6-sheets (blind sheets), m6-offline (build/m6/)
M6_FILES := m6-offline.csv m6-offline.md m6-rule.md m6-guard.csv m6-fit.csv reference-focus.csv
.PHONY: m6-sheets m6-offline m6-results m6-check

m6-sheets:
	python3 tools/m6_sheet.py --frames $(FRAMES) --out $(BUILD)/m6

# The five-metric test into build/m6/ (needs docs/notes/by-eye-picks.csv).
m6-offline: $(BUILD)/libfocus.so
	@mkdir -p $(BUILD)/m6 && cd $(BUILD)/m6 && rm -f $(M6_FILES)
	python3 tools/m6_offline.py --frames $(FRAMES) --out $(BUILD)/m6

# Into results/: needs a clean worktree and a committed picks file; nothing written on a failure.
m6-results: $(BUILD)/libfocus.so
	python3 tools/m6_offline.py --frames $(FRAMES) --out results --results

# Rerun compared exactly, except git_commit and host-timing lines; the rule's time test uses the
# committed m6-rule.md's stored timings, so a slower machine cannot flip it.
m6-check: $(BUILD)/libfocus.so
	@if [ ! -f results/m6-rule.md ]; then echo "m6-check: results/m6-rule.md is missing"; exit 1; fi
	@mkdir -p $(BUILD)/m6 && cd $(BUILD)/m6 && rm -f $(M6_FILES)
	python3 tools/m6_offline.py --frames $(FRAMES) --out $(BUILD)/m6 \
	    --rule-timings-from results/m6-rule.md
	@echo "m6-check: the rule's time test used the timings stored in results/m6-rule.md"
	@set -e; bad=0; for f in $(M6_FILES); do \
	    if [ ! -f results/$$f ]; then echo "m6-check: results/$$f is missing"; bad=1; continue; fi; \
	    grep -v -e 'git_commit:' -e '\[host timing, not QNX\]' results/$$f > $(BUILD)/m6/committed-$$f.txt; \
	    grep -v -e 'git_commit:' -e '\[host timing, not QNX\]' $(BUILD)/m6/$$f > $(BUILD)/m6/rerun-$$f.txt; \
	    if diff -u $(BUILD)/m6/committed-$$f.txt $(BUILD)/m6/rerun-$$f.txt > $(BUILD)/m6/diff-$$f.txt; then \
	        echo "m6-check: $$f matches ($$(wc -l < $(BUILD)/m6/rerun-$$f.txt) lines compared)"; \
	    else echo "m6-check: $$f DIFFERS; first differences:"; head -n 20 $(BUILD)/m6/diff-$$f.txt; bad=1; fi; \
	done; exit $$bad

# A default rerun into build/m6-same/ against an earlier run's files in BASE_DIR, compared like
# m6-check; the rule's time test uses BASE_DIR's stored timings.
.PHONY: m6-same
m6-same: $(BUILD)/libfocus.so
	@if [ -z "$(BASE_DIR)" ] || [ ! -f "$(BASE_DIR)/m6-rule.md" ]; then \
	    echo "m6-same: set BASE_DIR to a folder holding m6-rule.md and the other M6_FILES"; exit 1; fi
	@mkdir -p $(BUILD)/m6-same && cd $(BUILD)/m6-same && rm -f $(M6_FILES)
	python3 tools/m6_offline.py --frames $(FRAMES) --out $(BUILD)/m6-same \
	    --rule-timings-from $(BASE_DIR)/m6-rule.md
	@set -e; bad=0; for f in $(M6_FILES); do \
	    if [ ! -f $(BASE_DIR)/$$f ]; then echo "m6-same: $(BASE_DIR)/$$f is missing"; bad=1; continue; fi; \
	    grep -v -e 'git_commit:' -e '\[host timing, not QNX\]' $(BASE_DIR)/$$f > $(BUILD)/m6-same/base-$$f.txt; \
	    grep -v -e 'git_commit:' -e '\[host timing, not QNX\]' $(BUILD)/m6-same/$$f > $(BUILD)/m6-same/rerun-$$f.txt; \
	    if diff -u $(BUILD)/m6-same/base-$$f.txt $(BUILD)/m6-same/rerun-$$f.txt > $(BUILD)/m6-same/diff-$$f.txt; then \
	        echo "m6-same: $$f matches ($$(wc -l < $(BUILD)/m6-same/rerun-$$f.txt) lines compared)"; \
	    else echo "m6-same: $$f DIFFERS; first differences:"; head -n 20 $(BUILD)/m6-same/diff-$$f.txt; bad=1; fi; \
	done; exit $$bad

# ---- QNX side: qnx/qcc.sh runs the SDP's qcc with its environment loaded.
QCC     := qnx/qcc.sh
QBUILD  := $(BUILD)/qnx
# -Vgcc_ntox86_64: gcc for 64-bit x86 QNX; -D_QNX_SOURCE: -std=c11 alone hides the POSIX and
# QNX functions.
QCFLAGS := -Vgcc_ntox86_64 -std=c11 -D_QNX_SOURCE -Wall -Wextra -Werror -O2 -g -Iinclude
QLDLIBS := -lm
# Extra libraries for one program: httpd's sockets are in libsocket; libsecpol has the
# security-policy calls staged, superd and secpol_probe make.
QLDLIBS_httpd  := -lsocket
QLDLIBS_staged := -lsecpol
QLDLIBS_superd := -lsecpol
QLDLIBS_secpol_probe := -lsecpol

# lib/ is built once more for QNX, into one archive that every QNX program links against.
Q_LIB_OBJ := $(patsubst %.c,$(QBUILD)/%.o,$(LIB_SRC))
Q_LIB     := $(QBUILD)/libclearsweep.a
# Every .c file under bench/ is one program: bench/hello.c -> build/qnx/bench/hello.
Q_BENCH_BIN := $(patsubst %.c,$(QBUILD)/%,$(shell find bench -name '*.c'))
# Every folder src/<process>/ is one program, from all its .c files: build/qnx/bin/<process>.
Q_PROCS     := $(notdir $(patsubst %/,%,$(sort $(dir $(wildcard src/*/*.c)))))
Q_PROC_BIN  := $(addprefix $(QBUILD)/bin/,$(Q_PROCS))
# Every tests/qnx/test_*.c is one QNX test program: build/qnx/tests/qnx/test_<name>.
Q_TEST_BIN  := $(patsubst %.c,$(QBUILD)/%,$(wildcard tests/qnx/test_*.c))
# Every tools/qnx/*.c is one QNX tool program: build/qnx/tools/qnx/<name>.
Q_TOOL_BIN  := $(patsubst %.c,$(QBUILD)/%,$(wildcard tools/qnx/*.c))

# The programs make qnx-test runs in the guest, as paths under build/qnx/. Each must exit 0.
QNX_TEST_PROGS := bench/hello $(patsubst $(QBUILD)/%,%,$(Q_TEST_BIN))

# Cross-compiles src/, bench/, tests/qnx/ and tools/qnx/ with qcc into build/qnx/.
qnx: $(Q_LIB) $(Q_BENCH_BIN) $(Q_PROC_BIN) $(Q_TEST_BIN) $(Q_TOOL_BIN)
	@c=$$(git rev-parse HEAD); [ -z "$$(git status --porcelain)" ] || c=$$c-dirty; \
	 echo $$c > $(QBUILD)/git-commit.txt; echo "build/qnx/ built from $$c"

# Header lists for make go through -Wp to the preprocessor, as qcc needs the file name given.
$(QBUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) -Wp,-MMD,$(@:.o=.d),-MT,$@,-MP -c $< -o $@

# qcc -A builds a new library archive.
$(Q_LIB): $(Q_LIB_OBJ)
	@rm -f $@
	$(QCC) -Vgcc_ntox86_64 -A $@ $^

# Keep these objects (make would otherwise delete them as in-between files and relink each time).
.SECONDARY: $(addsuffix .o,$(Q_BENCH_BIN) $(Q_TEST_BIN) $(Q_TOOL_BIN)) \
            $(patsubst %.c,$(QBUILD)/%.o,$(wildcard src/*/*.c))

$(QBUILD)/bench/%: $(QBUILD)/bench/%.o $(Q_LIB)
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS)

$(QBUILD)/tests/qnx/%: $(QBUILD)/tests/qnx/%.o $(Q_LIB)
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS)

$(QBUILD)/tools/qnx/%: $(QBUILD)/tools/qnx/%.o $(Q_LIB)
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS) $(QLDLIBS_$*)

# .SECONDEXPANSION lets a program's prerequisites name its own folder's .c files. (No `%` may
# appear inside the function calls: in a pattern rule make would replace it with the stem.)
.SECONDEXPANSION:
$(QBUILD)/bin/%: $$(foreach f,$$(wildcard src/$$*/*.c),$(QBUILD)/$$(basename $$f).o) $(Q_LIB)
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) $(filter %.o,$^) $(Q_LIB) -o $@ $(QLDLIBS) $(QLDLIBS_$*)

# Copies the QNX test programs into the guest and runs them there.
qnx-test: qnx
	qnx/qnx-test.sh $(QNX_TEST_PROGS)

# Refuses if the guest disk already exists (rebuilding wipes /data); FORCE=1 rebuilds anyway.
image:
	FORCE='$(FORCE)' qnx/build-image.sh

# Rewrites the guest disk's descriptor (guest stopped), keeping the old one as .bak.
fix-vmdk:
	qnx/fix-vmdk.sh

# Checks the guest disk's descriptor without changing it.
vmdk-check:
	@bash -c '. qnx/common.sh && vmdk_check "$$GUEST_IMAGE_DIR/output/disk-qemu.vmdk" && echo "descriptor OK"'

# Starts the guest in the background; guest-stop syncs and stops it.
guest-start:
	qnx/start-guest.sh

guest-stop:
	qnx/stop-guest.sh

# CMD is passed to the guest exactly as typed: $(value ...) stops make expanding any $ in it,
# and the subst escapes single quotes for the shell.
guest:
	@[ -n '$(subst ','\'',$(value CMD))' ] || { echo "usage: make guest CMD='<command>'" >&2; exit 2; }
	@qnx/guest.sh '$(subst ','\'',$(value CMD))'

# check_run_info reads the file with lib/stamp's parser, the one the guest programs use.
$(BUILD)/tests/check_run_info: tests/check_run_info.c $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< $(LIB_OBJ) -o $@ $(LDLIBS)

# build/qnx/run-info.txt from the running guest (clean worktree, after make qnx), then checked.
run-info: $(BUILD)/tests/check_run_info
	qnx/run-info.sh $(QBUILD)/run-info.txt
	$(BUILD)/tests/check_run_info $(QBUILD)/run-info.txt

# deploy-frames: FRAMES and stacks.conf into the guest for superd; the frames only once (a marker).
deploy-frames:
	qnx/deploy-frames.sh $(FRAMES) src/superd/stacks.conf

# ---- Priority benchmark (guest running, after make qnx and make run-info from a clean commit)
BENCH_RESULTS ?= results/bench

# Inheritance on and off -> results/bench/ (nothing written there if a run or check fails).
bench:
	bench/run.sh results/bench

# QNX behaviour checks -> results/bench/checks.txt (nothing written if a check fails).
bench-checks:
	bench/checks/run.sh results/bench

# Median, p95, p99, max wait and timeouts for each CSV in BENCH_RESULTS.
bench-summary:
	python3 tools/bench_summary.py $(BENCH_RESULTS)

# The benchmark depends on timing, so a rerun is checked, not compared with the committed files.
bench-rerun:
	bench/run.sh $(BUILD)/bench
	bench/checks/run.sh $(BUILD)/bench
	python3 tools/check_results.py $(BUILD)/bench
	python3 tools/bench_summary.py $(BUILD)/bench

# ---- focusd's time per tile (guest running, after make qnx and make run-info from a clean commit)
FOCUSD_TIME_RESULTS ?= results/focusd-time

# Four methods on blood tiles 0 to 9 -> results/focusd-time/ (nothing written on a failure).
focusd-time:
	tools/focusd_time.sh results/focusd-time $(FRAMES)

# Each method's time per tile (median, p95, max) and statuses from FOCUSD_TIME_RESULTS.
focusd-time-summary:
	python3 tools/focusd_time_summary.py $(FOCUSD_TIME_RESULTS)

# Timing, so a rerun is checked, not compared with the committed files.
focusd-time-rerun:
	tools/focusd_time.sh $(BUILD)/focusd-time $(FRAMES)
	python3 tools/check_results.py $(BUILD)/focusd-time
	python3 tools/focusd_time_summary.py $(BUILD)/focusd-time

# ---- Measurement 6, QNX half: each C metric's ms per frame (guest running, after make qnx and
# make run-info from a clean commit; nothing else may use the guest meanwhile)
.PHONY: m6-qnx m6-qnx-summary m6-qnx-rerun
M6_QNX_RESULTS ?= results/m6-qnx

# Four metrics on 1,000 frames of the store -> results/m6-qnx/ (nothing written on a failure).
m6-qnx:
	tools/m6_qnx_time.sh results/m6-qnx $(FRAMES)

# Each metric's median, p95 and max ms per frame from M6_QNX_RESULTS.
m6-qnx-summary:
	python3 tools/m6_qnx_summary.py $(M6_QNX_RESULTS)

# Timing, so a rerun is checked, not compared with the committed file.
m6-qnx-rerun:
	tools/m6_qnx_time.sh $(BUILD)/m6-qnx $(FRAMES)
	$(MAKE) --no-print-directory check-results RESULTS=$(BUILD)/m6-qnx
	python3 tools/m6_qnx_summary.py $(BUILD)/m6-qnx

# ---- Scan, supervisor and faults (guest running, after make qnx and make run-info)

# 8 scans of 20 tiles (3 faults, a resume, 4 drift) into build/scan-test/ only, then both
# checkers; about 20 minutes. A check of the scan, not a measurement.
scan-test:
	tools/scan_test.sh $(BUILD)/scan-test $(FRAMES)

# ---- The live dashboard (after make qnx and make run-info)
.PHONY: demo demo-stop httpd-test
FAULT ?=

# Starts the guest if needed, then the loop, httpd and one 20-tile scan; FAULT=crash arms one camd
# crash at scan position 10. The page is at 127.0.0.1:GUEST_HTTP_PORT (8080 unless set).
demo:
	@case '$(FAULT)' in ''|crash) ;; *) echo "make demo: FAULT must be crash or empty" >&2; exit 2;; esac
	tools/demo.sh start $(FAULT) $(FRAMES)

demo-stop:
	tools/demo.sh stop

# Starts the demo, checks every endpoint from the host (a 409 during a sweep, the refusals), stops.
httpd-test:
	tools/httpd_test.sh $(FRAMES)

# ---- The codelab: one small QNX program per step in codelab/, apart from bench/; needs no frames
.PHONY: codelab codelab-step codelab-all
# Every codelab/*.c is one program: codelab/message.c -> build/qnx/codelab/message.
Q_CODELAB_BIN := $(patsubst %.c,$(QBUILD)/%,$(wildcard codelab/*.c))
.SECONDARY: $(addsuffix .o,$(Q_CODELAB_BIN))
N ?=

# Cross-compiles the codelab programs.
codelab: $(Q_CODELAB_BIN)

$(QBUILD)/codelab/%: $(QBUILD)/codelab/%.o
	$(QCC) $(QCFLAGS) $< -o $@ $(QLDLIBS)

# Step N (1 to 5) in the guest, which is started if needed; prints the step's verdict.
codelab-step: codelab
	@case '$(N)' in 1|2|3|4|5) ;; *) echo "make codelab-step: give N=1 to 5" >&2; exit 2;; esac
	codelab/run.sh $(N)

# Steps 1 to 5 in order, then one verdict line per step; fails if any step is not as expected.
codelab-all: codelab
	codelab/run.sh 1 2 3 4 5

# ---- AI load and the unattended run matrix
# configs/: one config per run of measurements 2 to 5, every key checked against the programs'.
configs:
	python3 tools/make_configs.py --out configs

BATCH   ?=
SWEEPS  ?=
CONFIGS ?=
MINUTES ?= 10

# Every config (or CONFIGS) under the watchdog, then finished ones into build/matrix/<name>/;
# timing, so a batch is checked, not compared with committed files. Hours: run under nohup.
matrix:
	@[ -n "$(BATCH)" ] || { echo "make matrix: give BATCH=<name>"; exit 1; }
	FRAMES=$(FRAMES) tools/matrix.sh run $(BATCH) -m $(MINUTES) $(if $(SWEEPS),-n $(SWEEPS)) $(CONFIGS)
	tools/matrix.sh collect $(BATCH) $(BUILD)/matrix/$(BATCH)

# The dry run: one sweep per config.
matrix-dry:
	$(MAKE) matrix BATCH=dry SWEEPS=1

# Copy a batch from the guest into build/matrix/<name>/ again, check it and print its times.
matrix-collect:
	@[ -n "$(BATCH)" ] || { echo "make matrix-collect: give BATCH=<name>"; exit 1; }
	tools/matrix.sh collect $(BATCH) $(BUILD)/matrix/$(BATCH)

# ---- Security policy, on its own guest: qnx-guest-secpol/ in the main checkout, SSH on 10023 and
# httpd on 8081, so it never clashes with the measurement guest, which it refuses to run beside.
SECPOL_ENV    := GUEST_DIR=$(shell realpath -s -m --relative-to=$(CURDIR) $(MAIN_DIR)/qnx-guest-secpol) \
                 GUEST_SSH_PORT=10023 GUEST_HTTP_PORT=8081
SECPOL_POLICY := secpol/clearsweep.policy
SECPOL_OUT    := $(BUILD)/secpol
MODE ?=

# Builds the secpol guest with the policy: MODE=open records what is missing, MODE=secure enforces.
# Refuses if its disk exists (rebuilding wipes /data); FORCE=1 rebuilds anyway.
image-secpol:
	@case '$(MODE)' in open|secure) ;; *) echo "make image-secpol: give MODE=open or MODE=secure" >&2; exit 2;; esac
	@$(SECPOL_ENV) SECPOL_MODE=$(MODE) SECPOL_POLICY=$(SECPOL_POLICY) FORCE='$(FORCE)' qnx/build-image.sh

# Starts or stops the secpol guest; it refuses to start while the measurement guest runs.
secpol-start:
	@$(SECPOL_ENV) qnx/start-guest.sh

secpol-stop:
	@$(SECPOL_ENV) qnx/stop-guest.sh

# build/qnx/run-info.txt from the secpol guest; make run-info writes it again for the other guest.
secpol-run-info: $(BUILD)/tests/check_run_info
	@$(SECPOL_ENV) qnx/run-info.sh $(QBUILD)/run-info.txt
	$(BUILD)/tests/check_run_info $(QBUILD)/run-info.txt

# The scan test (faults, resume, drift) on the secpol guest, into build/secpol/scan-test/.
secpol-demo: secpol-run-info
	@$(SECPOL_ENV) tools/scan_test.sh $(SECPOL_OUT)/scan-test $(FRAMES)

# The dashboard demo with httpd on the secpol guest, checked from the host and stopped.
secpol-httpd: secpol-run-info
	@$(SECPOL_ENV) tools/httpd_test.sh $(FRAMES)

# The dashboard demo on the secpol guest, left running (page on 127.0.0.1:8081).
secpol-dashboard: secpol-run-info
	@case '$(FAULT)' in ''|crash) ;; *) echo "make secpol-dashboard: FAULT must be crash or empty" >&2; exit 2;; esac
	@$(SECPOL_ENV) tools/demo.sh start $(FAULT) $(FRAMES)

secpol-dashboard-stop:
	@$(SECPOL_ENV) tools/demo.sh stop

# secpolgenerate's record from the open-mode guest into build/secpol/record/; fails if a rule is
# missing.
secpol-record:
	@$(SECPOL_ENV) tools/secpol_record.sh $(SECPOL_OUT)/record

# Each refusal the policy makes, on the secure-mode guest (after make qnx).
secpol-test:
	@$(SECPOL_ENV) tools/secpol_test.sh $(FRAMES)

# Compiles the policy on the host with the SDP's secpolcompile, to check it.
secpol-check:
	@mkdir -p $(SECPOL_OUT)
	@bash -c '. qnx/common.sh && load_sdp_env && secpolcompile -o $(SECPOL_OUT)/clearsweep.bin $(SECPOL_POLICY)' && echo "secpol-check: $(SECPOL_POLICY) compiles"

# Read the header lists gcc wrote (none exist before the first build, which is fine).
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
