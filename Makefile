# Host side (gcc on Ubuntu) and QNX side (the SDP's qcc, run in the QEMU guest).
#
# Host:
#   make                build lib/ objects and the C tests into build/
#   make test           run every C test, check the CSVs test_stamp wrote, then the Python
#                       tests in tools/
#   make check-results  check every CSV under RESULTS (default: results) against
#                       docs/results-format.md, e.g. make check-results RESULTS=some/folder
#   make clean          remove build/
#   make neighbour-check   host check of neighbouring blood tiles' focus; writes
#                          results/neighbour_check.csv and .md (FRAMES= to change the input)
#   make m1             measurement 1 (synthetic sweeps, tests/test_focus.c); writes
#                       results/m1-metrics.csv, stamped with the git commit
#   make m1-check       rerun measurement 1 into build/m1/ and compare it with the committed
#                       results/m1-metrics.csv (all but the git_commit line); writes nothing
#                       outside build/, so the Reviewer can run it
#   make analysis       tables, plots and claim lines for measurements 2 to 5 from the stamped
#                       CSVs under RESULTS (default: results), into build/analysis/; reads
#                       FRAMES/index.txt and the reference focus table REFERENCE (default:
#                       results/reference-focus.csv, from task 19; if missing, peak and final
#                       focus errors are skipped); writes nothing under results/
#   make analysis-test  the same on made-up TEST DATA that tools/test_analyse.py writes into
#                       build/analysis-test/ (CSVs, index.txt, reference table), into its own
#                       folder build/analysis-test/out/, never build/analysis/
#
# QNX (settings for the guest are all in qnx/config.sh):
#   make qnx            cross-compile every program under src/ and bench/, the QNX test
#                       programs in tests/qnx/ and the QNX tools in tools/qnx/, with qcc into
#                       build/qnx/
#   make qnx-test       build, copy the test programs into the guest and run them there
#   make image          build the guest disk image in qnx-guest/; refuses if it exists
#                       (rebuilding wipes /data) unless FORCE=1: make image FORCE=1
#   make guest-start    start the guest in the background; make guest-stop stops it
#   make guest CMD='<command>'   run one command in the guest; prints output and exit code
#   make run-info       write build/qnx/run-info.txt from the running guest (clean worktree,
#                       after make qnx), then check it with the same parser the guest uses
#   make deploy-frames  copy FRAMES and src/superd/stacks.conf into the guest's
#                       /data/clearsweep/ for superd; the frames only once (a marker file in
#                       the guest says which folder is there)
#
# Priority micro-benchmark (task 09; guest running, after make qnx and make run-info from a
# clean commit):
#   make bench          run bench/run.sh: inheritance on and off in the guest, stamped CSVs
#                       into results/bench/ (nothing written there if a run or check fails)
#   make bench-checks   run bench/checks/run.sh: the QNX behaviour checks, stamped output into
#                       results/bench/checks.txt (nothing written there if a check fails)
#   make bench-summary  print median, p95, p99, max wait and timeouts for each bench CSV in
#                       BENCH_RESULTS (default results/bench)
#   make bench-rerun    both runs again into build/bench/ (never results/), then
#                       make check-results and the summary on that copy, for the Reviewer
#
# focusd's time per tile (task 12; guest running, after make qnx and make run-info from a clean
# commit):
#   make focusd-time    run tools/focusd_time.sh: the four methods on blood tiles 0 to 9 in the
#                       guest, focusd's stamped CSVs into results/focusd-time/ (nothing written
#                       there if the run or the check fails); copies FRAMES into the guest first
#                       if it is not already there
#   make focusd-time-summary  print each method's time per tile (median, p95, max) and
#                       statuses from FOCUSD_TIME_RESULTS (default results/focusd-time)
#   make focusd-time-rerun    the run again into build/focusd-time/ (never results/), then
#                       make check-results and the summary on that copy, for the Reviewer
#
# Scan, supervisor and faults (task 13; guest running, after make qnx and make run-info):
#   make scan-test      run tools/scan_test.sh: eight 20-tile blood scans in the guest (a crash,
#                       a hang before receive and a hang holding a request, each at scan
#                       position 10; scand killed mid-scan and started again; and drift tracking
#                       on and off at the measurement drift and at a stress drift), run folders
#                       into build/scan-test/ (never results/), then tools/check_results.py and
#                       tools/scan_test_check.py on them: 0 lost tiles, 1 fault repeat per
#                       fault, the fault/camera-back/resume times, the resume position, the
#                       drift offsets. About 20 minutes; copies FRAMES into the guest first if
#                       not already there
#
# AI load and the unattended run matrix (task 14):
#   make configs        write configs/: one config file per run of measurements 2 to 5
#                       (tools/make_configs.py), every key checked against the keys the
#                       programs know (tools/config_keys.py, read from their own code)
#   make matrix BATCH=<name> [SWEEPS=<n>] [CONFIGS='<config name> ...'] [MINUTES=<m>]
#                       guest running, after make qnx, make run-info (clean commit) and
#                       make configs: tools/matrix.sh run: copy the programs, configs and
#                       tools/run_matrix into the guest, run every config (or CONFIGS) there
#                       under qnx/watchdog.sh (restarts the guest and the batch if the serial
#                       console is silent for MINUTES, default 10, or QEMU dies), then copy
#                       the finished configs into build/matrix/<name>/ (never results/), check
#                       every CSV and print the time each config took. SWEEPS=1 is the dry
#                       run. Hours for the full set; start it under nohup
#   make matrix-dry     the dry run: make matrix BATCH=dry SWEEPS=1
#   make matrix-collect BATCH=<name>   copy a batch from the guest into build/matrix/<name>/
#                       again, check it and print its times (after a watchdog gave up, say)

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

