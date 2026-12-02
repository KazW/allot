import QtQuick

// A flat bar for a share of the plan: fill to `value` percent, a tick at
// `budget` when there is one. Over budget, the fill turns the theme's red.
Item {
    id: meter
    property real value: -1
    property real budget: -1
    property real span: 100
    // Where the plan's reserve begins, when there is one: a tick in the warning color.
    property real reserveLine: -1
    property color fill: theme.accent
    implicitHeight: 6

    readonly property bool over: budget >= 0 && value >= budget
    readonly property bool near: budget >= 0 && !over && value >= 0.8 * budget

    Rectangle {
        anchors.fill: parent
        color: theme.muted
        radius: Math.min(2, theme.radius)
    }
    Rectangle {
        height: parent.height
        width: meter.value <= 0 ? 0 : Math.max(2, Math.min(1, meter.value / meter.span) * parent.width)
        color: meter.over ? theme.danger : meter.near ? theme.warning : meter.fill
        radius: Math.min(2, theme.radius)
    }
    Rectangle {
        visible: meter.reserveLine >= 0
        x: Math.min(1, meter.reserveLine / meter.span) * (parent.width - width)
        y: -3
        width: 2
        height: parent.height + 6
        color: theme.warning
    }
    Rectangle {
        visible: meter.budget >= 0
        x: Math.min(1, meter.budget / meter.span) * (parent.width - width)
        y: -3
        width: 2
        height: parent.height + 6
        color: theme.foreground
    }
}
