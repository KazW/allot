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
  ALLOT_ACCOUNTS ALLOT_CLAUDE_BIN ALLOT_PLUGIN_SOURCE ALLOT_MCP_LOG
)

# Variables that redirect allot to the user's session or Claude account when
# set; they must be gone.
SANDBOX_UNSET_VARS=(
  CLAUDE_CONFIG_DIR OMARCHY_AGENT_CLAUDE_HOME OMARCHY_PATH
  HYPRLAND_INSTANCE_SIGNATURE WAYLAND_DISPLAY DISPLAY
  ANTHROPIC_API_KEY ANTHROPIC_AUTH_TOKEN QT_QPA_PLATFORMTHEME QT_IM_MODULE
)

# Commands allot starts that reach the user's session. Each is replaced by a
# stub on PATH that only appends its arguments to $SANDBOX_ROOT/stub.log.
SANDBOX_STUBS=(
  notify-send hyprctl omarchy-font-current omarchy-shell omarchy-restart-shell
  omarchy-plugin-enable omarchy-plugin-disable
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
  export ALLOT_PLUGIN_SOURCE="$root/plugin-source"
  export ALLOT_MCP_LOG="$root/mcp.log"
  unset "${SANDBOX_UNSET_VARS[@]}"

  # A reused sandbox may hold symlinks: resolve every destination and refuse
  # anything outside the root before the first write.
  local dir
  for dir in "$ALLOT_CLAUDE_DIR/projects" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" "$XDG_DATA_HOME" \
    "$XDG_CACHE_HOME" "$root/work" "$root/stubs" "$XDG_RUNTIME_DIR"; do
    sandbox_inside "$dir"
  done
  for stub in "${SANDBOX_STUBS[@]}"; do sandbox_inside "$root/stubs/$stub"; done
  mkdir -p "$ALLOT_CLAUDE_DIR/projects" "$XDG_CONFIG_HOME" "$XDG_STATE_HOME" \
    "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$root/work" "$root/stubs" "$XDG_RUNTIME_DIR"
  chmod 700 "$XDG_RUNTIME_DIR"

  for stub in "${SANDBOX_STUBS[@]}"; do
    printf '#!/bin/sh\necho "%s $*" >>"%s/stub.log"\nexit 1\n' "$stub" "$root" >"$root/stubs/$stub"
    chmod +x "$root/stubs/$stub"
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
