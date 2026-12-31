.pragma library

// Turns an `allot status --all --json` report into the slices of one plan
// window's and the bar's donut: the busiest projects, the rest folded into one slice, use
// from outside Claude Code, and what's left. Kept apart from the QML so the
// shell-free tests can run it.

// Every project gets its own segment unless it's under 3% of the donut: a
// segment that thin can't be drawn or pointed at cleanly, so those fold into
// one "other projects" segment. The cap keeps colors from repeating much.
var MaxProjects = 16
var MinimumShare = 3

function projectPercent(project, key) {
  var usage = project ? project[key] : null
  return usage && typeof usage.percent === "number" && usage.percent > 0 ? usage.percent : 0
}

function slices(report, key) {
  var window = report ? report[key] : null
  if (!window || window.known !== true || typeof window.percent !== "number")
    return { known: false, used: 0, slices: [] }
  var used = Math.max(0, Math.min(100, window.percent))

  // The window hands over a Qt list, which isn't an Array but has a length.
  var list = report.projects
  var projects = (list && typeof list.length === "number" ? Array.prototype.slice.call(list) : [])
    .filter(function(p) { return p && typeof p.name === "string" && projectPercent(p, key) > 0 })
    .sort(function(a, b) { return projectPercent(b, key) - projectPercent(a, key) })

  var result = []
  var shown = projects.filter(function(p, i) { return i < MaxProjects && projectPercent(p, key) >= MinimumShare })
  shown.forEach(function(p) {
    var usage = p[key]
    result.push({
      kind: "project",
      name: p.name.slice(0, 120),
      path: String(p.path || ""),
      percent: projectPercent(p, key),
      budget: usage && typeof usage.budget === "number" ? usage.budget : null,
      state: usage && typeof usage.state === "string" ? usage.state : "none"
    })
  })
  // The folded projects stay listed, for the window's legend to expand; the
  // bar draws only the combined segment.
  var members = projects.slice(shown.length).map(function(p) {
    var usage = p[key]
    return {
      kind: "project",
      name: p.name.slice(0, 120),
      path: String(p.path || ""),
      percent: projectPercent(p, key),
      budget: usage && typeof usage.budget === "number" ? usage.budget : null,
      state: usage && typeof usage.state === "string" ? usage.state : "none"
    }
  })
  var rest = members.reduce(function(sum, m) { return sum + m.percent }, 0)
  if (rest > 0) result.push({ kind: "other", percent: rest, count: members.length, members: members, budget: null, state: "none" })
  // A project given its own budget that has used nothing yet still gets its
  // line (at 0%, no segment), so it shows before work starts. The default
  // budget holds every project and lists none.
  var unused = (list && typeof list.length === "number" ? Array.prototype.slice.call(list) : [])
    .filter(function(p) {
      var usage = p ? p[key] : null
      return p && typeof p.name === "string" && projectPercent(p, key) === 0 && usage
        && typeof usage.budget === "number" && usage.budgetKind === "own"
    })
  unused.forEach(function(p) {
    result.push({ kind: "project", name: p.name.slice(0, 120), path: String(p.path || ""), percent: 0, unused: true,
                  budget: p[key].budget, state: typeof p[key].state === "string" ? p[key].state : "none" })
  })
  if (typeof window.elsewhere === "number" && window.elsewhere > 0)
    result.push({ kind: "elsewhere", percent: window.elsewhere, budget: null, state: "none" })

  // Before calibration the estimates can add up to a little more than the
  // plan's reading; the reading is the truth, so scale them into it.
  var total = result.reduce(function(sum, s) { return sum + s.percent }, 0)
  if (total > used && total > 0) {
    var scale = used / total
    result.forEach(function(s) { s.share = s.percent * scale })
  } else {
    result.forEach(function(s) { s.share = s.percent })
    // Readings are whole percents, so a sliver of use can go unassigned.
    if (used - total > 0.05) result.push({ kind: "elsewhere", percent: used - total, share: used - total, budget: null, state: "none", unassigned: true })
  }
  // The members' shares scale with the segment they make up, so they add up to it.
  result.forEach(function(s) {
    if (s.members) s.members.forEach(function(m) { m.share = s.percent > 0 ? m.percent * s.share / s.percent : 0 })
  })
  // Merge the unassigned remainder into an existing elsewhere slice.
  var merged = []
  result.forEach(function(s) {
    var prior = merged.filter(function(m) { return m.kind === "elsewhere" })[0]
    if (s.kind === "elsewhere" && prior) { prior.percent += s.percent; prior.share += s.share }
    else merged.push(s)
  })
  merged.push({ kind: "left", percent: 100 - used, share: 100 - used, budget: null, state: "none" })
  return { known: true, used: used, slices: merged }
}