.PHONY: all test clean check-results neighbour-check m1 m1-check analysis analysis-test
.PHONY: qnx qnx-test image guest-start guest-stop guest run-info deploy-frames
.PHONY: bench bench-checks bench-summary bench-rerun
.PHONY: focusd-time focusd-time-summary focusd-time-rerun
.PHONY: scan-test
.PHONY: configs matrix matrix-dry matrix-collect

all: $(LIB_OBJ) $(TEST_BIN) $(BUILD)/libfocus.so

# The focus library as a shared library, so the host Python tools (measurement 6,
# tools/focuslib.py) call the real C metrics through ctypes instead of rewriting them.
# -fPIC: position-independent code, which a shared library needs; -shared: make a .so.
$(BUILD)/libfocus.so: lib/focus/focus.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -fPIC -shared $< -o $@ $(LDLIBS)

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/tests/%: tests/%.c tests/test.h $(LIB_OBJ)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $< $(LIB_OBJ) -o $@ $(LDLIBS)

# Each C test runs in turn; the first failure stops make with an error.
# test_stamp writes one stamped CSV per format into build/stamp-out/csv/ (emptied first);
# check_results.py then checks them against docs/results-format.md.
test: all
	@rm -rf $(BUILD)/stamp-out && mkdir -p $(BUILD)/stamp-out/csv
	@set -e; for t in $(TEST_BIN); do echo "== $$t"; ./$$t; done
	python3 tools/check_results.py --every-format $(BUILD)/stamp-out/csv
	python3 -m unittest discover -s tools -p "test_*.py"

check-results:
	python3 tools/check_results.py $(RESULTS)

clean:
	rm -rf $(BUILD)

# The main checkout: the parent of git's common folder, the same from every worktree (outside
# git, this folder). The dataset is its link `data`, the guest's folder its link `qnx-guest`.
# Both can be overridden from the environment; they are passed on relative to this folder, so
# no output carries the machine's folder names.
MAIN_DIR := $(patsubst %/,%,$(dir $(shell git rev-parse --path-format=absolute --git-common-dir 2>/dev/null)))
ifeq ($(MAIN_DIR),)
MAIN_DIR := $(CURDIR)
endif
DATA_DIR  ?= $(shell realpath -s -m --relative-to=$(CURDIR) $(MAIN_DIR)/data)
GUEST_DIR ?= $(MAIN_DIR)/qnx-guest
export DATA_DIR GUEST_DIR

# Frames written by tools/convert.py; read only.
FRAMES ?= $(DATA_DIR)/frames

neighbour-check:
	python3 tools/neighbour_check.py --frames $(FRAMES) --out results

# Measurement 1: the same test program as in `make test`, told to also write its rows. The
# commit is HEAD, with -dirty after it if the worktree has changes (then check_results.py will
# not accept the file, so it is rerun from a clean commit before it is committed).
m1: $(BUILD)/tests/test_focus
	./$(BUILD)/tests/test_focus --csv results/m1-metrics.csv \
	    --commit "$$(git rev-parse HEAD)$$(test -z "$$(git --no-optional-locks status --porcelain)" || echo -dirty)"

