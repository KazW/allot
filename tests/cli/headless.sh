#!/usr/bin/env bash
# The headless allot, as a cluster VM runs it: the fleet's status, accounts
# and pools from a hub, over a key or a client certificate, with no Qt and
# nothing kept; and a clear no for what only the desktop allot does.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

headless="$(dirname "$ALLOT_BIN")/../headless/allot"
[[ -x $headless ]] || fail "no headless allot beside $ALLOT_BIN"
if ldd "$headless" | grep -i qt; then fail "the headless allot links Qt"; fi

db="$sandbox/hub.db"
tls="$sandbox/tls"
mkdir -p "$tls" "$sandbox/vm"
pid=
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT

# vm VAR=VALUE...: the headless allot with only what the VM gives it.
vm() {
  local vars=()
  while [[ $# -gt 0 && $1 == *=* ]]; do vars+=("$1"); shift; done
  env -i PATH="$PATH" HOME="$sandbox/vm" "${vars[@]}" "$headless" "$@"
}

# --- what needs no hub ---
expect "the version" "$(vm --version | cut -d' ' -f1)" allot
[[ -n $(vm --version | cut -d' ' -f2) ]] || fail "no version number"
vm --help | grep -c 'hub pools' >/dev/null || fail "the help doesn't list hub pools"
vm -h | grep -c ALLOT_HUB_URL >/dev/null || fail "the help doesn't list the environment"

# --- the skills, which need no hub either ---
root="$(cd "$(dirname "$0")/../.." && pwd)"
skill=allot-agent-quickstart
vm --help | grep -c 'skills show' >/dev/null || fail "the help doesn't list the skills"
expect "the skills are the Markdown files" "$(vm skills list | cut -f1)" "$(basename -a -s .md "$root"/skills/*.md)"
while IFS=$'\t' read -r name description; do
  [[ -n $description ]] || fail "$name has no description"
  vm skills show "$name" >"$sandbox/skill.md"
  cmp "$sandbox/skill.md" "$root/skills/$name.md" || fail "$name isn't as skills/$name.md: mise run embed-skills"
  vm skills show "$name" --json | jq -j .content | cmp - "$root/skills/$name.md" || fail "$name differs in JSON"
done < <(vm skills list)
expect "the list in JSON" "$(vm skills list --json | jq -r '.[] | [.name, .description] | @tsv')" "$(vm skills list)"
expect "its fields" "$(vm skills list --json | jq -c '.[0] | keys')" '["description","name"]'
expect "a skill's fields" "$(vm skills show "$skill" --json | jq -c '[keys, .name]')" \
  "[[\"content\",\"description\",\"name\"],\"$skill\"]"
vm skills | grep -c 'skills COMMAND' >/dev/null || fail "allot skills doesn't say how to use it"
for wrong in "show nosuch" show "show $skill more" nosuch "list more" "list --bogus"; do
  rc=0
  # shellcheck disable=SC2086 # the words of the command
  vm skills $wrong >"$sandbox/out" 2>"$sandbox/err" || rc=$?
  expect "'skills $wrong' is a usage error" "$rc" 2
  [[ ! -s $sandbox/out ]] || fail "'skills $wrong' printed: $(cat "$sandbox/out")"
done
rc=0; vm skills show nosuch --json >"$sandbox/out" 2>"$sandbox/err" || rc=$?
expect "an unknown skill, in JSON" "$rc $(jq -c '[.ok, (.error | test("nosuch.*allot skills list"))]' "$sandbox/out")" '2 [false,true]'
grep -q "'nosuch'.*allot skills list" "$sandbox/err" || fail "no pointer to the list: $(cat "$sandbox/err")"

rc=0; vm >/dev/null 2>&1 || rc=$?
expect "no command is a usage error" "$rc" 2
rc=0; vm status 2>"$sandbox/err" || rc=$?
expect "without a hub it isn't set up" "$rc" 2
grep -q ALLOT_HUB_URL "$sandbox/err" || fail "no hint to set the hub: $(cat "$sandbox/err")"
rc=0; vm ALLOT_HUB_URL=http://allot.example status 2>"$sandbox/err" || rc=$?
expect "plain http only to this machine" "$rc" 2
rc=0; vm hub connect http://hub.example:8443 --json >"$sandbox/out" 2>"$sandbox/err" || rc=$?
expect "unsafe connect" "$rc" 2
jq -e '.ok == false and (.error | contains("http://hub.example:8443") and contains("https://"))' "$sandbox/out" >/dev/null || fail "no HTTPS hint"
connect_json() { vm hub connect "$1" --json; }
check_hub_url_errors connect_json
for safe in 'http://[::1]:8443' http://127.2.3.4:80 http://localhost https://hub.example; do
  rc=0; vm ALLOT_HUB_URL="$safe" hub status 2>"$sandbox/err" || rc=$?
  expect "needs credentials" "$rc" 2
  grep -q ALLOT_CLIENT_CERT "$sandbox/err" || fail "refused $safe"
done
for command in daemon "bar install" mcp "hub serve" budgets "claude setup" "hub key add x" hub; do
  rc=0
  # shellcheck disable=SC2086 # the words of the command
  vm ALLOT_HUB_URL=http://127.0.0.1:1 ALLOT_TOKEN_FILE=/none $command 2>"$sandbox/err" || rc=$?
  expect "'$command' isn't headless" "$rc" 2
  grep -q 'headless allot' "$sandbox/err" || fail "'$command': no reason: $(cat "$sandbox/err")"
done
rc=0; answer="$(vm daemon --json 2>/dev/null)" || rc=$?
expect "a local command, in JSON" "$(jq -c '[.ok, (.error | test("desktop"))]' <<<"$answer")" '[false,true]'
rc=0; vm status --bogus 2>"$sandbox/err" || rc=$?
expect "an option it doesn't know" "$rc" 2

# --- a hub, over a key and over client certificates ---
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
cert reader ca "DNS:reader.agents.example"
cat >"$sandbox/policy.hujson" <<'POLICY'
{"allot": [{"principals": ["reader"], "capabilities": ["usage:read"]}]}
POLICY
allot hub policy import "$sandbox/policy.hujson" --db "$db" >/dev/null
(umask 077 && allot hub key add vm --db "$db" >"$sandbox/key")

# Nothing listens here once the hub is stopped below: a port of a hub that was.
"$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" --mtls-listen 127.0.0.1:0 --mtls-cert "$tls/server.crt" \
  --mtls-key "$tls/server.key" --mtls-client-ca "$tls/ca.crt" --mtls-san-suffix agents.example \
  >"$sandbox/hub.out" 2>"$sandbox/hub.err" &
pid=$!
wait_for_hub "$pid" "$sandbox/hub.out" "$sandbox/hub.err" 'client certificates'
url="$(grep -o 'http://[^ ]*' "$sandbox/hub.out")" || fail "no hub address: $(cat "$sandbox/hub.out")"
mtls="$(grep -o 'https://[^ ]*' "$sandbox/hub.out")" || fail "no mTLS listener: $(cat "$sandbox/hub.out")"

now=$(($(date +%s) * 1000))
later=$((now + 86400000))
batch="$(jq -nc --argjson now "$now" --argjson later "$later" '{machine: "vm-1",
  messages: [{provider: "openai-chatgpt", id: "g1", ts: $now, project: "store", session: "v2", account: "demo", input: 9007199254740992, output: 1},
             {provider: "claude", id: "c1", ts: $now, project: "shop", session: "v1", account: "team", input: 10, output: 20}],
  readings: [{provider: "claude", ts: $now, source: "statusline", window: "weekly", percent: 40, resetsAt: $later, account: "team"},
             {provider: "claude", ts: ($now - 1000), source: "statusline", window: "weekly", percent: 10, resetsAt: $later, account: "solo"},
             {provider: "agy", ts: $now, source: "statusline", window: "agy.gemini.weekly", percent: 5, resetsAt: $later, account: "x y"}]}')"
code="$(curl -sS -o /dev/null -w '%{http_code}' -H "Authorization: Bearer $(cat "$sandbox/key")" \
  -H 'Content-Type: application/json' --data "$batch" "$url/v1/ingest")"
expect "the push" "$code" 200

# keyed ARGS: over http, with the key in a file.
keyed() { vm ALLOT_HUB_URL="$url/" ALLOT_TOKEN_FILE="$sandbox/key" "$@"; }

expect "the hub answers" "$(keyed hub status --json | jq -c '[.configured, .url, .reachable]')" "[true,\"$url\",true]"
# A proxy in the environment never gets a local hub's requests, or the key in them.
expect "a proxy isn't used for a local hub" "$(keyed http_proxy=http://127.0.0.1:1 hub status --json | jq -c .reachable)" true
keyed hub status | grep -c "Connected to $url" >/dev/null || fail "hub status doesn't say which hub"
if keyed hub status --json | grep -c alk_ >/dev/null; then fail "hub status shows the key"; fi
expect "the pools" "$(keyed hub pools --json | jq -c '[.pools[].id] | sort')" '["agy-x y","claude-solo","claude-team","openai-chatgpt-demo"]'
keyed hub pools | grep -cE '^[* ] claude-team +60\.0% left \(weekly\)' >/dev/null || fail "the pools as text: $(keyed hub pools)"

keyed hub pools | grep -cE '^  openai-chatgpt-demo +– left \(not reported\)' >/dev/null || fail "a pool without percentages: $(keyed hub pools)"

accounts="$(keyed accounts --fleet --json)"
expect "the provider's accounts" "$(jq -c '[.accounts[].id]' <<<"$accounts")" '["solo","team"]'
expect "fresh accounts" "$(jq -c '[.fleet, .stale, .active]' <<<"$accounts")" '[true,false,"solo"]'

expect "ALLOT_ACCOUNT marks the active one" \
  "$(vm ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/key" ALLOT_ACCOUNT=team accounts --json | jq -r .active)" team
