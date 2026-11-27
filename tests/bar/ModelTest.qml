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
      projects: [project("small", 0.4), project("b", 20, 15, "over"), project("a", 30), project("idle", 0)]
    }
    var pie = Model.slices(report, "weekly")
    var kinds = pie.slices.map(function(s) { return s.kind + ":" + (s.name || "") }).join(",")
    check("orders projects by use, folds slivers, ends with what's left",
          kinds === "project:a,project:b,other:,elsewhere:,left:")
    check("keeps budget and state", pie.slices[1].budget === 15 && pie.slices[1].state === "over")
    var total = pie.slices.reduce(function(sum, s) { return sum + s.share }, 0)
    check("shares fill the whole pie", near(total, 100))
    check("use not assigned to a project shows as elsewhere", near(pie.slices[3].share, 60 - 30 - 20 - 0.4))
    check("left is the rest of the plan", near(pie.slices[4].share, 40))

    var over = { weekly: { known: true, percent: 50 }, projects: [project("a", 40), project("b", 20)] }
    var scaled = Model.slices(over, "weekly")
    check("estimates past the reading scale into it",
          near(scaled.slices[0].share + scaled.slices[1].share, 50) && near(scaled.slices[0].percent, 40))

    check("an unknown window has no slices", Model.slices(report, "session").known === false
          && Model.slices(null, "weekly").slices.length === 0)

    var many = { weekly: { known: true, percent: 100 }, projects: [] }
    for (var i = 0; i < 20; i++) many.projects.push(project("p" + i, 5))
    var capped = Model.slices(many, "weekly")
    check("caps the segments", capped.slices.filter(function(s) { return s.kind === "project" }).length === Model.MaxProjects
          && capped.slices.some(function(s) { return s.kind === "other" }))

    // The window passes its projects as a Qt list: array-like, not an Array.
    var listLike = { weekly: { known: true, percent: 10 }, projects: { length: 1, 0: project("a", 10) } }
    check("takes array-like project lists", Model.slices(listLike, "weekly").slices[0].name === "a")

    // Painting: every segment is filled from the center, and the dividers
    // beside a thin segment start further out than those beside wide ones.
    var calls = []
    var ctx = {
      beginPath: function() {}, closePath: function() {}, fill: function() { calls.push(["fill"]) },
      stroke: function() {}, arc: function() {},
      moveTo: function(x, y) { calls.push(["move", Math.sqrt((x - 100) * (x - 100) + (y - 100) * (y - 100))]) },
      lineTo: function() {}
    }
    var thin = [{ share: 49, state: "ok" }, { share: 1, state: "ok" }, { share: 50, state: "ok" }]
    Model.paint(ctx, { cx: 100, cy: 100, radius: 90, pull: 4, slices: thin, focused: -1,
                       color: function() { return "red" }, gap: "black", over: "red", lineWidth: 2 })
    // Three segments, then the hub.
    var fills = calls.filter(function(c) { return c[0] === "fill" }).length - 1
    var moves = calls.filter(function(c) { return c[0] === "move" }).map(function(c) { return c[1] })
    check("every segment reaches the center", fills === 3 && moves.slice(0, 3).every(function(r) { return r < 0.001 }))
    var dividers = moves.slice(3)
    check("dividers beside a thin segment start further out",
          dividers.length === 3 && dividers[0] > 30 && dividers[1] > 30 && dividers[2] === 0)

    var colors = Model.parseColors('accent = "#82FB9C"\nblue = "#829dd4"\nred = "#82fb9c"\nname = "Tokyo"\ncyan = "<img src=x>"\n')
    var palette = Model.palette(colors)
    check("palette takes theme hex colors only, without repeats",
          palette.length === 2 && palette[0] === "#82FB9C" && palette[1] === "#829dd4")
    Qt.quit()
  }
}
