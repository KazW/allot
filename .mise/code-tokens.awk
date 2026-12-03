# Turns clang's -Xclang -dump-raw-tokens output (on stdin) into one
# "file<TAB>line<TAB>column" per code token and line it covers. Used by
# .mise/tasks/lint/assertions; `mise run test-assertions` also feeds it dumps
# written by hand (tests/assertions/dump-*.txt). Set file= on the command line.
# A token record ends with its location (and flags), whatever the text
# before it holds: newer clang prints the spelling unescaped, so a raw
# string spreads over several lines of dump. Collect until that end.
{ rec = (rec == "" ? $0 : rec "\n" $0) }
$0 !~ /Loc=<[^>]*>[ \t]*(\[[A-Za-z ]*\][ \t]*)*$/ { next }
{
  kind = rec; sub(/[ \t].*$/, "", kind)
  text = rec; sub(/^[^ \t]+[ \t]+\x27/, "", text)
  tail = $0; match(tail, /\x27[ \t]+Loc=<[^>]*>.*$/)
  text = substr(text, 1, length(text) - RLENGTH)
  loc = $0; sub(/^.*Loc=</, "", loc); sub(/>.*$/, "", loc)
  n = split(loc, p, ":"); line = p[n - 1] + 0; col = p[n] + 0
  rec = ""
  # The token before ended where this one starts: a multi-line token
  # (a raw string) covers the lines in between, which no other token
  # can be on. This needs nothing from the text.
  if (pending) for (l = pLine + 1; l <= line; l++) print file "\t" l "\t" 1
  pending = 0
  if (kind == "comment" || kind == "l_brace" || kind == "r_brace" || kind == "semi") next
  if (kind == "unknown" && text ~ /^([ \t\n]|\\[nrtfv])*$/) next
  print file "\t" line "\t" col
  pending = 1; pLine = line
}
