#!/usr/bin/env bash
# Backups of the database: one now, the list, and restoring one, which keeps the
# current database first and is refused while the daemon runs (systemctl is a
# stub that says it does).
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

project="$sandbox/work/app"
folder="$ALLOT_STATE_DIR/backups"
file="$(transcript "$project" s1 msg_1 30 4000)"
statusline_input "$project" "$file" 12.5 30 | allot statusline >/dev/null
weekly() { (cd "$project" && allot status --json | jq -r .weekly.percent); }
expect "reading before" "$(weekly)" 12.5

[[ ! -e $folder ]] || fail "a backups folder exists before any backup"
[[ "$(allot backups)" == *"No backups yet"* ]] || fail "an empty list doesn't say so"
expect "empty list as JSON" "$(allot backups --json | jq -c .backups)" '[]'

# One now: its path is printed, named for the local time.
path="$(allot backup)"
[[ $path == "$folder"/allot-[0-9][0-9][0-9][0-9][0-9][0-9][0-9][0-9]-[0-9][0-9][0-9][0-9][0-9][0-9].db* ]] ||
  fail "the printed path isn't a backup in the folder: $path"
[[ -s $path ]] || fail "the backup is missing or empty: $path"
if command -v zstd >/dev/null; then
  [[ $path == *.db.zst ]] || fail "zstd is on PATH but the backup isn't compressed: $path"
  zstd -t -q "$path" || fail "the compressed backup is damaged"
else
  [[ $path == *.db ]] || fail "no zstd, but the backup is named as compressed: $path"
fi
# The folder holds only finished copies: nothing half-written under another name.
[[ -z "$(find "$folder" -name '*.tmp')" ]] || fail "a temporary copy was left behind"
# Local time, from the system's zone database: the name's date is the local date today.
[[ $(basename "$path") == allot-"$(date +%Y%m%d)"-* ]] || fail "the name doesn't carry today's local date: $path"

# Without zstd on PATH the copy is kept as it is.
sleep 1
plain="$(PATH="$sandbox/stubs" "$ALLOT_BIN" backup)"
[[ $plain == *.db ]] || fail "without zstd the backup should be uncompressed: $plain"
[[ "$(head -c 15 "$plain")" == "SQLite format 3" ]] || fail "the uncompressed backup isn't a SQLite file"

# The list, newest first, with sizes; the same as JSON.
listed="$(allot backups --json)"
expect "two copies" "$(jq -r '.backups | length' <<<"$listed")" 2
expect "newest first" "$(jq -r '.backups[0].path' <<<"$listed")" "$plain"
expect "kind" "$(jq -r '.backups[0].kind' <<<"$listed")" daily
expect "size is the file's" "$(jq -r '.backups[0].size' <<<"$listed")" "$(stat -c %s "$plain")"
expect "compressed flag" "$(jq -r '.backups[0].compressed' <<<"$listed")" false
text="$(allot backups)"
[[ $text == *"$(basename "$plain")"*daily* ]] || fail "the text list doesn't show the copy: $text"
# Names have one-second resolution: a second copy in the same second is the first.
sleep 1
expect "json of one backup" "$(PATH="$sandbox/stubs" "$ALLOT_BIN" backup --json | jq -r .ok)" true

# Change what the database holds, then restore the first copy.
sleep 1
statusline_input "$project" "$file" 77 30 | allot statusline >/dev/null
expect "reading after" "$(weekly)" 77

# The daemon "runs": nothing is restored, nothing is copied, and the reason is said.
cat >"$sandbox/stubs/systemctl" <<STUB
#!/bin/sh
echo "systemctl \$*" >>"$sandbox/stub.log"
exit 0
STUB
before="$(find "$folder" -type f | wc -l)"
if refused="$(allot restore "$path" 2>&1)"; then fail "restore ran while the daemon was active"; fi
[[ $refused == *"daemon is running"* ]] || fail "the refusal doesn't say why: $refused"
grep -q 'systemctl --user is-active .*allot.service' "$sandbox/stub.log" || fail "the daemon wasn't asked about"
expect "no copy made by a refused restore" "$(find "$folder" -type f | wc -l)" "$before"
expect "reading after a refused restore" "$(weekly)" 77
refusedJson="$(allot restore "$path" --json 2>/dev/null || true)"
expect "refusal as JSON" "$(jq -r .ok <<<"$refusedJson")" false

# The daemon is not running: the database is replaced, and the one it replaced is kept.
printf '#!/bin/sh\nexit 3\n' >"$sandbox/stubs/systemctl"
restored="$(allot restore "$path")"
[[ $restored == Restored* ]] || fail "restore didn't say it restored: $restored"
expect "reading after restore" "$(weekly)" 12.5
kinds="$(allot backups --json | jq -r '[.backups[].kind] | sort | join(",")')"
expect "kinds" "$kinds" daily,daily,daily,pre-restore
[[ ! -e "$ALLOT_STATE_DIR/allot.db.restoring" ]] || fail "the staged copy was left behind"

# A copy named without its folder, and one that doesn't exist or isn't a database.
sleep 1
allot restore "$(basename "$plain")" >/dev/null || fail "restore by name failed"
if allot restore "$sandbox/missing.db" >/dev/null 2>&1; then fail "restoring a missing file succeeded"; fi
echo "not a database" >"$sandbox/junk.db"
if allot restore "$sandbox/junk.db" >/dev/null 2>&1; then fail "restoring a text file succeeded"; fi
expect "reading after the refusals" "$(weekly)" 12.5
if allot restore >/dev/null 2>&1; then fail "restore without a file succeeded"; fi

# They are in the help.
help="$(allot help)"
for command in "backup [--json]" "backups [--json]" "restore FILE [--json]"; do
  [[ $help == *"$command"* ]] || fail "the help doesn't list $command"
done