// Segment colors from the theme's own palette, in an order that keeps
// neighbours apart; anything the theme lacks is skipped.
var PaletteKeys = ["accent", "blue", "magenta", "cyan", "yellow", "green", "orange", "red",
                   "bright_blue", "bright_magenta", "bright_cyan", "bright_yellow"]

function parseColors(toml) {
  var colors = {}
  String(toml || "").split("\n").forEach(function(line) {
    var m = /^\s*([a-z_]+)\s*=\s*"(#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?)"\s*$/.exec(line)
    if (m) colors[m[1]] = m[2]
  })
  return colors
}

// For themes (or desktops without Omarchy) that name too few colors to tell
// segments apart, a palette of its own fills in after the theme's.
var FallbackColors = ["#7aa2f7", "#bb9af7", "#7dcfff", "#9ece6a", "#e0af68", "#f7768e", "#73daca", "#ff9e64"]

function palette(colors) {
  var seen = {}
  var out = []
  var add = function(c) {
    if (c && !seen[c.toLowerCase()]) { seen[c.toLowerCase()] = true; out.push(c) }
  }
  PaletteKeys.forEach(function(k) { add(colors ? colors[k] : null) })
  if (out.length < 4) FallbackColors.forEach(add)
  return out
}

// The donut's geometry, shared by the window and the bar panel so both cut
// the ring the same way. The ring's thickness is a share of its outer
// radius; the channel between neighbors, in pixels, is cut out of the ring
// rather than drawn over it, so no background color has to match.
var RingThickness = 0.3
var RingChannel = 3

// The ring that fits a square of `size` pixels: the focused segment is
// pulled out by `pull`, so the outer radius leaves room for it.
function ring(size) {
  var pull = Math.max(4, size * 0.025)
  var outer = size / 2 - pull
  return { size: size, pull: pull, outer: outer, inner: outer * (1 - RingThickness) }
}

// The segment under (x, y) in a ring centered at (cx, cy), or -1 for the
// hollow center, the outside, or a plan with no readings. Segments run
// clockwise from twelve o'clock; the focused one (o.focused, -1 for none) is
// drawn pulled out by `pull`, so its radii shift with it.
//   o: { cx, cy, x, y, outer, inner, pull, slices, known, focused }
function sliceAt(o) {
  var dx = o.x - o.cx, dy = o.y - o.cy
  var distance = Math.sqrt(dx * dx + dy * dy)
  if (!o.known) return -1
  // Clockwise from twelve o'clock, as a percentage of the turn.
  var turn = (Math.atan2(dy, dx) + Math.PI / 2 + Math.PI * 2) % (Math.PI * 2) / (Math.PI * 2) * 100
  var end = 0
  var index = o.slices.length - 1
  for (var i = 0; i < o.slices.length; i++) {
    end += o.slices[i].share
    if (turn < end) { index = i; break }
  }
  var pulled = index === o.focused ? o.pull : 0
  return distance >= o.inner + pulled && distance <= o.outer + pulled ? index : -1
}

