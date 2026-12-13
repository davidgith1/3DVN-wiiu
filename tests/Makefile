# The C unit tests (greatest), built with the host compiler and run:
#   make -C tests            all of them (build/tests/test_*)
#   make -C tests test_xp3   one (then e.g. build/tests/test_xp3 -v, or -t NAME for one test)
#   make -C tests python     the Python tests (unittest)
# Every tests/test_*.c is a test, except the ones in TOOLS below (they need game files).
# A test links source/<name>.c for test_<name>.c when that file exists; others say what
# they link in SOURCES_<test> below. Each test also gets third_party/greatest and source/
# on its include path.
ROOT := ..
OUT := $(ROOT)/build/tests
CC ?= cc
CFLAGS ?= -O1 -g -Wall -fsanitize=address,undefined
CFLAGS += -I$(ROOT)/source -I$(ROOT)/third_party/greatest
LDLIBS += -lm
export ASAN_OPTIONS ?= detect_leaks=0

# need game files or a music file: built and run by hand (see each file's first comment)
TOOLS := test_kirikiri_bridge test_kirikiri_share test_onscripter_bridge test_wav_adpcm test_audio_feed

SOURCES_test_kirikiri_save := kirikiri_save.c xp3.c
SOURCES_test_xp3 := xp3.c kirikiri_save.c
SOURCES_test_wrap := wrap.c unibreak_impl.c
SOURCES_test_phone := gs.c
SOURCES_test_rule := rule.c gs.c

TESTS := $(filter-out $(TOOLS),$(basename $(notdir $(wildcard test_*.c))))
sources = $(addprefix $(ROOT)/source/,$(or $(SOURCES_$(1)),$(notdir $(wildcard $(ROOT)/source/$(1:test_%=%).c))))

.PHONY: all build python $(TESTS) clean
.SECONDEXPANSION:

all: build
	@status=0; for t in $(TESTS); do echo "== $$t"; $(OUT)/$$t || status=1; done; \
	[ $$status = 0 ] && echo "all C tests passed" || { echo "C TESTS FAILED"; exit 1; }

build: $(addprefix $(OUT)/,$(TESTS))

$(TESTS): %: $(OUT)/%
	$(OUT)/$@

$(OUT)/%: %.c $$(call sources,$$*) $(ROOT)/third_party/greatest/greatest.h $(wildcard $(ROOT)/source/*.h) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $< $(call sources,$*) $(LDLIBS)

$(OUT):
	mkdir -p $@

python:
	cd $(ROOT) && python3 -m unittest discover -s tests -p 'test_*.py'

clean:
	rm -rf $(OUT)
