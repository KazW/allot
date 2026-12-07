# The one definition of allot's sandbox, shared by tests/cli/lib.bash and the
# `sandbox` tasks. Sourced, never run.
#
#   sandbox_setup <dir>   point everything allot, Claude Code, and Omarchy
#                         could read or write at <dir>, then verify it
#   sandbox_verify        exit non-zero unless every one of those lives under
#                         the sandbox root (run again after any change)
#
# Every path variable is checked, not trusted: one that is unset, empty, or
# outside the sandbox (the user's real home included) stops the run instead
# of letting allot fall back to real data.
# shellcheck shell=bash

# Every variable that names a location, and so must sit under the sandbox.
SANDBOX_PATH_VARS=(
  HOME XDG_CONFIG_HOME XDG_STATE_HOME XDG_DATA_HOME XDG_CACHE_HOME XDG_RUNTIME_DIR
  ALLOT_CLAUDE_DIR ALLOT_STATE_DIR ALLOT_CONFIG_DIR ALLOT_OMARCHY_USAGE
  ALLOT_ACCOUNTS ALLOT_CLAUDE_BIN ALLOT_PLUGIN_SOURCE ALLOT_MCP_LOG ALLOT_AGY_DIR ALLOT_AGY_BIN
)

# Variables that redirect allot to the user's session or Claude account when
# set; they must be gone.
SANDBOX_UNSET_VARS=(
  CLAUDE_CONFIG_DIR OMARCHY_AGENT_CLAUDE_HOME OMARCHY_PATH
  HYPRLAND_INSTANCE_SIGNATURE WAYLAND_DISPLAY DISPLAY
  ANTHROPIC_API_KEY ANTHROPIC_AUTH_TOKEN QT_QPA_PLATFORMTHEME QT_IM_MODULE
)

# Commands allot starts that reach the user's session. Each is replaced by a
# stub on PATH that only appends its arguments to $SANDBOX_ROOT/stub.log and
# exits 1 (for systemctl: no unit is active, so a restore may go on).
SANDBOX_STUBS=(
  notify-send hyprctl omarchy-font-current omarchy-shell omarchy-restart-shell
  omarchy-plugin-enable omarchy-plugin-disable systemctl
)

# The account database's home, not $HOME: HOME may already be wrong.
sandbox_real_home() { realpath -m "$(getent passwd "$(id -u)" | cut -d: -f6)"; }

sandbox_die() {
  echo "sandbox: $*" >&2
  exit 1
}

