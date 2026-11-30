# webc: single-file libraries, each maintained directly as one header —
# webc.h (the networking client), json.h, phx_json.h, webc_mailbox.h.
#
#   make test        every test: the single-file tests, then webc.h's protocol
#                    tests and http/websocket against in-process servers
#                    (~15 s); tls and browser tests when their tools are found
#   make tsan/asan   the same under ThreadSanitizer / AddressSanitizer + UBSan
#                    (no browser tests)
#   make check-live  webc.h against real servers (needs the internet)
#
# With openssl and python3 on the PATH, make test also runs tests/tls (net_tls:
# insecure_skip_verify, ca_pem) against a local HTTPS server. With emcc and
# node, it also builds webc.h for wasm and runs tests/web (the browser
# backends) under node.
#
# On macOS each network test is built twice: against Network.framework and,
# with NET_BACKEND_UNIX, against the POSIX backend.

CC     ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror -Wpedantic -I.
BUILD  ?= build

ifeq ($(shell uname),Darwin)
NATIVE_LIBS = -framework Network -framework Security -framework CoreFoundation
UNIX_PROGS  = $(BUILD)/websocket_test_unix $(BUILD)/http_test_unix
else
NATIVE_LIBS = -ldl -lpthread
UNIX_PROGS  =
endif
UNIX_LIBS = -ldl -lpthread

PROGS = $(BUILD)/json_test $(BUILD)/phx_test $(BUILD)/mailbox_test \
        $(BUILD)/webc_test $(BUILD)/webc_alloc_test $(BUILD)/net_proto_test \
        $(BUILD)/websocket_test $(BUILD)/http_test $(UNIX_PROGS)
TLS_PROGS = $(BUILD)/tls_test $(if $(UNIX_PROGS),$(BUILD)/tls_test_unix)

.PHONY: all test native-test tsan asan check-live clean
all: $(PROGS) $(TLS_PROGS)

# json.h and phx_json.h are on base.h (../lib).
$(BUILD)/json_test: tests/json_test.c tests/test.h json.h ../lib/base.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I../lib $(SAN) $< -o $@ -lm

$(BUILD)/phx_test: tests/phx_test.c tests/test.h phx_json.h json.h ../lib/base.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -I../lib $(SAN) $< -o $@ -lm

$(BUILD)/mailbox_test: tests/mailbox_test.c tests/test.h webc_mailbox.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ -lpthread

# The API in one translation unit, the implementation in another.
$(BUILD)/webc_test: tests/webc_test.c tests/webc_impl.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) tests/webc_test.c tests/webc_impl.c -o $@ $(NATIVE_LIBS)

$(BUILD)/%_test: tests/%_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ $(NATIVE_LIBS)

# NET_TEST_HOOKS: *.hang.test names take 2 s to resolve (the Unix backend).
$(BUILD)/%_test_unix: tests/%_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX -DNET_TEST_HOOKS $< -o $@ $(UNIX_LIBS)

$(BUILD)/tls_test: tests/tls/tls_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ $(NATIVE_LIBS)

$(BUILD)/tls_test_unix: tests/tls/tls_test.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX $< -o $@ $(UNIX_LIBS)

native-test: $(PROGS) $(TLS_PROGS)
	@for p in $(PROGS); do echo "== $$p"; ./$$p || exit 1; done
	@if command -v openssl >/dev/null && command -v python3 >/dev/null; then \
	   sh tests/tls/run.sh $(BUILD) $(TLS_PROGS); \
	 else echo "== tls tests skipped: no openssl or python3"; fi

test: native-test
	@if command -v emcc >/dev/null && command -v node >/dev/null; then \
	   echo "== tests/web (emcc, node)"; sh tests/web/run.sh $(BUILD); \
	 else echo "== web tests skipped: no emcc or node"; fi

tsan:
	$(MAKE) BUILD=build-tsan SAN=-fsanitize=thread native-test

asan:
	$(MAKE) BUILD=build-asan SAN="-fsanitize=address,undefined -fno-omit-frame-pointer" native-test

# By hand, against real servers: a few HTTPS and WSS checks that must pass,
# and badssl.com hosts that must be refused.
$(BUILD)/%_check: tests/%_check.c webc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< -o $@ $(NATIVE_LIBS)

check-live: $(BUILD)/http_check $(BUILD)/ws_check
	./$(BUILD)/http_check https://example.com/ > /dev/null
	./$(BUILD)/http_check -X POST -H "Content-Type: application/json" \
	   -d '{"a":1}' https://httpbin.org/post > /dev/null
	./$(BUILD)/http_check http://github.com/ > /dev/null # redirects to https
	./$(BUILD)/ws_check wss://echo.websocket.org/
	@for h in expired wrong.host self-signed untrusted-root; do \
	   if ./$(BUILD)/http_check https://$$h.badssl.com/ >/dev/null 2>&1; then \
	      echo "$$h.badssl.com was accepted"; exit 1; \
	   else echo "$$h.badssl.com refused: ok"; fi; done

clean:
	rm -rf build build-tsan build-asan