keyed accounts | grep -c '^Fleet: ' >/dev/null || fail "the accounts' text doesn't say it's the fleet's"
expect "another provider's" "$(keyed accounts --provider agy --json | jq -c '[.accounts[].id]')" '["x y"]'

status="$(keyed status --fleet --account team --json)"
expect "the hub's status" "$(jq -c '[.account.id, .weekly.percent, (.projects[] | select(.path == "shop") | .weekly.tokens.output)]' <<<"$status")" '["team",40,20]'
expect "fresh status" "$(jq -c '[.fleet, .stale, has("staleReason")]' <<<"$status")" '[true,false,false]'
[[ $(jq -r .fetchedAt <<<"$status") == *Z ]] || fail "fetchedAt isn't UTC ISO 8601: $status"
expect "the first account when none is named" "$(keyed status --json | jq -r .account.id)" solo
expect "or the one the VM names" "$(vm ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/key" ALLOT_ACCOUNT=team status --json | jq -r .account.id)" team
expect "an account named with a space" "$(keyed status --provider agy --account 'x y' --json | jq -c '[.account.id, .["agy.gemini.weekly"].percent]')" '["x y",5]'
text="$(keyed status --account team --all)"
grep -q '^Fleet: .*, account team$' <<<"$text" || fail "no banner: $text"
grep -q '%' <<<"$text" || fail "no windows: $text"
grep -q '^  shop ' <<<"$text" || fail "--all doesn't list the projects: $text"
# A provider without quota windows reports all-time project tokens, even without --all.
tokens=(status --fleet --provider openai-chatgpt --account demo)
status="$(keyed "${tokens[@]}" --json)"
expect "token-only status" "$(jq -c '[.windows, .projects[].path, .projects[].allTime.total, .fleet, .stale]' <<<"$status")" \
  '[[],"store",9007199254740993,true,false]'
