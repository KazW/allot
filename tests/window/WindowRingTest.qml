import QtQuick
import "."

// Draws the window's DonutChart in the cases where one segment covers all or
// nearly all of the turn and reads pixels back: the hollow center must stay
// clear while the ring holds the segment's color. tests/cli/window.sh copies
// DonutChart.qml and Model.js beside this file (as the resource file does for
// the app) and prints the PASS/FAIL lines it reads.
Item {
  id: root
  width: 600
  height: 260
  readonly property string ringColor: "#e0a030"
  readonly property string overColor: "#f01040"
  readonly property string emptyColor: "#336699"
  function slice(share, kind, state) { return { share: share, kind: kind, state: state || "ok" } }

  readonly property var cases: {
    var mid = 0, pulledMid = 0, outer = 0, pull = 0
    return [
      { name: "0% used (left is the whole turn)", slices: [slice(100, "left")], known: true, focused: -1, reserve: -1, probes: [["mid", ringColor]] },
      { name: "no readings (empty ring)", slices: [], known: false, focused: -1, reserve: -1, probes: [["mid", emptyColor]] },
      { name: "one project at 100%", slices: [slice(100, "project")], known: true, focused: -1, reserve: -1, probes: [["mid", ringColor]] },
      { name: "99.99% plus a tiny slice", slices: [slice(99.99, "project"), slice(0.01, "left")], known: true, focused: -1, reserve: -1,
        probes: [["mid", ringColor]] },
      { name: "focused full-turn segment is pulled out", slices: [slice(100, "left")], known: true, focused: 0, reserve: -1,
        probes: [["pulledMid", ringColor]] },
      { name: "over-budget rim on a full-turn segment", slices: [slice(100, "project", "over")], known: true, focused: -1, reserve: -1,
        probes: [["rim", overColor], ["mid", ringColor]] },
      { name: "reserve hatching on a full-turn left", slices: [slice(100, "left")], known: true, focused: -1, reserve: 10,
        probes: [["mid", ringColor]] },
      { name: "reserve hatching on a focused full-turn left", slices: [slice(100, "left")], known: true, focused: 0, reserve: 10,
        probes: [["pulledMid", ringColor]] }
    ]
  }
  property int finished: 0
  readonly property string dir: Qt.application.arguments[Qt.application.arguments.indexOf("--dir") + 1]

  Repeater {
    model: root.cases.length
    DonutChart {
      id: chart
      width: 260
      height: 260
      readonly property var spec: root.cases[index]
      slices: spec.slices
      known: spec.known
      focused: spec.focused
      reserve: spec.reserve
      reserveColor: "#102030"
      colorFor: function() { return root.ringColor }
      over: root.overColor
      empty: root.emptyColor
      dimOthers: false
      // distance from the center, by name
      function distance(name) {
        var mid = (outer + inner) / 2
        return name === "mid" ? mid : name === "pulledMid" ? mid + pull : outer - 1.5
      }
      Component.onCompleted: {
        for (var i = 0; i < children.length; i++) {
          var child = children[i]
          if (typeof child.requestPaint === "function") {
            child.painted.connect(function() {
              chart.grabToImage(function(result) {
                var file = root.dir + "/ring-" + index + ".png"
                if (result.saveToFile(file)) reader.enqueue(spec, "file://" + file, chart)
                else { console.log("FAIL window donut: could not save " + file); Qt.exit(1) }
              })
            })
          }
        }
      }
    }
  }

  // Reads grabbed pictures back one at a time and judges their pixels.
  Canvas {
    id: reader
    width: 260
    height: 260
    x: 300
    property var queue: []
    property var current: null
    function enqueue(spec, url, chart) {
      queue.push({ spec: spec, url: url, chart: chart })
      next()
    }
    function next() {
      if (current || queue.length === 0) return
      current = queue.shift()
      loadImage(current.url)
    }
    onImageLoaded: requestPaint()
    onPaint: {
      if (!current || !isImageLoaded(current.url)) return
      var ctx = getContext("2d")
      ctx.reset()
      ctx.drawImage(current.url, 0, 0)
      var spec = current.spec
      var chart = current.chart
      function pixel(distance) {
        return ctx.getImageData(Math.round(width / 2 + distance), Math.round(height / 2), 1, 1).data
      }
      function close(d, want) {
        var w = [1, 3, 5].map(function(i) { return parseInt(want.substr(i, 2), 16) })
        return Math.abs(d[0] - w[0]) <= 3 && Math.abs(d[1] - w[1]) <= 3 && Math.abs(d[2] - w[2]) <= 3
      }
      function hex(d) { return "#" + [d[0], d[1], d[2]].map(function(v) { return (v < 16 ? "0" : "") + v.toString(16) }).join("") }
      var center = pixel(0)
      var ok = center[3] === 0
      var detail = "center alpha " + center[3]
      spec.probes.forEach(function(p) {
        var d = pixel(current.chart.distance(p[0]))
        ok = ok && d[3] === 255 && close(d, p[1])
        detail += ", ring at " + p[0] + " is " + hex(d) + "/" + d[3] + " (want " + p[1] + ")"
      })
      console.log((ok ? "PASS " : "FAIL ") + "window donut: " + spec.name + ": " + detail)
      unloadImage(current.url)
      current = null
      if (++root.finished === root.cases.length) Qt.quit()
      else next()
    }
  }
  Timer { interval: 8000; running: true; onTriggered: { console.log("FAIL window donut: painting never finished"); Qt.exit(1) } }
}
