import QtQuick
import "Model.js" as Model

// The plan as one pie, drawn from Model.slices(): segments clockwise from
// twelve o'clock, the focused one pulled out a little, and a project past
// its budget edged in the danger color. Reports the segment under the
// pointer so the window can name it.
Item {
    id: chart

    property var slices: []
    property bool known: true
    property int focused: -1
    // Whether the segments other than the focused one fade.
    property bool dimOthers: true
    property var colorFor: function(index) { return "gray" }
    property color gap: "black"
    property color over: "red"
    property color empty: "#333333"
    // Bumped by the owner when colors change, since colorFor is a function.
    property int paletteRevision: 0

    signal hoveredSlice(int index)
    signal clickedSlice(int index)

    function sliceAt(x, y) {
        const radius = Math.min(width, height) / 2
        const dx = x - width / 2, dy = y - height / 2
        if (!known || Math.sqrt(dx * dx + dy * dy) > radius)
            return -1
        // Clockwise from twelve o'clock, as a percentage of the turn.
        const turn = (Math.atan2(dy, dx) + Math.PI / 2 + Math.PI * 2) % (Math.PI * 2) / (Math.PI * 2) * 100
        let end = 0
        for (let i = 0; i < slices.length; i++) {
            end += slices[i].share
            if (turn < end)
                return i
        }
        return slices.length - 1
    }

    onSlicesChanged: canvas.requestPaint()
    onFocusedChanged: canvas.requestPaint()
    onDimOthersChanged: canvas.requestPaint()
    onPaletteRevisionChanged: canvas.requestPaint()
    onKnownChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.centerIn: parent
        width: Math.min(chart.width, chart.height)
        height: width
        onWidthChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const cx = width / 2, cy = height / 2
            const pull = Math.max(4, width * 0.025)
            const radius = width / 2 - pull
            if (!chart.known) {
                ctx.fillStyle = chart.empty
                ctx.beginPath(); ctx.arc(cx, cy, radius, 0, Math.PI * 2); ctx.fill()
                return
            }
            Model.paint(ctx, {
                cx: cx, cy: cy, radius: radius, pull: pull, slices: chart.slices, focused: chart.focused, dim: chart.dimOthers,
                color: chart.colorFor, gap: chart.gap, over: chart.over, lineWidth: 2
            })
        }
    }

    MouseArea {
        anchors.fill: canvas
        hoverEnabled: true
        onPositionChanged: mouse => chart.hoveredSlice(chart.sliceAt(mouse.x + canvas.x, mouse.y + canvas.y))
        onExited: chart.hoveredSlice(-1)
        onClicked: mouse => {
            const index = chart.sliceAt(mouse.x + canvas.x, mouse.y + canvas.y)
            if (index >= 0)
                chart.clickedSlice(index)
        }
    }
}
