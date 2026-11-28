# webc: the networking client (net/, generated into webc.h) and the
# single-file libraries next to it (webc_json.h, webc_phx.h, webc_mailbox.h).
#
#   make            regenerate webc.h from net/
#   make test       webc.h smoke test, the single-file tests, then net/tests
#                   (protocol tests and http/websocket against local servers, ~15 s)
#   make tsan/asan  the same under ThreadSanitizer / AddressSanitizer + UBSan
#   make check-h    fail if webc.h is stale (for CI)
#
# Packages with many files live in a directory and are amalgamated with
# tool/singleh; small ones are maintained directly as one file here.

CC     ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror -Wpedantic -I.
BUILD  ?= build

SINGLEH  = $(BUILD)/singleh
NET_SRCS = $(wildcard net/*.c net/*.h) net/webc.manifest

ifeq ($(shell uname),Darwin)
NATIVE_LIBS = -framework Network -framework Security -framework CoreFoundation
WEBC_UNIX   = $(BUILD)/webc_test_unix
else
NATIVE_LIBS = -ldl -lpthread
WEBC_UNIX   =
endif

TESTS = $(BUILD)/webc_test $(WEBC_UNIX) $(BUILD)/webc_alloc_test $(BUILD)/json_test \
        $(BUILD)/phx_test $(BUILD)/mailbox_test

.PHONY: all test tsan asan check-h clean
all: webc.h

$(SINGLEH): ../tool/singleh/singleh.c
	@mkdir -p $(BUILD)
	$(CC) -std=c11 -O1 $< -o $@

webc.h: $(SINGLEH) $(NET_SRCS)
	$(SINGLEH) -manifest net/webc.manifest

check-h: $(SINGLEH)
	@cp webc.h $(BUILD)/webc.h.committed
	@$(SINGLEH) -manifest net/webc.manifest
	@cmp -s webc.h $(BUILD)/webc.h.committed || \
	   { echo "webc.h is stale: run make and commit it"; exit 1; }

$(BUILD)/webc_test: net/tests/webc_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ $(NATIVE_LIBS)

$(BUILD)/webc_test_unix: net/tests/webc_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX $< -o $@ -ldl -lpthread

$(BUILD)/webc_alloc_test: net/tests/webc_alloc_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ $(NATIVE_LIBS)

$(BUILD)/json_test: tests/json_test.c tests/test.h webc_json.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ -lm

$(BUILD)/phx_test: tests/phx_test.c tests/test.h webc_phx.h webc_json.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ -lm

$(BUILD)/mailbox_test: tests/mailbox_test.c tests/test.h webc_mailbox.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ -lpthread

test: $(TESTS)
	@for p in $(TESTS); do echo "== $$p"; ./$$p || exit 1; done
	$(MAKE) -C net/tests test

tsan:
	$(MAKE) BUILD=build-tsan SAN=-fsanitize=thread $(TESTS:$(BUILD)/%=build-tsan/%)
	@for p in $(TESTS:$(BUILD)/%=build-tsan/%); do echo "== $$p"; ./$$p || exit 1; done
	$(MAKE) -C net/tests tsan

asan:
	$(MAKE) BUILD=build-asan SAN="-fsanitize=address,undefined -fno-omit-frame-pointer" $(TESTS:$(BUILD)/%=build-asan/%)
	@for p in $(TESTS:$(BUILD)/%=build-asan/%); do echo "== $$p"; ./$$p || exit 1; done
	$(MAKE) -C net/tests asan

clean:
	rm -rf build build-tsan build-asan
	$(MAKE) -C net/tests clean
