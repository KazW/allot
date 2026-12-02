---
name: budget
description: Check this project's share of the @PLAN@ before starting large work, and stop when allot says the project is over its budget or the plan's reserve is reached. Use at the start of any multi-step task, before spawning subagents, and whenever the user asks how much usage is left.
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
- `state`: `ok`, `near` (80% of a budget, or close to the plan's reserve),
  `over` (over a budget, or blocked by the reserve), or `none` (no limit).
- `remaining`: percentage points left before the tightest limit is reached.
- `rules`: where `state` isn't ok, which rule applies and how to change it.
  `own` is the project's own budget. `default` is the budget every project
  without its own gets, and `budgetKind` says which one a window's budget is.
  `reserve` is the part of the plan (`@FIRST@.reserve`) the user holds back
  for system work such as hardware troubleshooting: once the plan reaches
  100% minus the reserve, every project is blocked except reserve users
  (`reserveUser`). `blocked` is true when a prompt would be refused.

## Acting on it

- **ok / none**: carry on.
- **near**: tell the user, in one line, how much is left, and prefer the
  cheaper plan: fewer subagents, smaller reads, no speculative exploration.
  Ask before starting anything that would clearly use more than what remains.
- **over**: stop and say so, naming the rule from `rules` (own budget,
  default budget, or the plan's reserve). Don't try to work around it. The
  user raises the budget in the allot app or with
  `allot budget set <path> --@FIRST@ <n>`, changes the default with
  `allot budget default --@FIRST@ <n>`, or lets the project into the reserve
  with `allot reserve allow <path>`. A reserve block isn't about this
  project's own use: the plan as a whole is nearly spent.

The percentages are estimates (the plan's accounting isn't published); the
`calibration` block says how many readings back them. Quote them with a `~`.

`usage_report` lists every project, when the user asks where their plan went.
