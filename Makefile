# Host-side build only (gcc on Ubuntu). No QNX code is built here.
#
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

.PHONY: all test clean check-results neighbour-check m1 m1-check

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

# Read the header lists gcc wrote (none exist before the first build, which is fine).
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)