# Measurement 1 check. The sweeps use fixed seeds, so a rerun must give exactly the committed
# rows. Proves results/m1-metrics.csv is real program output and that later code changes have
# not changed it. Only the git_commit line may differ (the rerun is stamped with HEAD).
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

# Measurements 2 to 5: tools/analyse.py checks every CSV with tools/check_results.py first and
# writes nothing if any fails.
REFERENCE ?= results/reference-focus.csv

analysis:
	python3 tools/analyse.py --results $(RESULTS) --frames $(FRAMES) --reference $(REFERENCE) \
	    --out $(BUILD)/analysis

# The same on made-up test CSVs and frames (labelled TEST DATA, not a measurement), written fresh.
analysis-test:
	@rm -rf $(BUILD)/analysis-test
	python3 tools/test_analyse.py --write $(BUILD)/analysis-test
	python3 tools/analyse.py --results $(BUILD)/analysis-test/results \
	    --frames $(BUILD)/analysis-test/frames \
	    --reference $(BUILD)/analysis-test/reference-focus.csv --out $(BUILD)/analysis-test/out

# ---- Measurement 6, offline half (task 19; host only) -------------------------------------
# m6-sheets   blind sheets for the by-eye picks and the picks template, into build/m6/
# m6-offline  the five-metric test into build/m6/ (needs docs/notes/by-eye-picks.csv)
# m6-results  the same into results/ (clean worktree, picks file committed; nothing written
#             there if any check fails)
# m6-check    rerun into build/m6/ and compare with the committed results, leaving out the
#             git_commit line and the host-timing lines (marked "[host timing, not QNX]").
#             The rerun's rule takes its time test from the timings stored in the committed
#             results/m6-rule.md (--rule-timings-from), so a slower machine cannot flip it;
#             every other line, the rule's result included, must match exactly.
M6_FILES := m6-offline.csv m6-offline.md m6-rule.md m6-guard.csv m6-fit.csv reference-focus.csv
.PHONY: m6-sheets m6-offline m6-results m6-check

m6-sheets:
	python3 tools/m6_sheet.py --frames $(FRAMES) --out $(BUILD)/m6

m6-offline: $(BUILD)/libfocus.so
	@mkdir -p $(BUILD)/m6 && cd $(BUILD)/m6 && rm -f $(M6_FILES)
	python3 tools/m6_offline.py --frames $(FRAMES) --out $(BUILD)/m6

m6-results: $(BUILD)/libfocus.so
	python3 tools/m6_offline.py --frames $(FRAMES) --out results --results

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

# ---- QNX side ----------------------------------------------------------------------------
# qnx/qcc.sh runs the SDP's qcc with the SDP environment loaded. qcc is documented in the SDP
# at com.qnx.doc.neutrino.utilities/topic/q/qcc.html ("q++, qcc"); the options used here:
#   -Vgcc_ntox86_64   compiler and target: gcc for QNX on 64-bit x86 (the default, made explicit)
#   -std=c11 -D_QNX_SOURCE   C11; -std alone hides POSIX and QNX functions, and the page says
#                     to define _QNX_SOURCE to get them back
#   -Wp,-MMD,<file>,-MT,<target>,-MP   header lists for make, passed to the preprocessor
#                     with -Wp as the page describes (qcc needs the file name given)
#   -A <archive>      build a new library archive
QCC     := qnx/qcc.sh
QBUILD  := $(BUILD)/qnx
QCFLAGS := -Vgcc_ntox86_64 -std=c11 -D_QNX_SOURCE -Wall -Wextra -Werror -O2 -g -Iinclude
QLDLIBS := -lm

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
# Every tools/qnx/*.c is one QNX tool program: build/qnx/tools/qnx/<name> (task 12: af_client).
Q_TOOL_BIN  := $(patsubst %.c,$(QBUILD)/%,$(wildcard tools/qnx/*.c))

# The programs make qnx-test runs in the guest, as paths under build/qnx/. Each must exit 0.
QNX_TEST_PROGS := bench/hello $(patsubst $(QBUILD)/%,%,$(Q_TEST_BIN))

qnx: $(Q_LIB) $(Q_BENCH_BIN) $(Q_PROC_BIN) $(Q_TEST_BIN) $(Q_TOOL_BIN)
	@c=$$(git rev-parse HEAD); [ -z "$$(git status --porcelain)" ] || c=$$c-dirty; \
	 echo $$c > $(QBUILD)/git-commit.txt; echo "build/qnx/ built from $$c"

$(QBUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) -Wp,-MMD,$(@:.o=.d),-MT,$@,-MP -c $< -o $@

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
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS)

# .SECONDEXPANSION lets a program's prerequisites name its own folder's .c files. (No `%` may
# appear inside the function calls: in a pattern rule make would replace it with the stem.)
.SECONDEXPANSION:
$(QBUILD)/bin/%: $$(foreach f,$$(wildcard src/$$*/*.c),$(QBUILD)/$$(basename $$f).o) $(Q_LIB)
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) $(filter %.o,$^) $(Q_LIB) -o $@ $(QLDLIBS)

