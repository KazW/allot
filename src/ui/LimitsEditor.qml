import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The plan-wide rules: the default budget (what every project without a
// budget of its own gets), the reserve (the part of each window held back for
// reserve users), and who the reserve users are. Enter saves, Esc cancels; an
// empty field follows the primary window's, or is off when that is empty too.
Rectangle {
    id: editor
    property bool shown: false
    signal done()
    // Asks the window to pick a folder to mark as a reserve user.
    signal addReserveUser()

    // The windows the provider declares, taken when the editor opens: a
    // report refresh while someone types replaces backend.windows, and fields
    // built from that would be rebuilt empty.
    property var windowList: []
    property string defaultPrimaryText: ""
    property string reservePrimaryText: ""

    visible: shown
    anchors.fill: parent
    color: Qt.rgba(0, 0, 0, 0.55)

    function defaultField(i) { const row = defaultFields.itemAt(i); return row ? row.children[1] : null }
    function reserveField(i) { const row = reserveFields.itemAt(i); return row ? row.children[1] : null }
    function text(value) { return value === undefined || value === null ? "" : String(value) }
    function open() {
        windowList = backend.windows.map(w => ({ id: w.id, budgetName: w.budgetName, label: w.label, primary: w.primary }))
        shown = true
        for (let i = 0; i < windowList.length; ++i) {
            defaultField(i).text = text(backend.limits.default[windowList[i].id])
            reserveField(i).text = text(backend.limits.reserve[windowList[i].id])
        }
        const primary = windowList.findIndex(w => w.primary)
        defaultPrimaryText = primary >= 0 ? defaultField(primary).text : ""
        reservePrimaryText = primary >= 0 ? reserveField(primary).text : ""
        defaultField(0).forceActiveFocus()
        defaultField(0).selectAll()
    }
    // Hiding doesn't release keyboard focus: a hidden field would keep
    // eating the window's shortcuts, so hand focus back to the window.
    function close() {
        for (let i = 0; i < windowList.length; ++i) {
            defaultField(i).focus = false
            reserveField(i).focus = false
        }
        if (Window.window)
            Window.window.contentItem.forceActiveFocus()
        shown = false
        done()
    }
    function parse(value) {
        const v = Number(String(value).replace(",", "."))
        return value.trim() === "" ? -1 : v
    }
    function followHint(primaryText, limit) {
        const v = parse(primaryText)
        return v > 0 && v < limit
    }
    readonly property bool valid: {
        for (let i = 0; i < Math.min(defaultFields.count, reserveFields.count); ++i) {
            const d = parse(defaultField(i).text)
            const r = parse(reserveField(i).text)
            if (!(d === -1 || (d > 0 && d <= 100)) || !(r === -1 || (r > 0 && r < 100)))
                return false
        }
        return true
    }
    function save() {
        if (!valid)
            return
        const defaults = {}
        const reserves = {}
        for (let i = 0; i < windowList.length; ++i) {
            defaults[windowList[i].id] = parse(defaultField(i).text)
            reserves[windowList[i].id] = parse(reserveField(i).text)
        }
        if (backend.setLimits(defaults, reserves))
            close()
    }

    Keys.onEscapePressed: close()
    MouseArea { anchors.fill: parent; onClicked: editor.close() }

    Rectangle {
        anchors.centerIn: parent
        width: 720
        height: Math.min(column.implicitHeight + 40, editor.height - 40)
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
                text: qsTr("Default budget and reserve")
                color: theme.foreground
                font.family: theme.fontFamily
                font.pixelSize: 15
                font.bold: true
            }
            Text {
                Layout.fillWidth: true
                text: qsTr("The default budget caps every project that has none of its own, a new folder from its first prompt. The reserve is held back from every project: once the plan reaches 100% minus it, only reserve users can go on. An empty secondary field follows the primary window. An empty primary field turns the rule off.")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                wrapMode: Text.WordWrap
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: 20
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: 8
                    Text {
                        text: qsTr("DEFAULT BUDGET")
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        font.letterSpacing: 1.5
                    }
                    Repeater {
                        id: defaultFields
                        model: editor.windowList
                        delegate: RowLayout {
                            required property var modelData
                            required property int index
                            property alias field: input
                            Layout.fillWidth: true
                            spacing: 10
                            Text {
                                Layout.preferredWidth: 64
                                text: qsTr(modelData.label)
                                color: theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            TextField {
                                id: input
                                Layout.fillWidth: true
                                placeholderText: !modelData.primary && editor.followHint(editor.defaultPrimaryText, 101)
                                                 ? qsTr("%1% · follows %2").arg(editor.parse(editor.defaultPrimaryText)).arg(qsTr(editor.windowList.find(w => w.primary).label))
                                                 : qsTr("%1 (%)").arg(qsTr(modelData.budgetName))
                                onTextChanged: if (modelData.primary) editor.defaultPrimaryText = text
                                inputMethodHints: Qt.ImhFormattedNumbersOnly
                                font.family: theme.fontFamily
                                Keys.onReturnPressed: editor.save()
                                Keys.onEnterPressed: editor.save()
                                Keys.onEscapePressed: editor.close()
                            }
                        }
                    }
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                    spacing: 8
                    Text {
                        text: qsTr("RESERVE")
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        font.letterSpacing: 1.5
                    }
                    Repeater {
                        id: reserveFields
                        model: editor.windowList
                        delegate: RowLayout {
                            required property var modelData
                            required property int index
                            property alias field: reserveInput
                            Layout.fillWidth: true
                            spacing: 10
                            Text {
                                Layout.preferredWidth: 64
                                text: qsTr(modelData.label)
                                color: theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                            TextField {
                                id: reserveInput
                                Layout.fillWidth: true
                                placeholderText: !modelData.primary && editor.followHint(editor.reservePrimaryText, 100)
                                                 ? qsTr("%1% · follows %2").arg(editor.parse(editor.reservePrimaryText)).arg(qsTr(editor.windowList.find(w => w.primary).label))
                                                 : qsTr("%1 held back (%)").arg(qsTr(modelData.budgetName))
                                onTextChanged: if (modelData.primary) editor.reservePrimaryText = text
                                inputMethodHints: Qt.ImhFormattedNumbersOnly
                                font.family: theme.fontFamily
                                Keys.onReturnPressed: editor.save()
                                Keys.onEnterPressed: editor.save()
                                Keys.onEscapePressed: editor.close()
                            }
                        }
                    }
                }
            }
            Text {
                visible: !editor.valid
                text: qsTr("A budget is above 0 and at most 100; a reserve above 0 and below 100.")
                color: theme.danger
                font.family: theme.fontFamily
                font.pixelSize: 11
            }
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: qsTr("RESERVE USERS")
                    color: theme.dim
                    font.family: theme.fontFamily
                    font.pixelSize: 11
                    font.letterSpacing: 1.5
                }
                Button {
                    text: qsTr("Add…")
                    flat: true
                    font.family: theme.fontFamily
                    onClicked: editor.addReserveUser()
                }
            }
            Text {
                visible: backend.limits.reserveUsers.length === 0
                Layout.fillWidth: true
                text: qsTr("None. Press Add… (or select a project and press E) to let one use the reserve.")
                color: theme.soft
                font.family: theme.fontFamily
                font.pixelSize: 12
                wrapMode: Text.WordWrap
            }
            ListView {
                id: users
                visible: backend.limits.reserveUsers.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(contentHeight, 96)
                clip: true
                model: backend.limits.reserveUsers
                boundsBehavior: Flickable.StopAtBounds
                delegate: RowLayout {
                    required property string modelData
                    width: users.width
                    height: 32
                    spacing: 12
                    Text {
                        Layout.fillWidth: true
                        text: modelData
                        color: theme.foreground
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                        elide: Text.ElideMiddle
                    }
                    Button {
                        text: qsTr("Remove")
                        flat: true
                        font.family: theme.fontFamily
                        onClicked: backend.setReserveUser(modelData, false)
                    }
                }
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
