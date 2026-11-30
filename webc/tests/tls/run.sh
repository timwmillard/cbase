#!/bin/sh
# Makes a throwaway CA and a certificate for 127.0.0.1, serves HTTPS with
# python3, and runs tls_test on every backend. Usage (from webc/):
#   tests/tls/run.sh <build dir> <test binary>...
# On macOS the POSIX backend needs a libssl: set NET_LIBSSL, or Homebrew's
# OpenSSL is used if present.
set -e
B=$1
shift
D="$B/tls"
mkdir -p "$D"
cfg() {
   printf '[req]\ndistinguished_name=dn\n[dn]\n[ext]\nsubjectAltName=IP:127.0.0.1\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n'
}
if [ ! -s "$D/server.pem" ]; then
   for ca in ca other; do
      openssl req -x509 -newkey rsa:2048 -nodes -days 3650 -subj "/CN=webc test $ca" \
         -keyout "$D/$ca.key" -out "$D/$ca.pem" 2>/dev/null
   done
   cfg > "$D/ext.cnf"
   openssl req -newkey rsa:2048 -nodes -subj "/CN=127.0.0.1" -keyout "$D/server.key" \
      -out "$D/server.csr" -config "$D/ext.cnf" 2>/dev/null
   openssl x509 -req -in "$D/server.csr" -CA "$D/ca.pem" -CAkey "$D/ca.key" \
      -CAcreateserial -days 825 -extfile "$D/ext.cnf" -extensions ext \
      -out "$D/server.pem" 2>/dev/null
fi
rm -f "$D/port"
python3 tests/tls/server.py "$D/server.pem" "$D/server.key" > "$D/port" &
SERVER=$!
trap 'kill $SERVER 2>/dev/null' EXIT
i=0
while [ ! -s "$D/port" ] && [ $i -lt 50 ]; do sleep 0.1; i=$((i+1)); done
if [ -z "$NET_LIBSSL" ] && [ -e /opt/homebrew/opt/openssl/lib/libssl.dylib ]; then
   NET_LIBSSL=/opt/homebrew/opt/openssl/lib/libssl.dylib
   export NET_LIBSSL
fi
for t in "$@"; do
   echo "== $t"
   "$t" "$(cat "$D/port")" "$D/ca.pem" "$D/other.pem"
done
