#!/bin/sh
# Builds webc.h for wasm and runs websocket_web_test under node against
# echo_server.mjs. Usage: run.sh <build dir>  (from webc/net/tests)
set -e
B=${1:-build}
mkdir -p "$B"
for t in websocket_web_test http_web_test; do
   emcc -std=c11 -Wall -Wextra -Werror -Wpedantic -I../.. -sENVIRONMENT=node \
      "web/$t.c" -o "$B/$t.js" -lwebsocket.js
done
rm -f "$B/port"
node web/server.mjs > "$B/port" &
SERVER=$!
trap 'kill $SERVER 2>/dev/null' EXIT
i=0
while [ ! -s "$B/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
# A port nothing listens on: grab one from the OS and let it go.
CLOSED=$(node -e "const s=require('net').createServer().listen(0,'127.0.0.1',()=>{console.log(s.address().port);s.close()})")
# A test that stops without printing "ok" (nothing left to wait for) fails.
for t in websocket_web_test http_web_test; do
   out=$(node "$B/$t.js" "$(cat "$B/port")" "$CLOSED" 2>&1) || { echo "$out"; exit 1; }
   echo "$out"
   case "$out" in *"$t: ok"*) ;; *) echo "$t: did not finish"; exit 1 ;; esac
done
