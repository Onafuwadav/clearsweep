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
#
# QNX (settings for the guest are all in qnx/config.sh):
#   make qnx            cross-compile every program under src/ and bench/, and the QNX test
#                       programs in tests/qnx/, with qcc into build/qnx/
#   make qnx-test       build, copy the test programs into the guest and run them there
#   make image          build the guest disk image in ~/clearsweep-qnx/ (replaces /data)
#   make guest-start    start the guest in the background; make guest-stop stops it
#   make guest CMD='<command>'   run one command in the guest; prints output and exit code
#   make run-info       write build/qnx/run-info.txt from the running guest (clean worktree,
#                       after make qnx), then check it with the same parser the guest uses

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

.PHONY: all test clean check-results neighbour-check
.PHONY: qnx qnx-test image guest-start guest-stop guest run-info

all: $(LIB_OBJ) $(TEST_BIN)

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

# Frames written by tools/convert.py; read only.
FRAMES ?= /home/david-onafuwa/clearsweep-data/frames

neighbour-check:
	python3 tools/neighbour_check.py --frames $(FRAMES) --out results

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

# The programs make qnx-test runs in the guest, as paths under build/qnx/. Each must exit 0.
QNX_TEST_PROGS := bench/hello $(patsubst $(QBUILD)/%,%,$(Q_TEST_BIN))

qnx: $(Q_LIB) $(Q_BENCH_BIN) $(Q_PROC_BIN) $(Q_TEST_BIN)
	@c=$$(git rev-parse HEAD); [ -z "$$(git status --porcelain)" ] || c=$$c-dirty; \
	 echo $$c > $(QBUILD)/git-commit.txt; echo "build/qnx/ built from $$c"

$(QBUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) -Wp,-MMD,$(@:.o=.d),-MT,$@,-MP -c $< -o $@

$(Q_LIB): $(Q_LIB_OBJ)
	@rm -f $@
	$(QCC) -Vgcc_ntox86_64 -A $@ $^

# Keep these objects (make would otherwise delete them as in-between files and relink each time).
.SECONDARY: $(addsuffix .o,$(Q_BENCH_BIN) $(Q_TEST_BIN))

$(QBUILD)/bench/%: $(QBUILD)/bench/%.o $(Q_LIB)
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS)

$(QBUILD)/tests/qnx/%: $(QBUILD)/tests/qnx/%.o $(Q_LIB)
	$(QCC) $(QCFLAGS) $< $(Q_LIB) -o $@ $(QLDLIBS)

# .SECONDEXPANSION lets a program's prerequisites name its own folder's .c files.
.SECONDEXPANSION:
$(QBUILD)/bin/%: $$(patsubst %.c,$(QBUILD)/%.o,$$(wildcard src/$$*/*.c)) $(Q_LIB)
	@mkdir -p $(dir $@)
	$(QCC) $(QCFLAGS) $(filter %.o,$^) $(Q_LIB) -o $@ $(QLDLIBS)

qnx-test: qnx
	qnx/qnx-test.sh $(QNX_TEST_PROGS)

image:
	qnx/build-image.sh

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

# Read the header lists gcc wrote (none exist before the first build, which is fine).
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
