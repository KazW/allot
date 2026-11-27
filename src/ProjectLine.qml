import QtQuick
import QtQuick.Layouts

// One project in the list: name, its share of each window against its
// budget, and this week's tokens.
Rectangle {
    id: line
    property var project
    property bool selected: false
    property real weeklyScale: 100
    property real sessionScale: 100
    // Off for accounts without a 5-hour window.
    property bool showSession: true
    property real fableScale: 100
    signal clicked()
    signal activated()

    implicitHeight: 44
    color: selected ? theme.selection : hover.hovered ? Qt.rgba(1, 1, 1, theme.dark ? 0.03 : 0) : "transparent"
    radius: Math.min(4, theme.radius)

    function pct(v) { return v === null || v === undefined ? "–" : "~" + Number(v).toLocaleString(Qt.locale(), 'f', 1) + "%" }
    function num(v) { return v === null || v === undefined ? -1 : v }

    HoverHandler { id: hover }
    TapHandler {
        onTapped: line.clicked()
        onDoubleTapped: line.activated()
    }

    Rectangle {
        visible: line.selected
        width: 2
        height: parent.height
        color: theme.accent
    }

    RowLayout {
        anchors.fill: parent
        anchors.leftMargin: 14
        anchors.rightMargin: 14
        spacing: 18

        ColumnLayout {
            Layout.preferredWidth: 200
            Layout.maximumWidth: 200
            spacing: 1
            Text {
                Layout.fillWidth: true
                text: line.project.name
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 13
                font.bold: line.selected
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: line.project.path
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 10
                elide: Text.ElideMiddle
            }
        }

        Repeater {
            model: line.showSession ? [["weekly", line.weeklyScale], ["session", line.sessionScale], ["fable", line.fableScale]]
                                    : [["weekly", line.weeklyScale], ["fable", line.fableScale]]
            delegate: ColumnLayout {
                required property var modelData
                readonly property var usage: line.project[modelData[0]]
                Layout.fillWidth: true
                Layout.preferredWidth: 160
                spacing: 4
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: line.pct(usage.percent)
                        color: usage.state === "over" ? theme.danger : usage.state === "near" ? theme.warning : theme.foreground
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                    }
                    Text {
                        Layout.fillWidth: true
                        text: usage.budget === null || usage.budget === undefined ? ""
                            : "/ " + Number(usage.budget).toLocaleString(Qt.locale(), 'f', usage.budget % 1 ? 1 : 0) + "%"
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                    }
                }
                Meter {
                    Layout.fillWidth: true
                    value: line.num(usage.percent)
                    budget: line.num(usage.budget)
                    scale: modelData[1]
                }
            }
        }

        Text {
            Layout.preferredWidth: 150
            horizontalAlignment: Text.AlignRight
            text: qsTr("%1 out").arg(backend.tokens(line.project.weekly.tokens.output))
                  + "  " + qsTr("%1 in").arg(backend.tokens(line.project.weekly.tokens.input
                                                             + line.project.weekly.tokens.cacheWrite5m
                                                             + line.project.weekly.tokens.cacheWrite1h))
            color: theme.soft
            font.family: theme.fontFamily
            font.pixelSize: 11
        }
    }
}
