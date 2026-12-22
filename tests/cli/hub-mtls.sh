#!/usr/bin/env bash
# The hub's listener for client certificates: the certificate says which agent
# is calling, the policy says what it may do, and allot-push gets through it.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

push_bin="$(dirname "$ALLOT_BIN")/../push/allot-push"
db="$sandbox/hub.db"
tls="$sandbox/tls"
mkdir -p "$tls"
hub() { allot hub "$@" --db "$db"; }

# authority NAME, and cert NAME AUTHORITY DNS
authority() {
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 -subj "/CN=$1" \
    -keyout "$tls/$1.key" -out "$tls/$1.crt" 2>/dev/null
}
cert() {
  openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -days 2 -subj "/CN=$1" \
    -CA "$tls/$2.crt" -CAkey "$tls/$2.key" -addext "subjectAltName=$3" -addext "basicConstraints=critical,CA:FALSE" \
    -keyout "$tls/$1.key" -out "$tls/$1.crt" 2>/dev/null
}
authority ca
authority stranger-ca
cert server ca "IP:127.0.0.1"
cert agent-1 ca "DNS:agent-1.agents.example"
cert reader ca "DNS:reader.agents.example"
cert outsider ca "DNS:outsider.elsewhere.example"
cert impostor stranger-ca "DNS:agent-1.agents.example"
# The agent's name only in the common name, and only in the DNS name.
cert agent-1.agents.example ca "IP:192.0.2.1"
cert outsider.elsewhere.example ca "DNS:agent-1.agents.example"

# --- the options and the policy are checked before anything starts ---
if hub serve --listen 127.0.0.1:0 --mtls-listen 127.0.0.1:0 2>"$sandbox/err"; then fail "started half set up"; fi
grep -q 'go together' "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
if hub serve --listen 127.0.0.1:0 --mtls-lisen 127.0.0.1:0 2>"$sandbox/err"; then fail "took a mistyped option"; fi
cat >"$sandbox/policy.hujson" <<'POLICY'
{
  // Shared with other services.
  "groups": {"agents": ["agent-*"]},
  "allot": [
    {"principals": ["group:agents"], "capabilities": ["usage:push"]},
  ],
}
POLICY
echo '{"allot": [{"principals": ["a"], "capabilities": ["all"]}]}' >"$sandbox/wrong.hujson"
if hub policy import "$sandbox/wrong.hujson" 2>/dev/null; then fail "imported a policy with a mistake"; fi
# Read no further than the most a policy may be.
{ echo '{"allot": []}'; head -c 2000000 /dev/zero | tr '\0' ' '; } >"$sandbox/large.hujson"
if hub policy check "$sandbox/large.hujson" 2>"$sandbox/err"; then fail "took a policy too large"; fi
grep -q 'larger than' "$sandbox/err" || fail "no reason for a large policy: $(cat "$sandbox/err")"
expect "a policy to check" "$(hub policy check "$sandbox/policy.hujson")" "Valid: 1 rules"
expect "checking doesn't import" "$(hub policy show)" ""

key="$(hub key add laptop)"
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" --mtls-listen 127.0.0.1:0 --mtls-cert "$tls/server.crt" \
  --mtls-key "$tls/server.key" --mtls-client-ca "$tls/ca.crt" --mtls-san-suffix agents.example \
  >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
wait_for_hub "$pid" "$sandbox/out" "$sandbox/err" 'client certificates'
url="$(grep -o 'https://[^ ]*' "$sandbox/out")" || fail "no hub address: $(cat "$sandbox/out")"
plain="$(grep -o 'http://[^ ]*' "$sandbox/out")"

# as WHO CURL-ARGS: the status, 000 when the connection itself is refused
as() {
  local who="$1"
  shift
  curl -s -o "$sandbox/body" -w '%{http_code}' --cacert "$tls/ca.crt" --cert "$tls/$who.crt" --key "$tls/$who.key" "$@" || true
}
push='{"machine": "agent-1", "messages": []}'
readings='{"machine": "agent-1", "messages": [], "readings": [{"provider": "claude", "ts": 1, "source": "line", "window": "weekly", "percent": 99, "account": "work"}]}'

