import QtQuick

// The plan as one donut, drawn from Model.slices(): segments clockwise from
// twelve o'clock, the focused one pulled out a little, and a project past
// its budget edged in the danger color. Reports the segment under the
// pointer so the window can name it. A reserve (the percent of the plan held
// back) is marked where it begins: a thin tick across the ring and a light
// hatching over what the reserve covers of the "left" arc. The hollow center shows centerText
// (the focused segment's share, or the window's total) over a small label.
Item {
    id: chart

    property var slices: []
    property bool known: true
    property int focused: -1
    // Whether the segments other than the focused one fade.
    property bool dimOthers: true
    property var colorFor: function(index) { return "gray" }
    property color over: "red"
    property color empty: "#333333"
    property string centerText: ""
    property string centerLabel: ""
    property color centerColor: "white"
    property color labelColor: "gray"
    property string fontFamily: ""
    // The percent of the plan held back, or -1 for none (and in past weeks).
    property real reserve: -1
    property color reserveColor: "gray"
    readonly property bool hasReserve: known && reserve > 0 && reserve < 100
    // Whether the pointer is over the reserve's hatched arc.
    property bool reserveHovered: false
    // Bumped by the owner when colors change, since colorFor is a function.
    property int paletteRevision: 0

    // The ring's thickness as a share of its outer radius, and the width in
    // pixels of the channel between neighbors. The channel is cut out of
    // the ring rather than drawn over it, so adjacent antialiased edges
    // never leave a seam and no background color has to match.
    readonly property real thickness: 0.3
    readonly property real channel: 3

    signal hoveredSlice(int index)
    signal clickedSlice(int index)

    // Geometry shared by painting and hit testing, in the canvas's pixels.
    readonly property real size: Math.min(width, height)
    readonly property real pull: Math.max(4, size * 0.025)
    readonly property real outer: size / 2 - pull
    readonly property real inner: outer * (1 - thickness)

    // The turn's start, as a percentage, of the "left" arc: where the
    // reserve's hatching starts (the later of its line and where usage ends).
    readonly property real reserveFrom: {
        let used = 0
        for (const s of slices)
            if (s.kind !== "left")
                used += Math.max(0, s.share)
        return Math.max(100 - reserve, Math.min(100, used))
    }

    function reserveAt(x, y) {
        if (!hasReserve)
            return false
        const dx = x - width / 2, dy = y - height / 2
        const distance = Math.sqrt(dx * dx + dy * dy)
        // A focused Left is drawn pulled outward, so its hollow starts later.
        const pulled = focused >= 0 && focused < slices.length && slices[focused].kind === "left" ? pull : 0
        if (distance > outer + pull || distance < inner + pulled)
            return false
        const turn = (Math.atan2(dy, dx) + Math.PI / 2 + Math.PI * 2) % (Math.PI * 2) / (Math.PI * 2) * 100
        return turn >= reserveFrom
    }

    function sliceAt(x, y) {
        const dx = x - width / 2, dy = y - height / 2
        const distance = Math.sqrt(dx * dx + dy * dy)
        if (!known || distance > outer + pull || distance < inner)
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

    onSlicesChanged: {
        reserveHovered = false
        canvas.requestPaint()
    }
    onFocusedChanged: canvas.requestPaint()
    onDimOthersChanged: canvas.requestPaint()
    onPaletteRevisionChanged: canvas.requestPaint()
    onKnownChanged: canvas.requestPaint()
    // The pointer may no longer be on a reserve that is gone or has moved.
    onReserveChanged: {
        reserveHovered = false
        canvas.requestPaint()
    }
    onReserveColorChanged: canvas.requestPaint()

    Canvas {
        id: canvas
        anchors.centerIn: parent
        width: chart.size
        height: width
        onWidthChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const cx = width / 2, cy = height / 2
            const outer = chart.outer, inner = chart.inner
            if (!chart.known) {
                ctx.fillStyle = chart.empty
                ctx.beginPath()
                ctx.arc(cx, cy, outer, 0, Math.PI * 2)
                ctx.arc(cx, cy, inner, Math.PI * 2, 0, true)
                ctx.fill()
                return
            }

            const turn = Math.PI * 2
            const sweeps = chart.slices.map(s => Math.max(0, s.share) / 100 * turn)
            const drawn = sweeps.filter(w => w > 0).length
            const dim = chart.dimOthers && chart.focused >= 0
            // Half the channel as an angle at the ring's middle, kept small
            // for a thin segment so it never vanishes into its neighbors.
            const half = chart.channel / 2 / ((outer + inner) / 2)
            const rim = 3
            let angle = -Math.PI / 2
            let left = null  // the painted "left" segment, for the reserve's hatching
            for (let i = 0; i < sweeps.length; i++) {
                const sweep = sweeps[i]
                if (sweep > 0) {
                    const pulled = i === chart.focused ? chart.pull : 0
                    const trim = drawn > 1 ? Math.min(half, sweep / 4) : 0
                    const from = angle + trim, to = angle + sweep - trim
                    ctx.globalAlpha = !dim || i === chart.focused ? 1 : 0.6
                    ctx.fillStyle = chart.colorFor(i)
                    ctx.beginPath()
                    ctx.arc(cx, cy, outer + pulled, from, to)
                    ctx.arc(cx, cy, inner + pulled, to, from, true)
                    ctx.closePath()
                    ctx.fill()
                    if (chart.slices[i].kind === "left")
                        left = { from: from, to: to, pulled: pulled }
                    // A project past its budget gets an edge on its rim.
                    if (chart.slices[i].state === "over") {
                        ctx.globalAlpha = 1
                        ctx.strokeStyle = chart.over
                        ctx.lineWidth = rim
                        ctx.beginPath()
                        ctx.arc(cx, cy, outer + pulled - rim / 2, from, to)
                        ctx.stroke()
                    }
                }
                angle += sweep
            }
            ctx.globalAlpha = 1

            if (chart.hasReserve) {
                const at = angleOf => -Math.PI / 2 + angleOf / 100 * turn
                const line = at(100 - chart.reserve)
                const from = left ? Math.max(left.from, at(chart.reserveFrom)) : 0
                ctx.strokeStyle = chart.reserveColor
                if (left && from < left.to) {
                    // Hatching clipped to Left's painted arc (pulled out when
                    // focused), so the ring's own color shows through.
                    ctx.save()
                    ctx.beginPath()
                    ctx.arc(cx, cy, outer + left.pulled, from, left.to)
                    ctx.arc(cx, cy, inner + left.pulled, left.to, from, true)
                    ctx.closePath()
                    ctx.clip()
                    ctx.globalAlpha = 0.55
                    ctx.lineWidth = 1.5
                    ctx.beginPath()
                    for (let d = -width; d < width * 2; d += 6) {
                        ctx.moveTo(d, 0)
                        ctx.lineTo(d - height, height)
                    }
                    ctx.stroke()
                    ctx.restore()
                }
                // The tick reaches a little past both edges of the ring.
                ctx.globalAlpha = 1
                ctx.lineWidth = 2
                ctx.beginPath()
                ctx.moveTo(cx + (inner - 3) * Math.cos(line), cy + (inner - 3) * Math.sin(line))
                ctx.lineTo(cx + (outer + 3) * Math.cos(line), cy + (outer + 3) * Math.sin(line))
                ctx.stroke()
            }
        }
    }

    // The hollow center: nothing to see when the plan has no readings, or
    // when the ring is too small for the text to read.
    Column {
        anchors.centerIn: parent
        width: chart.inner * 1.5
        visible: chart.known && chart.inner >= 44
        spacing: 0
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            text: chart.centerText
            color: chart.centerColor
            font.family: chart.fontFamily
            font.bold: true
            // Shrinks to the hole rather than truncating a long number.
            font.pixelSize: Math.max(14, Math.round(chart.inner * 0.34))
            fontSizeMode: Text.Fit
            minimumPixelSize: 8
            height: font.pixelSize * 1.3
        }
        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            text: chart.centerLabel
            color: chart.labelColor
            font.family: chart.fontFamily
            font.pixelSize: Math.max(10, Math.round(chart.inner * 0.13))
        }
    }

    MouseArea {
        anchors.fill: canvas
        hoverEnabled: true
        onPositionChanged: mouse => {
            chart.reserveHovered = chart.reserveAt(mouse.x + canvas.x, mouse.y + canvas.y)
            chart.hoveredSlice(chart.sliceAt(mouse.x + canvas.x, mouse.y + canvas.y))
        }
        onExited: {
            chart.reserveHovered = false
            chart.hoveredSlice(-1)
        }
        onClicked: mouse => {
            const index = chart.sliceAt(mouse.x + canvas.x, mouse.y + canvas.y)
            if (index >= 0)
                chart.clickedSlice(index)
        }
    }
}
