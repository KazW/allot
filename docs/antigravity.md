# Antigravity as a second provider

Status: built. All four steps of the PR order (section 5) are merged: the
`Runtime(providerId)` refactor, the adapters in `src/infra/agy/` (offered once
`agy` looks installed), the window and bar, and `allot agy setup | remove |
status` (the `PreInvocation` hook, the MCP server and the skill; no status
line). Written against `agy` 1.5.22. Everything below marked "verified" was
run or read on a real install; "unverified" is an assumption. There is no live
`agy` probe: v1 is built against fixtures, each unverified point is written
down as an assumption (section 6) and the code tolerates either answer (the
hook payload fields in `src/infra/agy/hook.h` and `transcriptPath` in
`setup.cpp` are marked as such in the code). A probe can come later if a test
cannot settle something.

Decisions for v1 (provisional, the user can override them): scope is the `agy`
CLI only; an over-budget project is blocked at the start of the next prompt;
`allot agy setup` may add allot's entries to agy's config; the bar shows the
provider closest to its budget or limit. Details in section 6.

Antigravity (`agy`) is Google's terminal coding agent. Its plan has two quota
groups, each with a 5-hour and a weekly window:

- Gemini models (Gemini 4 Neon, Carbon, Hydrogen, and the Orchestrator rows).
- Claude and GPT models (the third-party models `agy` also offers).

The aim is a `src/infra/agy/` that implements `Provider`, so the services, the
window, the bar, the CLI and the MCP server show and budget it like Claude
Code. Section 5 lists the one place that needed more than an adapter: the
runtime, the window and the CLI used to assume a single provider.

## 1. Usage: reading what was spent

### Where the tokens are

Two places record every model call. Both are per conversation, and a
conversation id is the directory or file name.

1. `~/.gemini/antigravity-cli/brain/<conversation>/.system_generated/logs/transcript.jsonl`
   (verified). JSON lines, one per step. A model step looks like this (made-up
   values):

   ```json
   {"step_index":4,"source":"MODEL","type":"PLANNER_RESPONSE","status":"DONE",
    "created_at":"2026-12-03T01:42:34Z","model":"gemini-4-neon-high",
    "input_tokens":2670,"cache_read_tokens":8201,"output_tokens":138,
    "tool_calls":[...]}
   ```

   Steps without a model call (`USER_INPUT`, `GENERIC`) carry no token fields.
   There is no cache-write count and no working directory in a line.
   `transcript_full.jsonl` has the same steps with less truncation of long
   content; `chunks/transcript/NNNNNNNN.jsonl` holds the same text in chunk
   files. Omarchy's Agents collector reads this file and adds the same three
   token fields under the step's `model`, carrying the last seen model forward
   (and falling back to "Model Selection" steps when a step names none).

2. `~/.gemini/antigravity-cli/conversations/<conversation>.db` (verified). One
   SQLite database per conversation with tables `steps`, `gen_metadata`,
   `executor_metadata`, `trajectory_meta`, `parent_references`,
   `battle_mode_infos`, `trajectory_metadata_blob`. All payloads are protobuf
   blobs. `gen_metadata.data` holds a usage message: decoded with
   `protoc --decode_raw`, field 1.4 has `2` = input, `3` = output, `5` = cache
   read, and `7` = a model string. For one conversation the transcript lines
   and these numbers agreed (input 10258/2670, output 491/138, cache read
   0/8201), but the database was missing one of the three calls the transcript
   lists, and has an extra field (`1`, a constant 1532 in both rows, and `6`,
   24) nobody has named.

Recommendation: read the transcript. It is JSON, it names the model and the
time on the same line, it matches what Omarchy already reads, and its lines map
onto allot's `Message` without a protobuf decoder. The database stays a
fallback for later (a hand-written varint reader is enough; no protobuf
dependency).

