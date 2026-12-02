import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Dialogs
import QtQuick.Layouts

// Adds a project that has no usage yet, so it can be budgeted before it
// starts: a folder typed (or picked with Ctrl+O, through the desktop's folder
// picker), which then opens the budget editor. Enter continues, Esc cancels.
Rectangle {
    id: adder
    property bool shown: false
    // The folder was accepted: its project path.
    signal chosen(string path)
    // "budget": the folder is budgeted next; "reserve": it is marked as a reserve user.
    property string purpose: "budget"
    signal done()

    visible: shown
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    function open(forWhat) {
        purpose = forWhat || "budget"
        shown = true
        field.text = ""
        field.forceActiveFocus()
    }
    // Hiding doesn't release keyboard focus: hand it back to the window.
    function close() {
        field.focus = false
        if (Window.window)
            Window.window.contentItem.forceActiveFocus()
        shown = false
        done()
    }
    function accept() {
        const path = backend.projectFolder(field.text)
        if (path === "")
            return
        close()
        chosen(path)
    }

    FolderDialog {
        id: picker
        title: qsTr("Pick the project's folder")
        onAccepted: {
            field.text = backend.projectFolder(selectedFolder.toString())
            field.forceActiveFocus()
            field.cursorPosition = field.text.length
        }
    }

    Keys.onEscapePressed: close()
    MouseArea { anchors.fill: parent; onClicked: adder.close() }

    Rectangle {
        anchors.centerIn: parent
        width: 520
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
                text: adder.purpose === "reserve" ? qsTr("Add a reserve user") : qsTr("Add a project")
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 15
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: adder.purpose === "reserve" ? qsTr("A folder that may keep working once the plan reaches its reserve, e.g. one for system work.")
                      : qsTr("Give a folder a budget before any work starts in it. It shows in the list at 0% until it has usage.")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                TextField {
                    id: field
                    Layout.fillWidth: true
                    placeholderText: qsTr("Folder, e.g. ~/Work/app")
                    font.family: theme.fontFamily
                    Keys.onReturnPressed: adder.accept()
                    Keys.onEnterPressed: adder.accept()
                    Keys.onEscapePressed: adder.close()
                    Keys.onPressed: event => {
                        if (event.key === Qt.Key_O && (event.modifiers & Qt.ControlModifier)) {
                            picker.open()
                            event.accepted = true
                        }
                    }
                }
                Button {
                    text: qsTr("Browse…")
                    flat: true
                    font.family: theme.fontFamily
                    onClicked: picker.open()
                }
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                spacing: 8
                Button {
                    text: qsTr("Cancel")
                    flat: true
                    font.family: theme.fontFamily
                    onClicked: adder.close()
                }
                Button {
                    text: adder.purpose === "reserve" ? qsTr("Add") : qsTr("Next")
                    enabled: field.text.trim() !== ""
                    highlighted: true
                    font.family: theme.fontFamily
                    Material.foreground: theme.accentForeground
                    onClicked: adder.accept()
                }
            }
        }
    }
}
