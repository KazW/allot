import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Edits one project's budget: a share of each of the plan's limit windows. Enter saves, Esc cancels; an empty field follows the primary window's share, or is no budget when that is empty too.
Rectangle {
    id: editor
    property var project: null
    signal done()

    // What the primary window's field holds, for the others' "follows" hint.
    property string primaryText: ""
    readonly property var primaryWindow: windowList.find(w => w.primary) || ({})
    readonly property real primaryShare: parse(primaryText)

    visible: project !== null
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    // One field per window the provider declares, in its order. The list is
    // taken when the editor opens and stays as it was: a report refresh while
    // someone types replaces backend.windows, and fields built from that
    // would be rebuilt empty (or end up beside the wrong window).
    property var windowList: []
    function field(i) { return fields.itemAt(i) }
    function open(p) {
        project = p
        windowList = backend.windows.map(w => ({ id: w.id, budgetName: w.budgetName, label: w.label, primary: w.primary }))
        for (let i = 0; i < fields.count; ++i) {
            // Only a share set here is typed in: one that follows the primary window's stays empty.
            const usage = p[windowList[i].id] || {}
            const explicit = usage.budget !== null && usage.budget !== undefined && usage.budgetSource === "explicit"
            field(i).text = explicit ? String(usage.budget) : ""
        }
        primaryText = ""
        for (let i = 0; i < fields.count; ++i)
            if (windowList[i].primary)
                primaryText = field(i).text
        field(0).forceActiveFocus()
        field(0).selectAll()
    }
    // Hiding doesn't release keyboard focus: a hidden field would keep
    // eating the window's shortcuts, so hand focus back to the window.
    function close() {
        for (let i = 0; i < fields.count; ++i)
            field(i).focus = false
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
        for (let i = 0; i < fields.count; ++i) {
            const v = parse(field(i).text)
            if (!(v === -1 || (v > 0 && v <= 100)))
                return false
        }
        return true
    }
    function save() {
        if (!valid)
            return
        const shares = {}
        for (let i = 0; i < fields.count; ++i)
            shares[windowList[i].id] = parse(field(i).text)
        backend.setBudget(project.path, shares)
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
                text: qsTr("A share of your %1, in percent. New prompts in this project are blocked once it's used up.").arg(backend.provider.planName)
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            Repeater {
                id: fields
                model: editor.windowList
                delegate: TextField {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    // An empty field follows the primary window's share, and says so.
                    placeholderText: !modelData.primary && editor.primaryShare > 0 && editor.primaryShare <= 100
                                     ? qsTr("%1% · follows %2").arg(editor.primaryShare).arg(qsTr(editor.primaryWindow.label))
                                     : qsTr("%1 (%)").arg(qsTr(modelData.budgetName))
                    onTextChanged: if (modelData.primary) editor.primaryText = text
                    inputMethodHints: Qt.ImhFormattedNumbersOnly
                    font.family: theme.fontFamily
                    Keys.onReturnPressed: editor.save()
                    Keys.onEnterPressed: editor.save()
                    Keys.onEscapePressed: editor.close()
                    KeyNavigation.tab: editor.field((index + 1) % fields.count)
                }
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