// The segment the pointer selects: the one under it as drawn now (with the
// focused segment pulled out) when that's the focused one, else the one under
// it that would still be under it once pulled out. Without this, a point
// near a segment's inner edge would focus it, pulling it out from under the
// point, which would unfocus it, and so on with each movement.
//   o: as for sliceAt()
function hoverAt(o) {
  var at = function(focused) {
    return sliceAt({ cx: o.cx, cy: o.cy, x: o.x, y: o.y, outer: o.outer, inner: o.inner, pull: o.pull,
                     slices: o.slices, known: o.known, focused: focused })
  }
  var focused = o.focused === undefined ? -1 : o.focused
  if (focused >= 0 && at(focused) === focused) return focused
  var candidate = at(-1)
  return candidate >= 0 && at(candidate) === candidate ? candidate : -1
}

// Adds one ring segment (an arc of the band between `inner` and `outer`
// radii, from angle `from` to `to`) to the context's current path. A segment
// that is a whole turn is added as two half rings: Qt Quick's Canvas does not
// cut the hole when the inner circle is traced back over a full turn, so the
// donut would fill in.
function ringPath(ctx, cx, cy, outer, inner, from, to) {
  var turn = Math.PI * 2
  var parts = to - from >= turn - 1e-6 ? 2 : 1
  var step = (to - from) / parts
  for (var i = 0; i < parts; i++) {
    var a = from + i * step, b = a + step
    if (i > 0) ctx.moveTo(cx + outer * Math.cos(a), cy + outer * Math.sin(a))
    ctx.arc(cx, cy, outer, a, b)
    ctx.arc(cx, cy, inner, b, a, true)
    ctx.closePath()
  }
}

// Paints the donut from slices() onto a 2D canvas context for the bar panel.
//   o: { cx, cy, outer, inner, pull, slices, focused, dim, color(i), over, known, empty }
// Channels are cut between segments, the focused one is pulled out (with dim,
// the default, the rest fade), and a project past its budget gets an edge in
// the `over` color on its rim. Without readings it paints an empty ring.
function paint(ctx, o) {
  var turn = Math.PI * 2
  if (!o.known) {
    ctx.fillStyle = o.empty
    ctx.beginPath()
    ringPath(ctx, o.cx, o.cy, o.outer, o.inner, -Math.PI / 2, -Math.PI / 2 + turn)
    ctx.fill()
    return
  }
  var sweeps = o.slices.map(function(s) { return Math.max(0, s.share) / 100 * turn })
  var drawn = sweeps.filter(function(w) { return w > 0 }).length
  var dim = o.dim !== false && o.focused >= 0
  // Half the channel as an angle at the ring's middle, kept small for a thin
  // segment so it never vanishes into its neighbors.
  var half = RingChannel / 2 / ((o.outer + o.inner) / 2)
  var rim = 3
  var angle = -Math.PI / 2
  for (var i = 0; i < sweeps.length; i++) {
    var sweep = sweeps[i]
    if (sweep > 0) {
      var pulled = i === o.focused ? o.pull : 0
      var trim = drawn > 1 ? Math.min(half, sweep / 4) : 0
      var from = angle + trim, to = angle + sweep - trim
      ctx.globalAlpha = !dim || i === o.focused ? 1 : 0.6
      ctx.fillStyle = o.color(i)
      ctx.beginPath()
      ringPath(ctx, o.cx, o.cy, o.outer + pulled, o.inner + pulled, from, to)
      ctx.fill()
      if (o.slices[i].state === "over") {
        ctx.globalAlpha = 1
        ctx.strokeStyle = o.over
        ctx.lineWidth = rim
        ctx.beginPath()
        ctx.arc(o.cx, o.cy, o.outer + pulled - rim / 2, from, to)
        ctx.stroke()
      }
    }
    angle += sweep
  }
  ctx.globalAlpha = 1
}

// The primary window's used share in a report, or -1 when the plan hasn't
// been read.
function primaryPercent(report) {
  var windows = report && Array.isArray(report.windows) ? report.windows : []
  var primary = windows.filter(function(w) { return w && w.primary })[0]
  var window = primary ? report[primary.id] : null
  return window && window.known === true && typeof window.percent === "number" ? window.percent : -1
}