# Die unless <path>, with every symlink resolved, lies inside the sandbox.
sandbox_inside() {
  local resolved
  resolved="$(realpath -m "$1")"
  [[ $resolved/ == "${SANDBOX_ROOT:?}"/* ]] || sandbox_die "$1 resolves to $resolved, outside the sandbox $SANDBOX_ROOT"
}

# Reads Qt's output (QT_MESSAGE_PATTERN="QTMSG[%{type}] %{message}") on stdin
# and prints the lines that are problems: typed warning/critical/fatal
# messages whatever their wording, and untyped output (a GTK or loader
# message) that says warning or error.
sandbox_qt_problems() {
  awk '/^sandbox: / || /^QTMSG\[(debug|info)\]/ { next }
       /^QTMSG\[/ { print; next }
       tolower($0) ~ /warning|error|binding loop/ { print }'
}

# Every write the sandbox scripts make goes through these helpers, so nothing
# is created, copied, appended or chmodded through a symlink or into a
# directory by mistake.

# Die unless <path> is a place a regular file can be written: not a symlink,
# not a directory, and (unless "anywhere") inside the sandbox.
sandbox_dest() {
  [[ ! -L $1 ]] || sandbox_die "$1 is a symlink"
  [[ ! -d $1 ]] || sandbox_die "$1 is a directory"
  # A second hard link could be a real file's inode: writing or chmodding
  # here would change it too.
  [[ ! -e $1 || $(stat -c %h "$1") -le 1 ]] || sandbox_die "$1 has more than one hard link"
  [[ ${2:-} == anywhere ]] || sandbox_inside "$1"
}

# sandbox_mkdir <dir>...: mkdir -p, after each resolves inside the sandbox.
sandbox_mkdir() {
  local dir
  for dir in "$@"; do sandbox_inside "$dir"; done
  mkdir -p "$@"
}

# sandbox_install <source> <dest> [anywhere]: copy one file, never into a
# directory and never through a symlink at the destination.
sandbox_install() {
  sandbox_dest "$2" "${3:-}"
  cp -LT "$1" "$2"
}

# sandbox_emit <dest> <mode>: write stdin to <dest> with <mode>.
sandbox_emit() {
  sandbox_dest "$1"
  cat >"$1"
  chmod "$2" "$1"
}

# Die if any symlink already in the sandbox leads out of it (a reused one).
sandbox_check_links() {
  local link
  [[ -d $SANDBOX_ROOT ]] || return 0
  while IFS= read -r -d '' link; do sandbox_inside "$link"; done < <(find "$SANDBOX_ROOT" -type l -print0)
}

sandbox_setup() {
  local root real stub
  root="$(realpath -m "${1:?sandbox_setup needs a directory}")"
  real="$(sandbox_real_home)"
  [[ $root != "$real" && $real/ != "$root"/* ]] || sandbox_die "$root is the real home or contains it"

  export SANDBOX_ROOT="$root"
  export HOME="$root/home"
  export XDG_CONFIG_HOME="$HOME/.config"
  export XDG_STATE_HOME="$HOME/.local/state"
  export XDG_DATA_HOME="$HOME/.local/share"
  export XDG_CACHE_HOME="$HOME/.cache"
  export XDG_RUNTIME_DIR="$root/run"
  export ALLOT_CLAUDE_DIR="$HOME/.claude"
  export ALLOT_STATE_DIR="$XDG_STATE_HOME/allot"
  export ALLOT_CONFIG_DIR="$XDG_CONFIG_HOME/allot"
  export ALLOT_OMARCHY_USAGE="$root/omarchy-claude.json"
  export ALLOT_ACCOUNTS="$root/accounts.json"
  export ALLOT_CLAUDE_BIN="$root/no-claude"
  # agy is not installed in the sandbox (no folder, no binary), so allot offers
  # only Claude; a test that wants agy makes the folder and points the binary at a stub.
  export ALLOT_AGY_DIR="$HOME/.gemini"
  export ALLOT_AGY_BIN="$root/no-agy"
  # The demo (mise run sandbox:demo) leaves a stub that answers `agy usage --json`, so both providers show.
  [[ ! -f $root/agy || ! -x $root/agy ]] || export ALLOT_AGY_BIN="$root/agy"
  export ALLOT_PLUGIN_SOURCE="$root/plugin-source"
  export ALLOT_MCP_LOG="$root/mcp.log"
  unset "${SANDBOX_UNSET_VARS[@]}"

  # A reused sandbox may hold symlinks: check them all, then write only
  # through the helpers.
  sandbox_check_links
  sandbox_mkdir "$ALLOT_CLAUDE_DIR/projects" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME" \
    "$XDG_CACHE_HOME" "$root/work" "$root/stubs" "$XDG_RUNTIME_DIR"
  chmod 700 "$XDG_RUNTIME_DIR"

  # The files the stubs and allot append to, which must not be links.
  sandbox_dest "$root/stub.log"
  sandbox_dest "$ALLOT_MCP_LOG"
  for stub in "${SANDBOX_STUBS[@]}"; do
    printf '#!/bin/sh\necho "%s $*" >>"%s/stub.log"\nexit 1\n' "$stub" "$root" | sandbox_emit "$root/stubs/$stub" +x
  done
  case ":$PATH:" in *":$root/stubs:"*) ;; *) export PATH="$root/stubs:$PATH" ;; esac

  sandbox_verify
}

sandbox_verify() {
  [[ -n ${SANDBOX_ROOT:-} ]] || sandbox_die "SANDBOX_ROOT is not set"
  local real name value resolved stub
  real="$(sandbox_real_home)"
  for name in "${SANDBOX_PATH_VARS[@]}"; do
    value="${!name:-}"
    [[ -n $value ]] || sandbox_die "$name is unset: allot would fall back to real data"
    resolved="$(realpath -m "$value")"
    [[ $resolved != "$real" ]] || sandbox_die "$name is the real home ($value)"
    [[ $resolved/ == "$SANDBOX_ROOT"/* ]] || sandbox_die "$name=$value is outside the sandbox $SANDBOX_ROOT"
  done
  for name in "${SANDBOX_UNSET_VARS[@]}"; do
    [[ -z ${!name:-} ]] || sandbox_die "$name must be unset in the sandbox"
  done
  for stub in "${SANDBOX_STUBS[@]}"; do
    [[ $(command -v "$stub") == "$SANDBOX_ROOT/stubs/$stub" ]] || sandbox_die "$stub is not the sandbox stub"
  done
}
