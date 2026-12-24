#!/usr/bin/env bash
# A desktop connects to the hub's certificate listener: it keeps the files'
# paths, reads them again for each push, and is named by its certificate.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

db="$sandbox/hub.db"
tls="$sandbox/tls"
saved="$ALLOT_CONFIG_DIR/hub"
mkdir -p "$tls"
hub_pid=
daemon_pid=
stop() { [[ -z $1 ]] || { kill -TERM "$1" 2>/dev/null && wait "$1" 2>/dev/null || true; }; }
trap 'stop "$daemon_pid"; stop "$hub_pid"; rm -rf "$sandbox"' EXIT

# cert NAME DNS: made-up files, signed by the made-up authority
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 -subj "/CN=ca" \
  -keyout "$tls/ca.key" -out "$tls/ca.crt" 2>/dev/null
cert() {
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 -subj "/CN=$1" \
    -CA "$tls/ca.crt" -CAkey "$tls/ca.key" -addext "subjectAltName=$2" -addext "basicConstraints=critical,CA:FALSE" \
    -keyout "$tls/$1.key" -out "$tls/$1.crt" 2>/dev/null
}
cert server "IP:127.0.0.1"
cert first "DNS:desk.agents.example"
cert renewed "DNS:desk.agents.example"
cert moved "DNS:other.agents.example"
install_cert() { cp "$tls/$1.crt" "$tls/live.crt" && cp "$tls/$1.key" "$tls/live.key"; }
install_cert first

"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" --mtls-listen 127.0.0.1:0 --mtls-cert "$tls/server.crt" \
  --mtls-key "$tls/server.key" --mtls-client-ca "$tls/ca.crt" --mtls-san-suffix agents.example \
  >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
hub_pid=$!
wait_for_hub "$hub_pid" "$sandbox/hub.out" "$sandbox/hub.err" 'client certificates'
url="$(grep -o 'https://[^ ]*' "$sandbox/hub.out")"
plain="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")"
key="$(allot hub key add reader --db "$db")"
policy() {
  echo "{\"allot\": [{\"principals\": [\"desk\", \"other\"], \"capabilities\": [$1]}]}" >"$sandbox/policy.hujson"
  allot hub policy import "$sandbox/policy.hujson" --db "$db" >/dev/null
}
policy '"usage:push"'