text="$(keyed "${tokens[@]}")"
expect "the exact project total" "$text" "$(printf 'Fleet: openai-chatgpt, account demo\n  %-14s%s tokens\n  %-14s%s tokens\n  %-30s%s tokens' \
  'Last 5 hours' 9007199254740993 'Last 7 days' 9007199254740993 store 9007199254740993)"
expect "--all needs no quota column" "$(keyed "${tokens[@]}" --all)" "$text"

rc=0; keyed status --account nobody --json >"$sandbox/out" 2>/dev/null || rc=$?
expect "an account the hub doesn't have" "$rc" 1
expect "says so in JSON" "$(jq -c .ok "$sandbox/out")" false
rc=0; keyed status --provider none --json >/dev/null 2>"$sandbox/err" || rc=$?
expect "a provider the hub doesn't have" "$rc" 1
grep -q 'no account of none' "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"

# A key the hub doesn't know.
echo alk_wrong >"$sandbox/wrong"
rc=0; vm ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/wrong" hub pools 2>"$sandbox/err" || rc=$?
expect "a refused read fails" "$rc" 1
grep -q 'answered 401' "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
if grep -q alk_wrong "$sandbox/err"; then fail "printed the key"; fi

# --- client certificates, by allot's own names and Adjutant's ---
certified() {
  vm ALLOT_HUB_URL="$mtls" ALLOT_CLIENT_CERT="$tls/reader.crt" ALLOT_CLIENT_KEY="$tls/reader.key" \
    ALLOT_CA_CERT="$tls/ca.crt" "$@"
}
adjutant() {
  vm ALLOT_HUB_URL="$mtls" ADJUTANT_TLS_CERT="$tls/reader.crt" ADJUTANT_TLS_KEY="$tls/reader.key" \
    ADJUTANT_TLS_CA="$tls/ca.crt" "$@"
}
expect "mTLS: the hub answers" "$(certified hub status --json | jq -c .reachable)" true
expect "mTLS: the pools" "$(certified hub pools --json | jq '.pools | length')" 4
expect "mTLS: the status" "$(certified status --account team --json | jq -c '[.account.id, .weekly.percent]')" '["team",40]'
expect "mTLS by Adjutant's names" "$(adjutant accounts --json | jq -c '[.accounts[].id]')" '["solo","team"]'
expect "Adjutant's names: the status" "$(adjutant status --json | jq -r .account.id)" solo
rc=0; adjutant ADJUTANT_TLS_CA="$tls/stranger-ca.crt" hub status >/dev/null 2>"$sandbox/err" || rc=$?
expect "a hub it can't trust doesn't answer" "$rc" 1
grep -q "Can't reach the hub" "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"