# --- who gets in ---
expect "no certificate, no connection" "$(curl -s -o /dev/null -w '%{http_code}' --cacert "$tls/ca.crt" "$url/v1/health" || true)" 000
expect "nor with another authority's" "$(as impostor "$url/v1/health")" 000
expect "nor over TLS 1.2" "$(as agent-1 --tls-max 1.2 "$url/v1/health")" 000
expect "health" "$(as agent-1 "$url/v1/health")" 200
expect "a certificate that names no agent" "$(as outsider "$url/v1/pools")" 401
expect "a key is no use here" "$(as outsider -H "Authorization: Bearer $key" "$url/v1/pools")" 401
expect "a certificate is no use to the other listener" "$(as agent-1 "$plain/v1/pools")" 401

# --- what it may do ---
expect "nothing, without a policy" "$(as agent-1 --data "$push" "$url/v1/ingest")" 403
hub policy import "$sandbox/policy.hujson" >/dev/null
expect "a push, from the next request on" "$(as agent-1 --data "$push" "$url/v1/ingest")" 200
expect "but not as another machine" "$(as agent-1 --data '{"machine": "agent-2", "messages": []}' "$url/v1/ingest")" 403
# A push that leaves its machine out is the certificate's; one with a key can't.
expect "the machine left out" "$(as agent-1 --data '{"messages": []}' "$url/v1/ingest")" 200
expect "the machine left empty" "$(as agent-1 --data '{"machine": "", "messages": []}' "$url/v1/ingest")" 200
for body in '{"messages": []}' '{"machine": "", "messages": []}'; do
  expect "a key names its machine: $body" "$(curl -s -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $key" --data "$body" "$plain/v1/ingest")" 400
done
expect "nor the plan's readings" "$(as agent-1 --data "$readings" "$url/v1/ingest")" 403
grep -q 'plan readings' "$sandbox/body" || fail "no reason for refusing readings: $(cat "$sandbox/body")"
expect "nor to read" "$(as agent-1 "$url/v1/pools")" 403
expect "the common name counts for nothing" "$(as agent-1.agents.example --data "$push" "$url/v1/ingest")" 401
expect "the DNS name is what counts" "$(as outsider.elsewhere.example --data "$push" "$url/v1/ingest")" 200
# Metrics: the totals for any certificate, each pool's series for one that may read the pools.
totals_only() {
  expect "metrics for $1" "$(as "$1" "$url/metrics")" 200
  grep -q '^allot_hub_pools ' "$sandbox/body" || fail "no totals for $1: $(cat "$sandbox/body")"
  if grep -q '^allot_hub_pool_' "$sandbox/body"; then fail "pool series for $1: $(cat "$sandbox/body")"; fi
}
expect "nor one that isn't in the policy" "$(as reader "$url/v1/pools")" 403
expect "the laptop's key still reads" "$(curl -s -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $key" "$plain/v1/pools")" 200

# --- allot-push, with what Adjutant gives it ---
workspace="$sandbox/vm/shop"
transcript "$workspace" s1 msg_1 30 4000 >/dev/null
agent_push() {
  env -i PATH="$PATH" HOME="$sandbox/vm" ADJUTANT_STATE_DIR="$sandbox/vm/state" ADJUTANT_WORKSPACE="$workspace" \
    ADJUTANT_AGENT_NAME="Display Name" CLAUDE_CONFIG_DIR="$ALLOT_CLAUDE_DIR" ALLOT_ACCOUNT=work ALLOT_HUB_URL="$url" \
    ADJUTANT_TLS_CERT="$tls/agent-1.crt" ADJUTANT_TLS_KEY="$tls/agent-1.key" ADJUTANT_TLS_CA="$tls/ca.crt" "$@" "$push_bin"
}
if agent_push ADJUTANT_TLS_CA="$tls/stranger-ca.crt" >/dev/null 2>&1; then fail "pushed to a hub it can't trust"; fi
if agent_push ALLOT_MACHINE=agent-2 >/dev/null 2>"$sandbox/err"; then fail "pushed as another machine"; fi
grep -q '403' "$sandbox/err" || fail "no reason for pushing as another machine: $(cat "$sandbox/err")"
# Adjutant's display name isn't the machine: the certificate's DNS name is.
expect "allot-push gets through" "$(agent_push)" "claude: 1 sent"
expect "its usage is the certificate's machine's" \
  "$(curl -s -H "Authorization: Bearer $key" "$plain/v1/status?provider=claude&account=work" | jq -c '[.machines[].name]')" '["agent-1"]'

