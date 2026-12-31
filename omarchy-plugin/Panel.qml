import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Quickshell
import Quickshell.Io
import qs.Commons
import qs.Commons as Commons
import qs.Ui
import "Model.js" as Model

// allot in the Omarchy bar: the plan's windows and the projects using them,
// from `allot status --all --json` (the same report the window and the CLI
// show). The allot package owns these files; `allot bar install` links them
// into ~/.config/omarchy/plugins.
Panel {
  id: root
  moduleName: "allot.bar"
  ipcTarget: "allot.bar"

  // The last report of every provider and account read, by Model.reportKey(), so going back to
  // one shows it at once. The provider is "" when the allot there doesn't list providers.
  property var reports: ({})
  property var providers: []
  // The provider chosen with P or a tab; empty follows the one closest to its limit.
  property string chosen: ""
  readonly property string shownId: {
    // A chosen provider shows even before its first report, so its error can.
    if (chosen !== "" && providers.some(function(p) { return p.id === chosen })) return chosen
    var read = Model.closest(providers.filter(function(p) { return reportOf(p.id) }).map(function(p) { return { id: p.id, report: reportOf(p.id) } }))
    return read !== "" || providers.length === 0 ? read : providers[0].id
  }
  readonly property var report: reportOf(shownId)
  readonly property var providerInfo: providers.filter(function(p) { return p.id === shownId })[0] || null
  property var problems: ({})
  readonly property string problem: problems[Model.reportKey(shownId, accountOf(shownId))] || ""
  property var queue: []
  // The provider and account the status command running was asked for.
  property string loading: ""
  property string loadingAccount: ""
  // "Donut" or "Bars", from the widget's settings; V switches while open.
  // Settings saved before the donut name the view "Pie", which is the donut.
  property string view: setting("view", "Donut") === "Bars" ? "Bars" : "Donut"
  // The windows the report lists: the provider's primary one, and the others
  // once there is something to show (older accounts have no 5-hour window).
  readonly property var windowList: report && Array.isArray(report.windows) ? report.windows : []
  readonly property var windowKeys: windowList.length > 0 ? windowList.filter(function(w) { return w.listed }).map(function(w) { return w.id }) : ["weekly"]
  readonly property string primaryKey: {
    var primary = windowList.filter(function(w) { return w.primary })[0]
    return primary ? primary.id : "weekly"
  }
  property int windowIndex: 0
  readonly property string windowKey: windowKeys[Math.min(windowIndex, windowKeys.length - 1)]
  readonly property var plan: Model.slices(report, windowKey)
  // The segment under the pointer or the keyboard cursor, -1 for none.
  property int focusSlice: -1
  property var segmentColors: []
  // Every Claude account Omarchy knows, one tab each; the panel opens on
  // the one Omarchy's switcher has active.
  property var accounts: []
  // The account chosen with A or a tab; empty follows the active one.
  property string chosenAccount: ""
  readonly property string accountId: Model.accountShown(accounts, chosenAccount)
  property bool refreshAgain: false
  // Whether the hub itself is asked, not its answer of a moment ago: by the reads going on, and by the next to read everything.
  property bool fresh: false
  property bool freshNext: false
  // The accounts are to be listed again, by the hub itself, once the list being read is.
  property bool accountsFresh: false
  // With a hub (allot hub status), the panel shows this machine or the fleet; F switches.
  property bool hubConfigured: false
  // Whether the hub was asked about yet: the first reports wait for it, so a fleet never opens on this machine's.
  property bool hubChecked: false
  // "fleet" or "local", from the widget's settings; F switches while open.
  property string scope: Model.initialScope(setting("scope", "Fleet"))
  readonly property bool fleet: hubConfigured && scope === "fleet"
  property string hubUrl: ""
  // Counts changes of scope and hub: what was asked for before the latest is another's.
  property int epoch: 0
  property int statusEpoch: 0
  property int accountsEpoch: 0
  // What was read for one scope, or from one hub, never shows as the other's.
  function forget() {
    epoch += 1
    queue = []
    reports = ({})
    problems = ({})
    accounts = []
    chosenAccount = ""
    focusSlice = -1
  }
  // Whether F or a lost hub changed it.
  onFleetChanged: {
    forget()
    // The first answer about the hub comes during a refresh, which goes on to read the right scope.
    if (hubChecked) refresh()
  }

  readonly property color foreground: bar ? bar.foreground : Commons.Color.foreground
  readonly property color urgent: bar ? bar.urgent : Commons.Color.urgent
  readonly property color dim: Qt.darker(foreground, 1.55)
  readonly property string fontFamily: bar ? bar.fontFamily : Style.font.family

  // Only the busiest projects fit a bar panel; the window has the rest.
  readonly property var projects: {
    if (!report || !Array.isArray(report.projects)) return []
    var active = report.projects.filter(function(p) {
      return p && p[primaryKey] && p[primaryKey].tokens && p[primaryKey].tokens.total > 0
    })
    return active.slice(0, 8)
  }
  // Over or near a budget in any provider: the dot on the icon is for all of them.
  function anyState(state) {
    return providers.some(function(p) {
      var r = reportOf(p.id)
      var list = r && Array.isArray(r.projects) ? r.projects : []
      return list.some(function(p) { return p && p.state === state })
    })
  }
  readonly property bool anyOver: anyState("over")
  readonly property bool anyNear: anyState("near")

  function pct(value) {
    return value === null || value === undefined ? "–" : Commons.I18n.formatNumber(value, 1) + "%"
  }
  // The report's shape, checked before anything uses it: the output of a
  // program is not trusted to be what it should.
  function validReport(r) {
    if (!r || typeof r !== "object" || !Array.isArray(r.windows) || r.windows.length === 0 || r.windows.length > 16)
      return false
    return r.windows.every(function(w) {
      return w && typeof w === "object" && typeof w.id === "string" && w.id !== "" && w.id.length <= 64
    }) && (r.projects === undefined || Array.isArray(r.projects))
  }
  function windowOf(key) { return report && report[key] ? report[key] : null }
  // The label of a window: translated for the ones allot names itself,
  // the report's own for any other provider's.
  function windowLabel(key) {
    if (key === "weekly" || key === "session" || key === "fable") return strings.t(key)
    var w = windowList.filter(function(x) { return x.id === key })[0]
    return w && typeof w.label === "string" ? w.label.slice(0, 40) : key
  }
  // The account a provider's report is read for: the accounts are the default provider's.
  function accountOf(id) { return providers.length > 0 && id === providers[0].id ? chosenAccount : "" }
  function reportOf(id) { return reports[Model.reportKey(id, accountOf(id))] || null }
  // Says why the report just asked for wasn't read.
  function setProblem(text) {
    var copy = Object.assign({}, problems)
    copy[Model.reportKey(loading, loadingAccount)] = text
    problems = copy
  }
  // Whether the report being read is still of the scope and hub shown. Of another account, it is kept for later.
  function statusWanted() { return statusEpoch === epoch }
  // No report was read. A fleet without one, not even the hub's last answer, shows none: the hub
  // refuses, or it is another hub now. That goes for the provider's other accounts too.
  function statusFailed(why) {
    if (fleet) reports = Model.ofProviders(reports, providers.map(function(p) { return p.id }).filter(function(id) { return id !== root.loading }))
    setProblem(strings.t("missing").arg(why))
  }
  // What `allot hub status` said: whether it is another hub than before, whose fleet none of the reports is of.
  function hubChanged(raw) {
    const url = Model.hubUrl(raw)
    if (url === hubUrl) return false
    hubUrl = url
    if (fleet) forget()
    return true
  }
  // Reads everything again; with `live`, from the hub itself.
  function refresh(live) {
    // Kept until everything is read, whatever is read or asked for before that.
    freshNext = freshNext || live === true
    if (statusProc.running || providersProc.running || hubProc.running) {
      refreshAgain = true
      return
    }
    // The hub first: whether there is one decides the scope the reports are read for.
    hubProc.running = true
  }
  function refreshQueued() {
    refreshAgain = false
    refresh()
  }
  // Reads the provider shown next, and nothing else that wasn't to be read anyway.
  function refreshShown() {
    // The providers are being listed: all of them are read after that, for the account now chosen.
    if (hubProc.running || providersProc.running) return
    // The reports kept are only good while the hub is the same.
    if (fleet) hubCheckProc.running = true
    // What was left to read is read as it was to be, from the hub itself or not.
    if (queue.length === 0 && !statusProc.running) fresh = false
    queue = [shownId].concat(queue.filter(function(id) { return id !== root.shownId }))
    nextProvider()
  }
  // The providers are asked for each time: one may have been installed since.
  function startProviders() {
    // A change of scope may have started another refresh since the hub answered; that one reads them.
    if (providersProc.running || hubProc.running) return
    // One account's report started being read meanwhile: everything is read after it.
    if (statusProc.running) { refreshAgain = true; return }
    providersProc.running = true
  }
  function readProviders() {
    fresh = freshNext
    freshNext = false
    // The one shown first: it is the one being looked at.
    queue = [shownId].concat(providers.map(function(p) { return p.id }).filter(function(id) { return id !== root.shownId }))
    nextProvider()
    readAccounts()
  }
  function readAccounts() {
    if (accountsProc.running) {
      accountsFresh = accountsFresh || fresh
      return
    }
    accountsEpoch = epoch
    accountsProc.command = Model.accountsCommand(fleet, fresh || accountsFresh)
    accountsFresh = false
    accountsProc.running = true
  }
  // Reads the next provider's report.
  function nextProvider() {
    // One already running goes on to the queue when it exits.
    if (queue.length === 0 || statusProc.running) return
    loading = queue[0]
    queue = queue.slice(1)
    loadingAccount = accountOf(loading)
    statusEpoch = epoch
    statusProc.command = Model.statusCommand(loading, loadingAccount, fleet, fresh)
    statusProc.running = true
  }
  // F: this machine or the fleet.
  function toggleScope() {
    if (!hubConfigured) return
    scope = scope === "fleet" ? "local" : "fleet"
  }
  function stepProvider(step) {
    if (providers.length < 2) return
    var i = providers.findIndex(function(p) { return p.id === root.shownId })
    chosen = providers[(i + step + providers.length) % providers.length].id
    windowIndex = 0
    focusSlice = -1
  }
  // What the icon's tooltip says: each provider's primary window, the one shown first.
  function tooltipLines() {
    var list = providers.filter(function(p) { return reportOf(p.id) })
    list.sort(function(a, b) { return (b.id === shownId ? 1 : 0) - (a.id === shownId ? 1 : 0) })
    return list.map(function(p) {
      var r = reportOf(p.id)
      var primary = Array.isArray(r.windows) ? r.windows.filter(function(w) { return w.primary })[0] : null
      var w = primary ? r[primary.id] : null
      var label = primary ? (primary.id === "weekly" ? strings.t("weekly") : String(primary.label || primary.id).slice(0, 40)) : ""
      return (list.length > 1 ? p.name + " " : "") + label + " " + pct(w ? w.percent : null)
    }).join(" · ") + (fleet ? " · " + strings.t(Model.isStale(report) ? "fleetStale" : "fleet") : "")
  }
  function selectAccount(id) {
    if (id === accountId) return
    // The provider stays: following the one closest to its limit, it could change with the account's use.
    chosen = shownId
    chosenAccount = id
    focusSlice = -1
    refreshShown()
  }
  function nextAccount() {
    if (accounts.length < 2 || providers.length === 0 || shownId !== providers[0].id) return
    var i = accounts.findIndex(function(a) { return a.id === root.accountId })
    selectAccount(accounts[(i + 1) % accounts.length].id)
  }
  function sliceColor(index) {
    var slice = plan.slices[index]
    if (!slice) return root.dim
    if (slice.kind === "left") return Qt.rgba(foreground.r, foreground.g, foreground.b, 0.1)
    if (slice.kind === "elsewhere" || slice.kind === "other") return Qt.rgba(foreground.r, foreground.g, foreground.b, slice.kind === "other" ? 0.45 : 0.3)
    var colors = segmentColors.length > 0 ? segmentColors : [Commons.Color.accent]
    return colors[index % colors.length]
  }
  function sliceName(slice) {
    if (!slice) return ""
    if (slice.kind === "project") return slice.name
    return strings.t(slice.kind)
  }
  function shiftWindow(step) {
    windowIndex = (windowIndex + step + windowKeys.length) % windowKeys.length
    focusSlice = -1
  }
  function stepSlice(step) {
    var count = plan.slices.length
    if (count === 0) return
    focusSlice = focusSlice < 0 ? (step > 0 ? 0 : count - 1) : (focusSlice + step + count) % count
  }
  function openApp() {
    Quickshell.execDetached(shownId === "" ? ["allot", "open"] : ["allot", "open", "--provider", shownId])
    root.close()
  }

  implicitWidth: button.implicitWidth
  implicitHeight: button.implicitHeight

  onOpenedChanged: if (opened) {
    chosen = ""
    windowIndex = 0
    focusSlice = -1
    chosenAccount = ""
    refresh()
    Qt.callLater(function() { if (panel.loadedContent) panel.loadedContent.forceActiveFocus() })
  }

  Commons.Translations { id: strings; directory: Qt.resolvedUrl("i18n") }

  // Segment colors come from the current Omarchy theme, and follow a switch.
  FileView {
    path: Commons.Color.currentThemePath + "/colors.toml"
    watchChanges: true
    onFileChanged: reload()
    onLoaded: root.segmentColors = Model.palette(Model.parseColors(text()))
  }

  Process {
    id: statusProc
    command: ["allot", "status", "--all", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        if (!root.statusWanted()) return
        var raw = String(text || "")
        // A report is a few kilobytes; anything far larger isn't one.
        if (raw.length === 0 || raw.length > 4 * 1024 * 1024) {
          root.statusFailed("no output")
          return
        }
        try {
          const parsed = JSON.parse(raw)
          if (!root.validReport(parsed)) {
            root.statusFailed("unexpected output")
            return
          }
          root.problems = Model.withoutProblems(root.problems, Model.reportKeys(root.reports, root.loading, root.loadingAccount, parsed))
          root.reports = Model.withReport(root.reports, root.loading, root.loadingAccount, parsed)
        } catch (e) {
          root.statusFailed("unreadable output")
        }
      }
    }
    onExited: function(exitCode) {
      if (exitCode !== 0 && root.statusWanted()) root.statusFailed("exit " + exitCode)
      if (root.queue.length > 0) { Qt.callLater(root.nextProvider); return }
      if (root.refreshAgain) Qt.callLater(root.refreshQueued)
    }
  }

  // The providers on offer, once; an allot that doesn't list them has the one.
  Process {
    id: providersProc
    command: ["allot", "providers", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        var raw = String(text || "")
        var list = []
        try {
          if (raw.length > 0 && raw.length <= 256 * 1024) {
            const parsed = JSON.parse(raw)
            list = (Array.isArray(parsed.providers) ? parsed.providers : [])
              .filter(function(p) { return p && typeof p.id === "string" && /^[a-z0-9]{1,16}$/.test(p.id) })
              .slice(0, 8)
              .map(function(p) { return { id: p.id, name: String(p.name || p.id).slice(0, 40) } })
          }
        } catch (e) {}
        root.providers = list.length > 0 ? list : [{ id: "", name: "" }]
        // Whatever a provider that is no longer offered left behind goes with it.
        const offered = root.providers.map(function(p) { return p.id })
        if (offered.indexOf(root.chosen) < 0) root.chosen = ""
        root.reports = Model.ofProviders(root.reports, offered)
      }
    }
    onExited: Qt.callLater(root.readProviders)
  }

  // Whether this machine is connected to a hub; without one, there is no fleet to show.
  Process {
    id: hubProc
    command: ["allot", "hub", "status", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        var raw = String(text || "")
        if (raw.length > 64 * 1024) raw = ""
        root.hubChanged(raw)
        root.hubConfigured = Model.hubConfigured(raw)
      }
    }
    // An allot without `hub status`, or one that can't read its connection, shows this machine.
    onExited: function(exitCode) {
      if (exitCode !== 0) root.hubConfigured = false
      root.hubChecked = true
      Qt.callLater(root.startProviders)
    }
  }

  // The same question while one account's report is read: another hub than before has everything read again.
  Process {
    id: hubCheckProc
    command: ["allot", "hub", "status", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        const raw = String(text || "")
        if (root.hubChanged(raw.length > 64 * 1024 ? "" : raw)) root.refresh()
      }
    }
  }

  Process {
    id: accountsProc
    command: ["allot", "accounts", "--json"]
    stdout: StdioCollector {
      waitForEnd: true
      onStreamFinished: {
        if (root.accountsEpoch !== root.epoch) return
        var raw = String(text || "")
        if (raw.length === 0 || raw.length > 256 * 1024) return
        try {
          const parsed = JSON.parse(raw)
          const list = Array.isArray(parsed.accounts) ? parsed.accounts : []
          root.accounts = list.filter(function(a) { return a && typeof a.id === "string" }).slice(0, 8)
            .map(function(a) { return { id: a.id, label: String(a.label || a.id).slice(0, 40), plan: String(a.plan || "").slice(0, 40), active: a.active === true } })
          // A chosen account that is gone (another hub, say) gives way to the active one.
          if (root.chosenAccount !== "" && root.accountId !== root.chosenAccount) {
            root.chosenAccount = ""
            root.refresh()
          }
        } catch (e) {}
      }
    }
    onExited: if (root.accountsFresh || root.accountsEpoch !== root.epoch) Qt.callLater(root.readAccounts)
  }

  Timer {
    interval: 60000
    running: true
    repeat: true
    triggeredOnStart: true
    onTriggered: root.refresh()
  }

  BarIconButton {
    id: button
    anchors.fill: parent
    bar: root.bar
    text: "󰞯"
    tooltipText: root.opened ? "" : strings.t("tooltip").arg(root.tooltipLines())
    opacity: root.problem !== "" ? 0.5 : 1
    onPressed: function(code) {
      if (code === Qt.RightButton) root.refresh(true)
      else if (code === Qt.MiddleButton) root.openApp()
      else root.toggle()
    }
  }

  // Over budget turns the glyph the theme's urgent color, near it a dimmer one.
  Rectangle {
    visible: root.anyOver || root.anyNear
    width: Style.space(5)
    height: width
    radius: width / 2
    color: root.anyOver ? root.urgent : Qt.darker(root.urgent, 1.4)
    anchors.right: button.right
    anchors.top: button.top
    anchors.margins: Style.space(3)
  }

  KeyboardPanel {
    id: panel
    anchorItem: button
    owner: root
    bar: root.bar
    open: root.opened
    focusTarget: panel.loadedContent
    contentWidth: panel.fittedContentWidth(Style.space(400))
    contentHeight: panel.fittedContentHeight(panel.loadedContentHeight, Style.space(600))

    content: PanelKeyCatcher {
      anchors.fill: parent
      implicitHeight: column.implicitHeight
      onMoveRequested: function(dx, dy) {
        if (dx !== 0) root.shiftWindow(dx)
        else if (dy !== 0 && root.view === "Donut") root.stepSlice(dy)
      }
      onActivateRequested: root.openApp()
      onCloseRequested: root.close()
      onTabRequested: function(direction) { root.switchPanel(direction) }
      onTextKey: function(t) {
        if (t === "r" || t === "R") root.refresh(true)
        else if (t === "o" || t === "O") root.openApp()
        else if (t === "a" || t === "A") root.nextAccount()
        else if (t === "p") root.stepProvider(1)
        else if (t === "P") root.stepProvider(-1)
        else if (t === "f" || t === "F") root.toggleScope()
        else if (t === "v" || t === "V") root.view = root.view === "Donut" ? "Bars" : "Donut"
      }

      Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: width
        contentHeight: column.implicitHeight
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        interactive: contentHeight > height
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
          id: column
          width: flick.width
          spacing: Style.space(12)

          PanelHero {
            width: parent.width
            title: strings.t("title")
            meta: root.report && root.report.account
                  ? root.report.account.label + (root.report.account.plan ? " · " + root.report.account.plan : "")
                  : ""
            foreground: root.foreground
            fontFamily: root.fontFamily
            iconComponent: Component {
              Text {
                textFormat: Text.PlainText
                text: "󰞯"
                color: root.anyOver ? root.urgent : root.foreground
                font.family: root.fontFamily
                font.pixelSize: Style.font.display
              }
            }
          }

          // This machine or the fleet, shown only with a hub.
          Row {
            visible: root.hubConfigured
            spacing: Style.space(6)
            Repeater {
              model: [{ id: "local", key: "thisMachine" }, { id: "fleet", key: "fleet" }]
              delegate: Rectangle {
                id: scopeTab
                required property var modelData
                readonly property bool selected: modelData.id === (root.fleet ? "fleet" : "local")
                width: scopeLabel.implicitWidth + Style.space(20)
                height: scopeLabel.implicitHeight + Style.space(10)
                radius: Style.space(4)
                color: selected ? Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, 0.12) : "transparent"
                border.width: 1
                border.color: Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, selected ? 0.5 : 0.15)
                PlainLabel {
                  id: scopeLabel
                  anchors.centerIn: parent
                  text: strings.t(scopeTab.modelData.key)
                  color: scopeTab.selected ? root.foreground : root.dim
                }
                MouseArea {
                  anchors.fill: parent
                  cursorShape: Qt.PointingHandCursor
                  onClicked: if (!scopeTab.selected) root.toggleScope()
                }
              }
            }
          }

          // The hub couldn't be reached: the fleet shown is its last answer.
          PlainLabel {
            visible: root.fleet && Model.isStale(root.report)
            width: parent.width
            text: root.report ? strings.t("staleSince").arg(new Date(root.report.fetchedAt).toLocaleString(Qt.locale(Commons.I18n.formatLocale), "ddd HH:mm")).arg(String(root.report.staleReason || "").slice(0, 120)) : ""
            color: root.dim
            wrapMode: Text.WordWrap
          }

          // One tab per provider, shown once there's more than one.
          Row {
            visible: root.providers.length > 1
            spacing: Style.space(6)
            Repeater {
              model: root.providers
              delegate: Rectangle {
                id: providerTab
                required property var modelData
                readonly property bool selected: modelData.id === root.shownId
                width: providerLabel.implicitWidth + Style.space(20)
                height: providerLabel.implicitHeight + Style.space(10)
                radius: Style.space(4)
                color: selected ? Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, 0.12) : "transparent"
                border.width: 1
                border.color: Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, selected ? 0.5 : 0.15)
                PlainLabel {
                  id: providerLabel
                  anchors.centerIn: parent
                  text: providerTab.modelData.name
                  color: providerTab.selected ? root.foreground : root.dim
                }
                MouseArea {
                  anchors.fill: parent
                  cursorShape: Qt.PointingHandCursor
                  onClicked: { root.chosen = providerTab.modelData.id; root.windowIndex = 0; root.focusSlice = -1 }
                }
              }
            }
          }

          // One tab per account, shown once there's more than one: the accounts are the default provider's.
          Row {
            visible: root.accounts.length > 1 && root.providers.length > 0 && root.shownId === root.providers[0].id
            spacing: Style.space(6)
            Repeater {
              model: root.accounts
              delegate: Rectangle {
                id: tab
                required property var modelData
                readonly property bool selected: root.chosenAccount !== "" ? modelData.id === root.chosenAccount
                                                 : root.report && root.report.account
                                                 ? root.report.account.id === modelData.id
                                                 : modelData.active
                width: tabLabel.implicitWidth + Style.space(20)
                height: tabLabel.implicitHeight + Style.space(10)
                radius: Style.space(4)
                color: selected ? Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, 0.12) : "transparent"
                border.width: 1
                border.color: Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, selected ? 0.5 : 0.15)
                PlainLabel {
                  id: tabLabel
                  anchors.centerIn: parent
                  text: tab.modelData.label + (tab.modelData.active ? " •" : "")
                  color: tab.selected ? root.foreground : root.dim
                }
                MouseArea {
                  anchors.fill: parent
                  cursorShape: Qt.PointingHandCursor
                  onClicked: root.selectAccount(tab.modelData.id)
                }
              }
            }
          }

          PlainLabel {
            visible: root.problem !== ""
            width: parent.width
            text: root.problem
            color: root.urgent
            wrapMode: Text.WordWrap
          }

          DonutView {
            visible: root.view === "Donut"
            width: parent.width
          }

          Column {
            visible: root.view === "Bars"
            width: parent.width
            spacing: Style.space(12)

            Repeater {
              model: root.windowKeys
              delegate: WindowMeter {
                required property string modelData
                width: column.width
                key: modelData
                info: root.windowOf(modelData)
              }
            }

            PanelSeparator { foreground: root.foreground }

            PanelSectionHeader {
              text: strings.t("projects")
              foreground: root.foreground
              fontFamily: root.fontFamily
            }

            PlainLabel {
              visible: root.projects.length === 0
              width: parent.width
              text: strings.t("noProjects")
              color: root.dim
            }

            Repeater {
              model: root.projects
              delegate: ProjectRow {
                required property var modelData
                width: column.width
                project: modelData
              }
            }
          }

          PanelSeparator { foreground: root.foreground }

          PlainLabel {
            width: parent.width
            text: strings.t("viewHint")
            wrapMode: Text.WordWrap
            elide: Text.ElideNone
            color: root.dim
            font.pixelSize: Style.font.caption
          }
        }
      }
    }
  }

  component PlainLabel: Text {
    textFormat: Text.PlainText
    color: root.foreground
    font.family: root.fontFamily
    font.pixelSize: Style.font.bodySmall
    elide: Text.ElideRight
  }

  // A thin meter, like the window's: fill to the percentage, the theme's
  // urgent color past 90%.
  component Meter: Item {
    id: meter
    property real value: -1
    property real budget: -1
    property bool over: false
    implicitHeight: Style.space(4)
    Rectangle { anchors.fill: parent; color: root.foreground; opacity: 0.12; radius: height / 2 }
    Rectangle {
      height: parent.height
      width: meter.value <= 0 ? 0 : Math.max(height, Math.min(1, meter.value / 100) * meter.width)
      radius: height / 2
      color: meter.over ? root.urgent : root.foreground
    }
    Rectangle {
      visible: meter.budget >= 0
      x: Math.min(1, meter.budget / 100) * (meter.width - width)
      y: -Style.space(2)
      width: Style.space(2)
      height: meter.height + Style.space(4)
      color: root.urgent
    }
  }

  component WindowMeter: Column {
    id: meterRow
    property string key: ""
    // Not "data": that is every Item's list of children.
    property var info: null
    readonly property bool known: info !== null && info !== undefined && info.known === true
    spacing: Style.space(4)

    RowLayout {
      width: meterRow.width
      PlainLabel { text: root.windowLabel(meterRow.key) }
      Item { Layout.fillWidth: true }
      PlainLabel {
        text: !meterRow.known ? strings.t("noReadings")
              : root.pct(meterRow.info.percent)
                + (meterRow.info.calibration && !meterRow.info.calibration.calibrated ? "  · " + strings.t("calibrating") : "")
        color: meterRow.known ? root.foreground : root.dim
      }
    }
    Meter {
      width: meterRow.width
      value: meterRow.known && meterRow.info.percent !== null ? meterRow.info.percent : -1
      over: meterRow.known && meterRow.info.percent >= 90
    }
  }

  component ProjectRow: Column {
    id: projectRow
    property var project: null
    readonly property var weekly: project ? project[root.primaryKey] : null
    readonly property bool hasBudget: weekly !== null && weekly.budget !== null && weekly.budget !== undefined
    spacing: Style.space(4)

    RowLayout {
      width: projectRow.width
      PlainLabel {
        Layout.fillWidth: true
        text: projectRow.project ? projectRow.project.name : ""
        font.pixelSize: Style.font.body
      }
      PlainLabel {
        text: !projectRow.weekly ? "" : "~" + root.pct(projectRow.weekly.percent)
              + (projectRow.hasBudget ? " / " + root.pct(projectRow.weekly.budget) : "")
        color: projectRow.project && projectRow.project.state === "over" ? root.urgent : root.foreground
      }
    }
    Meter {
      width: projectRow.width
      value: projectRow.weekly && projectRow.weekly.percent !== null ? projectRow.weekly.percent : -1
      budget: projectRow.hasBudget ? projectRow.weekly.budget : -1
      over: projectRow.project !== null && projectRow.project.state === "over"
    }
  }

  // The whole plan as one donut: a segment per project, from the top, in
  // order of use, then what's left. Pointing at a segment names it in the
  // hollow center, which shows the whole plan when it's on nothing.
  component DonutView: Column {
    id: donutView
    spacing: Style.space(10)

    PlainLabel {
      anchors.horizontalCenter: parent.horizontalCenter
      text: root.windowLabel(root.windowKey)
      color: root.dim
    }

    Item {
      id: donutBox
      width: parent.width
      height: Math.min(parent.width, Style.space(260))

      Canvas {
        id: canvas
        anchors.centerIn: parent
        width: donutBox.height
        height: donutBox.height
        readonly property var model: root.plan
        readonly property int focused: root.focusSlice
        readonly property var colors: root.segmentColors
        readonly property var geometry: Model.ring(width)
        onModelChanged: requestPaint()
        onFocusedChanged: requestPaint()
        onColorsChanged: requestPaint()
        onWidthChanged: requestPaint()
        onPaint: {
          var ctx = getContext("2d")
          ctx.reset()
          Model.paint(ctx, {
            cx: width / 2, cy: height / 2, outer: geometry.outer, inner: geometry.inner, pull: geometry.pull,
            slices: model.slices, focused: focused, known: model.known, color: root.sliceColor, over: root.urgent,
            empty: Qt.rgba(root.foreground.r, root.foreground.g, root.foreground.b, 0.1)
          })
        }

        MouseArea {
          anchors.fill: parent
          hoverEnabled: true
          onExited: root.focusSlice = -1
          onPositionChanged: function(mouse) { root.focusSlice = canvas.hoverAt(mouse.x, mouse.y) }
          onClicked: root.openApp()
        }

        // The hollow center and the outside are not a segment.
        function hoverAt(x, y) {
          return Model.hoverAt({ cx: width / 2, cy: height / 2, x: x, y: y, outer: geometry.outer, inner: geometry.inner,
                                 pull: geometry.pull, slices: root.plan.slices, known: root.plan.known, focused: root.focusSlice })
        }

        // What the pointer is on, or the whole plan when it's on nothing.
        Column {
          anchors.centerIn: parent
          width: canvas.geometry.inner * 1.6
          spacing: Style.space(2)
          readonly property var slice: root.focusSlice >= 0 ? root.plan.slices[root.focusSlice] : null

          PlainLabel {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            font.pixelSize: Style.font.body
            text: !root.plan.known ? strings.t("noReadings")
                  : parent.slice ? root.sliceName(parent.slice)
                  : strings.t("used").arg(root.pct(root.plan.used))
            color: parent.slice && parent.slice.state === "over" ? root.urgent : root.foreground
          }
          PlainLabel {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.WordWrap
            color: root.dim
            text: {
              var slice = parent.slice
              if (!root.plan.known) return ""
              if (!slice) {
                const w = root.windowOf(root.windowKey)
                const left = strings.t("remaining").arg(root.pct(100 - root.plan.used))
                if (!w || !w.resetsAt) return left
                const when = new Date(w.resetsAt)
                return left + " · " + strings.t("resetsAt").arg(when.toLocaleString(Qt.locale(Commons.I18n.formatLocale), "ddd HH:mm"))
              }
              var text = (slice.kind === "left" ? "" : "~") + root.pct(slice.percent)
              if (slice.kind === "other") text += " · " + strings.tn("projectCount", slice.count).arg(slice.count)
              if (slice.budget !== null) text += " / " + strings.t("budget").arg(root.pct(slice.budget))
              if (slice.state === "over") text += " · " + strings.t("over")
              else if (slice.state === "near") text += " · " + strings.t("near")
              return text
            }
          }
        }
      }
    }
  }
}