Mapping to `Tokens`: `input_tokens` to `input`, `output_tokens` to `output`,
`cache_read_tokens` to `cacheRead`, cache writes 0. Message id
`<conversation>:<step_index>` (stable, unique, and re-reading a step is
harmless because ids are idempotent in the store).

Unknown: whether `output_tokens` includes thinking tokens. Omarchy sums the
same three fields, and the usage message's field `6` may be the thinking count.
If quota moves more than the fit predicts, this is the first suspect.

### Reading new usage incrementally

`UsageCursor::positions` is a map of unit to number. Unit = the transcript's
path, position = the byte offset consumed, the same shape as the Claude
scanner. `scanAll` lists `brain/*/.system_generated/logs/transcript.jsonl`;
`scanUnit` takes one path (the hook passes `transcriptPath`).

Whether `transcript.jsonl` is appended to or rewritten whole is unverified: on
this install the file and its chunk copy have identical modification times to
the nanosecond and different inodes, and the file was last written a few
hundred milliseconds after its last step, so it appears to be written in
flushes at the end of a turn, not live. A shrunk file is not the only way a
rewrite hides records: one that inserts lines before the offset leaves the file
longer and the byte before the offset still a newline. So the cursor also keeps
a checksum of the last consumed line, in a second entry of the same map
(`<path>#tail`, a 63-bit hash of that line's bytes). Before resuming, the
scanner reads the line that ends at the stored offset and compares: if the file
is shorter than the offset, the byte before it is not a newline, or the
checksum differs, it reads from 0. Ids being idempotent makes that safe. Consequence: usage shows up when a turn ends, not
mid-turn (a long agent run is invisible to the budget until it finishes).

### Which project a conversation belongs to

The transcript carries no directory. The link is
`~/.gemini/antigravity-cli/conversation_summaries.db`, table
`conversation_summaries` (verified), joined on `conversation_id` (the brain
directory name). Relevant columns: `workspace_uris`, `parent_conversation_id`,
`nesting_depth`, `last_modified_time`, `agent_name`, `project_id`, `status`.
There is also a `conversation_parents(conversation_id, parent_id)` table and
an fts table that holds conversation text (ignore it).

- `workspace_uris` is a JSON array of `file://` URIs, for example
  `["file:///home/me/Work/app/docs","file:///home/me/Work/app"]`. Several roots
  happen (`--add-dir`, or the CLI started in a subfolder). On this install the
  first root was a child of the second in every multi-root row; whether the
  first is "the cwd" is unverified.
- Proposed rule: the project is the first root, mapped through allot's existing
  directory-to-project logic. One conversation is charged to one project in v1;
  splitting it across roots has no data to go on.
- Subagents: a child conversation has its own brain directory, a
  `parent_conversation_id` and a `nesting_depth`. No subagent exists on this
  machine, so unverified. Rule: walk `parent_conversation_id` to the root (with
  a visited set and a depth bound) and charge the root's project; the
  `conversation_parents` table and the hook's `rootConversationId` (below)
  should agree. Omarchy does the same: a subagent counts toward the
  conversation that spawned it.
- The summaries row can lag the first steps. `ProjectLink.provisional` exists
  for rows read before the path is known, so use it, and let the next scan
  correct it.
- The summaries database is a live WAL database; open it
  `file:...?mode=ro` with a short busy timeout, as Omarchy does, and treat a
  failure as "project unknown, retry next scan".
- `ProjectResolver::canonical` is the identity for agy (it has no worktree
  convention of its own), after stripping `file://` and a trailing slash.

### Model to quota group

The transcript's `model` is the picker id: `<family>-<effort>`, for example
`gemini-4-neon-high`, `claude-opus-5-5-medium` (`agy models` lists them;
effort is low, medium, high, xhigh or max). Groups, from `agy usage` itself,
which lists the models of each group by name:

| Model id starts with | Group | Bucket ids |
| --- | --- | --- |
| `gemini-` | Gemini Models | `gemini-weekly`, `gemini-5h` |
| `gemini-pro-orchestrator` | Gemini Models | same (the Orchestrator rows) |
| `claude-`, `gpt-` | Claude and GPT models | `3p-weekly`, `3p-5h` |

Allot's `WindowSpec::modelFilter` is a single prefix of the *family*, and
`family()` is the adapter's to define, so no domain change is needed:

- family = `gemini-<codename>` for Gemini (`gemini-neon`, `gemini-carbon`,
  `gemini-hydrogen`, `gemini-argon`, `gemini-orchestrator`), effort dropped
  (thinking is already in the token counts);
- family = `3p-<name>` for the third-party group (`3p-opus`, `3p-sonnet`,
  `3p-gpt`);
- anything else falls to `other-<id>`, which no window counts, and is logged
  once so a new group is noticed.

## 2. Plan readings

### `agy usage --json` (verified)

```
agy usage --json
```

Returns one JSON object. The useful part is `command.data.groups[]`:

```json
{"status":"SUCCESS",
 "command":{"name":"usage","data":{"groups":[
  {"name":"Gemini Models","buckets":[
    {"id":"gemini-weekly","window":"weekly","remaining_fraction":0.988,
     "reset_time":"2026-12-10T01:40:58Z"},
    {"id":"gemini-5h","window":"5h","remaining_fraction":0.982,
     "reset_time":"2026-12-03T06:40:58Z"}]},
  {"name":"Claude and GPT models","buckets":[
    {"id":"3p-weekly","window":"weekly","remaining_fraction":1,
     "reset_time":"1970-01-01T00:00:00Z"},
    {"id":"3p-5h","window":"5h","remaining_fraction":1,
     "reset_time":"1970-01-01T00:00:00Z"}]}]}}}
```

(each bucket also has `name` and, when used, a `description`). Plain
`agy usage` prints the same as tab-separated rows with whole-number percents,
so use `--json`: `remaining_fraction` is a full-precision double.

Mapping to `Reading`: `percent = (1 - remaining_fraction) * 100`,
`resetsAt = reset_time`, `ts` = when the call returned, window id from the
bucket id (`gemini-weekly` to `agy.gemini.weekly`, and so on), source label
`agy-usage`. A bucket whose `reset_time` is the epoch (1970) belongs to a group
that has never been used (or has no window running): no reading, the same as
Claude's paused window. Match on the bucket `id`, not the group's display
name. A bucket id allot does not know is ignored.

Reset timing (verified): the first Gemini call on this install was at
`01:40:58Z` and the two resets are exactly 7 days and 5 hours after that
second. So the windows start with the first response and then run for their
length: `Reset::OnUse` for all four. What happens after expiry (the next
response opens a new window, presumably, as the epoch value for a never-used
group suggests) cannot be seen until a window ends: unverified.

Cost of one call (measured): about 2.0 to 2.4 s wall, about 0.2 s CPU, no
tokens, and it creates no conversation (the conversation count did not change).
It does hit the network: the offline error names
`https://daily-cloudcode-pa.googleapis.com/v1internal:loadCodeAssist`, and the
quota summary is a second request to the same Cloud Code API. Offline it exits
1 with nothing on stdout and a one-line `Error: retrieving quota summary: ...`
on stderr, after about 7 s (in an empty network namespace; a dead DNS could be
slower). I could not reproduce "signed out": credentials live in the Secret
Service keyring, which a scratch `HOME` still reaches. Assume a non-zero exit
with a message on stderr, and treat any non-zero exit, any `status` other than
`SUCCESS`, or JSON of another shape as "no reading" (never as 0% used).

A `GEMINI_API_KEY` session has no account quota (the changelog says `/usage`
explains this and exits); an adapter would see no groups. Not supported in v1:
no windows, and the provider says why.

### Polling

`PlanSource::readings()` is const and sits on the sync path, so a two-second
subprocess does not belong in it. Proposal:

- Add a non-pure `virtual void refresh() {}` to `PlanSource` (no-op for Claude).
  `SyncService` calls it before `importReadings()`. `AgyPlan::refresh()` runs
  `agy usage --json` (timeout 15 s, no shell, binary from `ALLOT_AGY_BIN` or
  `PATH`) and writes the parsed buckets to its own cache file in allot's state
  directory. `readings()`, `changedAt()` and `scheduleResets()` read only that
  file, so the hook and the status commands stay instant.
- When to call: the daemon already notices that transcripts changed. Poll at
  most once a minute while a conversation changed in the last 10 minutes, once
  when a turn ends (the transcript flush), and once every 30 minutes otherwise.
  Back off after a failure (1, 2, 4 ... up to 30 minutes) and say so in
  `allot status`. Never poll when `agy` is not installed.
- The hook never calls `agy usage`; it uses the cache.

### Alternatives

| Source | Pros | Cons |
| --- | --- | --- |
| `agy usage --json` | A supported command, handles sign-in, token refresh, proxy and certificates itself; both groups; exact fractions and resets | 2 s and a network call per poll; needs `agy` on PATH |
| Omarchy's cache `~/.local/state/omarchy/agents/usage/agy.json` | Free to read; no extra requests | Gemini group only plus other groups once touched; two windows labelled Session and Weekly; depends on Omarchy's polling interval; on this machine today it read 0% with no reset time while `agy usage` read about 1% and 2% with resets (its refresh path or timing differs; not investigated) |
| Google's API directly | No subprocess | Needs the OAuth token from the keyring (service `gemini`, user `antigravity`) and refresh logic; undocumented `v1internal` endpoints (`loadCodeAssist`, `retrieveUserQuotaSummary`) that can change; reading another app's credential is a trust and terms question |

Recommendation: `agy usage --json`. It is the only path that is both supported
and complete. Omarchy's cache could be a cheap secondary (as Claude does), but
only if its shape matches; do not build on it in v1.

## 3. Enforcement, MCP, status line

All verified against the documentation compiled into the binary and
`agy plugin validate`.

### Hooks

`agy` has hooks, and they can block. The file is `hooks.json`:

- global: `~/.gemini/config/hooks.json` (the changelog says `/hooks` writes
  there, so TUI and backend agree);
- per workspace: `<workspace>/.agents/hooks.json`;
- inside a plugin: `hooks.json` at the plugin root (plugin commands must be a
  bare executable name or a `./` path inside the plugin).

Format: a JSON object whose keys are hook *names*; each holds events.

```json
{
  "allot": {
    "PreInvocation": [
      {"type": "command", "command": "allot hook --provider agy", "timeout": 10}
    ]
  }
}
```

Events: `SessionStart`, `PreToolUse`, `PostToolUse`, `PreInvocation`,
`PostInvocation`, `Stop`. Tool events take `matcher` groups (a regex on the
tool name, lowercased step type such as `run_command`); the rest take a flat
list. Only `type: "command"`, run with `sh -c`, working directory = the
directory of `hooks.json`, default timeout 30 s, **synchronous** (they block the
agent loop). Input is JSON on stdin in camelCase:
`conversationId`, `rootConversationId` (added in a later release, also inside
subagents), `workspacePaths` (array), `cwd`, `transcriptPath`, `modelName`,
`lastUserInput`, `hookEventName`, plus per-event fields (`invocationNum`,
`toolCall`, `stepIdx`).

Blocking, which maps to what Claude's `UserPromptSubmit` and `PreToolUse` do:

- `PreInvocation` (before every model call) can stop the run:

  ```json
  {"injectSteps":[{"errorMessage":{"userMessage":"allot: over budget ..."}}],
   "terminationBehavior":"terminate"}
  ```

  and can add context: `{"injectSteps":[{"systemMessage":{"systemMessage":"allot: near budget ..."}}]}`.
- `PreToolUse` can answer `{"decision":"deny","reason":"..."}` (also `allow`,
  `ask`, `force_ask`, and an argument `overwrite`). This is the right tool to
  stop a long autonomous run mid-turn.
- Hook input carries no quota readings (Claude's status line does), so the hook
  answers from the cached `agy usage` poll and from `scanUnit(transcriptPath)`.

Two things differ from Claude: `PreInvocation` fires before each model call,
not once per user prompt (the example payload has `invocationNum: 3`), and an
injected `systemMessage` persists in the conversation. Decided behavior: the
hook acts only on the first `PreInvocation` of a turn. There it blocks
(`terminate`) an over-budget project, and injects the near-budget message. A
turn already in progress is never terminated: on later calls the hook may add a
short warning, once per turn, and never blocks. State for "first call of a
turn" is `invocationNum` when it says so (assumed to be 0 or 1 for the first),
else a small per-conversation marker in allot's state directory keyed by
`conversationId` and `lastUserInput`, which works whichever the numbering is.
Unverified, and handled both ways: which of `cwd` and `workspacePaths[0]` is
the project (the adapter tries `cwd`, then each workspace path, and takes the
first that resolves to a known project), and whether `transcriptPath` is the
CLI's `brain/<id>/.system_generated/logs/transcript.jsonl` (when it is absent
or not a file, the hook skips `scanUnit` and reads what the daemon has).

`Integration::sessionEvent` maps the payload: session = `rootConversationId`
(else `conversationId`), transcript = `transcriptPath`, directories = `cwd`
then `workspacePaths`, readings empty. `connect()` adds allot's entry to the `PreInvocation` list under an `"allot"`
key in `~/.gemini/config/hooks.json` and `disconnect()` removes that entry (and
the key, or the file when allot created it, only when nothing else is left in
it; a file that was there before allot, such as agy's own, stays as `{}`). An
empty or whitespace-only config file, which agy creates when it migrates its
config, counts as `{}`; content that isn't JSON is left alone and reported. A user's other hooks are
never touched. The SetupParts are `hook`, `server` and `skill`, without a
status line (see below). Built: the "first call of a turn" rules are in
`src/infra/agy/hook.cpp` (`AgyHook::phaseOf`), the notes in
`<state>/agy-turns/`. Beyond the text above: a subagent (its
`rootConversationId` differs from its `conversationId`) is never first, since
it runs inside its parent's turn; with a note, a new `lastUserInput` or an
`invocationNum` that did not rise opens a turn; with no note and an
`invocationNum` above 1 the call is treated as mid-turn (warn only). A call
that blocked or advised at the start of a turn counts as the turn's one
message. Files are rewritten with their keys sorted (Qt's JSON), indented.

### MCP

Supported. `agy mcp add [flags] <name> <command> [args...]` (stdio, or an
http URL; `-e KEY=value`) writes `~/.gemini/config/mcp_config.json`:

```json
{"mcpServers":{"allot":{"command":"/usr/bin/allot","args":["mcp","--provider","agy"],
 "disabled":false,"env":{}}}}
```

`agy mcp list/remove/enable/disable` exist. Built: `Integration` edits
`mcp_config.json` directly instead of shelling out to `agy`, so setup never
runs `agy`. The server must be told the provider (`allot mcp
--provider agy`, section 5) so its tool descriptions and instructions name the
Gemini and third-party windows.

The budget skill: `agy` discovers skills in `~/.agents/skills/<name>/SKILL.md`
(cross-tool, since a recent release) and in `~/.gemini/config/skills`. Allot's
skill text is already templated per provider by the MCP server; whether `agy`
surfaces MCP-served skills is unverified, so `connect()` writes the file into
`~/.agents/skills/allot-budget/` (named `allot-budget` in its frontmatter, and
rewritten when allot's text changes; a `SKILL.md` that is not allot's is never
replaced) and `disconnect()` removes it.

### Status line

`settings.json` (`~/.gemini/antigravity-cli/settings.json`; absent on this
machine until something saves a setting) takes a `statusLine` object with a
shell command (`/statusline <command>` sets it), and `stack_with_default` to
draw both lines. The command is documented to stay current on quota. The
payload it receives is not documented in the binary's embedded text, so it
cannot be designed from here. It is not needed: quota comes from the poll, and
Claude's status-line use (recording readings) has no equivalent requirement.
Skip it in v1 and say "no status line" in the setup parts; a later change can
use it to trigger a poll right when quota changes.

## 4. Windows and prices

Ids are prefixed because Claude's are the unprefixed originals.

| id | label | short | length | reset | show | modelFilter | primary |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `agy.gemini.weekly` | gemini weekly | `g-wk` | 7 days | OnUse | Always | `gemini` | yes |
| `agy.gemini.5h` | gemini 5-hour | `g-5h` | 5 hours | OnUse | WhenUsed | `gemini` | no |
| `agy.other.weekly` | claude/gpt weekly | `3p-wk` | 7 days | OnUse | WhenUsed | `3p` | no |
| `agy.other.5h` | claude/gpt 5-hour | `3p-5h` | 5 hours | OnUse | WhenUsed | `3p` | no |

(The id says "other" because the group's own name is "Claude and GPT models",
and the strings `claude` and `fable` may only appear in `src/infra/claude`, per
`lint:layers`; the lint will need `agy`, `antigravity` and `gemini` added to
the same rule for `src/infra/agy`.)

`Reset::OnUse` everywhere, from the reset arithmetic above: a window exists
only after a response, so the weekly is not on a fixed schedule like Claude's.
`scheduleResets()` still reports the primary window's reset per account, but
there is no schedule to carry across an expired window, so it returns the last
known `reset_time` and the report must tolerate it being in the past.

Prices (`ProviderInfo::prices`): the quota is "proportional to the cost of the
tokens", so cost weights matter, and the fit learns one scale per family only
after 6 steps in a window. Priors:

- `3p-opus` 5, `3p-sonnet` 3, `3p-gpt` 3 (Claude's own ratios against haiku; the
  GPT figure is a placeholder).
- `gemini-*`: no public price for the codenames (Neon, Carbon, Hydrogen,
  Argon), so 1 for each and `fallback` 1; the calibration separates them when it
  has data. Do not invent a ratio; mark the windows uncalibrated in the UI
  until the fit is real, as Claude's are.

Token-type ratios (`Tokens::units()`: output 5x, cache read 0.1x) are
Anthropic's. Gemini's differ, and the fit only rescales per family, not per
token type. If `allot calibration` shows a large rmse for the Gemini windows,
the follow-up is a small `TokenWeights` field in `ProviderInfo` that
`Tokens::units()` takes. Not needed for v1.

Rough scale (not a fit): a handful of short test prompts, about 90 thousand
tokens in total, moved the Gemini weekly bucket by about 1 percentage point and
the 5-hour bucket by about 2, so the 5-hour window is the first to bind.

## 5. What changes outside `src/infra/agy/`

Adapters (all new, in `src/infra/agy/`): `AgyProvider` (`describe()` and the
adapters), `AgyScanner : UsageSource`, `AgyProjects : ProjectResolver`,
`AgyPlan : PlanSource`, `AgySetup : Integration`, `AgyAccounts : AccountSource`,
`agypaths.*` (`ALLOT_AGY_DIR`, default `~/.gemini`; `ALLOT_AGY_BIN`; the
cache path). `AgyAccounts` is a single account: `agy usage` names none and `agy`
signs in one at a time, so rows and readings carry one account id. Multiple
accounts are out of scope (section 6).

Outside the folder:

- **`edges.pri`**: add the new sources. **`runtime.*`**: build `AgyProvider` in
  `providers()`.
- **Runtime serves one provider.** `Runtime` exposes `provider()`, `info()`
  and every service as "the first provider's", the CLI's `status`, `budget`
  and the MCP server read `runtime.info()`, and the window's `Backend` holds one
  `Runtime`. A second provider needs `Runtime(providerId)` (default Claude, so
  nothing existing changes) whose services are built around the chosen
  provider, plus these callers:
  - `Daemon`: one runtime per provider, each synced on its own timer, so agy
    is scanned and polled even with the window closed.
  - CLI: a global `--provider <id>` for `status`, `budget`, `reserve`,
    `project`, `scan`, `calibration`, `statusline`, `hook`. `hook`/`mcp` get it
    from the registration (`allot hook --provider agy`, `allot mcp --provider
    agy`). Default: Claude, so nothing existing changes. The existing
    `allot claude setup|remove|status` pattern gives `allot agy setup|remove|status`
    for free (it already loops `Runtime::providerIds()`).
  - MCP: the server takes the provider the same way; limit names, the skill and
    the instructions already come from `ProviderInfo`.
- **Window (QML)**, keyboard first, in the existing style. `P` (free today)
  cycles providers; `Shift+P` cycles back; the header shows the provider name
  and `Backend` rebuilds its model for the selected one. `Left/Right` still
  step through the selected provider's windows (it has four, not three), `Tab`
  still switches accounts of the selected provider, `[`/`]` weeks. A provider
  with no data and no installed binary is not offered; with one provider
  nothing changes visually. The help overlay lists `P`. `ProjectPicker`
  and the budget editor show only the selected provider's windows.
- **Bar widget**: it shows the primary window of one provider: decided, the
  provider closest to its budget or limit (highest used share of its
  primary window), with the other in the tooltip; clicking opens the window on
  that provider. The
  bar's `Model.js` takes the provider id from the report JSON, which therefore
  gains a `provider` field.
- **CLI/MCP output and JSON**: the report JSON adds `provider` at its top
  level; window ids are already free-form keys, so `agy.gemini.weekly` flows
  through unchanged. `allot status` prints the provider name in its header.
- **Budgets** (budgets.json, now kept in the database): unchanged shape. Windows are keys per project, so a
  project can have `{"weekly": 25, "agy.gemini.weekly": 10}`. The budget store
  stores window ids verbatim (no validation against a provider's windows), so
  saving from one provider does not drop the other's keys. Display names,
  merges and the default budget are shared across providers; the default
  budget's `weekly` key applies only to Claude because an unset window follows
  its own provider's primary window.
- **SQLite**: no migration. Every table already has `provider`. `files`
  (`ledger`) gets rows with `provider = 'agy'`; the `files` path is the
  transcript path. The calibration, shares and notifications tables key by
  provider already.
- **i18n**: the provider and window strings.
- **Tests**: `tests/sandbox.bash` gains `ALLOT_AGY_DIR`, `ALLOT_AGY_BIN`; a fake
  `agy` script that prints the fixture JSON (and one that exits 1 for the
  offline case); fixtures for a transcript, a summaries database with a
  subagent, and a hooks file with someone else's hook already in it.
- **`lint:layers`**: forbid `agy`/`antigravity`/`gemini` outside
  `src/infra/agy`, `runtime.*` and `src/i18n`, and forbid includes of
  `infra/agy/`, like Claude's.

PR order, all merged: (1) `Runtime(providerId)`, `--provider`, daemon loop over
providers, with no second provider yet (pure refactor, tests prove nothing
changes); (2) the adapters and windows, hidden until an `agy` install is found;
(3) the window and bar; (4) `allot agy setup` (hook, MCP, skill).

## 6. Decisions, assumptions and risks

Decided for v1 (provisional; the user can override):

1. Scope: the `agy` CLI only (usage and budgets for the Gemini and the
   Claude/GPT groups, enforced by a hook). Not in v1: `GEMINI_API_KEY` mode, the
   Antigravity desktop app and IDE (they write other directories; later, once
   we know where), and pi/omp/opencode's Antigravity answers (Omarchy counts
   those; they do not run through `agy`).
2. Blocking: an over-budget project is blocked at the start of the next prompt
   (the first `PreInvocation` of a turn). A turn already running finishes; mid-turn
   the hook only warns. `PreToolUse` deny is not used in v1.
3. Setup: `allot agy setup` may add allot's hook, MCP server and skill to
   agy's config files (`~/.gemini/config/hooks.json`, `mcp_config.json`,
   `~/.agents/skills/allot-budget`). It adds entries (only allot's own key in the
   JSON files), never replaces a file, and writes atomically (temp file, then
   rename). `allot agy remove` undoes it, like Claude's setup, and removes only
   what it added. It runs only when the user runs it. `agy` treats hook files
   as safety controls and asks before its own agent edits them; allot writes
   them from outside, at the user's explicit command.
4. Bar: shows the provider closest to its budget or limit. `P` in the window
   cycles providers.
5. Accounts: one account in v1 (`agy` has an `AGY_ACCOUNT` variable and Omarchy
   has an account switcher; following them is a later decision).
6. No live `agy -p` probe. Implement against fixtures; the assumptions below are
   what the code and fixtures assume, and the code accepts either answer.

Assumptions (each written as a fixture or a test, not verified live):

- `transcript.jsonl` may be appended or rewritten, and flushed per step or per
  turn. The scanner uses the byte-offset guard (re-read from 0 when the file
  shrank, the byte before the offset is not a newline, or the last consumed
  line no longer matches its stored checksum) and idempotent ids,
  so either works; the only difference is how fresh usage is.
- A subagent may or may not get its own brain directory and transcript, and its
  `workspace_uris` may or may not match its parent's. The scanner finds any
  transcript under `brain/*/`, and attributes a conversation by walking
  `parent_conversation_id` to the root, falling back to its own `workspace_uris`
  when the chain is broken.
- `invocationNum`, `cwd`, `workspacePaths` and `transcriptPath` in a CLI
  payload: handled as described in section 3, with the per-conversation marker
  as the fallback for the first-call test.
- `output_tokens` may or may not include thinking, and usage fields `1` and `6`
  in `gen_metadata` are unnamed: v1 counts the three transcript fields only.
  The calibration absorbs a constant ratio; a large rmse is the signal.
- A window after it expires: a new one probably starts with the next response.
  The plan source reports whatever `agy usage` says (epoch reset time means no
  window), so either behavior reads correctly, and the report tolerates a stored
  reset time in the past.
- `agy usage` signed out: any non-zero exit, `status` other than `SUCCESS`, or
  an unexpected shape is "no reading", never 0%.
- Banked quota resets: the binary has a "claim banked quota reset" action
  that drops a window back to 0%. The fit must tolerate an official percentage
  that goes down inside a window (Claude's calibration never sees that); a
  test feeds it one.
- Plan tiers change allowances ("tied to your individual tier"), as Anthropic's
  do; the fit is per window and recalibrates, same as today.

A probe can come later if a test cannot settle one of these.

Risks:

- Undocumented formats: the transcript and `conversation_summaries.db` are not a
  public interface. `agy` ships often (1.5.22 here, a long changelog), so the
  scanner must skip lines and rows it does not understand, never fail a scan on
  one, and each format change is a test fixture, not a guess.
- `agy usage` is a network call: it can be slow or fail for reasons unrelated to
  quota. Readings are optional everywhere downstream; a poll failure must never
  show as 0% used or block the hook.
- Priors for Gemini are unknown, so for the first weeks the Gemini percentages
  per project are estimates with no calibration behind them. The UI already
  marks uncalibrated windows; keep that visible.
- Privacy: the summaries database and transcripts contain prompts and text.
  The scanner reads only the token and model fields and the workspace URIs;
  nothing else is stored, logged, or put in test fixtures.