# --- the plan's readings, once the policy trusts the agent with them ---
sed 's/"usage:push"/"usage:push", "readings:push"/' "$sandbox/policy.hujson" >"$sandbox/readings.hujson"
hub policy import "$sandbox/readings.hujson" >/dev/null
expect "the plan's readings, when the policy allows them" "$(as agent-1 --data "$readings" "$url/v1/ingest")" 200

# --- the dispatch check, for a certificate the policy lets read ---
expect "the check needs leave to read" "$(as agent-1 "$url/v1/budget?provider=claude&account=work&project=shop")" 403
cat >"$sandbox/reader.hujson" <<'POLICY'
{
  "groups": {"agents": ["agent-*"]},
  "allot": [
    {"principals": ["group:agents"], "capabilities": ["usage:push", "readings:push"]},
    {"principals": ["reader"], "capabilities": ["usage:read"]},
  ],
}
POLICY
hub policy import "$sandbox/reader.hujson" >/dev/null
hub budget reserve weekly=50 >/dev/null
expect "the check" "$(as reader "$url/v1/budget?provider=claude&account=work&project=shop&priority=low")" 200
# The only reading is ancient: stale, so the check fails open.
expect "stale readings let work start" "$(jq -c '[.project, .priority, .allow, .fresh, .stale]' "$sandbox/body")" '["shop","low",true,false,true]'
# There is a pool by now, so only the policy keeps its series from the others.
expect "metrics for a reader" "$(as reader "$url/metrics")" 200
grep -q '^allot_hub_pool_fresh{' "$sandbox/body" || fail "no pool series for a reader: $(cat "$sandbox/body")"
grep -q '^allot_hub_pool_limited{.*account="work"} 0$' "$sandbox/body" || fail "no account: $(cat "$sandbox/body")"
totals_only agent-1
totals_only outsider
expect "no connection for metrics without a certificate" \
  "$(curl -s -o /dev/null -w '%{http_code}' --cacert "$tls/ca.crt" "$url/metrics" || true)" 000
expect "a priority it knows" "$(as reader "$url/v1/budget?provider=claude&account=work&priority=urgent")" 400

# --- the selection, for the same reader ---
choice='{"project": "shop", "candidates": [{"id": "claude-work", "allot": {"provider": "claude", "account": "work"}}]}'
expect "the selection needs leave to read" "$(as agent-1 --data "$choice" "$url/v1/select")" 403
expect "the selection" "$(as reader --data "$choice" "$url/v1/select")" 200
expect "a stale account may start" "$(jq -c '[.allow, .selected.id, .stale, .ranked[0].stale]' "$sandbox/body")" '[true,"claude-work",true,true]'

# --- the policy decides for the next scrape too, and --no-metrics turns both listeners' off ---
hub policy import "$sandbox/policy.hujson" >/dev/null
totals_only reader
hub policy import "$sandbox/reader.hujson" >/dev/null
kill -TERM "$pid" && wait "$pid" 2>/dev/null || true
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --no-metrics --db "$db" --mtls-listen 127.0.0.1:0 \
  --mtls-cert "$tls/server.crt" --mtls-key "$tls/server.key" --mtls-client-ca "$tls/ca.crt" \
  --mtls-san-suffix agents.example >"$sandbox/quiet" 2>"$sandbox/err" &
pid=$!
wait_for_hub "$pid" "$sandbox/quiet" "$sandbox/err" 'client certificates' "the hub without metrics"
url="$(grep -o 'https://[^ ]*' "$sandbox/quiet")" || fail "no hub address: $(cat "$sandbox/quiet")"
expect "the reader still reads the pools" "$(as reader "$url/v1/pools")" 200
expect "no metrics when turned off" "$(as reader "$url/metrics")" 404
