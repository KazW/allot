#!/usr/bin/env bash
# The hub's OIDC readers: the options go together and are checked before it
# starts, and on the key listener GET /v1/pools takes a token signed by a key
# of the issuer's (from the key cache here, with the issuer away) and nothing
# else does.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"
# Only what each check gives counts, never the environment it ran in.
unset ALLOT_HUB_OIDC_ISSUER ALLOT_HUB_OIDC_AUDIENCES ALLOT_HUB_OIDC_CA_CERT ALLOT_HUB_OIDC_JWKS_URL \
  ALLOT_HUB_OIDC_JWKS_CACHE

db="$sandbox/hub.db"
# Bounded: a check that let one through would start a hub that never stops.
serve() { timeout 10 "$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" "$@"; }
refused() {
  local reason="$1"
  shift
  if serve "$@" 2>"$sandbox/err" >/dev/null; then fail "started with $*"; fi
  grep -q -- "$reason" "$sandbox/err" || fail "no reason for $*: $(cat "$sandbox/err")"
}

# --- the options are checked before anything starts ---
refused "needs --oidc-audience" --oidc-issuer https://issuer.example
refused "need --oidc-issuer" --oidc-audience allot-hub
refused "need --oidc-issuer" --oidc-jwks-cache "$sandbox/jwks.json"
ALLOT_HUB_OIDC_AUDIENCES=allot-hub refused "need --oidc-issuer"
refused "Can't read" --oidc-issuer https://issuer.example --oidc-audience a --oidc-ca-cert "$sandbox/none.pem"
echo "not a certificate" >"$sandbox/empty.pem"
refused "no PEM certificates" --oidc-issuer https://issuer.example --oidc-audiences a,b \
  --oidc-ca-cert "$sandbox/empty.pem"
refused "https:// URL" --oidc-issuer https://issuer.example --oidc-audience a --oidc-jwks-url "ftp://keys"
refused "https:// URL" --oidc-issuer https://issuer.example --oidc-audience a --oidc-jwks-url "http://keys.example/k"
refused "https:// URL" --oidc-issuer https://issuer.example --oidc-audience a --oidc-jwks-url "https:///k"
refused "--oidc-issuer takes an https:// URL" --oidc-issuer http://issuer.example --oidc-audience a
refused "--oidc-issuer takes an https:// URL" --oidc-issuer issuer.example --oidc-audience a
# An audience given, even empty, is the one meant: the environment's isn't taken instead.
ALLOT_HUB_OIDC_AUDIENCES=allot-hub refused "needs --oidc-audience" --oidc-issuer https://issuer.example \
  --oidc-audience ,
ALLOT_HUB_OIDC_AUDIENCES=allot-hub refused "needs --oidc-audience" --oidc-issuer https://issuer.example \
  --oidc-audience ""
ALLOT_HUB_OIDC_AUDIENCES=allot-hub refused "needs --oidc-audience" --oidc-issuer https://issuer.example \
  --oidc-audiences ""
# The key cache can't be the hub's database or a file SQLite keeps beside it.
refused "is the hub's database" --oidc-issuer https://issuer.example --oidc-audience a --oidc-jwks-cache "$db"
refused "is the hub's database" --oidc-issuer https://issuer.example --oidc-audience a --oidc-jwks-cache "$db-wal"

# --- an issuer's key and a token it signed ---
b64url() { basenc --base64url -w0 | tr -d '='; }
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:2048 -out "$sandbox/issuer.key" 2>/dev/null
n="$(openssl rsa -in "$sandbox/issuer.key" -noout -modulus | cut -d= -f2 | basenc --base16 -d | b64url)"
# Kept for this issuer and keys' URL, as the hub keeps them.
printf '{"issuer": "https://issuer.example", "jwksUrl": "https://127.0.0.1:9/keys", "jwks": {"keys": [{"kty": "RSA",
 "kid": "k1", "use": "sig", "alg": "RS256", "n": "%s", "e": "AQAB"}]}}' "$n" >"$sandbox/jwks.json"
cp "$sandbox/jwks.json" "$sandbox/jwks.before"
token() {
  local input
  input="$(printf '{"alg":"RS256","kid":"k1"}' | b64url).$(printf '%s' "$1" | b64url)"
  printf '%s.%s' "$input" "$(printf '%s' "$input" | openssl dgst -sha256 -sign "$sandbox/issuer.key" | b64url)"
}
now=$(date +%s)
good="$(token "{\"iss\":\"https://issuer.example\",\"aud\":\"allot-hub\",\"sub\":\"scope\",\"exp\":$((now + 300))}")"
expired="$(token "{\"iss\":\"https://issuer.example\",\"aud\":\"allot-hub\",\"exp\":$((now - 600))}")"
stranger="$(token "{\"iss\":\"https://issuer.example\",\"aud\":\"elsewhere\",\"exp\":$((now + 300))}")"

# --- the server: the issuer from the environment, its keys from the cache ---
key="$(allot hub key add laptop --db "$db")"
# Nothing listens on port 9: the keys can't be fetched, and the cached ones serve.
ALLOT_HUB_OIDC_ISSUER=https://issuer.example "$ALLOT_BIN" hub serve --listen 127.0.0.1:0 --db "$db" \
  --oidc-audience allot-hub --oidc-jwks-url https://127.0.0.1:9/keys --oidc-jwks-cache "$sandbox/jwks.json" \
  >"$sandbox/out" 2>"$sandbox/err" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null && wait "$pid" 2>/dev/null || true; rm -rf "$sandbox"' EXIT
for _ in $(seq 50); do grep -q 'takes OIDC tokens' "$sandbox/out" && break; sleep 0.1; done
url="$(grep -o 'http://[^ ]*' "$sandbox/out")" || fail "the hub didn't start: $(cat "$sandbox/err")"
grep -q "1 OIDC keys from" "$sandbox/out" || fail "the cache wasn't read: $(cat "$sandbox/out")"
grep -q "can't fetch the OIDC keys" "$sandbox/err" || fail "no word of the issuer away: $(cat "$sandbox/err")"

call() { curl -sS -o "$sandbox/body" -w '%{http_code}' "$@"; }
expect "a token reads the pools" "$(call -H "Authorization: Bearer $good" "$url/v1/pools")" 200
expect "with the pace" "$(jq -r 'has("pools")' "$sandbox/body")" true
expect "a key still does" "$(call -H "Authorization: Bearer $key" "$url/v1/pools")" 200
expect "an expired token is 401" "$(call -H "Authorization: Bearer $expired" "$url/v1/pools")" 401
expect "and says why" "$(jq -r '.error | contains("expired")' "$sandbox/body")" true
expect "another audience's is 401" "$(call -H "Authorization: Bearer $stranger" "$url/v1/pools")" 401
expect "not a token is 401" "$(call -H "Authorization: Bearer a.b.c" "$url/v1/pools")" 401
expect "no status for a token" "$(call -H "Authorization: Bearer $good" "$url/v1/status?provider=claude&account=main")" 401
expect "no budget for a token" "$(call -H "Authorization: Bearer $good" "$url/v1/budget?provider=claude&account=main")" 401
expect "no push for a token" "$(call -H "Authorization: Bearer $good" -d '{"machine":"vm"}' "$url/v1/ingest")" 401
cmp -s "$sandbox/jwks.json" "$sandbox/jwks.before" || fail "a failed fetch changed the key cache"
