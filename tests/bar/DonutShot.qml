import QtQuick
import "../../omarchy-plugin/Model.js" as Model

// Draws the bar panel's donut the way Panel.qml does (same Model.js geometry,
// painting and hollow-center layout) on made-up data, saves it to the file in
// --out and quits. Panel.qml itself needs Omarchy's shell, so this is
// the closest a plain Qt run gets. Run it with `mise run sandbox:bar`.
Item {
  id: root
  width: 320
  height: 340
  function argument(name) {
    var at = Qt.application.arguments.indexOf(name)
    return at >= 0 ? Qt.application.arguments[at + 1] : ""
  }
  readonly property int focused: Number(argument("--focus") || -1)

  function usage(percent, budget, state) { return { percent: percent, budget: budget, state: state } }
  // --used N shows an account at N% used with no projects, instead of the made-up ones.
  readonly property bool bare: argument("--used") !== ""
  readonly property var plan: bare ? Model.slices({ weekly: { known: true, percent: Number(argument("--used")) }, projects: [] }, "weekly") : Model.slices({
    weekly: { known: true, percent: 65, elsewhere: 4 },
    projects: [
      { name: "storefront", path: "/d/storefront", weekly: usage(24, 40, "ok") },
      { name: "api", path: "/d/api", weekly: usage(15, 13, "over") },
      { name: "mobile-app", path: "/d/mobile-app", weekly: usage(10, null, "none") },
      { name: "docs-site", path: "/d/docs-site", weekly: usage(8, 12, "ok") },
      { name: "inkwell", path: "/d/inkwell", weekly: usage(4, null, "none") }
    ]
  }, "weekly")
  readonly property var colorsOf: ["#82FB9C", "#829dd4", "#FFD60A", "#e68e0d", "#bc8cff", "#4ec9b0"]
  function detail(slice) {
    var text = (slice.kind === "left" ? "" : "~") + slice.percent + "%"
    if (slice.budget !== null) text += " / " + slice.budget + "% budget"
    return slice.state === "over" ? text + " · over" : text
  }
  readonly property var slice: focused >= 0 ? plan.slices[focused] : null

  Rectangle { anchors.fill: parent; color: "#1a1b26" }

  Canvas {
    id: canvas
    anchors.horizontalCenter: parent.horizontalCenter
    y: 40
    width: 260
    height: 260
    readonly property var geometry: Model.ring(width)
    onPaint: {
      var ctx = getContext("2d")
      ctx.reset()
      Model.paint(ctx, {
        cx: width / 2, cy: height / 2, outer: geometry.outer, inner: geometry.inner, pull: geometry.pull,
        slices: root.plan.slices, focused: root.focused, known: root.plan.known,
        color: function(i) { return root.plan.slices[i].kind === "left" ? "#3b3f51" : root.colorsOf[i % root.colorsOf.length] },
        over: "#f7768e", empty: "#333333"
      })
    }
    Column {
      anchors.centerIn: parent
      width: canvas.geometry.inner * 1.6
      Text {
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        elide: Text.ElideRight
        font.pixelSize: 14
        color: root.slice && root.slice.state === "over" ? "#f7768e" : "#c0caf5"
        text: root.slice ? (root.slice.name || root.slice.kind) : root.plan.used + "% used"
      }
      Text {
        width: parent.width
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        font.pixelSize: 12
        color: "#7a8099"
        text: root.slice ? root.detail(root.slice) : (100 - root.plan.used) + "% left · resets Fri 09:00"
      }
    }
  }

  Component.onCompleted: grabTimer.start()
  Timer {
    id: grabTimer
    interval: 400
    onTriggered: root.grabToImage(function(result) {
      if (result.saveToFile(root.argument("--out"))) Qt.quit()
      else { console.error("could not save " + root.argument("--out")); Qt.exit(1) }
    })
  }
}
