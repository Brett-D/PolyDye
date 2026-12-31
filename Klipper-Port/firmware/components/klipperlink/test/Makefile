# Host unit tests for the klipperlink core and its generator.
#
#   make             generate, build and run the C tests, then the generator tests
#   make c-test      only the C tests
#   make gen-test    only the generator tests
#   make sanitize    the C tests under AddressSanitizer and UndefinedBehaviorSanitizer
#   make strict      compile the core and the generated tables with extra warnings (no run)
#   make clean
#
# The message list defaults to ../kl_messages.py (component layout) or ../../inputs/kl_messages.py; override with
# make SPEC=path/to/kl_messages.py.

CC ?= gcc
PYTHON ?= python3
WARN := -std=c11 -Wall -Wextra -Werror
CFLAGS ?= -O2 -g
SPEC ?= $(firstword $(wildcard ../kl_messages.py) $(wildcard ../../inputs/kl_messages.py))
BUILD := build

GEN_STAMP := $(BUILD)/gen.stamp
GEN_C := $(BUILD)/kl_generated.c
TEST_SRCS := test_main.c harness.c test_codec.c test_framing.c test_dispatch.c test_timing.c stub_polydye.c
CORE_SRCS := ../kl_core.c
HDRS := harness.h ../include/klipperlink.h ../include/kl_types.h
INCLUDES := -I../include -I$(BUILD)

.PHONY: all test c-test gen-test sanitize strict clean

all: test

test: c-test gen-test

$(GEN_STAMP): ../gen_dict.py $(SPEC)
	@test -n "$(SPEC)" || { echo "no kl_messages.py found; pass SPEC=..." >&2; exit 1; }
	mkdir -p $(BUILD)
	$(PYTHON) ../gen_dict.py --spec $(SPEC) --version host-test \
		--out-c $(BUILD)/kl_generated.c --out-h $(BUILD)/kl_generated.h --dict-json $(BUILD)/kl_dict.json
	touch $@

$(BUILD)/kl_tests: $(GEN_STAMP) $(TEST_SRCS) $(CORE_SRCS) $(HDRS)
	$(CC) $(WARN) $(CFLAGS) $(INCLUDES) -o $@ $(TEST_SRCS) $(CORE_SRCS) $(GEN_C)

$(BUILD)/kl_tests_san: $(GEN_STAMP) $(TEST_SRCS) $(CORE_SRCS) $(HDRS)
	$(CC) $(WARN) -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer \
		$(INCLUDES) -o $@ $(TEST_SRCS) $(CORE_SRCS) $(GEN_C)

c-test: $(BUILD)/kl_tests
	./$(BUILD)/kl_tests

gen-test:
	$(PYTHON) test_gen_dict.py --spec $(SPEC)

sanitize: $(BUILD)/kl_tests_san
	./$(BUILD)/kl_tests_san

strict: $(GEN_STAMP)
	$(CC) $(WARN) -O2 -pedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wcast-qual -Wundef \
		-Wconversion -Wsign-conversion -Wcast-align -Wpointer-arith -Wswitch-enum -Wformat=2 \
		$(INCLUDES) -c -o $(BUILD)/kl_core.o $(CORE_SRCS)
	$(CC) $(WARN) -O2 -pedantic -Wundef -Wmissing-prototypes $(INCLUDES) -c -o $(BUILD)/kl_generated.o $(GEN_C)

clean:
	rm -rf $(BUILD)
