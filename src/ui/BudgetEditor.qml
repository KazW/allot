import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Edits one project's budget: a share of the plan's weekly and 5-hour
// limits. Enter saves, Esc cancels; an empty field means no budget there.
Rectangle {
    id: editor
    property var project: null
    signal done()

    visible: project !== null
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    function open(p) {
        project = p
        weekly.text = p.weekly.budget === null || p.weekly.budget === undefined ? "" : String(p.weekly.budget)
        session.text = p.session.budget === null || p.session.budget === undefined ? "" : String(p.session.budget)
        fable.text = p.fable.budget === null || p.fable.budget === undefined ? "" : String(p.fable.budget)
        weekly.forceActiveFocus()
        weekly.selectAll()
    }
    // Hiding doesn't release keyboard focus: a hidden field would keep
    // eating the window's shortcuts, so hand focus back to the window.
    function close() {
        for (const field of [weekly, session, fable])
            field.focus = false
        if (Window.window)
            Window.window.contentItem.forceActiveFocus()
        project = null
        done()
    }
    function parse(text) {
        const v = Number(String(text).replace(",", "."))
        return text.trim() === "" ? -1 : v
    }
    readonly property bool valid: {
        for (const field of [weekly, session, fable]) {
            const v = parse(field.text)
            if (!(v === -1 || (v > 0 && v <= 100)))
                return false
        }
        return true
    }
    function save() {
        if (!valid)
            return
        backend.setBudget(project.path, parse(weekly.text), parse(session.text), parse(fable.text))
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
                text: qsTr("Budget for %1").arg(editor.project ? editor.project.name : "")
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 15
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("A share of your Claude plan, in percent. New prompts in this project are blocked once it's used up.")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            TextField {
                id: weekly
                Layout.fillWidth: true
                placeholderText: qsTr("Weekly limit (%)")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                font.family: theme.fontFamily
                Keys.onReturnPressed: editor.save()
                Keys.onEnterPressed: editor.save()
                Keys.onEscapePressed: editor.close()
                KeyNavigation.tab: session
            }
            TextField {
                id: session
                Layout.fillWidth: true
                placeholderText: qsTr("5-hour session limit (%)")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                font.family: theme.fontFamily
                Keys.onReturnPressed: editor.save()
                Keys.onEnterPressed: editor.save()
                Keys.onEscapePressed: editor.close()
                KeyNavigation.tab: fable
            }
            TextField {
                id: fable
                Layout.fillWidth: true
                placeholderText: qsTr("Fable weekly allowance (%)")
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                font.family: theme.fontFamily
                Keys.onReturnPressed: editor.save()
                Keys.onEnterPressed: editor.save()
                Keys.onEscapePressed: editor.close()
                KeyNavigation.tab: weekly
            }
            Text {
                visible: !editor.valid
                text: qsTr("Each budget is a percentage above 0 and at most 100.")
                color: theme.danger
                font.family: theme.fontFamily
                font.pixelSize: 11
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
                    enabled: editor.valid
                    highlighted: true
                    font.family: theme.fontFamily
                    Material.foreground: theme.accentForeground
                    onClicked: editor.save()
                }
            }
        }
    }
}
