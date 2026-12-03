.pragma library

// Turns an `allot status --all --json` report into the slices of one plan
// window's donut or pie: the busiest projects, the rest folded into one slice, use
// from outside Claude Code, and what's left. Kept apart from the QML so the
// shell-free tests can run it.

// Every project gets its own segment unless it's under 3% of the pie: a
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

// Paints a pie from slices() onto a 2D canvas context for the bar panel (the
// window's donut has its own painting). Each segment is filled from the center and edged
// in the background color; slices() folds anything thin enough for those
// edges to swallow into one segment, so every segment reads to the center.
//   o: { cx, cy, radius, pull, slices, focused, dim, color(i), gap, over, lineWidth }
// The focused segment is pulled out; with dim (the default) the rest fade.
function paint(ctx, o) {
  var lineWidth = o.lineWidth || 2
  var sweeps = o.slices.map(function(s) { return Math.max(0, s.share) / 100 * Math.PI * 2 })
  var radiusOf = function(i) { return i === o.focused ? o.radius + o.pull : o.radius }
  var drawn = sweeps.filter(function(w) { return w > 0 }).length
  var dim = o.dim !== false && o.focused >= 0

  var angle = -Math.PI / 2
  for (var i = 0; i < o.slices.length; i++) {
    if (sweeps[i] > 0) {
      ctx.globalAlpha = !dim || i === o.focused ? 1 : 0.6
      ctx.fillStyle = o.color(i)
      ctx.beginPath()
      ctx.moveTo(o.cx, o.cy)
      ctx.arc(o.cx, o.cy, radiusOf(i), angle, angle + sweeps[i])
      ctx.closePath()
      ctx.fill()
      if (drawn > 1) {
        ctx.globalAlpha = 1
        // Round joins: a mitered corner at the center pokes out as a spike.
        ctx.lineJoin = "round"
        ctx.strokeStyle = o.gap
        ctx.lineWidth = lineWidth
        ctx.stroke()
      }
    }
    angle += sweeps[i]
  }
  ctx.globalAlpha = 1

  // A project past its budget gets an edge on its rim in the warning color.
  angle = -Math.PI / 2
  for (var j = 0; j < o.slices.length; j++) {
    if (sweeps[j] > 0 && o.slices[j].state === "over") {
      ctx.strokeStyle = o.over
      ctx.lineWidth = lineWidth * 1.5
      ctx.beginPath()
      ctx.arc(o.cx, o.cy, radiusOf(j) - lineWidth, angle, angle + sweeps[j])
      ctx.stroke()
    }
    angle += sweeps[j]
  }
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