// Which provider the bar shows when none is chosen: the one closest to its
// limit, the highest used share of its primary window. `entries` is
// [{id, report}] in provider order; the first wins a tie, and when nothing
// has been read the first is shown. Returns the id, or "" with no entries.
function closest(entries) {
  var best = null
  var bestPercent = -2
  entries.forEach(function(e) {
    var percent = primaryPercent(e.report)
    if (percent > bestPercent) { best = e; bestPercent = percent }
  })
  return best ? best.id : ""
}

// Whether `allot hub status --json` says this machine is connected to a hub.
function hubConfigured(raw) {
  try {
    var parsed = JSON.parse(String(raw || ""))
    return parsed !== null && typeof parsed === "object" && parsed.configured === true
  } catch (e) {
    return false
  }
}

// The scope the panel opens on, from the widget's `scope` setting: the fleet
// unless this machine was chosen. Without a hub the panel shows this machine anyway.
function initialScope(saved) {
  return saved === "This machine" || saved === "local" ? "local" : "fleet"
}

// The command that reads a provider's report: this machine's, or the fleet's
// (the hub's) when `fleet` is set. An empty provider or account is left out.
// `fresh` has the hub asked now, rather than its answer of a moment ago shown;
// this machine's report is always read now.
function statusCommand(provider, account, fleet, fresh) {
  var command = ["allot", "status", "--all", "--json"]
  if (fleet) command.push("--fleet")
  if (fleet === true && fresh === true) command.push("--fresh")
  if (provider) command.push("--provider", provider)
  if (account) command.push("--account", account)
  return command
}

// The command that lists the accounts, this machine's or the fleet's; `fresh` as for statusCommand().
function accountsCommand(fleet, fresh) {
  if (!fleet) return ["allot", "accounts", "--json"]
  return ["allot", "accounts", "--fleet"].concat(fleet === true && fresh === true ? ["--fresh"] : [], ["--json"])
}

// What a report is kept under: its provider and the account it was asked for,
// "" for the active one. Neither holds a NUL, so no two pairs share a key.
function reportKey(provider, account) {
  return String(provider || "") + "\u0000" + String(account || "")
}

// The account a report says it is of, "" when it doesn't say.
function reportAccount(report) {
  return report && report.account && typeof report.account.id === "string" ? report.account.id : ""
}

// What a report just read is kept as: what was asked for, and the account it
// says it is of. Asked for the active account, it is there when that account is
// chosen by name, and the other way around.
function reportKeys(reports, provider, account, report) {
  var keys = [reportKey(provider, account)]
  var own = reportAccount(report)
  if (own === "") return keys
  keys.push(reportKey(provider, own))
  var active = reportKey(provider, "")
  if (reports[active] && reportAccount(reports[active]) === own) keys.push(active)
  return keys
}
// The reports with a new one added.
function withReport(reports, provider, account, report) {
  var kept = Object.assign({}, reports)
  reportKeys(reports, provider, account, report).forEach(function(key) { kept[key] = report })
  return kept
}
// The problems left once a report was read, kept as `keys`.
function withoutProblems(problems, keys) {
  var left = Object.assign({}, problems)
  keys.forEach(function(key) { delete left[key] })
  return left
}

// The reports (or problems) of the providers listed, whatever the account.
function ofProviders(kept, providers) {
  var result = {}
  Object.keys(kept).forEach(function(key) {
    if (providers.indexOf(key.split("\u0000")[0]) >= 0) result[key] = kept[key]
  })
  return result
}

// The hub `allot hub status --json` names, "" for none: what was read from one is not another's.
function hubUrl(raw) {
  if (!hubConfigured(raw)) return ""
  var url = JSON.parse(String(raw)).url
  return typeof url === "string" ? url : ""
}

// The account the panel shows: the one chosen there while it is still listed, else the active one.
function accountShown(accounts, chosen) {
  if (chosen !== "" && accounts.some(function(a) { return a.id === chosen })) return chosen
  var active = accounts.filter(function(a) { return a.active })[0]
  return active ? active.id : ""
}

// Whether a fleet report is the hub's last answer rather than its answer now.
function isStale(report) {
  return report !== null && typeof report === "object" && report.fleet === true && report.stale === true
}
