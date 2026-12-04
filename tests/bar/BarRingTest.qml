import QtQuick
import "../../omarchy-plugin/Model.js" as Model

// Paints the bar donut (Model.paint) in the cases where one segment covers
// all or nearly all of the turn and reads pixels back: the hollow center must
// stay clear while the ring holds the segment's color. Prints PASS/FAIL lines
// that tests/cli/bar.sh reads.
Item {
  id: root
  width: 600
  height: 260
  readonly property string ringColor: "#e0a030"
  readonly property string overColor: "#f01040"
  readonly property string emptyColor: "#336699"
  readonly property var ring: Model.ring(260)
  function slice(share, kind, state) { return { share: share, kind: kind, state: state || "ok" } }

  // at: the ring-pixel to sample as [distance from the center, expected color]
  readonly property var cases: {
    var mid = (ring.outer + ring.inner) / 2
    var pulledMid = mid + ring.pull
    return [
      { name: "0% used (left is the whole turn)", slices: [slice(100, "left")], known: true, focused: -1,
        probes: [[mid, ringColor]] },
      { name: "no readings (empty ring)", slices: [], known: false, focused: -1, probes: [[mid, emptyColor]] },
      { name: "one project at 100%", slices: [slice(100, "project")], known: true, focused: -1, probes: [[mid, ringColor]] },
      { name: "99.99% plus a tiny slice", slices: [slice(99.99, "project"), slice(0.01, "left")], known: true, focused: -1,
        probes: [[mid, ringColor]] },
      { name: "focused full-turn segment is pulled out", slices: [slice(100, "left")], known: true, focused: 0,
        probes: [[pulledMid, ringColor]] },
      { name: "over-budget rim on a full-turn segment", slices: [slice(100, "project", "over")], known: true, focused: -1,
        probes: [[ring.outer - 1.5, overColor], [mid, ringColor]] },
      { name: "focused over-budget full-turn segment", slices: [slice(100, "project", "over")], known: true, focused: 0,
        probes: [[ring.outer + ring.pull - 1.5, overColor], [pulledMid, ringColor]] }
    ]
  }
  property int finished: 0
  // Where the grabbed pictures are saved (--dir DIR).
  readonly property string dir: Qt.application.arguments[Qt.application.arguments.indexOf("--dir") + 1]

  Repeater {
    model: root.cases.length
    Canvas {
      id: canvas
      width: 260
      height: 260
      readonly property var spec: root.cases[index]
      onPaint: {
        var ctx = getContext("2d")
        ctx.reset()
        Model.paint(ctx, {
          cx: width / 2, cy: height / 2, outer: root.ring.outer, inner: root.ring.inner, pull: root.ring.pull,
          slices: spec.slices, focused: spec.focused, known: spec.known,
          color: function() { return root.ringColor }, over: root.overColor, empty: root.emptyColor
        })
      }
      // The scene graph's picture of the canvas is what the user sees, so
      // read that back (the canvas's own buffer can differ from it).
      onPainted: grabToImage(function(result) {
        var file = root.dir + "/ring-" + index + ".png"
        if (result.saveToFile(file)) reader.enqueue(spec, "file://" + file)
        else { console.log("FAIL bar donut: could not save " + file); Qt.exit(1) }
      })
      Component.onCompleted: requestPaint()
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
    function enqueue(spec, url) {
      queue.push({ spec: spec, url: url })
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
        var d = pixel(p[0])
        ok = ok && d[3] === 255 && close(d, p[1])
        detail += ", ring at " + p[0].toFixed(1) + " is " + hex(d) + "/" + d[3] + " (want " + p[1] + ")"
      })
      console.log((ok ? "PASS " : "FAIL ") + "bar donut: " + spec.name + ": " + detail)
      unloadImage(current.url)
      current = null
      if (++root.finished === root.cases.length) Qt.quit()
      else next()
    }
  }
  Timer { interval: 8000; running: true; onTriggered: { console.log("FAIL bar donut: painting never finished"); Qt.exit(1) } }
}
