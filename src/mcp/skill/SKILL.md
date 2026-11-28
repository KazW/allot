---
name: budget
description: Check this project's share of the @PLAN@ before starting large work, and stop when allot says the project is over its budget. Use at the start of any multi-step task, before spawning subagents, and whenever the user asks how much usage is left.
---

# Working within the project's budget

The user gives each project folder a budget: a share of their @PLAN@'s
limits (@LIMITS@). allot measures how much of each limit this project has
used, from @AGENT@'s own records, calibrated against the plan's official
percentages.

## Before large work

Call the `budget_status` tool (no arguments checks the current project). Read:

- `@PERCENTS@`: the estimated share of the plan this project has used in
  the current window.
@HINTS@
- `@BUDGETS@`: the share the user allotted (null when there is no budget
  for that window).
- `state`: `ok`, `near` (80% of a budget), `over`, or `none` (no budget).
- `remaining`: percentage points left before the tighter budget is reached.

## Acting on it

- **ok / none**: carry on.
- **near**: tell the user, in one line, how much is left, and prefer the
  cheaper plan: fewer subagents, smaller reads, no speculative exploration.
  Ask before starting anything that would clearly use more than what remains.
- **over**: stop and say so. Don't try to work around it; the user raises a
  budget in the allot app or with `allot budget set <path> --@FIRST@ <n>`.

The percentages are estimates (the plan's accounting isn't published); the
`calibration` block says how many readings back them. Quote them with a `~`.

`usage_report` lists every project, when the user asks where their plan went.
