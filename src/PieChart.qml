import QtQuick

// The plan as one pie, drawn from Model.slices(): segments clockwise from
// twelve o'clock, the focused one pulled out a little, and a project past
// its budget edged in the danger color. Reports the segment under the
// pointer so the window can name it.
Item {
    id: chart

    property var slices: []
    property bool known: true
    property int focused: -1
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
            let angle = -Math.PI / 2
            for (let i = 0; i < chart.slices.length; i++) {
                const sweep = chart.slices[i].share / 100 * Math.PI * 2
                if (sweep <= 0)
                    continue
                const r = i === chart.focused ? radius + pull : radius
                ctx.globalAlpha = chart.focused < 0 || i === chart.focused ? 1 : 0.6
                ctx.fillStyle = chart.colorFor(i)
                ctx.beginPath(); ctx.moveTo(cx, cy); ctx.arc(cx, cy, r, angle, angle + sweep); ctx.closePath(); ctx.fill()
                ctx.globalAlpha = 1
                // A miter join where a thin wedge's edges meet at the center
                // sticks out past it as a dark spike; round joins don't.
                ctx.lineJoin = "round"
                ctx.strokeStyle = chart.gap
                ctx.lineWidth = 2
                ctx.stroke()
                if (chart.slices[i].state === "over") {
                    ctx.strokeStyle = chart.over
                    ctx.lineWidth = 3
                    ctx.beginPath(); ctx.arc(cx, cy, r - 2, angle, angle + sweep); ctx.stroke()
                }
                angle += sweep
            }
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
