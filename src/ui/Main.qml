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
    readonly property bool editing: editor.visible || nameEditor.visible || picker.visible || limits.visible || adder.visible
    readonly property bool overlay: helpVisible || editing
    // "donut" or "bars"; V switches, and the choice is remembered.
    property string view: "donut"
    // Whether "Other projects" shows the projects folded into it; remembered.
    property bool othersOpen: true
    Settings {
        location: StandardPaths.writableLocation(StandardPaths.AppConfigLocation) + "/allot.conf"
        property alias view: win.view
        property alias othersOpen: win.othersOpen
    }
    // Settings saved before the donut name the view "pie".
    Component.onCompleted: if (view === "pie") view = "donut"
    // The windows the provider declares that are worth showing: the primary
    // one, and the others once there is something to show (see WindowState::shown).
    readonly property var listedWindows: backend.windows.filter(w => w.listed)
    readonly property var windowKeys: listedWindows.map(w => w.id)
    property int windowIndex: 0
    readonly property string windowKey: windowKeys[Math.min(windowIndex, windowKeys.length - 1)] || ""
    // P: the next provider (Shift+P the previous); each has its own windows, so start from its first.
    function stepProvider(step) {
        backend.stepProvider(step)
        windowIndex = 0
        legendSelected = 0
        selected = 0
    }
    function stepProviderTo(id) {
        backend.selectProvider(id)
        windowIndex = 0
        legendSelected = 0
        selected = 0
    }
    readonly property var primaryWindow: backend.windows.find(w => w.primary) || ({})
    // The report as the donut wants it: each window under its id, and the projects.
    readonly property var planReport: {
        const report = { projects: backend.projects }
        for (const w of backend.windows)
            report[w.id] = w
        return report
    }
    // A week gone by is usage only: no budgets to edit, and when the plan
    // read nothing in it, the projects show their share of the week's tokens.
    // Also true while a past report is still on show after stepping forward, until the current one arrives.
    readonly property bool past: backend.week !== 0 || Object.keys(backend.weekInfo).length > 0
    // The fleet is the hub's: nothing of it is edited here.
    readonly property bool fleet: backend.scope === "fleet"
    readonly property bool readOnly: past || fleet
    readonly property bool byTokens: past && backend.weekInfo.known === false
    readonly property var donut: {
        const shown = Model.slices(planReport, windowKey)
        if (!byTokens)
            return shown
        return { known: shown.known, used: shown.used, slices: shown.slices.filter(s => s.kind !== "left") }
    }
    // The percent held back in the window on show, or -1: none set, or a past week.
    readonly property real donutReserve: {
        if (past || byTokens) return -1
        const w = backend.windows.find(x => x.id === windowKey)
        return w && w.reserve !== null && w.reserve !== undefined ? w.reserve : -1
    }
    // Bars share one scale per window (see scaleFor).
    readonly property var scales: {
        const result = {}
        for (const w of backend.windows)
            result[w.id] = scaleFor(w.id)
        return result
    }
    readonly property var segmentColors: Model.palette(theme.colors)
    // The legend's rows: each segment, and under an expanded "Other projects"
    // the projects folded into it (child is their index there, else -1).
    readonly property var legendRows: {
        const rows = []
        donut.slices.forEach((slice, i) => {
            rows.push({ slice: i, child: -1 })
            if (slice.kind === "other" && othersOpen)
                slice.members.forEach((m, j) => rows.push({ slice: i, child: j }))
        })
        return rows
    }
    property int legendSelected: 0
    // The selected row's identity, so a refresh that adds or drops projects
    // keeps the selection on the same entry instead of the same index.
    property string legendKey: ""
    function rowKey(row) {
        if (!row) return ""
        const slice = donut.slices[row.slice]
        if (!slice) return ""
        const entry = row.child >= 0 ? slice.members[row.child] : slice
        return windowKey + "|" + (row.child >= 0 ? "m:" : "") + (entry.kind === "project" ? entry.path : entry.kind)
    }
    onLegendSelectedChanged: legendKey = rowKey(legendRows[legendRow])
    onLegendRowsChanged: {
        const at = legendRows.findIndex(r => rowKey(r) === legendKey)
        if (at >= 0 && at !== legendSelected) legendSelected = at
        else if (at < 0) legendKey = rowKey(legendRows[legendRow])
    }
    readonly property int legendRow: Math.min(legendSelected, legendRows.length - 1)
    readonly property int donutSelected: legendRow >= 0 ? legendRows[legendRow].slice : 0
    // The selected project inside "Other projects", if one is selected.
    readonly property var selectedMember: {
        const row = legendRows[legendRow]
        return row && row.child >= 0 ? donut.slices[row.slice].members[row.child] : null
    }
    property int donutHover: -1
    readonly property int donutFocus: donutHover >= 0 ? donutHover : (donutSelected < donut.slices.length ? donutSelected : -1)
    readonly property var donutSlice: donutFocus >= 0 ? donut.slices[donutFocus] : null
    // What the center names: a selected folded project, unless the pointer is elsewhere.
    readonly property var centerSlice: donutHover < 0 && selectedMember ? selectedMember : donutSlice

    readonly property var current: {
        if (view === "donut") {
            const slice = selectedMember || donut.slices[donutSelected]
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
    // A click on a segment selects its legend row (the "Other projects" row for its segment).
    function selectSlice(index) {
        const row = legendRows.findIndex(r => r.slice === index && r.child < 0)
        if (row >= 0) legendSelected = row
    }
    function stepSlice(step) {
        if (legendRows.length > 0)
            legendSelected = Math.max(0, Math.min(legendRows.length - 1, legendRow + step))
    }
    // Whether the selection is the "Other projects" row, which folds and unfolds.
    readonly property bool onOthersRow: view === "donut" && legendRow >= 0 && !selectedMember
                                        && donut.slices[donutSelected].kind === "other"

    function pct(v, digits) {
        return v === null || v === undefined ? "–" : Number(v).toLocaleString(Qt.locale(), 'f', digits === undefined ? 1 : digits) + "%"
    }
    function day(iso) {
        void translator.language
        return iso ? new Date(iso).toLocaleString(Qt.locale(), "ddd MMM d, HH:mm") : "–"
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
    function toggleReserveUse() {
        const allowed = !win.current.reserveUser
        if (backend.setReserveUser(win.current.path, allowed))
            flash(allowed ? qsTr("%1 may now use the plan's reserve.").arg(win.current.name)
                          : qsTr("%1 can no longer use the plan's reserve.").arg(win.current.name))
    }
    // The windows with a reserve, as "weekly 10%".
    readonly property var reserved: backend.windows.filter(w => w.listed && w.reserve !== null && w.reserve !== undefined)
    readonly property string reserveState: reserved.some(w => w.reserveState === "reached") ? "reached"
                                           : reserved.some(w => w.reserveState === "near") ? "near" : "ok"
    function budgetText(v) { return v === null || v === undefined ? "–" : win.pct(v, v % 1 ? 1 : 0) }
    // Another scope has its own projects: the cursor starts over.
    function showScope(scope) { backend.scope = scope; legendSelected = 0; selected = 0 }
    function flash(text) { toast = text; toastTimer.restart() }

    Connections {
        target: backend
        function onMessage(text) { win.flash(text) }
    }
    Timer { id: toastTimer; interval: 4000; onTriggered: win.toast = "" }

    Shortcut { sequence: "?"; context: Qt.ApplicationShortcut; onActivated: win.helpVisible = !win.helpVisible }
    Shortcut { sequence: "Q"; context: Qt.ApplicationShortcut; enabled: !win.editing; onActivated: Qt.quit() }
    Shortcut { sequence: "Esc"; context: Qt.ApplicationShortcut; enabled: win.helpVisible; onActivated: win.helpVisible = false }
    Shortcut { sequences: ["Space", "Return", "Enter"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: editor.open(win.current) }
    Shortcut { sequences: ["Space", "Return", "Enter"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.onOthersRow; onActivated: win.othersOpen = !win.othersOpen }
    Shortcut { sequence: "N"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: nameEditor.open(win.current) }
    Shortcut { sequence: "A"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly; onActivated: adder.open() }
    Shortcut { sequence: "D"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly; onActivated: limits.open() }
    Shortcut { sequence: "E"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: win.toggleReserveUse() }
    Shortcut { sequence: "M"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: win.pickMergeTarget() }
    Shortcut { sequence: "U"; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: win.pickSplit() }
    Shortcut { sequences: ["Up", "K"]; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.move(-1) }
    Shortcut { sequences: ["Down", "J"]; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.move(1) }
    Shortcut { sequences: ["Delete", "Backspace"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && !win.readOnly && win.current !== null; onActivated: backend.clearBudget(win.current.path) }
    Shortcut { sequences: [StandardKey.Undo]; context: Qt.ApplicationShortcut; enabled: !win.editing && !win.readOnly; onActivated: backend.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Shift+Z"]; context: Qt.ApplicationShortcut; enabled: !win.editing && !win.readOnly; onActivated: backend.redo() }
    Shortcut { sequence: "Tab"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: backend.nextAccount() }
    Shortcut { sequence: "P"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.stepProvider(1) }
    Shortcut { sequence: "Shift+P"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.stepProvider(-1) }
    Shortcut { sequence: "V"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: win.view = win.view === "donut" ? "bars" : "donut" }
    Shortcut { sequences: ["Left", "H"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.view === "donut"
               onActivated: { win.windowIndex = (win.windowIndex + win.windowKeys.length - 1) % win.windowKeys.length; win.legendSelected = 0 } }
    Shortcut { sequences: ["Right", "L"]; context: Qt.ApplicationShortcut; enabled: !win.overlay && win.view === "donut"
               onActivated: { win.windowIndex = (win.windowIndex + 1) % win.windowKeys.length; win.legendSelected = 0 } }
    Shortcut { sequence: "F"; context: Qt.ApplicationShortcut; enabled: !win.overlay && backend.hubConfigured; onActivated: win.showScope(backend.scope === "fleet" ? "local" : "fleet") }
    Shortcut { sequence: "["; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: { backend.earlierWeek(); win.legendSelected = 0; win.selected = 0 } }
    Shortcut { sequence: "]"; context: Qt.ApplicationShortcut; enabled: !win.overlay; onActivated: { backend.laterWeek(); win.legendSelected = 0; win.selected = 0 } }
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
                // This machine's usage or the fleet's (the hub's); F moves between them. Only with a hub.
                Row {
                    visible: backend.hubConfigured
                    spacing: 0
                    Repeater {
                        model: [{ id: "local", label: qsTr("This machine") }, { id: "fleet", label: qsTr("Fleet") }]
                        delegate: Rectangle {
                            required property var modelData
                            readonly property bool current: modelData.id === backend.scope
                            implicitWidth: scopeLabel.implicitWidth + 16
                            implicitHeight: scopeLabel.implicitHeight + 8
                            radius: Math.min(4, theme.radius)
                            color: current ? theme.selection : "transparent"
                            border.color: current ? theme.accent : theme.muted
                            Text {
                                id: scopeLabel
                                anchors.centerIn: parent
                                text: parent.modelData.label
                                color: parent.current ? theme.foreground : theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 11
                            }
                            TapHandler { onTapped: win.showScope(parent.modelData.id) }
                        }
                    }
                }
                // Each provider has its own plan, windows and budgets; P moves between them.
                Repeater {
                    model: backend.providers.length > 1 ? backend.providers : []
                    delegate: Rectangle {
                        required property var modelData
                        readonly property bool current: modelData.id === backend.provider.id
                        implicitWidth: providerLabel.implicitWidth + 16
                        implicitHeight: providerLabel.implicitHeight + 8
                        radius: Math.min(4, theme.radius)
                        color: current ? theme.selection : "transparent"
                        border.color: current ? theme.accent : theme.muted
                        Text {
                            id: providerLabel
                            anchors.centerIn: parent
                            text: modelData.name
                            color: parent.current ? theme.foreground : theme.dim
                            font.family: theme.fontFamily
                            font.pixelSize: 11
                        }
                        TapHandler { onTapped: win.stepProviderTo(modelData.id) }
                    }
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

            // ── The fleet ────────────────────────────────────────────
            // How many machines, or, when the hub can't be reached, how old its last answer is.
            Rectangle {
                Layout.fillWidth: true
                visible: win.fleet && backend.loaded
                implicitHeight: fleetNote.implicitHeight + 12
                color: theme.surface
                border.color: backend.fleetStale ? theme.warning : theme.muted
                radius: Math.min(4, theme.radius)
                Text {
                    id: fleetNote
                    anchors.fill: parent
                    anchors.margins: 6
                    anchors.leftMargin: 12
                    wrapMode: Text.WordWrap
                    color: backend.fleetStale ? theme.warning : theme.soft
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                    text: backend.fleetStale
                          // No reason yet while the hub is still being asked: the text goes without one.
                          ? qsTr("Stale · %1 · as it was %2").replace(backend.fleetProblem === "" ? "%1 · " : "", "")
                                .replace("%1", () => backend.fleetProblem).replace("%2", () => win.when(backend.fleetFetchedAt))
                          : qsTr("Fleet · %n machines · read-only, budgets are edited on this machine", "", backend.fleetMachines.length)
                }
            }

            // ── A past week ──────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                visible: win.past
                implicitHeight: weekNote.implicitHeight + 16
                color: theme.surface
                border.color: theme.muted
                radius: Math.min(4, theme.radius)
                Text {
                    id: weekNote
                    anchors.fill: parent
                    anchors.margins: 8
                    anchors.leftMargin: 12
                    wrapMode: Text.WordWrap
                    color: theme.soft
                    font.family: theme.fontFamily
                    font.pixelSize: 12
                    text: !win.past ? ""
                          : win.byTokens
                            ? qsTr("Week %1 to %2 · usage only, budgets have no history\nThe plan's percentage isn't known for this week (no readings of it), so each project shows its share of the week's tokens.").arg(win.day(backend.weekInfo.start)).arg(win.day(backend.weekInfo.end))
                            : qsTr("Week %1 to %2 · usage only, budgets have no history").arg(win.day(backend.weekInfo.start)).arg(win.day(backend.weekInfo.end))
                }
            }

            // ── Problems ─────────────────────────────────────────────
            Rectangle {
                Layout.fillWidth: true
                visible: backend.problem !== "" || (!backend.integration.connected && backend.integration.available !== false)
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
                          : qsTr("%1 isn't connected (not set up: %2). Press C to connect.")
                                .arg(backend.provider.name).arg(backend.setupMissing)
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
                                Layout.preferredWidth: 110
                                elide: Text.ElideRight
                                text: modelData[0]
                                color: theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                            }
                            Meter {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 8
                                value: win.byTokens || w.percent === null || w.percent === undefined ? -1 : w.percent
                                reserveLine: w.reserve === null || w.reserve === undefined ? -1 : 100 - w.reserve
                            }
                            Text {
                                Layout.preferredWidth: 64
                                horizontalAlignment: Text.AlignRight
                                text: win.byTokens ? "–" : win.pct(w.percent)
                                color: theme.foreground
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                Layout.preferredWidth: 180
                                text: win.past ? qsTr("ended %1").arg(win.when(backend.weekInfo.end)) : qsTr("resets %1").arg(win.when(w.resetsAt))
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
                                text: win.byTokens ? qsTr("no readings that week")
                                    : win.past ? (w.calibration.calibrated ? qsTr("calibrated on that week's readings") : qsTr("split by API price ratios"))
                                    : !w.known ? qsTr("no readings yet")
                                    : w.calibration && w.calibration.calibrated
                                      ? qsTr("calibrated · %1 steps · ±%2 pts")
                                            .arg(w.calibration.steps).arg(Number(w.calibration.error).toLocaleString(Qt.locale(), 'f', 1))
                                      : qsTr("calibrating · %1 of %2 steps").arg(w.calibration ? w.calibration.steps : 0).arg(6)
                            }
                        }
                    }
                }
            }

            // The plan-wide reserve, when there is one.
            Text {
                Layout.fillWidth: true
                visible: win.reserved.length > 0
                elide: Text.ElideRight
                font.family: theme.fontFamily
                font.pixelSize: 11
                color: win.reserveState === "reached" ? theme.danger : win.reserveState === "near" ? theme.warning : theme.dim
                text: {
                    const held = win.reserved.map(w => qsTr(w.label) + " " + win.pct(w.reserve, 0)).join(" · ")
                    if (win.reserveState === "reached")
                        return qsTr("reserve  %1 held back for reserve users · reached: every other project is blocked").arg(held)
                    if (win.reserveState === "near")
                        return qsTr("reserve  %1 held back for reserve users · about to be reached").arg(held)
                    return qsTr("reserve  %1 held back for reserve users").arg(held)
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
                                    onClicked: { win.windowIndex = index; win.legendSelected = 0 }
                                }
                            }
                        }
                    }

                    DonutChart {
                        id: donutChart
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
                        reserve: win.donutReserve
                        reserveColor: theme.foreground
                        empty: theme.sunken
                        fontFamily: theme.fontFamily
                        centerColor: win.centerSlice && win.centerSlice.state === "over" && (win.donutHover >= 0 || win.selectedMember) ? theme.danger : theme.foreground
                        labelColor: theme.dim
                        centerText: win.centerSlice ? (win.centerSlice.kind === "left" || win.byTokens ? "" : "~") + win.pct(win.centerSlice.percent) : win.byTokens ? "–" : win.pct(win.donut.used)
                        centerLabel: win.centerSlice ? win.sliceName(win.centerSlice) : win.byTokens ? qsTr("share of tokens") : qsTr("used")
                        onHoveredSlice: index => win.donutHover = index
                        onClickedSlice: index => win.selectSlice(index)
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
                              : win.byTokens && !(win.donutHover >= 0 && win.donutSlice) ? qsTr("share of tokens")
                              : donutChart.reserveHovered && win.donutReserve > 0 ? qsTr("Reserve · %1 held back").arg(win.pct(win.donutReserve, 0))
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
                                let line = (slice.kind === "left" || win.byTokens ? "" : "~") + win.pct(slice.percent)
                                if (slice.kind === "other") line += " · " + qsTr("%n projects", "", slice.count)
                                if (slice.budget !== null) line += " / " + win.budgetText(slice.budget)
                                return line
                            }
                            if (win.byTokens) return ""
                            if (win.past) return qsTr("%1 left").arg(win.pct(100 - win.donut.used))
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
                    model: win.legendRows
                    currentIndex: win.legendRow
                    onCurrentIndexChanged: positionViewAtIndex(currentIndex, ListView.Contain)
                    boundsBehavior: Flickable.StopAtBounds
                    ScrollBar.vertical: ScrollBar {}
                    delegate: Rectangle {
                        id: legendItem
                        required property var modelData
                        required property int index
                        readonly property bool child: modelData.child >= 0
                        readonly property var entry: child ? win.donut.slices[modelData.slice].members[modelData.child]
                                                           : win.donut.slices[modelData.slice]
                        width: legend.width
                        height: child ? 30 : 34
                        radius: Math.min(4, theme.radius)
                        color: index === win.legendRow ? theme.selection
                               : (!child && modelData.slice === win.donutHover) || rowMouse.containsMouse ? Qt.rgba(1, 1, 1, 0.03) : "transparent"
                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: legendItem.child ? 34 : 12
                            anchors.rightMargin: 12
                            spacing: 12
                            Rectangle {
                                Layout.preferredWidth: 12
                                Layout.preferredHeight: 12
                                radius: Math.min(2, theme.radius)
                                color: win.sliceColor(legendItem.modelData.slice)
                                border.width: legendItem.entry.kind === "left" ? 1 : 0
                                border.color: theme.muted
                            }
                            Text {
                                Layout.fillWidth: true
                                text: (legendItem.entry.kind === "other" ? (win.othersOpen ? "▾ " : "▸ ") : "") + win.sliceName(legendItem.entry)
                                elide: Text.ElideRight
                                color: legendItem.entry.kind === "project" ? theme.foreground : theme.soft
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.italic: legendItem.entry.kind !== "project"
                            }
                            Text {
                                text: (legendItem.entry.kind === "left" ? "" : win.byTokens ? "" : "~") + win.pct(legendItem.entry.percent)
                                color: legendItem.entry.state === "over" ? theme.danger
                                       : legendItem.entry.state === "near" ? theme.warning : theme.foreground
                                font.family: theme.fontFamily
                                font.pixelSize: 13
                                font.bold: true
                            }
                            Text {
                                Layout.preferredWidth: 70
                                horizontalAlignment: Text.AlignRight
                                text: legendItem.entry.budget !== null ? "/ " + win.budgetText(legendItem.entry.budget) : ""
                                color: theme.dim
                                font.family: theme.fontFamily
                                font.pixelSize: 12
                            }
                        }
                        MouseArea {
                            id: rowMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            onEntered: win.donutHover = legendItem.modelData.slice
                            onExited: if (win.donutHover === legendItem.modelData.slice) win.donutHover = -1
                            onClicked: {
                                win.legendSelected = legendItem.index
                                if (legendItem.entry.kind === "other") win.othersOpen = !win.othersOpen
                            }
                            onDoubleClicked: { win.legendSelected = legendItem.index; if (win.current && !win.readOnly) editor.open(win.current) }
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
                               .concat([[win.past ? qsTr("TOKENS THAT WEEK") : qsTr("TOKENS THIS WEEK"), 150, false]])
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
                            primaryId: win.primaryWindow.id || ""
                            onClicked: win.selected = index
                            onActivated: { win.selected = index; if (!win.readOnly) editor.open(modelData) }
                        }
                    }
                    Text {
                        anchors.centerIn: parent
                        visible: backend.loaded && backend.projects.length === 0
                        text: win.past ? qsTr("No %1 usage in that week.").arg(backend.provider.name) : qsTr("No %1 usage this week.").arg(backend.provider.name)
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
                        visible: !win.past
                        text: win.current
                              ? qsTr("budget  %1").arg(win.listedWindows.map(w => qsTr(w.label) + " " + win.budgetText(win.current[w.id].budget)
                                                               + (win.current[w.id].budgetFollows ? " (" + qsTr("follows %1").arg(win.windowName(win.current[w.id].budgetFollows)) + ")" : "")).join(" · "))
                                + ((win.current[win.primaryWindow.id] || {}).budgetKind === "default" ? " · " + qsTr("default") : "")
                              : ""
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        color: theme.soft
                        font.family: theme.fontFamily
                        font.pixelSize: 12
                    }
                    Text {
                        visible: win.current !== null && win.current.reserveUser === true
                        text: qsTr("reserve user: may go on into the plan's reserve")
                        color: theme.soft
                        font.family: theme.fontFamily
                        font.pixelSize: 11
                        Layout.fillWidth: true
                        elide: Text.ElideRight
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
                        visible: !win.readOnly
                        text: qsTr("space budget · n name · m merge · u split · e reserve use")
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
                          ? (win.fleet ? qsTr("↑↓ segment   ←→ window   f this machine   v bars   ? help   q quit")
                                     : win.past ? qsTr("↑↓ segment   ←→ window   [ ] week   v bars   ? help   q quit")
                                     : qsTr("↑↓ segment   ←→ window   [ ] week   space budget   a add   d defaults   n name   m merge   v bars   ? help   q quit"))
                          : (win.fleet ? qsTr("↑↓ select   f this machine   v donut   r refresh   ? help   q quit")
                                      : win.past ? qsTr("↑↓ select   [ ] week   v donut   r refresh   ? help   q quit")
                                      : qsTr("↑↓ select   [ ] week   space budget   a add   d defaults   n name   m merge   v donut   r refresh   ? help   q quit"))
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
        LimitsEditor { id: limits; onAddReserveUser: adder.open("reserve") }
        ProjectAdder {
            id: adder
            // A folder added: its budget is the next thing to set. It isn't a project allot lists until the budget exists.
            onChosen: path => {
                if (purpose === "reserve")
                    backend.setReserveUser(path, true)
                else
                    // A folder that already has a budget opens with it, so saving unedited keeps it.
                    editor.open(backend.projects.find(p => p.path === path) || { path: path, name: path.split("/").pop() })
            }
        }
        // `mise run sandbox:window --open NAME` shows a panel in the screenshot.
        Timer {
            interval: 1200
            running: backend.screenshotOpen !== ""
            onTriggered: {
                if (backend.screenshotOpen === "limits") limits.open()
                else if (backend.screenshotOpen === "add") adder.open()
                else if (backend.screenshotOpen === "budget" && win.current) editor.open(win.current)
            }
        }
    }
}
