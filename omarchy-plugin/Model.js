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

// Paints a pie from slices() onto a 2D canvas context; the bar panel and the
// window both draw with it. Segments are filled first and the dividers drawn
// over them. A divider only starts where both segments beside it are a few
// line widths wide (two): nearer the center a thin segment is narrower than the
// line, which would hide it and make it look like it starts partway out.
// There the segments just meet, so every one reaches the center.
//   o: { cx, cy, radius, pull, slices, focused, color(i), gap, over, lineWidth }
function paint(ctx, o) {
  var lineWidth = o.lineWidth || 2
  var sweeps = o.slices.map(function(s) { return Math.max(0, s.share) / 100 * Math.PI * 2 })
  var radiusOf = function(i) { return i === o.focused ? o.radius + o.pull : o.radius }

  var angle = -Math.PI / 2
  for (var i = 0; i < o.slices.length; i++) {
    if (sweeps[i] > 0) {
      ctx.globalAlpha = o.focused < 0 || i === o.focused ? 1 : 0.6
      ctx.fillStyle = o.color(i)
      ctx.beginPath()
      ctx.moveTo(o.cx, o.cy)
      ctx.arc(o.cx, o.cy, radiusOf(i), angle, angle + sweeps[i])
      ctx.closePath()
      ctx.fill()
    }
    angle += sweeps[i]
  }
  ctx.globalAlpha = 1

  // Dividers at each boundary between two drawn segments.
  var drawn = []
  for (var d = 0; d < sweeps.length; d++) if (sweeps[d] > 0) drawn.push(d)
  if (drawn.length > 1) {
    ctx.strokeStyle = o.gap
    ctx.lineWidth = lineWidth
    ctx.lineCap = "butt"
    angle = -Math.PI / 2
    var starts = []
    for (var s = 0; s < sweeps.length; s++) { starts.push(angle); angle += sweeps[s] }
    for (var k = 0; k < drawn.length; k++) {
      var a = drawn[k], b = drawn[(k + 1) % drawn.length]
      var boundary = starts[a] + sweeps[a]
      var narrow = Math.min(sweeps[a], sweeps[b])
      var inner = Math.min(o.radius, 2 * lineWidth / narrow)
      // Beside wide segments, run the divider to the middle, under the hub.
      if (inner < o.radius * 0.15) inner = 0
      var outer = Math.max(radiusOf(a), radiusOf(b)) + 1
      if (inner >= o.radius - lineWidth) continue
      ctx.beginPath()
      ctx.moveTo(o.cx + Math.cos(boundary) * inner, o.cy + Math.sin(boundary) * inner)
      ctx.lineTo(o.cx + Math.cos(boundary) * outer, o.cy + Math.sin(boundary) * outer)
      ctx.stroke()
    }
  }

  // A small hub in the background color, where the dividers meet.
  if (drawn.length > 1) {
    ctx.fillStyle = o.gap
    ctx.beginPath()
    ctx.arc(o.cx, o.cy, lineWidth * 1.75, 0, Math.PI * 2)
    ctx.fill()
  }

  // A project past its budget gets an edge in the warning color.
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