qnx-test: qnx
	qnx/qnx-test.sh $(QNX_TEST_PROGS)

# Refuses if the guest disk already exists (rebuilding wipes /data); FORCE=1 rebuilds anyway.
image:
	FORCE='$(FORCE)' qnx/build-image.sh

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

run-info: $(BUILD)/tests/check_run_info
	qnx/run-info.sh $(QBUILD)/run-info.txt
	$(BUILD)/tests/check_run_info $(QBUILD)/run-info.txt

# The frames folder and the stack list superd loads (task 11).
deploy-frames:
	qnx/deploy-frames.sh $(FRAMES) src/superd/stacks.conf

# ---- Priority micro-benchmark (task 09) ---------------------------------------------------
BENCH_RESULTS ?= results/bench

bench:
	bench/run.sh results/bench

bench-checks:
	bench/checks/run.sh results/bench

bench-summary:
	python3 tools/bench_summary.py $(BENCH_RESULTS)

# The benchmark depends on timing, so a rerun is checked, not compared with the committed files.
bench-rerun:
	bench/run.sh $(BUILD)/bench
	bench/checks/run.sh $(BUILD)/bench
	python3 tools/check_results.py $(BUILD)/bench
	python3 tools/bench_summary.py $(BUILD)/bench

# ---- focusd's time per tile (task 12) -------------------------------------------------------
FOCUSD_TIME_RESULTS ?= results/focusd-time

focusd-time:
	tools/focusd_time.sh results/focusd-time $(FRAMES)

focusd-time-summary:
	python3 tools/focusd_time_summary.py $(FOCUSD_TIME_RESULTS)

# Timing, so a rerun is checked, not compared with the committed files.
focusd-time-rerun:
	tools/focusd_time.sh $(BUILD)/focusd-time $(FRAMES)
	python3 tools/check_results.py $(BUILD)/focusd-time
	python3 tools/focusd_time_summary.py $(BUILD)/focusd-time

# ---- scan, supervisor and faults (task 13) ----------------------------------------------------
# A check of the scan, not a measurement: build/ only. tools/scan_test.sh runs both checkers.
scan-test:
	tools/scan_test.sh $(BUILD)/scan-test $(FRAMES)

# ---- AI load and the unattended run matrix (task 14) -----------------------------------------
configs:
	python3 tools/make_configs.py --out configs

BATCH   ?=
SWEEPS  ?=
CONFIGS ?=
MINUTES ?= 10

# Timing, so a batch is checked (tools/check_results.py), not compared with any committed file.
matrix:
	@[ -n "$(BATCH)" ] || { echo "make matrix: give BATCH=<name>"; exit 1; }
	FRAMES=$(FRAMES) tools/matrix.sh run $(BATCH) -m $(MINUTES) $(if $(SWEEPS),-n $(SWEEPS)) $(CONFIGS)
	tools/matrix.sh collect $(BATCH) $(BUILD)/matrix/$(BATCH)

matrix-dry:
	$(MAKE) matrix BATCH=dry SWEEPS=1

matrix-collect:
	@[ -n "$(BATCH)" ] || { echo "make matrix-collect: give BATCH=<name>"; exit 1; }
	tools/matrix.sh collect $(BATCH) $(BUILD)/matrix/$(BATCH)

# Read the header lists gcc wrote (none exist before the first build, which is fine).
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
