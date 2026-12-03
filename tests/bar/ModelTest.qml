import QtQuick
import "../../omarchy-plugin/Model.js" as Model

// Runs the bar widget's slice logic under plain Qt (no Omarchy shell) and
// prints one line per check; tests/cli/bar.sh reads them.
Item {
  function check(name, ok) { console.log((ok ? "PASS " : "FAIL ") + name) }
  function near(a, b) { return Math.abs(a - b) < 0.001 }
  function project(name, weekly, budget, state) {
    return { name: name, path: "/w/" + name, weekly: { percent: weekly, budget: budget, state: state || "ok" } }
  }

  Component.onCompleted: {
    var report = {
      weekly: { known: true, percent: 60, elsewhere: 5 },
      session: { known: false },
      projects: [project("small", 0.4), project("thin", 2.5), project("b", 20, 15, "over"), project("a", 30), project("idle", 0)]
    }
    var pie = Model.slices(report, "weekly")
    var kinds = pie.slices.map(function(s) { return s.kind + ":" + (s.name || "") }).join(",")
    check("orders projects by use, folds slivers, ends with what's left",
          kinds === "project:a,project:b,other:,elsewhere:,left:")
    check("keeps budget and state", pie.slices[1].budget === 15 && pie.slices[1].state === "over")
    var total = pie.slices.reduce(function(sum, s) { return sum + s.share }, 0)
    check("shares fill the whole pie", near(total, 100))
    check("segments under 3% fold into one, with their count", near(pie.slices[2].share, 2.9) && pie.slices[2].count === 2)
    check("use not assigned to a project shows as elsewhere", near(pie.slices[3].share, 60 - 30 - 20 - 2.9))
    check("left is the rest of the plan", near(pie.slices[4].share, 40))

    var other = pie.slices[2]
    check("the folded projects are listed, biggest first, and add up to the segment",
          other.members.length === 2 && other.members[0].name === "thin" && other.members[1].name === "small"
          && near(other.members[0].percent + other.members[1].percent, other.percent)
          && near(other.members[0].share + other.members[1].share, other.share))
    check("a folded project keeps its path, budget and state", other.members[0].path === "/w/thin"
          && other.members[0].kind === "project" && other.members[0].state === "ok")
    var tight = { weekly: { known: true, percent: 4 }, projects: [project("x", 2.5), project("y", 2.5)] }
    var tightOther = Model.slices(tight, "weekly").slices[0]
    check("scaled estimates keep the members adding up to the segment",
          near(tightOther.share, 4) && near(tightOther.members[0].share + tightOther.members[1].share, 4))

    var over = { weekly: { known: true, percent: 50 }, projects: [project("a", 40), project("b", 20)] }
    var scaled = Model.slices(over, "weekly")
    check("estimates past the reading scale into it",
          near(scaled.slices[0].share + scaled.slices[1].share, 50) && near(scaled.slices[0].percent, 40))

    check("an unknown window has no slices", Model.slices(report, "session").known === false
          && Model.slices(null, "weekly").slices.length === 0)

    var many = { weekly: { known: true, percent: 100 }, projects: [] }
    for (var i = 0; i < 20; i++) many.projects.push(project("p" + i, 4))
    var capped = Model.slices(many, "weekly")
    check("caps the segments", capped.slices.filter(function(s) { return s.kind === "project" }).length === Model.MaxProjects
          && capped.slices.some(function(s) { return s.kind === "other" }))

    // A project with its own budget and no use yet is listed at 0% before work
    // starts, with no segment; one held only by the default budget is not.
    function budgeted(name, kind) {
      return { name: name, path: "/w/" + name, weekly: { percent: 0, budget: 10, budgetKind: kind, state: "ok" } }
    }
    var fresh = { weekly: { known: true, percent: 30 },
                  projects: [project("a", 30), budgeted("planned", "own"), budgeted("capped", "default")] }
    var withFresh = Model.slices(fresh, "weekly")
    var freshKinds = withFresh.slices.map(function(s) { return s.kind + ":" + (s.name || "") }).join(",")
    check("a budgeted project with no use is listed at 0%", freshKinds === "project:a,project:planned,left:")
    check("it takes no segment", withFresh.slices[1].share === 0 && withFresh.slices[1].unused === true
          && withFresh.slices[1].budget === 10)
    check("the pie is still whole", near(withFresh.slices.reduce(function(sum, s) { return sum + s.share }, 0), 100))

    // The window passes its projects as a Qt list: array-like, not an Array.
    var listLike = { weekly: { known: true, percent: 10 }, projects: { length: 1, 0: project("a", 10) } }
    check("takes array-like project lists", Model.slices(listLike, "weekly").slices[0].name === "a")

    // Painting: every segment is filled and edged from the center.
    var calls = []
    var ctx = {
      beginPath: function() {}, closePath: function() {}, fill: function() { calls.push(["fill"]) },
      stroke: function() { calls.push(["stroke"]) }, arc: function() {}, lineTo: function() {},
      moveTo: function(x, y) { calls.push(["move", Math.sqrt((x - 100) * (x - 100) + (y - 100) * (y - 100))]) }
    }
    var three = [{ share: 47, state: "ok" }, { share: 3, state: "over" }, { share: 50, state: "ok" }]
    Model.paint(ctx, { cx: 100, cy: 100, radius: 90, pull: 4, slices: three, focused: -1,
                       color: function() { return "red" }, gap: "black", over: "red", lineWidth: 2 })
    var kinds = calls.map(function(c) { return c[0] })
    check("every segment is filled and edged from the center",
          kinds.filter(function(k) { return k === "fill" }).length === 3
          && kinds.filter(function(k) { return k === "stroke" }).length === 4
          && calls.filter(function(c) { return c[0] === "move" }).every(function(c) { return c[1] < 0.001 }))

    var colors = Model.parseColors('accent = "#82FB9C"\nblue = "#829dd4"\nred = "#82fb9c"\nname = "Tokyo"\ncyan = "<img src=x>"\n')
    var palette = Model.palette(colors)
    check("palette takes theme hex colors first, without repeats",
          palette[0] === "#82FB9C" && palette[1] === "#829dd4" && palette.indexOf("<img src=x>") < 0
          && palette.filter(function(c) { return c.toLowerCase() === "#82fb9c" }).length === 1)
    check("a theme with too few colors gets the fallback palette", Model.palette({ accent: "#FFD60A" }).length >= 4
          && Model.palette({}).length >= 4)
    var rich = {}; Model.PaletteKeys.forEach(function(k, i) { rich[k] = "#0000" + (10 + i) })
    check("a full theme uses only its own colors", Model.palette(rich).length === Model.PaletteKeys.length)

    // The provider the bar shows: the highest used share of its primary window.
    function reportOf(id, percent) {
      var r = { windows: [{ id: id + ".week", primary: true, listed: true }, { id: id + ".day", primary: false, listed: true }] }
      r[id + ".week"] = percent === null ? { known: false } : { known: true, percent: percent }
      r[id + ".day"] = { known: true, percent: 99 }
      return r
    }
    check("the bar shows the provider closest to its limit",
          Model.closest([{ id: "a", report: reportOf("a", 30) }, { id: "b", report: reportOf("b", 55) }]) === "b")
    check("only the primary window counts", Model.primaryPercent(reportOf("a", 10)) === 10)
    check("a tie, or nothing read, shows the first",
          Model.closest([{ id: "a", report: reportOf("a", 40) }, { id: "b", report: reportOf("b", 40) }]) === "a"
          && Model.closest([{ id: "a", report: reportOf("a", null) }, { id: "b", report: reportOf("b", null) }]) === "a")
    check("a provider that was read beats one that wasn't",
          Model.closest([{ id: "a", report: reportOf("a", null) }, { id: "b", report: reportOf("b", 0) }]) === "b")
    check("no providers show none", Model.closest([]) === "" && Model.primaryPercent(null) === -1)
    Qt.quit()
  }
}