# --- the skill's own examples of the hub's API, as it gives them ---
vm skills show "$skill" | awk '/^```bash$/ { on = 1; block = ""; next }
  /^```$/ { if (on && block ~ /ask_hub/) printf "%s", block; on = 0; next }
  on { block = block $0 "\n" }' >"$sandbox/examples.sh"
examples() {
  env -i PATH="$PATH" HOME="$sandbox/vm" ALLOT_PROVIDER=claude ALLOT_ACCOUNT=team "$@" \
    bash -euo pipefail "$sandbox/examples.sh" | jq -sc '[length, .[0].verdict, .[0].allow, .[1].selected.id]'
}
expect "the examples, with a key" "$(examples ALLOT_HUB_URL="$url/" ALLOT_TOKEN_FILE="$sandbox/key")" '[2,"ok",true,"first"]'
expect "the examples, with a certificate" "$(examples ALLOT_HUB_URL="$mtls" ADJUTANT_TLS_CERT="$tls/reader.crt" \
  ADJUTANT_TLS_KEY="$tls/reader.key" ADJUTANT_TLS_CA="$tls/ca.crt")" '[2,"ok",true,"first"]'

# A .curlrc can't log the key, and the key never goes to another machine in the clear.
mkdir -p "$sandbox/vm"
printf 'trace-ascii = "%s"\n' "$sandbox/trace" >"$sandbox/vm/.curlrc"
expect "the examples, with a .curlrc" "$(examples ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/key")" '[2,"ok",true,"first"]'
[[ ! -e $sandbox/trace ]] || fail "the examples read .curlrc"
rm "$sandbox/vm/.curlrc"
expect "the examples, with a proxy set" "$(examples http_proxy=http://127.0.0.1:1 ALLOT_HUB_URL="$url" ALLOT_TOKEN_FILE="$sandbox/key")" '[2,"ok",true,"first"]'
for unsafe in http://hub.invalid http://127.0.0.1:1@hub.invalid http://127.0.0.1.hub.invalid:1; do
  if examples ALLOT_HUB_URL="$unsafe" ALLOT_TOKEN_FILE="$sandbox/key" >/dev/null 2>"$sandbox/err"; then fail "the examples asked $unsafe"; fi
  grep -q 'must start with https://' "$sandbox/err" || fail "no reason to refuse $unsafe: $(cat "$sandbox/err")"
done

# --- the hub goes away: nothing kept, so nothing to show ---
kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true
rc=0; keyed hub status --json >"$sandbox/out" 2>/dev/null || rc=$?
expect "a stopped hub doesn't answer" "$rc" 1
expect "and says so" "$(jq -c '[.reachable, (.error | test("reach"))]' "$sandbox/out")" '[false,true]'
rc=0; keyed status --account team >/dev/null 2>"$sandbox/err" || rc=$?
expect "no status from a stopped hub" "$rc" 1
grep -q "Can't reach the hub" "$sandbox/err" || fail "no reason: $(cat "$sandbox/err")"
if [[ -n $(find "$sandbox/vm" -mindepth 1 -print -quit) ]]; then fail "the headless allot kept something: $(find "$sandbox/vm")"; fi
