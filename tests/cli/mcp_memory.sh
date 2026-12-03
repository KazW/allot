#!/usr/bin/env bash
# The MCP server lives as long as its client's session, and each request reads
# weeks of history into memory. It must give that back: after requests over
# 45,000 messages the server holds within 10 MB of what it started with
# (untrimmed, glibc kept 40 to 100 MB of freed pages), and keeps no more as
# requests go on. tests/soak/mcp.sh has the details and `mise run measure:mcp`
# the curve.
# shellcheck source=tests/cli/lib.bash
source "$(dirname "$0")/lib.bash"

# A sanitizer's runtime has its own allocator and shadow memory: sizes mean nothing.
[[ -z ${ALLOT_SANITIZE:-} ]] || exit 0

ALLOT_SOAK_PROJECTS=30 ALLOT_SOAK_MESSAGES=1500 ALLOT_SOAK_CALLS=80 ALLOT_SOAK_SAMPLES=4 \
  ALLOT_SOAK_BOUND_KB=3072 ALLOT_SOAK_IDLE_KB=10240 bash "$(dirname "$0")/../soak/mcp.sh" >/dev/null
