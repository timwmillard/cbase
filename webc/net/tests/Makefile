# Tests for webc/net. Apps vendor the generated webc.h, not this directory.
#
#   make test     the protocol tests, then http and websocket against in-process
#                 servers on 127.0.0.1 (no outside network needed)
#   make tsan     the same with ThreadSanitizer
#   make asan     the same with AddressSanitizer + UBSan
#
# With openssl and python3 on the PATH, make test also runs tls/tls_test
# (net_tls: insecure_skip_verify, ca_pem) against a local HTTPS server.
#
# With emcc and node on the PATH, make test also builds ../../webc.h for wasm
# and runs web/*_web_test.c (the browser backends) under node against
# web/server.mjs.
#
# On macOS each network test is built twice: against Network.framework and,
# with NET_BACKEND_UNIX, against the POSIX backend.

CC     ?= cc
CFLAGS ?= -O1 -g
CFLAGS += -std=c11 -Wall -Wextra -Werror -Wpedantic -I../..
BUILD  ?= build

NET     = ..
NET_SRC = $(addprefix $(NET)/,net_conn.c net_sys.c net_url.c websocket.c websocket_proto.c \
            http.c http_proto.c event_source.c)
NET_DEP = $(wildcard $(NET)/*.c $(NET)/*.h)

ifeq ($(shell uname),Darwin)
NATIVE_LIBS = -framework Network -framework Security -framework CoreFoundation
UNIX_PROGS  = $(BUILD)/websocket_test_unix $(BUILD)/http_test_unix
else
NATIVE_LIBS = -ldl -lpthread
UNIX_PROGS  =
endif
UNIX_LIBS = -ldl -lpthread

PROGS = $(BUILD)/net_proto_test $(BUILD)/websocket_test $(BUILD)/http_test $(UNIX_PROGS)

.PHONY: all test native-test tsan asan clean
all: $(PROGS)

$(BUILD)/net_proto_test: net_proto_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< $(NET_SRC) -o $@ $(NATIVE_LIBS)

$(BUILD)/%_test: %_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< $(NET_SRC) -o $@ $(NATIVE_LIBS)

# NET_TEST_HOOKS: *.hang.test names take 2 s to resolve (net_conn_unix.c).
$(BUILD)/%_test_unix: %_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX -DNET_TEST_HOOKS $< $(NET_SRC) -o $@ $(UNIX_LIBS)

TLS_PROGS = $(BUILD)/tls_test $(if $(UNIX_PROGS),$(BUILD)/tls_test_unix)

$(BUILD)/tls_test: tls/tls_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< $(NET_SRC) -o $@ $(NATIVE_LIBS)

$(BUILD)/tls_test_unix: tls/tls_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX $< $(NET_SRC) -o $@ $(UNIX_LIBS)

test: $(PROGS) $(TLS_PROGS)
	@for p in $(PROGS); do echo "== $$p"; ./$$p || exit 1; done
	@if command -v openssl >/dev/null && command -v python3 >/dev/null; then \
	   sh tls/run.sh $(BUILD) $(TLS_PROGS); \
	 else echo "== tls tests skipped: no openssl or python3"; fi
	@if command -v emcc >/dev/null && command -v node >/dev/null; then \
	   echo "== web/websocket_web_test (emcc, node)"; sh web/run.sh $(BUILD); \
	 else echo "== web tests skipped: no emcc or node"; fi

# The sanitizer runs skip the browser tests.
tsan:
	$(MAKE) BUILD=build-tsan SAN=-fsanitize=thread native-test

asan:
	$(MAKE) BUILD=build-asan SAN="-fsanitize=address,undefined -fno-omit-frame-pointer" native-test

native-test: $(PROGS) $(TLS_PROGS)
	@for p in $(PROGS); do echo "== $$p"; ./$$p || exit 1; done
	@if command -v openssl >/dev/null && command -v python3 >/dev/null; then \
	   sh tls/run.sh $(BUILD) $(TLS_PROGS); \
	 else echo "== tls tests skipped: no openssl or python3"; fi

# By hand, against real servers (needs the internet): a few HTTPS and WSS
# checks that must pass, and badssl.com hosts that must be refused.
CHECKS = $(BUILD)/http_check $(BUILD)/ws_check
$(BUILD)/%_check: %_check.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) $< $(NET_SRC) -o $@ $(NATIVE_LIBS)

check-live: $(CHECKS)
	./$(BUILD)/http_check https://example.com/ > /dev/null
	./$(BUILD)/http_check -X POST -H "Content-Type: application/json" \
	   -d '{"a":1}' https://httpbin.org/post > /dev/null
	./$(BUILD)/http_check http://github.com/ > /dev/null # redirects to https
	./$(BUILD)/ws_check wss://echo.websocket.org/
	@for h in expired wrong.host self-signed untrusted-root; do \
	   if ./$(BUILD)/http_check https://$$h.badssl.com/ >/dev/null 2>&1; then \
	      echo "$$h.badssl.com was accepted"; exit 1; \
	   else echo "$$h.badssl.com refused: ok"; fi; done

.PHONY: check-live

clean:
	rm -rf build build-tsan build-asan
