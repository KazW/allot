# Shared by lint:standards and lint:surfaces: run a check on the staged change
# with its message (--commit-msg FILE, from the commit-msg hook) or on every
# commit of a range (--range A..B, from CI). A check is a function called as
#   check LABEL OLD NEW MESSAGE
# where OLD and NEW are the trees to compare; an empty NEW means the index.
# It returns non-zero to refuse the change.
# shellcheck shell=bash

empty_tree=4b825dc642cb6eb9a060e54bf8d69288fbee4904

# changed_files: the paths between $OLD and $NEW, one per line. For a merge
# ($OTHER is its second parent) only the paths that differ from both parents,
# which is what the merge itself, as resolved, changed.
changed_files() {
  if [[ -n ${OTHER:-} ]]; then
    comm -12 <(diff_names "$OLD" "$NEW" | sort) <(diff_names "$OTHER" "$NEW" | sort)
  else
    diff_names "$OLD" "$NEW"
  fi
}
# diff_names FROM TO: the paths that differ; an empty TO means the index.
diff_names() {
  if [[ -z $2 ]]; then
    git -c core.quotepath=false diff --cached --name-only --no-renames "$1"
  else
    git -c core.quotepath=false diff --name-only --no-renames "$1" "$2"
  fi
}

# changed_lines PATH: the lines added or removed in PATH, with their +/-.
changed_lines() {
  if [[ -z $NEW ]]; then
    git diff --no-color --cached -U0 --no-renames "$OLD" -- "$1"
  else
    git diff --no-color -U0 --no-renames "$OLD" "$NEW" -- "$1"
  fi | awk '/^@@/ { body = 1; next } body && /^[+-]/' # not the file headers, which start ---/+++
}

# old_blob / new_blob PATH: the file's content on each side, empty if absent.
old_blob() { git show "$OLD:$1" 2>/dev/null || true; }
new_blob() {
  if [[ -z $NEW ]]; then git show ":$1" 2>/dev/null || true; else git show "$NEW:$1" 2>/dev/null || true; fi
}

# trailer_value MESSAGE KEY: the value of the last line "KEY: value", if any.
# Any paragraph counts, so two trailers separated by a blank line both work.
trailer_value() {
  printf '%s\n' "$1" | sed -n "s/^$2:[[:space:]]*//Ip" | tail -n 1
}

# run_check CALLBACK ARGS...: dispatch on the mode and return 1 if any
# commit is refused. The callback gets OLD, NEW, OTHER (a merge's second
# parent, else empty) and MERGE (1 for a merge, 2 for an autosquash commit: the subject is git's; a range also refuses one
# as unsquashed) in its environment. A merge
# is checked too, for what its resolution changed.
run_check() {
  local check="$1" status=0 label old other message commit merge commits
  shift
  case ${1:-} in
    --commit-msg)
      [[ -f ${2:-} ]] || { echo "usage: --commit-msg FILE [--amend]" >&2; return 2; }
      # Drop git's comment lines and everything under the scissors line.
      message="$(sed -e '/^# -* >8 -*$/,$d' -e '/^#/d' "$2")"
      other="" merge=0
      if other="$(git rev-parse -q --verify MERGE_HEAD)"; then merge=1; else other=""; fi
      # An autosquash commit's subject is git's, but its change is checked.
      if [[ $message =~ ^(fixup!|squash!|amend!)[[:space:]] ]]; then merge=${merge/0/2}; fi
      old=HEAD
      git rev-parse -q --verify HEAD >/dev/null || old=$empty_tree
      # Amending replaces HEAD, so the change is against HEAD's parent (and an
      # amended merge is still a merge).
      if [[ ${3:-} == --amend && $old == HEAD ]]; then
        old="HEAD^"
        git rev-parse -q --verify "$old" >/dev/null || old=$empty_tree
        if other="$(git rev-parse -q --verify HEAD^2)"; then merge=1; else other=""; fi
        if [[ $message =~ ^(fixup!|squash!|amend!)[[:space:]] ]]; then merge=${merge/0/2}; fi
      fi
      OLD=$old NEW="" OTHER=$other MERGE=$merge "$check" "the staged change" "$old" "" "$message" || status=1
      ;;
    --range)
      [[ -n ${2:-} ]] || { echo "usage: --range A..B" >&2; return 2; }
      commits="$(git rev-list --reverse "$2")" || { echo "cannot list the commits of $2" >&2; return 2; }
      while read -r commit; do
        [[ -n $commit ]] || continue
        old="$commit^"
        other="" merge=0
        if other="$(git rev-parse -q --verify "$commit^2")"; then merge=1; else other=""; fi
        git rev-parse -q --verify "$old" >/dev/null || old=$empty_tree
        label="$(git log -1 --format='%h %s' "$commit")"
        message="$(git log -1 --format=%B "$commit")"
        # Branches merge with their history, so an autosquash commit in a range
        # would land as it is: it must be squashed first. Its change is still checked.
        if [[ $message =~ ^(fixup!|squash!|amend!)[[:space:]] ]]; then
          echo "$label: an autosquash commit; squash it (git rebase -i --autosquash) before it is pushed" >&2
          status=1
          merge=${merge/0/2}
        fi
        OLD=$old NEW=$commit OTHER=$other MERGE=$merge "$check" "$label" "$old" "$commit" "$message" || status=1
      done <<<"$commits"
      ;;
    *)
      echo "usage: $0 --commit-msg FILE | --range A..B" >&2
      return 2
      ;;
  esac
  return "$status"
}
