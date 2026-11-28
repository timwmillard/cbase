#!/bin/sh
# Builds webc.h for wasm and runs websocket_web_test under node against
# echo_server.mjs. Usage: run.sh <build dir>  (from webc/net/tests)
set -e
B=${1:-build}
mkdir -p "$B"
emcc -std=c11 -Wall -Wextra -Werror -Wpedantic -I../.. -sENVIRONMENT=node \
   web/websocket_web_test.c -o "$B/websocket_web_test.js" -lwebsocket.js
node web/echo_server.mjs > "$B/echo_port" &
SERVER=$!
trap 'kill $SERVER 2>/dev/null' EXIT
i=0
while [ ! -s "$B/echo_port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
# A port nothing listens on: grab one from the OS and let it go.
CLOSED=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
node "$B/websocket_web_test.js" "$(cat "$B/echo_port")" "$CLOSED"
