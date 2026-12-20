import QtQuick
import QtQuick.Layouts

// Every shortcut, shown with ?.
Rectangle {
    id: help
    signal dismissed()
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    readonly property var keys: [
        ["↑ ↓  J K", qsTr("Select a project, or a segment of the ring")],
        ["← →  H L", qsTr("Donut of another window")],
        ["P  Shift+P", qsTr("Next provider, previous provider (each has its own windows and budgets)")],
        ["F", qsTr("This machine or the fleet (with a hub; the fleet is read-only)")],
        ["[ ]", qsTr("A week back, a week forward (past weeks show usage only)")],
        ["V", qsTr("Switch between the donut and the bars")],
        ["Space  Enter", qsTr("Set the selected project's budget")],
        ["Space  Enter", qsTr("On \"Other projects\": fold or unfold the projects inside it")],
        ["Delete", qsTr("Remove its budget")],
        ["A", qsTr("Add a project that has no usage yet, to budget it first")],
        ["D", qsTr("Default budget, reserve and reserve users")],
        ["E", qsTr("Let the selected project use the plan's reserve, or stop it")],
        ["N", qsTr("Name the selected project (empty: the folder's name)")],
        ["M", qsTr("Merge it into another project, e.g. after its folder moved")],
        ["U", qsTr("Split a merged project back out")],
        ["Ctrl+Z", qsTr("Undo a budget, reserve, name, or merge change")],
        ["Ctrl+Shift+Z", qsTr("Redo")],
        ["Tab", qsTr("Next account")],
        ["R", qsTr("Refresh now")],
        ["C", qsTr("Connect %1 (%2)").arg(backend.provider.name).arg(backend.setupParts)],
        ["?", qsTr("Show or hide this help")],
        ["Q", qsTr("Quit")]
    ].filter(k => k[0] !== "F" || backend.hubConfigured)

    MouseArea { anchors.fill: parent; onClicked: help.dismissed() }

    Rectangle {
        anchors.centerIn: parent
        width: 520
        height: grid.implicitHeight + 70
        color: theme.surface
        border.color: theme.muted
        radius: theme.radius

        Text {
            id: title
            x: 22; y: 18
            text: qsTr("Keyboard")
            color: theme.foreground
            font.family: theme.fontFamily
            font.pixelSize: 15
            font.bold: true
        }
        GridLayout {
            id: grid
            anchors.top: title.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.margins: 22
            anchors.topMargin: 14
            columns: 2
            columnSpacing: 22
            rowSpacing: 8
            Repeater {
                model: help.keys.length * 2
                delegate: Text {
                    required property int index
                    readonly property var entry: help.keys[Math.floor(index / 2)]
                    text: index % 2 === 0 ? entry[0] : entry[1]
                    color: index % 2 === 0 ? theme.accent : theme.soft
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                    Layout.fillWidth: index % 2 === 1
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}
