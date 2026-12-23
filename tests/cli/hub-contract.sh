#!/usr/bin/env bash
# Exercise both listeners against the published contract, not a second schema.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
allot hub key add fixture --db "$db" >"$sandbox/token"
allot hub budget reserve weekly=70 --db "$db" >/dev/null
# No certificate policy: the client's identity is recognized but forbidden.
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 \
  -addext basicConstraints=critical,CA:TRUE -addext keyUsage=critical,keyCertSign -subj /CN=ca \
  -keyout "$sandbox/ca.key" -out "$sandbox/ca.crt" 2>/dev/null
cert() {
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 1 -subj "/CN=$1" \
    -CA "$sandbox/ca.crt" -CAkey "$sandbox/ca.key" -addext "subjectAltName=$2" \
    -addext basicConstraints=critical,CA:FALSE -keyout "$sandbox/$1.key" -out "$sandbox/$1.crt" 2>/dev/null
}
cert server IP:127.0.0.1
cert client DNS:fixture.agents.example
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" --mtls-listen 127.0.0.1:0 \
  --mtls-cert "$sandbox/server.crt" --mtls-key "$sandbox/server.key" \
  --mtls-client-ca "$sandbox/ca.crt" --mtls-san-suffix agents.example \
  >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
wait_for_hub "$pid" "$sandbox/out" "$sandbox/err" 'client certificates'
# -B: no bytecode of hub_proto.py in the checkout.
python3 -B "$(dirname "$0")/hub_contract.py" "$sandbox" \
  "$(grep -o 'http://[^ ]*' "$sandbox/out")" "$(grep -o 'https://[^ ]*' "$sandbox/out")"
