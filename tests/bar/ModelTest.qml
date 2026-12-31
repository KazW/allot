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
    var plan = Model.slices(report, "weekly")
    var kinds = plan.slices.map(function(s) { return s.kind + ":" + (s.name || "") }).join(",")
    check("orders projects by use, folds slivers, ends with what's left",
          kinds === "project:a,project:b,other:,elsewhere:,left:")
    check("keeps budget and state", plan.slices[1].budget === 15 && plan.slices[1].state === "over")
    var total = plan.slices.reduce(function(sum, s) { return sum + s.share }, 0)
    check("shares fill the whole donut", near(total, 100))
    check("segments under 3% fold into one, with their count", near(plan.slices[2].share, 2.9) && plan.slices[2].count === 2)
    check("use not assigned to a project shows as elsewhere", near(plan.slices[3].share, 60 - 30 - 20 - 2.9))
    check("left is the rest of the plan", near(plan.slices[4].share, 40))

    var other = plan.slices[2]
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
    check("the donut is still whole", near(withFresh.slices.reduce(function(sum, s) { return sum + s.share }, 0), 100))

    // The window passes its projects as a Qt list: array-like, not an Array.
    var listLike = { weekly: { known: true, percent: 10 }, projects: { length: 1, 0: project("a", 10) } }
    check("takes array-like project lists", Model.slices(listLike, "weekly").slices[0].name === "a")

    // Painting: a ring, never wedges to the center, with channels cut between segments.
    var arcs = [], fills = 0, strokes = 0, moves = 0
    var ctx = {
      beginPath: function() {}, closePath: function() {}, fill: function() { fills++ },
      stroke: function() { strokes++ }, lineTo: function() {}, moveTo: function() { moves++ },
      arc: function(x, y, r, from, to, back) { arcs.push({ r: r, from: from, to: to, back: back === true }) }
    }
    var ring = Model.ring(200)
    var three = [{ share: 47, state: "ok" }, { share: 3, state: "over" }, { share: 50, state: "ok" }]
    Model.paint(ctx, { cx: 100, cy: 100, outer: ring.outer, inner: ring.inner, pull: ring.pull, slices: three, focused: 2,
                       known: true, color: function() { return "red" }, over: "red", empty: "gray" })
    check("every segment is a filled ring sector, with the over edge stroked", fills === 3 && strokes === 1 && moves === 0)
    check("no arc reaches the center", arcs.every(function(a) { return a.r >= ring.inner - 0.001 }))
    check("the focused segment is pulled out", arcs.some(function(a) { return near(a.r, ring.outer + ring.pull) }))
    check("the ring is 30% of the outer radius thick", near(ring.inner, ring.outer * 0.7))
    var firstEnd = arcs[0].to, secondStart = arcs[2].from
    check("a channel is cut between neighbors", secondStart - firstEnd > 0.01)
    arcs = []; fills = 0
    Model.paint(ctx, { cx: 100, cy: 100, outer: ring.outer, inner: ring.inner, pull: ring.pull, slices: [], focused: -1,
                       known: false, color: function() { return "red" }, over: "red", empty: "gray" })
    check("no readings paints one empty ring", fills === 1 && arcs.length === 4 && arcs.every(function(a) { return near(a.r, ring.outer) || near(a.r, ring.inner) }))

    // Hit testing: the segments only, not the hollow center or the outside.
    var hit = function(x, y, known, focused) {
      return Model.sliceAt({ cx: 100, cy: 100, x: x, y: y, outer: ring.outer, inner: ring.inner, pull: ring.pull,
                             slices: three, known: known !== false, focused: focused === undefined ? -1 : focused })
    }
    var mid = (ring.outer + ring.inner) / 2
    check("a point on the ring finds its segment", hit(100 + mid, 100) === 0 && hit(100 - mid, 100) === 2 && hit(100 + mid * 0.7, 100 + mid * 0.72) === 0)
    check("a point in the hollow center is no segment", hit(100, 100) === -1 && hit(100 + ring.inner - 2, 100) === -1)
    check("a point outside the ring is no segment", hit(100 + ring.outer + ring.pull + 2, 100) === -1)
    check("the ring's edges are inside", hit(100 + ring.inner + 1, 100) === 0 && hit(100 + ring.outer, 100) === 0)
    // A focused segment is drawn pulled out, so its radii shift; the others keep theirs.
    check("a pulled-out segment is hit where it is drawn, not in its old hollow",
          hit(100 - ring.inner - 1, 100, true, 2) === -1 && hit(100 - ring.inner - ring.pull - 1, 100, true, 2) === 2
          && hit(100 - ring.outer - ring.pull + 1, 100, true, 2) === 2 && hit(100 - ring.outer - ring.pull - 1, 100, true, 2) === -1)
    check("an unfocused segment ends where it is drawn", hit(100 - ring.outer - ring.pull + 1, 100) === -1)
    // Hovering: a point in the band a segment is pulled out of must not toggle its focus.
    var hover = function(x, y, focused) {
      return Model.hoverAt({ cx: 100, cy: 100, x: x, y: y, outer: ring.outer, inner: ring.inner, pull: ring.pull,
                             slices: three, known: true, focused: focused })
    }
    var band = 100 - ring.inner - ring.pull / 2
    check("a point in the inner band never flips the focus",
          hover(band, 100, -1) === -1 && hover(band, 100, 2) === -1
          && hover(100 - ring.inner - ring.pull - 1, 100, -1) === 2 && hover(100 - ring.inner - ring.pull - 1, 100, 2) === 2)
    check("hovering keeps the focused segment while the pointer is in its drawn area",
          hover(100 - ring.outer - ring.pull + 1, 100, 2) === 2 && hover(100 - ring.outer - ring.pull + 1, 100, -1) === -1)
    check("a plan with no readings has no segment", hit(100 + mid, 100, false) === -1)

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

    check("a hub is configured only when hub status says so",
          Model.hubConfigured('{"configured":true,"url":"https://hub.example"}')
          && !Model.hubConfigured('{"configured":false}') && !Model.hubConfigured("") && !Model.hubConfigured("not json")
          && !Model.hubConfigured("null"))
    check("the panel opens on the fleet unless this machine was chosen",
          ["Fleet", "", null, undefined].every(function(s) { return Model.initialScope(s) === "fleet" })
          && ["This machine", "local"].every(function(s) { return Model.initialScope(s) === "local" }))
    check("this machine's status command is today's",
          Model.statusCommand("", "", false).join(" ") === "allot status --all --json"
          && Model.statusCommand("p", "a1", false).join(" ") === "allot status --all --json --provider p --account a1")
    check("the fleet's status command asks the hub",
          Model.statusCommand("p", "", true).join(" ") === "allot status --all --json --fleet --provider p")
    check("the accounts command follows the scope",
          Model.accountsCommand(false).join(" ") === "allot accounts --json"
          && Model.accountsCommand(true).join(" ") === "allot accounts --fleet --json")
    check("--fresh is passed only when a fresh read of the fleet is asked for",
          Model.statusCommand("p", "a1", true, true).join(" ") === "allot status --all --json --fleet --fresh --provider p --account a1"
          && Model.accountsCommand(true, true).join(" ") === "allot accounts --fleet --fresh --json"
          && [[true, false], [true, undefined], [true, 1], [false, true], [undefined, true], ["yes", true]].every(function(o) {
            return Model.statusCommand("p", "a1", o[0], o[1]).indexOf("--fresh") < 0
                   && Model.accountsCommand(o[0], o[1]).indexOf("--fresh") < 0
          }))
    check("every provider and account has a report key of its own",
          Model.reportKey("p", "a") === "p\u0000a" && Model.reportKey("p", "") === "p\u0000"
          && Model.reportKey("p", undefined) === Model.reportKey("p", "")
          && Model.reportKey("p", "ab") !== Model.reportKey("pa", "b") && Model.reportKey("p", "a") !== Model.reportKey("q", "a"))
    var first = { account: { id: "a" }, n: 1 }, second = { account: { id: "b" }, n: 2 }, third = { account: { id: "a" }, n: 3 }
    var kept = Model.withReport({}, "p", "", first)
    check("the active account's report is there under its name too",
          kept[Model.reportKey("p", "")] === first && kept[Model.reportKey("p", "a")] === first)
    var both = Model.withReport(kept, "p", "b", second)
    check("another account's report leaves those read before",
          both[Model.reportKey("p", "b")] === second && both[Model.reportKey("p", "a")] === first
          && both[Model.reportKey("p", "")] === first && kept[Model.reportKey("p", "b")] === undefined)
    both = Model.withReport(both, "p", "a", third)
    check("the active account's report is renewed when it is read by name",
          both[Model.reportKey("p", "")] === third && both[Model.reportKey("p", "b")] === second)
    var failed = {}
    failed[Model.reportKey("p", "")] = failed[Model.reportKey("p", "a")] = failed[Model.reportKey("p", "b")] = "no"
    check("a report read clears the problems of everything it is kept as, and no other's",
          Object.keys(Model.withoutProblems(failed, Model.reportKeys(both, "p", "a", third))).join() === Model.reportKey("p", "b")
          && Object.keys(Model.withoutProblems(failed, Model.reportKeys(both, "p", "b", second))).sort().join()
             === [Model.reportKey("p", ""), Model.reportKey("p", "a")].join()
          && Object.keys(failed).length === 3)
    check("a report that names no account is kept as asked for",
          Object.keys(Model.withReport({}, "", "", {})).join() === Model.reportKey("", ""))
    var others = Model.ofProviders(Model.withReport(both, "q", "", second), ["q"])
    check("a provider that goes takes all its accounts' reports",
          Object.keys(others).sort().join() === [Model.reportKey("q", ""), Model.reportKey("q", "b")].join())
    check("the hub is told by its address",
          Model.hubUrl('{"configured":true,"url":"https://hub.example"}') === "https://hub.example"
          && Model.hubUrl('{"configured":false,"url":"https://hub.example"}') === "" && Model.hubUrl("") === "")
    var two = [{ id: "a", active: false }, { id: "b", active: true }]
    check("the account follows the active one until one is chosen",
          Model.accountShown(two, "") === "b" && Model.accountShown(two, "a") === "a"
          && Model.accountShown(two, "gone") === "b" && Model.accountShown([], "a") === "")
    check("only a stale fleet report is stale",
          Model.isStale({ fleet: true, stale: true }) && !Model.isStale({ fleet: true, stale: false })
          && !Model.isStale({ stale: true }) && !Model.isStale(null))
    Qt.quit()
  }
}
