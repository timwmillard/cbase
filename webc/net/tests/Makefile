# Tests for webc/net. Apps vendor the generated webc.h, not this directory.
#
#   make test     the protocol tests, then http and websocket against in-process
#                 servers on 127.0.0.1 (no outside network needed)
#   make tsan     the same with ThreadSanitizer
#   make asan     the same with AddressSanitizer + UBSan
#
# With emcc and node on the PATH, make test also builds ../../webc.h for wasm
# and runs web/websocket_web_test (the browser WebSocket backend) under node
# against web/echo_server.mjs.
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

$(BUILD)/%_test_unix: %_test.c $(NET_DEP)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SAN) -DNET_BACKEND_UNIX $< $(NET_SRC) -o $@ $(UNIX_LIBS)

test: $(PROGS)
	@for p in $(PROGS); do echo "== $$p"; ./$$p || exit 1; done
	@if command -v emcc >/dev/null && command -v node >/dev/null; then \
	   echo "== web/websocket_web_test (emcc, node)"; sh web/run.sh $(BUILD); \
	 else echo "== web tests skipped: no emcc or node"; fi

# The sanitizer runs skip the browser test.
tsan:
	$(MAKE) BUILD=build-tsan SAN=-fsanitize=thread native-test

asan:
	$(MAKE) BUILD=build-asan SAN="-fsanitize=address,undefined -fno-omit-frame-pointer" native-test

native-test: $(PROGS)
	@for p in $(PROGS); do echo "== $$p"; ./$$p || exit 1; done

clean:
	rm -rf build build-tsan build-asan
