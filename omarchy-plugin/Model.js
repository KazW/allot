.pragma library

// Turns an `allot status --all --json` report into the slices of one plan
// window's pie: the busiest projects, the rest folded into one slice, use
// from outside Claude Code, and what's left. Kept apart from the QML so the
// shell-free tests can run it.

// Every project gets its own segment unless it's a sliver too thin to
// point at; those fold into one. The cap keeps colors from repeating much.
var MaxProjects = 16
var MinimumShare = 1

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
  var rest = projects.slice(shown.length).reduce(function(sum, p) { return sum + projectPercent(p, key) }, 0)
  if (rest > 0) result.push({ kind: "other", percent: rest, budget: null, state: "none" })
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

function palette(colors) {
  var seen = {}
  var out = []
  PaletteKeys.forEach(function(k) {
    var c = colors[k]
    if (c && !seen[c.toLowerCase()]) { seen[c.toLowerCase()] = true; out.push(c) }
  })
  return out
}