# no_secrets FILE...: nothing of a private key in them
no_secrets() {
  local file line
  for file in "$tls"/*.key; do
    while IFS= read -r line; do
      if grep -Fq -e "$line" "$@"; then fail "a private key leaked into $*"; fi
    done <"$file"
  done
}

# --- what connect takes ---
# refused WHAT EXIT REASON ARGS...: says why, without a key on stdin or a saved connection
refused() {
  local what="$1" code="$2" reason="$3" rc=0
  shift 3
  allot hub connect "$@" --json <<<"$key" >"$sandbox/out" 2>"$sandbox/err" || rc=$?
  expect "$what" "$rc" "$code"
  jq -e --arg reason "$reason" '.ok == false and (.error | contains($reason))' "$sandbox/out" >/dev/null \
    || fail "$what: no reason: $(cat "$sandbox/out")"
  no_secrets "$sandbox/out" "$sandbox/err"
  [[ ! -e $saved ]] || fail "$what: saved a connection"
}
both=(--cert "$tls/live.crt" --key "$tls/live.key")
refused "a certificate alone" 2 'go together' "$url" --cert "$tls/live.crt"
refused "a key file alone" 2 'go together' "$url" --key "$tls/live.key"
refused "an option without its file" 2 'go together' "$url" --cert "$tls/live.crt" --key
refused "empty options" 2 'go together' "$url" --cert '' --key ''
refused "a mistyped option" 1 'Usage:' "$url" "${both[@]}" --caa "$tls/ca.crt"
refused "no URL" 1 'Usage:' "${both[@]}"
refused "plain HTTP on loopback" 2 'https://' "$plain" "${both[@]}"
refused "plain HTTP elsewhere" 2 'https://' http://hub.example "${both[@]}"
refused "a missing certificate" 2 "$tls/none.crt" "$url" --cert "$tls/none.crt" --key "$tls/live.key"
refused "a missing key" 2 "$tls/none.key" "$url" --cert "$tls/live.crt" --key "$tls/none.key"
refused "a missing authority" 2 "$tls/none-ca.crt" "$url" "${both[@]}" --ca "$tls/none-ca.crt"
refused "a key for the certificate" 2 "isn't an EC or RSA" "$url" --cert "$tls/live.crt" --key "$tls/live.crt"
refused "another certificate's key" 2 "isn't the certificate" "$url" --cert "$tls/live.crt" --key "$tls/moved.key"

# Relative paths are kept absolute: the daemon runs in another folder.
(cd "$tls" && "$ALLOT_BIN" hub connect "$url/" --cert live.crt --key live.key --ca ca.crt </dev/null >/dev/null)
expect "what is saved" "$(jq -cS . "$saved")" \
  "$(jq -ncS --arg url "$url" --arg tls "$tls" '{url:$url, certFile:($tls+"/live.crt"), keyFile:($tls+"/live.key"), ca:($tls+"/ca.crt")}')"
expect "the connection file is private" "$(stat -c %a "$saved")" 600
expect "the connected hub" "$(allot hub status --json | jq -r .url)" "$url"

# --- a push ---
project="$sandbox/work/shop"
push() { ALLOT_MACHINE=ignored allot hub push --json >"$sandbox/out" 2>"$sandbox/err"; }
pushed() { jq "[.pushed[].$1] | add" "$sandbox/out"; }
report() { curl -s -H "Authorization: Bearer $key" "$plain/v1/$1"; }
usage() {
  local account
  account="$(report pools | jq -r '.pools[0].account')"
  report "status?provider=claude&account=$account"
}
machines() { usage | jq -c '[.machines[].name] | sort'; }
output() { usage | jq '[.projects[].allTime.output] | add'; }
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 40 10 | allot statusline >/dev/null
if push; then fail "pushed readings without readings:push"; fi
grep -q 'HTTP 403.*readings' "$sandbox/out" || fail "no reason: $(cat "$sandbox/out")"
policy '"usage:push", "readings:push"'
push || fail "push failed: $(cat "$sandbox/out" "$sandbox/err")"
expect "pushed a message" "$(pushed messages)" 1
[[ $(pushed readings) -ge 1 ]] || fail "pushed no readings: $(cat "$sandbox/out")"
expect "named by its certificate" "$(machines)" '["desk"]'

# The fleet is read with the certificate too, once the policy allows it.
if allot status --fleet --json >"$sandbox/out" 2>&1; then fail "read the fleet without usage:read"; fi
policy '"usage:push", "readings:push", "usage:read"'
expect "the fleet" "$(allot status --fleet --json | jq -c '[.fleet, .stale]')" '[true,false]'

# --- files that go missing and come back renewed, under a running daemon ---
ALLOT_TICK_MS=200 "$ALLOT_BIN" daemon >/dev/null 2>"$sandbox/daemon.err" &
daemon_pid=$!
# until_true WHAT COMMAND...: waits up to 20s
until_true() {
  local what="$1"
  shift
  for _ in $(seq 100); do
    if "$@"; then return 0; fi
    sleep 0.2
  done
  fail "$what: $(cat "$sandbox/daemon.err")"
}
hub_has() { [[ $(output) == "$1" ]]; }
says() { grep -Fq "$1" "$sandbox/daemon.err"; }
rm "$tls/live.key"
transcript "$project" s1 msg_2 20 1000 >/dev/null
until_true "no word of the missing key" says "Can't read the key $tls/live.key"
if push; then fail "pushed without the key file"; fi
grep -Fq "Can't read the key $tls/live.key" "$sandbox/out" || fail "no reason: $(cat "$sandbox/out")"
rm "$tls/live.crt"
until_true "no word of the missing certificate" says "Can't read the certificate $tls/live.crt"
expect "nothing arrived meanwhile" "$(output)" 4000
install_cert renewed
until_true "the daemon didn't use the renewed files" hub_has 5000
expect "still the same machine" "$(machines)" '["desk"]'
# Replaced without a gap: what the files say now is what counts.
install_cert moved
transcript "$project" s2 msg_3 10 1000 >/dev/null
until_true "the daemon kept the old certificate" hub_has 6000
expect "the new certificate's machine" "$(machines)" '["desk","other"]'
kill -0 "$daemon_pid" || fail "the daemon ended: $(cat "$sandbox/daemon.err")"
stop "$daemon_pid"
daemon_pid=
no_secrets "$saved" "$sandbox/daemon.err" "$sandbox/out" "$sandbox/err"

# A connection made by hand is held to the same rules.
jq '.url |= sub("https"; "http")' "$saved" >"$sandbox/edited" && cat "$sandbox/edited" >"$saved"
if push; then fail "showed a certificate over plain HTTP"; fi
grep -q 'https://' "$sandbox/err" || fail "no HTTPS hint: $(cat "$sandbox/err")"
jq 'del(.keyFile)' "$saved" >"$sandbox/edited" && cat "$sandbox/edited" >"$saved"
if push; then fail "took half a certificate"; fi
grep -q 'keyFile' "$sandbox/err" || fail "no reason for half a certificate: $(cat "$sandbox/err")"

# --- back to a key: as it always was, named by ALLOT_MACHINE ---
allot hub connect "$plain" <<<"$key" >/dev/null
expect "a key connection's file" "$(jq -cS . "$saved")" "$(jq -ncS --arg url "$plain" --arg key "$key" '{url:$url, key:$key}')"
transcript "$project" s3 msg_4 5 1000 >/dev/null
ALLOT_MACHINE=laptop allot hub push --json >"$sandbox/out" || fail "key push failed: $(cat "$sandbox/out")"
expect "a key push names its machine" "$(machines)" '["desk","laptop","other"]'
