import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Picks a project from a short list: the target of a merge, or one merged
// project to split back out. Up/Down select, Enter picks, Esc cancels.
Rectangle {
    id: picker
    // "merge" or "split"; the project the choice is about.
    property string mode: "merge"
    property var project: null
    // [{path, name}]
    property var choices: []
    property int index: 0
    signal done()

    visible: project !== null
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    function openMerge(p, others) {
        mode = "merge"
        start(p, others)
    }
    function openSplit(p, merged) {
        mode = "split"
        start(p, merged)
    }
    function start(p, list) {
        choices = list
        index = 0
        project = list.length > 0 ? p : null
        if (list.length > 0) {
            focus = true
            forceActiveFocus()
        }
        else
            done()
    }
    function close() {
        focus = false
        if (Window.window)
            Window.window.contentItem.forceActiveFocus()
        project = null
        done()
    }
    function pick() {
        const choice = choices[index]
        if (mode === "merge")
            backend.merge(project.path, choice.path)
        else
            backend.unmerge(choice.path)
        close()
    }

    Keys.onEscapePressed: close()
    Keys.onReturnPressed: pick()
    Keys.onEnterPressed: pick()
    Keys.onUpPressed: index = Math.max(0, index - 1)
    Keys.onDownPressed: index = Math.min(choices.length - 1, index + 1)
    onIndexChanged: list.positionViewAtIndex(index, ListView.Contain)

    MouseArea { anchors.fill: parent; onClicked: picker.close() }

    Rectangle {
        anchors.centerIn: parent
        width: 460
        // Taller lists scroll inside the panel instead of running off the window.
        height: Math.min(column.implicitHeight + 40, picker.height - 80)
        color: theme.surface
        border.color: theme.muted
        radius: theme.radius
        MouseArea { anchors.fill: parent }

        ColumnLayout {
            id: column
            anchors.fill: parent
            anchors.margins: 20
            spacing: 12

            Text {
                Layout.fillWidth: true
                text: picker.mode === "merge"
                      ? qsTr("Merge %1 into").arg(picker.project ? picker.project.name : "")
                      : qsTr("Split out of %1").arg(picker.project ? picker.project.name : "")
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 15
                font.bold: true
                elide: Text.ElideRight
            }
            Text {
                Layout.fillWidth: true
                text: picker.mode === "merge"
                      ? qsTr("Its usage, history and budget count under the project you pick. Ctrl+Z undoes it.")
                      : qsTr("It goes back to being its own project, with its own history and budget.")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                Layout.preferredHeight: contentHeight
                clip: true
                model: picker.choices
                currentIndex: picker.index
                boundsBehavior: Flickable.StopAtBounds
                delegate: Rectangle {
                    required property var modelData
                    required property int index
                    width: list.width
                    height: 34
                    radius: 4
                    color: index === picker.index ? theme.selection : "transparent"
                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: 10
                        anchors.rightMargin: 10
                        spacing: 12
                        Text {
                            text: modelData.name
                            color: theme.foreground
                            font.family: theme.fontFamily
                            font.pixelSize: 12
                        }
                        Text {
                            Layout.fillWidth: true
                            text: modelData.path
                            color: theme.dim
                            font.family: theme.fontFamily
                            font.pixelSize: 11
                            elide: Text.ElideMiddle
                            horizontalAlignment: Text.AlignRight
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: { picker.index = index; picker.pick() }
                    }
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    font.family: theme.fontFamily
                    onClicked: picker.close()
                }
            }
        }
    }
}
