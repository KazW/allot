import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Sets one project's display name. Enter saves, Esc cancels; an empty name
// goes back to the folder's.
Rectangle {
    id: editor
    property var project: null
    signal done()

    visible: project !== null
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    function open(p) {
        project = p
        field.text = p.renamed ? p.name : ""
        field.forceActiveFocus()
        field.selectAll()
    }
    // Hiding doesn't release keyboard focus: the hidden field would keep
    // eating the window's shortcuts, so hand focus back to the window.
    function close() {
        field.focus = false
        if (Window.window)
            Window.window.contentItem.forceActiveFocus()
        project = null
        done()
    }
    function save() {
        backend.rename(project.path, field.text.trim())
        close()
    }

    MouseArea { anchors.fill: parent; onClicked: editor.close() }

    Rectangle {
        anchors.centerIn: parent
        width: 420
        height: column.implicitHeight + 40
        color: theme.surface
        border.color: theme.muted
        radius: theme.radius
        Material.roundedScale: theme.radius
        MouseArea { anchors.fill: parent }

        ColumnLayout {
            id: column
            anchors.fill: parent
            anchors.margins: 20
            spacing: 12

            Text {
                text: qsTr("Name for %1").arg(editor.project ? editor.project.path : "")
                Layout.fillWidth: true
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 15
                font.bold: true
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("Shown everywhere instead of the folder's name. Leave it empty to use the folder's name again. The budget and history stay as they are.")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            TextField {
                id: field
                Layout.fillWidth: true
                placeholderText: qsTr("Project name")
                font.family: theme.fontFamily
                Keys.onReturnPressed: editor.save()
                Keys.onEnterPressed: editor.save()
                Keys.onEscapePressed: editor.close()
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    font.family: theme.fontFamily
                    onClicked: editor.close()
                }
                Button {
                    text: qsTr("Save")
                    highlighted: true
                    font.family: theme.fontFamily
                    Material.foreground: theme.accentForeground
                    onClicked: editor.save()
                }
            }
        }
    }
}
