import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts
import QtCore
import "Model.js" as Model

ApplicationWindow {
    id: win
    width: 1000
    height: 700
    minimumWidth: 760
    minimumHeight: 480
    visible: true
    title: "allot"
    color: theme.background
    font.family: theme.fontFamily

    Material.theme: theme.dark ? Material.Dark : Material.Light
    Material.accent: theme.accent
    Material.background: theme.surface
    Material.foreground: theme.foreground
    Material.roundedScale: theme.radius

    property bool helpVisible: false
    property int selected: 0
    property string toast: ""
    readonly property bool editing: editor.visible || nameEditor.visible || picker.visible
    readonly property bool overlay: helpVisible || editing
    // "donut" or "bars"; V switches, and the choice is remembered.
    property string view: "donut"
    Settings {
        location: StandardPaths.writableLocation(StandardPaths.AppConfigLocation) + "/allot.conf"
        property alias view: win.view
    }
    // Settings saved before the donut name the view "pie".
    Component.onCompleted: if (view === "pie") view = "donut"
    // The windows the provider declares that are worth showing: the primary
    // one, and the others once there is something to show (see WindowState::shown).
    readonly property var listedWindows: backend.windows.filter(w => w.listed)
    readonly property var windowKeys: listedWindows.map(w => w.id)
    property int windowIndex: 0
    readonly property string windowKey: windowKeys[Math.min(windowIndex, windowKeys.length - 1)] || ""
    readonly property var primaryWindow: backend.windows.find(w => w.primary) || ({})
    // The report as the donut wants it: each window under its id, and the projects.
    readonly property var planReport: {
        const report = { projects: backend.projects }
        for (const w of backend.windows)
            report[w.id] = w
        return report
    }
    readonly property var donut: Model.slices(planReport, windowKey)
    // Bars share one scale per window (see scaleFor).
    readonly property var scales: {
        const result = {}
        for (const w of backend.windows)
            result[w.id] = scaleFor(w.id)
        return result
    }
    readonly property var segmentColors: Model.palette(theme.colors)
    property int donutSelected: 0
    property int donutHover: -1
    readonly property int donutFocus: donutHover >= 0 ? donutHover : (donutSelected < donut.slices.length ? donutSelected : -1)
    readonly property var donutSlice: donutFocus >= 0 ? donut.slices[donutFocus] : null

    readonly property var current: {
        if (view === "donut") {
            const slice = donut.slices[donutSelected]
            if (!slice || slice.kind !== "project") return null
            return backend.projects.find(p => p.path === slice.path) || null
        }
        return backend.projects.length > 0 ? backend.projects[Math.min(selected, backend.projects.length - 1)] : null
    }

    readonly property string currentPath: current ? current.path : ""

    function sliceColor(index) {
        const slice = donut.slices[index]
        if (!slice) return theme.muted
        if (slice.kind === "left") return theme.selection
        if (slice.kind === "elsewhere") return theme.muted
        if (slice.kind === "other") return theme.dim
        const colors = segmentColors.length > 0 ? segmentColors : [theme.accent]
        return colors[index % colors.length]
    }
    function sliceName(slice) {
        if (!slice) return ""
        if (slice.kind === "project") return slice.name
        if (slice.kind === "other") return qsTr("Other projects")
        if (slice.kind === "elsewhere") return qsTr("Elsewhere")
        return qsTr("Left")
    }
    function windowName(key) {
        const w = backend.windows.find(x => x.id === key)
        return w ? qsTr(w.label) : key
    }
    function stepSlice(step) {
        if (donut.slices.length > 0)
            donutSelected = Math.max(0, Math.min(donut.slices.length - 1, donutSelected + step))
    }

    function pct(v, digits) {
        return v === null || v === undefined ? "–" : Number(v).toLocaleString(Qt.locale(), 'f', digits === undefined ? 1 : digits) + "%"
    }
    function when(iso) {
        void translator.language  // Re-render on a language switch.
        if (!iso)
            return "–"
        return new Date(iso).toLocaleString(Qt.locale(), "ddd HH:mm")
    }
    // Bars share one scale per window, so a project using 5% of the plan
    // still reads, and the busiest one or the largest budget fills the width.
    function scaleFor(key) {
        let top = 5
        for (const p of backend.projects) {
            if (p[key].percent !== null && p[key].percent !== undefined) top = Math.max(top, p[key].percent)
            if (p[key].budget !== null && p[key].budget !== undefined) top = Math.max(top, p[key].budget)
        }
        return Math.min(100, top * 1.15)
    }
    function move(step) {
        if (view === "donut")
            stepSlice(step)
        else if (backend.projects.length > 0)
            selected = Math.max(0, Math.min(backend.projects.length - 1, selected + step))
    }
    // Every other project, for the merge picker.
    function pickMergeTarget() {
        picker.openMerge(current, backend.projects.filter(p => p.path !== current.path)
                                                  .map(p => ({ path: p.path, name: p.name })))
        if (!picker.visible)
            flash(qsTr("There is no other project to merge into."))
    }
    function pickSplit() {
        picker.openSplit(current, (current.merged || []).map(path => ({ path: path, name: path.split("/").pop() })))
        if (!picker.visible)
            flash(qsTr("Nothing is merged into this project."))
    }
    function budgetText(v) { return v === null || v === undefined ? "–" : win.pct(v, v % 1 ? 1 : 0) }
    function flash(text) { toast = text; toastTimer.restart() }

    Connections {
        target: backend
        function onMessage(text) { win.flash(text) }
    }
    Timer { id: toastTimer; interval: 4000; onTriggered: win.toast = "" }

    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; enabled: !win.editing; onActivated: Qt.quit() }
    Shortcut { sequence: "Esc"; context: Qt.ApplicationShortcut; enabled: win.helpVisible; onActivated: win.helpVisible = false }
    Shortcut { sequences: ["Space", "Return", "Enter"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.current !== null; onActivated: editor.open(win.current) }
    Shortcut { sequence: "N"; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.current !== null; onActivated: nameEditor.open(win.current) }
    Shortcut { sequence: "M"; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.current !== null; onActivated: win.pickMergeTarget() }
    Shortcut { sequence: "U"; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.current !== null; onActivated: win.pickSplit() }
    Shortcut { sequences: ["Up", "K"]; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.move(-1) }
    Shortcut { sequences: ["Down", "J"]; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.move(1) }
    Shortcut { sequences: ["Delete", "Backspace"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.current !== null; onActivated: backend.clearBudget(win.current.path) }
    Shortcut { sequences: [StandardKey.Undo]; context: Qt.ApplicationShortcut; enabled: !win.editing; onActivated: backend.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Shift+Z"]; context: Qt.ApplicationShortcut; enabled: !win.editing; onActivated: backend.redo() }
    Shortcut { sequence: "Tab"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: backend.nextAccount() }
    Shortcut { sequence: "V"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.view = win.view === "donut" ? "bars" : "donut" }
    Shortcut { sequences: ["Left", "H"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.view === "donut"
               onActivated: { win.windowIndex = (win.windowIndex + win.windowKeys.length - 1) % win.windowKeys.length; win.donutSelected = 0 } }
    Shortcut { sequences: ["Right", "L"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.view === "donut"
               onActivated: { win.windowIndex = (win.windowIndex + 1) % win.windowKeys.length; win.donutSelected = 0 } }
    Shortcut { sequence: "R"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: backend.refresh() }
    Shortcut { sequence: "C"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: backend.connectAgent() }

    // Right-to-left languages mirror the window; the Translator sets the
    // application's layout direction.
    Item {
        anchors.fill: parent
        // qmllint disable missing-property
        // QtQuick adds layoutDirection to Qt.application; qmllint only knows the QtQml type.
        LayoutMirroring.enabled: Qt.application.layoutDirection === Qt.RightToLeft
        // qmllint enable missing-property
        LayoutMirroring.childrenInherit: true

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 22
            spacing: 14

            // ── Header ───────────────────────────────────────────────
            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: "allot"
                    color: theme.accent
                    font.family: theme.fontFamily
                    font.pixelSize: 20
                    font.bold: true
                }
                Text {
                    Layout.leftMargin: 10
                    Layout.fillWidth: true
                    text: qsTr("each project's share of your %1").arg(backend.provider.planName)
                    color: theme.dim
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                }
                // Each account is its own plan; Tab moves between them.
                    Repeater {
                        model: backend.accounts.length > 1 ? backend.accounts : []
                        delegate: Rectangle {
                            required property var modelData
                            readonly property bool current: modelData.id === backend.account
                            implicitWidth: accountLabel.implicitWidth + 16
                            implicitHeight: accountLabel.implicitHeight + 8
                            radius: Math.min(4, theme.radius)
                            color: current ? theme.selection : "transparent"
                            border.color: current ? theme.accent : theme.muted
                            Text {
                                id: accountLabel
                                anchors.centerIn: parent
                                text: modelData.label + (modelData.plan ? " · " + modelData.plan : "") + (modelData.active ? " •" : "")
                                color: parent.current ? theme.foreground : theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                            }
                            TapHandler { onTapped: backend.account = modelData.id }
                        }
                    }
                Text {
                    visible: backend.busy && !backend.loaded
                    text: qsTr("reading transcripts %1").arg(win.pct(backend.progress * 100, 0))
                    color: theme.soft
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                }
                Text {
                    text: qsTr("? help")
                    color: theme.dim
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                }
            }

            // ── Problems ─────────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                visible: backend.problem !== "" || !backend.integration.connected
                implicitHeight: notice.implicitHeight + 16
                color: "transparent"
                border.color: backend.problem !== "" ? theme.danger : theme.warning
                radius: Math.min(4, theme.radius)
                Text {
                    id: notice
                    anchors.fill: parent
                    anchors.margins: 8
                    anchors.leftMargin: 12
                    wrapMode: Text.WordWrap
                    color: backend.problem !== "" ? theme.danger : theme.warning
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                    text: backend.problem !== "" ? backend.problem
                        : backend.integration.otherStatusLine
                          ? qsTr("%1 has another status line, so allot can't read the plan's usage. Run `allot %2 setup --replace-statusline` to swap it.")
                                .arg(backend.provider.name).arg(backend.provider.id)
                          : qsTr("%1 isn't connected: no plan readings, no budget hook, no MCP server. Press C to connect.")
                                .arg(backend.provider.name)
                }
            }

            // ── Plan ─────────────────────────────────────────────────
            Text {
                text: qsTr("PLAN")
                color: theme.dim
                font.family: theme.fontFamily
                font.pixelSize: 11
                font.letterSpacing: 1.5
            }
            GridLayout {
                Layout.fillWidth: true
                columns: 4
                columnSpacing: 18
                rowSpacing: 10
                Repeater {
                    model: win.listedWindows.map(w => [qsTr(w.label), w])
                    delegate: Item {
                        required property var modelData
                        Layout.columnSpan: 4
                        Layout.fillWidth: true
                        implicitHeight: planRow.implicitHeight
                        readonly property var w: modelData[1]
                        RowLayout {
                            id: planRow
                            anchors.left: parent.left
                            anchors.right: parent.right
                            spacing: 18
                            Text {
                                Layout.preferredWidth: 80
                                text: modelData[0]
                                color: theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                            }
                            Meter {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 8
                                value: w.percent === null || w.percent === undefined ? -1 : w.percent
                            }
                            Text {
                                Layout.preferredWidth: 64
                                horizontalAlignment: Text.AlignRight
                                text: win.pct(w.percent)
                                color: theme.foreground
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                Layout.preferredWidth: 180
                                text: qsTr("resets %1").arg(win.when(w.resetsAt))
                                color: theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                            }
                            Text {
                                Layout.preferredWidth: 240
                                elide: Text.ElideRight
                                color: theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                                text: !w.known ? qsTr("no readings yet")
                                    : w.calibration && w.calibration.calibrated
                                      ? qsTr("calibrated · %1 steps · ±%2 pts")
                                            .arg(w.calibration.steps).arg(Number(w.calibration.error).toLocaleString(Qt.locale(), 'f', 1))
                                      : qsTr("calibrating · %1 of %2 steps").arg(w.calibration ? w.calibration.steps : 0).arg(6)
                            }
                        }
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.muted }

            // ── Donut ──────────────────────────────────────────────────
            RowLayout {
                visible: win.view === "donut"
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 32

                ColumnLayout {
                    Layout.fillHeight: true
                    Layout.fillWidth: false
                    Layout.preferredWidth: Math.min(440, Math.max(220, height - 70))
                    Layout.maximumWidth: Layout.preferredWidth
                    spacing: 10

                    // The plan windows, one at a time; ←/→ or a click switches.
                    RowLayout {
                        Layout.alignment: Qt.AlignHCenter
                        spacing: 18
                        Repeater {
                            model: win.windowKeys
                            delegate: Text {
                                required property string modelData
                                required property int index
                                text: win.windowName(modelData).toUpperCase()
                                color: modelData === win.windowKey ? theme.foreground : theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                                font.letterSpacing: 1.5
                                font.bold: modelData === win.windowKey
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: { win.windowIndex = index; win.donutSelected = 0 }
                                }
                            }
                        }
                    }

                    DonutChart {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        slices: win.donut.slices
                        known: win.donut.known
                        focused: win.donutFocus
                        // The selection is always there, so it is pulled out
                        // without fading the rest; pointing at one fades them.
                        dimOthers: win.donutHover >= 0
                        colorFor: win.sliceColor
                        paletteRevision: win.segmentColors.length + (theme.dark ? 100 : 0) + theme.background.length
                        over: theme.danger
                        empty: theme.sunken
                        fontFamily: theme.fontFamily
                        centerColor: win.donutHover >= 0 && win.donutSlice && win.donutSlice.state === "over" ? theme.danger : theme.foreground
                        labelColor: theme.dim
                        centerText: win.donutSlice ? (win.donutSlice.kind === "left" ? "" : "~") + win.pct(win.donutSlice.percent) : win.pct(win.donut.used)
                        centerLabel: win.donutSlice ? win.sliceName(win.donutSlice) : qsTr("used")
                        onHoveredSlice: index => win.donutHover = index
                        onClickedSlice: index => win.donutSelected = index
                    }

                    // What the pointer or cursor is on, or the whole window.
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        font.family: theme.fontFamily
                        font.pixelSize: 14
                        font.bold: true
                        color: win.donutHover >= 0 && win.donutSlice && win.donutSlice.state === "over" ? theme.danger : theme.foreground
                        text: !win.donut.known ? qsTr("no readings yet")
                              : win.donutHover >= 0 && win.donutSlice ? win.sliceName(win.donutSlice)
                              : qsTr("%1 used").arg(win.pct(win.donut.used))
                    }
                    Text {
                        Layout.fillWidth: true
                        horizontalAlignment: Text.AlignHCenter
                        elide: Text.ElideRight
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                        color: theme.dim
                        text: {
                            if (!win.donut.known) return ""
                            const slice = win.donutHover >= 0 ? win.donutSlice : null
                            if (slice) {
                                let line = (slice.kind === "left" ? "" : "~") + win.pct(slice.percent)
                                if (slice.kind === "other") line += " · " + qsTr("%n projects", "", slice.count)
                                if (slice.budget !== null) line += " / " + win.budgetText(slice.budget)
                                return line
                            }
                            return qsTr("%1 left").arg(win.pct(100 - win.donut.used)) + " · "
                                   + qsTr("resets %1").arg(win.when(win.windowKey === "" ? 0 : (backend.windows.find(w => w.id === win.windowKey) || {}).resetsAt))
                        }
                    }
                }

                // Every segment, in the donut's order, with its color.
                ListView {
                    id: legend
                    Layout.fillWidth: true
                    Layout.minimumWidth: 280
                    Layout.fillHeight: true
                    clip: true
                    spacing: 2
                    model: win.donut.slices
                    currentIndex: win.donutSelected
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        required property var modelData
                        required property int index
                        width: legend.width
                        height: 34
                        radius: Math.min(4, theme.radius)
                        color: index === win.donutSelected ? theme.selection
                               : index === win.donutHover ? Qt.rgba(1, 1, 1, 0.03) : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Rectangle {
                                Layout.preferredWidth: 12
                                Layout.preferredHeight: 12
                                radius: Math.min(2, theme.radius)
                                color: win.sliceColor(index)
                                border.width: modelData.kind === "left" ? 1 : 0
                                border.color: theme.muted
                            }
                            Text {
                                Layout.fillWidth: true
                                text: win.sliceName(modelData)
                                elide: Text.ElideRight
                                color: modelData.kind === "project" ? theme.foreground : theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.italic: modelData.kind !== "project"
                            }
                            Text {
                                text: (modelData.kind === "left" ? "" : "~") + win.pct(modelData.percent)
                                color: modelData.state === "over" ? theme.danger
                                       : modelData.state === "near" ? theme.warning : theme.foreground
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                Layout.preferredWidth: 70
                                horizontalAlignment: Text.AlignRight
                                text: modelData.budget !== null ? "/ " + win.budgetText(modelData.budget) : ""
                                color: theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 12
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            hoverEnabled: true
                            onEntered: win.donutHover = index
                            onExited: if (win.donutHover === index) win.donutHover = -1
                            onClicked: win.donutSelected = index
                            onDoubleClicked: { win.donutSelected = index; if (win.current) editor.open(win.current) }
                        }
                    }
                }
            }

            // ── Bars ─────────────────────────────────────────────────
            ColumnLayout {
                visible: win.view === "bars"
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: 14

                // ── Projects ─────────────────────────────────────────────
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    Layout.rightMargin: 14
                    spacing: 18
                    Repeater {
                        model: [[qsTr("PROJECT"), 200, false]]
                               .concat(win.listedWindows.map(w => [qsTr(w.label).toLocaleUpperCase(), 160, true]))
                               .concat([[qsTr("TOKENS THIS WEEK"), 150, false]])
                        delegate: Text {
                            required property var modelData
                            required property int index
                            Layout.preferredWidth: modelData[1]
                            Layout.fillWidth: modelData[2]
                            horizontalAlignment: modelData[1] === 150 ? Text.AlignRight : Text.AlignLeft
                            text: modelData[0]
                            color: theme.dim
                            font.family: theme.fontFamily
                            font.pixelSize: 11
                            font.letterSpacing: 1.5
                        }
                    }
                }

                ListView {
                    id: list
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 2
                    model: backend.projects
                    currentIndex: win.selected
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Item {
                        required property var modelData
                        required property int index
                        width: list.width
                        height: row.implicitHeight
                        ProjectLine {
                            id: row
                            anchors.left: parent.left
                            anchors.right: parent.right
                            project: modelData
                            selected: index === win.selected
                            windows: win.listedWindows
                            scales: win.scales
                            primaryId: win.primaryWindow.id
                            onClicked: win.selected = index
                            onActivated: { win.selected = index; editor.open(modelData) }
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: backend.loaded && backend.projects.length === 0
                        text: qsTr("No %1 usage this week.").arg(backend.provider.name)
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 13
                    }
                }

                // ── Elsewhere ────────────────────────────────────────────
                RowLayout {
                    Layout.fillWidth: true
                    Layout.leftMargin: 14
                    visible: win.primaryWindow.calibration !== undefined && win.primaryWindow.calibration.calibrated
                    Text {
                        text: qsTr("elsewhere")
                        color: theme.soft
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                        font.italic: true
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("%1: other apps, other machines, anything allot has no record of here")
                                  .arg(win.listedWindows.map(w => "~" + win.pct(w.elsewhere) + " " + qsTr(w.label)).join(", "))
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        elide: Text.ElideRight
                    }
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: theme.muted }

            // ── Selected project ─────────────────────────────────────
            // A fixed height: the donut above never moves with the number of
            // models, and a project with more of them scrolls here. The donut
            // view keeps the space even when the selection is no project.
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 104
                Layout.minimumHeight: 104
                Layout.maximumHeight: 104
                visible: win.view === "donut" || win.current !== null
                spacing: 28
                ColumnLayout {
                    Layout.preferredWidth: 300
                    Layout.maximumWidth: 300
                    Layout.alignment: Qt.AlignTop
                    visible: win.current !== null
                    spacing: 4
                    // Nothing below may be wider than the column: the model
                    // table sits right of it.
                    Text {
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                        text: win.current ? win.current.name : ""
                        color: theme.foreground
                        font.family: theme.fontFamily
                        font.pixelSize: 14
                        font.bold: true
                    }
                    Text {
                        text: win.current
                              ? qsTr("budget  %1").arg(win.listedWindows.map(w => qsTr(w.label) + " " + win.budgetText(win.current[w.id].budget)
                                                               + (win.current[w.id].budgetFollows ? " (" + qsTr("follows %1").arg(win.windowName(win.current[w.id].budgetFollows)) + ")" : "")).join(" · "))
                              : ""
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: theme.soft
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                    }
                    Text {
                        visible: win.current !== null && (win.current.merged || []).length > 0
                        text: win.current ? qsTr("includes %1").arg((win.current.merged || []).map(p => p.split("/").pop()).join(", ")) : ""
                        color: theme.soft
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                    Text {
                        text: qsTr("space budget · n name · m merge · u split")
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: theme.dim
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                    }
                }
                Flickable {
                    id: modelsView
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: win.current !== null
                    clip: true
                    contentWidth: width
                    contentHeight: models.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    Connections {
                        target: win
                        function onCurrentPathChanged() { modelsView.contentY = 0 }
                    }
                    GridLayout {
                        id: models
                        width: modelsView.width - 12
                        columns: 5
                        columnSpacing: 18
                        rowSpacing: 3
                        Repeater {
                            model: [qsTr("model"), qsTr("output"), qsTr("input"), qsTr("cache write"), qsTr("cache read")]
                            delegate: Text {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: index === 0
                                horizontalAlignment: index === 0 ? Text.AlignLeft : Text.AlignRight
                                text: modelData
                                color: theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                            }
                        }
                        Repeater {
                            model: {
                                const rows = []
                                if (!win.current) return rows
                                const models = win.current.byModel
                                for (const name of Object.keys(models).sort()) {
                                    const t = models[name]
                                    rows.push(name, backend.tokens(t.output), backend.tokens(t.input),
                                              backend.tokens(t.cacheWrite5m + t.cacheWrite1h), backend.tokens(t.cacheRead))
                                }
                                return rows
                            }
                            delegate: Text {
                                required property var modelData
                                required property int index
                                Layout.fillWidth: index % 5 === 0
                                horizontalAlignment: index % 5 === 0 ? Text.AlignLeft : Text.AlignRight
                                text: modelData
                                color: index % 5 === 1 ? theme.foreground : theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 12
                            }
                        }
                    }
                }
            }

            // ── Footer ───────────────────────────────────────────────
            RowLayout {
                id: footer
                Layout.fillWidth: true
                Text {
                    id: hints
                    Layout.fillWidth: true
                    text: win.toast !== "" ? win.toast
                        : win.view === "donut"
                          ? qsTr("↑↓ segment   ←→ window   space budget   n name   m merge   v bars   ? help   q quit")
                          : qsTr("↑↓ select   space budget   n name   m merge   v donut   r refresh   ? help   q quit")
                    color: win.toast !== "" ? theme.accent : theme.dim
                    font.family: theme.fontFamily
                    font.pixelSize: 11
                    elide: Text.ElideRight
                }
                Text {
                    // The hints matter more: the note drops out when both
                    // can't fit, rather than cutting a hint short.
                    visible: hints.implicitWidth + implicitWidth + footer.spacing <= footer.width
                    text: qsTr("estimates: the plan's accounting isn't published")
                    color: theme.dim
                    font.family: theme.fontFamily
                    font.pixelSize: 11
                }
            }
        }

        HelpOverlay {
            visible: win.helpVisible
            onDismissed: win.helpVisible = false
        }
        BudgetEditor { id: editor }
        NameEditor { id: nameEditor }
        ProjectPicker { id: picker }
    }
}
