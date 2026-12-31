import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: pane
    property var powerController: null
    clip: true
    RoundedBox {
        anchors.fill: parent
        radius: theme.cardRadius
        color: theme.dark ? theme.window : theme.panel
        borderWidth: 0
    }
    readonly property var snapshot: powerController ? powerController.state : ({})
    readonly property bool unlocked: !!powerController && powerController.authorized
    readonly property bool connected: unlocked && !!pane.snapshot.connected
    readonly property var selfTest: powerController ? powerController.selfTest : ({})
    readonly property bool checking: !!selfTest.running
    readonly property bool hasReport: connected && selfTest.target === pane.snapshot.connectionId && !!selfTest.lines
    readonly property var taskInfo: pane.snapshot.task || ({})
    readonly property bool running: connected && !!taskInfo.running
    readonly property bool recovering: running && taskInfo.type === "recover"
    readonly property bool ready: connected && !running && !!powerController && !powerController.pending && !pane.snapshot.readbackStale
    readonly property var modes: ["independent", "parallel", "series", "tracking"]
    readonly property string modeName: pane.snapshot.mode || "independent"
    readonly property bool combineCh12: connected && (modeName === "parallel" || modeName === "series")
    readonly property bool syncCh12: connected && modeName !== "independent"
    readonly property var channels: pane.snapshot.channels || []
    readonly property bool outputsOff: channels.length === 3 && channels.every(function(c) { return c.output === false })
    property bool linked: false
    property int tab: 0
    property var monitorTarget: null
    property bool longLines: true
    readonly property var monitor: powerController ? powerController.keyword : ({})
    PowerRules {
        id: rules
        powerController: pane.powerController
        onApplied: {
            if (powerController) powerController.clearKeywordResult()
            pane.linked = true
            pane.persistTaskDefaults()
        }
    }
    property bool wasChecking: false
    onCheckingChanged: {
        if (wasChecking && !checking && pane.visible && pane.hasReport) report.open()
        wasChecking = checking
    }
    property bool editing: false
    property int mask: 0
    property string problem: ""
    property string autoSharedConnId: ""
    property bool pendingSelfTestAfterUnshare: false
    property bool trendPaused: false
    property var trendHistory: []
    property string lastSampleStamp: ""
    readonly property var selected: [1,2,3].filter(function(n) { return mask & (1 << (n-1)) })
    onSelectedChanged: {
        if (powerController) powerController.setSelectedChannels(selected)
        resetRecoveryBinding()
    }
    readonly property var recoveryTarget: (pane.monitorTarget && pane.monitorTarget.connected)
        ? pane.monitorTarget
        : (sessions.current && sessions.current.connected && sessions.current.serial ? sessions.current : null)
    readonly property bool recoveryEligible: !!recoveryTarget && recoveryTarget.connected && recoveryTarget.serial
    onRecoveryTargetChanged: resetRecoveryBinding()
    onRecoveryEligibleChanged: if (!recoveryEligible) resetRecoveryBinding()
    readonly property bool saved: ready && !editing && selected.length > 0 && selected.every(function(n) {
        var ch = channels[n-1]
        return ch && ch.paramsConfirmed && typeof ch.setVoltage === "number" && typeof ch.setCurrent === "number"
    })
    readonly property string identity: connected ? pane.snapshot.connectionId + "/" + pane.modeName : ""
    function maybeAutoShare() {
        if (!pane.connected || !powerController || powerController.remote || powerController.pending) return
        const cid = pane.snapshot.connectionId || ""
        if (!cid || cid === pane.autoSharedConnId) return
        pane.autoSharedConnId = cid
        if (serialSharing.active && !pane.snapshot.pairingCode && !powerCards.anySharing) {
            pane.submit({ type: "share" })
        }
    }
    onIdentityChanged: {
        editing = false
        rules.close()
        confirm.close()
        problem = ""
        pendingSelfTestAfterUnshare = false
        resetRecoveryBinding()
        if (!connected) {
            mask = 0
            autoSharedConnId = ""
            trendHistory = []
            lastSampleStamp = ""
        } else {
            if (syncCh12 && ((mask & 1) || (mask & 2))) mask |= 3
            maybeAutoShare()
        }
        requestChartsRepaint()
    }
    onVisibleChanged: {
        if (visible && unlocked && !connected) sessions.refreshPorts()
        if (!visible && connection) { rules.close(); connection.close(); editing = false; confirm.close() }
    }
    onUnlockedChanged: if (unlocked) sessions.refreshPorts()
    onConnectedChanged: {
        if (connected) {
            connection.close()
            maybeAutoShare()
        } else {
            autoSharedConnId = ""
            pendingSelfTestAfterUnshare = false
            trendHistory = []
            lastSampleStamp = ""
            resetRecoveryBinding()
            requestChartsRepaint()
        }
    }
    onTabChanged: {
        if (tab !== 0 && editing) editing = false
        if (body) body.contentY = 0
    }
    Component.onCompleted: {
        if (!powerController) return
        var def = powerController.loadTaskDefaults()
        if (def.onSeconds) onSec.text = String(def.onSeconds)
        if (def.offSeconds) offSec.text = String(def.offSeconds)
        if (def.count) cycleCount.text = String(def.count)
        if (def.keywords && def.keywords.rules) rules.config = def.keywords
        linked = !!def.keywordEnabled
    }
    Connections {
        target: powerController
        function onChanged() {
            if (pane.pendingSelfTestAfterUnshare && pane.connected && !powerController.remote &&
                !pane.snapshot.pairingCode && !powerController.pending) {
                pane.pendingSelfTestAfterUnshare = false
                pane.submit({ type: "selfTest", confirmed: true })
            }
            pane.maybeAutoShare()
            if (!pane.connected || pane.trendPaused) return
            var chs = pane.channels
            if (!chs || chs.length < 3) return
            var stamp = chs[0] && chs[0].timestamp ? String(chs[0].timestamp) : ""
            if (!stamp || stamp === pane.lastSampleStamp) return
            pane.lastSampleStamp = stamp
            var next = pane.trendHistory.slice()
            next.push([
                { v: typeof chs[0].voltage === "number" ? chs[0].voltage : null, a: typeof chs[0].current === "number" ? chs[0].current : null },
                { v: typeof chs[1].voltage === "number" ? chs[1].voltage : null, a: typeof chs[1].current === "number" ? chs[1].current : null },
                { v: typeof chs[2].voltage === "number" ? chs[2].voltage : null, a: typeof chs[2].current === "number" ? chs[2].current : null }
            ])
            if (next.length > 150) next.shift()
            pane.trendHistory = next
            pane.requestChartsRepaint()
        }
    }
    Connections {
        target: theme
        function onModeChanged() { pane.requestChartsRepaint() }
    }
    function requestChartsRepaint() {
        if (typeof voltageChart !== "undefined" && voltageChart) voltageChart.requestPaint()
        if (typeof currentChart !== "undefined" && currentChart) currentChart.requestPaint()
    }
    function resetRecoveryBinding() {
        if (typeof recoveryCheck !== "undefined" && recoveryCheck && recoveryCheck.checked)
            recoveryCheck.checked = false
        if (powerController) powerController.setRecoveryBinding(false, "", [])
    }
    function persistTaskDefaults() {
        if (!powerController) return
        powerController.saveTaskDefaults({
            onSeconds: onSec.text.trim() || "5",
            offSeconds: offSec.text.trim() || "5",
            count: cycleCount.text.trim() || "10",
            channels: pane.mask,
            keywordEnabled: pane.linked,
            keywords: rules.config
        })
    }
    function showConnection() {
        if (unlocked && !connected) sessions.refreshPorts()
        connection.open()
    }
    function submit(cmd) {
        if (!powerController) return
        problem = ""
        cmd.target = pane.snapshot.connectionId || ""
        cmd.expectedMode = pane.snapshot.mode || ""
        powerController.submit(cmd)
    }
    function ask(message, cmd) {
        confirm.message = message
        confirm.command = cmd
        confirm.open()
    }
    function value(v) { return typeof v === "number" ? v.toFixed(3) : "—" }
    function channelUnconfirmed(chIndex, combined) {
        if (pane.snapshot.connectionLost) return true
        var list = pane.snapshot.unconfirmedPowerOffChannels || []
        for (var i = 0; i < list.length; ++i) {
            if (list[i] === chIndex + 1 || (combined && list[i] === 2)) return true
        }
        return false
    }
    readonly property string headerStatusText: {
        var s = pane.snapshot
        var label = ""
        if (s.remoteHost) {
            label = (s.remoteLost ? "远程已断开 · " : pane.connected ? "远程 · " : "正在连接 · ") + s.remoteHost
            if (pane.connected && s.pairingCode) label += " · 配对码 " + s.pairingCode
        } else if (!pane.connected && s.connectionLost) {
            label = "连接丢失"
        } else if (!pane.connected && s.unconfirmedPowerOff) {
            label = "输出未知"
            var list = s.unconfirmedPowerOffChannels || []
            for (var i = 0; i < list.length; ++i) label += " CH" + list[i]
        } else if (pane.connected) {
            label = s.pairingCode ? ("已连接 · 配对码 " + s.pairingCode) : "已连接"
        } else if (powerController.remote) {
            label = "正在连接…"
        } else {
            label = s.disconnectReason === "manual" ? "已断开" : "未连接"
        }
        var retry = Number(s.pollRetryCount || 0)
        if (retry > 0) label += " · 通信重试(" + retry + "/5)"
        else if (s.readbackStale) label += " · 上次读回"
        return label
    }
    readonly property bool headerStatusDanger: {
        var s = pane.snapshot
        return !!(s.remoteLost || (!pane.connected && (s.connectionLost || s.unconfirmedPowerOff)))
    }
    readonly property string footerStatusText: {
        if (pane.problem) return pane.problem
        if (pane.snapshot.unconfirmedPowerOff) return pane.snapshot.error ? String(pane.snapshot.error) : "输出未确认，请检查硬件"
        if (pane.snapshot.error) return String(pane.snapshot.error)
        if (pane.snapshot.readbackStale) return "读数过期，等待设备回读"
        if (pane.checking) return "正在执行电源一键自检…"
        if (!pane.connected) return powerController.notice || "未连接"
        if (powerController.pending) return "正在写入并回读确认…"
        if (pane.editing) return "编辑中 · 修改后请点击「保存」锁定参数"
        if (pane.selected.length === 0) return "请勾选要控制的通道"
        var chText = "已选 " + pane.selected.map(function(n) { return "CH" + n }).join(" ")
        return chText + (pane.saved ? " · 已保存锁定" : (powerController.remote ? " · 请在直连电源的本机设置并保存参数" : " · 请先设置并保存"))
    }
    readonly property color footerStatusColor: {
        if (pane.problem || pane.snapshot.unconfirmedPowerOff || pane.snapshot.error || pane.snapshot.readbackStale)
            return theme.danger
        if (pane.editing) return theme.accent
        return theme.muted
    }
    function save() {
        var settings = [], warnings = []
        for (var i = 0; i < 3; ++i) {
            if (syncCh12 && i === 1) continue
            var row = rows.itemAt(i)
            if (!row || !row.visible || !row.marked) continue
            var vText = row.volts.trim(), aText = row.amps.trim()
            var v = Number(vText), a = Number(aText)
            if (!/^(?:[0-9]+\.?[0-9]*|\.[0-9]+)$/.test(vText) ||
                !/^(?:[0-9]+\.?[0-9]*|\.[0-9]+)$/.test(aText) || v > row.maxV || a > row.maxA) {
                problem = row.name + " 参数超出范围（电压 0–" + row.maxV + " V，限流 0–" + row.maxA + " A）"
                return
            }
            if (v >= 5 || v - row.oldV > 1) warnings.push(row.name + " " + v.toFixed(3) + " V")
            settings.push({ channels: (syncCh12 && i === 0) ? [1, 2] : [i + 1], voltage: v, current: a })
        }
        if (settings.length === 0) {
            problem = "请先勾选要保存的通道"
            return
        }
        var cmd = { type: "batch", mode: pane.modeName, settings: settings }
        if (warnings.length) ask("检测到高压或较大幅度升压（" + warnings.join("、") + "；单次设定 ≥ 5.0V 或升压 > +1.0V）。\n\n请确认负载安全，是否继续写入并锁定？", cmd)
        else { submit(cmd); editing = false }
    }
    function startAutomationTest() {
        problem = ""
        if (pane.selected.length === 0) { problem = "请先在「监测」页勾选要控制的通道"; return }
        if (!pane.saved) {
            problem = powerController.remote
                ? "请先在直连电源的本机设置并保存所选通道参数"
                : "请先在「监测」页点击「设置」并「保存」锁定所选通道参数"
            return
        }
        var onVal = Number(onSec.text.trim())
        var offVal = Number(offSec.text.trim())
        var cntVal = Number(cycleCount.text.trim())
        if (!isFinite(onVal) || onVal < 0 || onVal > 604800 || !isFinite(offVal) || offVal < 0 || offVal > 604800) {
            problem = "上电时长和断电等待须在 0–604800 秒范围内"
            return
        }
        if (!isFinite(cntVal) || Math.floor(cntVal) !== cntVal || cntVal < 1 || cntVal > 1000000) {
            problem = "循环次数须为 1–1000000 的整数"
            return
        }
        persistTaskDefaults()
        var cmd = {
            type: "task",
            channels: pane.selected,
            onMs: Math.round(onVal * 1000),
            offMs: Math.round(offVal * 1000),
            count: Math.round(cntVal)
        }
        if (!pane.linked || powerController.remote) {
            pane.submit(cmd)
            return
        }
        if ((!rules.config.rules || rules.config.rules.length === 0) && !String(rules.config.ready || "").trim()) {
            problem = "请先点击「关键字配置」添加规则或上电完成标志"
            return
        }
        var target = (pane.monitorTarget && pane.monitorTarget.connected) ? pane.monitorTarget : sessions.current
        if (!target || !target.connected) {
            problem = "请先连接并在右侧选择要联动的实时终端"
            return
        }
        confirm.boundSession = target
        pane.ask("将 " + rules.config.rules.length + " 条规则绑定到 " + target.address +
                 "。切换终端后，命令仍发送到此会话。确认开始测试？", cmd)
    }

    Popup {
        id: confirm
        parent: Overlay.overlay
        property var boundSession
        property string message
        property var command
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        width: Math.min(416, parent ? parent.width - 32 : 416)
        height: question.implicitHeight + 112
        padding: theme.dialogPadding
        modal: true
        focus: true
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "电源安全确认"; font: titleFont; color: theme.ink }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: confirm.close() }
        }
        Text {
            id: question; y: 38; width: parent.width; text: confirm.message
            textFormat: Text.PlainText; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14; wrapMode: Text.Wrap; lineHeight: 1.35
        }
        Row {
            anchors.right: parent.right; anchors.bottom: parent.bottom; spacing: 8
            Tool { label: "取消"; selected: true; onClicked: confirm.close() }
            Tool {
                label: "确认"; primary: enabled; selected: !enabled
                ink: enabled ? theme.ink : theme.muted
                enabled: pane.ready && (!confirm.command ||
                    (confirm.command.type !== "batch" && confirm.command.type !== "selfTest") || pane.outputsOff)
                onClicked: {
                    if (confirm.command.type === "task") {
                        if (confirm.boundSession && confirm.boundSession.connected)
                            powerController.startKeywords(confirm.boundSession, confirm.command, rules.config)
                        else pane.problem = "关联终端已断开，请重新启动测试"
                    } else if (confirm.command.type === "share") {
                        if (!serialSharing.active) serialSharing.start(false)
                        pane.submit(confirm.command)
                    } else if (confirm.command.type === "selfTest" && !powerController.remote && !!pane.snapshot.pairingCode) {
                        pane.pendingSelfTestAfterUnshare = true
                        pane.submit({ type: "unshare" })
                    } else {
                        pane.submit(confirm.command)
                    }
                    editing = false
                    confirm.close()
                }
            }
        }
    }

    Popup {
        id: report
        parent: Overlay.overlay
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        width: Math.min(520, parent.width - 32)
        height: Math.min(420, parent.height - 32)
        modal: true; focus: true; padding: theme.dialogPadding
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "电源自检记录"; color: theme.ink; font: titleFont }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: report.close() }
        }
        Flickable {
            anchors.fill: parent; anchors.topMargin: 38; anchors.bottomMargin: 44
            clip: true; boundsBehavior: Flickable.StopAtBounds
            contentWidth: width; contentHeight: reportText.implicitHeight
            ScrollBar.vertical: AppScrollBar {}
            Text {
                id: reportText
                width: parent.width - 12; color: theme.ink; wrapMode: Text.WrapAnywhere
                font.family: monoFontFamily; font.pixelSize: 13
                textFormat: Text.PlainText; lineHeight: 1.4
                text: (pane.selfTest.lines || []).join("\n")
            }
        }
        Tool { anchors.bottom: parent.bottom; anchors.right: parent.right; primary: true; label: "关闭"; onClicked: report.close() }
    }

    Popup {
        id: connection
        parent: Overlay.overlay
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        width: Math.min(448, parent ? parent.width - 32 : 448)
        height: Math.min(parent.height - 24, connectionForm.implicitHeight + 40 + 48 + theme.dialogPadding * 2)
        modal: true; focus: true; padding: theme.dialogPadding
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        onOpened: {
            if (!unlocked) password.input.forceActiveFocus()
            else if (pane.snapshot.remoteHost && !connected) {
                backend.index = 1
                if (!host.text.trim()) host.text = pane.snapshot.remoteHost
                pairing.input.forceActiveFocus()
            }
        }
        onClosed: { password.text = ""; pairing.text = "" }
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "连接电源"; color: theme.ink; font: titleFont }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: connection.close() }
        }
        Flickable {
            id: connFlick
            x: 0; y: 40
            width: parent.width
            height: Math.max(0, connection.availableHeight - 40 - 48)
            clip: true; boundsBehavior: Flickable.StopAtBounds
            contentWidth: width
            contentHeight: connectionForm.implicitHeight
            ScrollBar.vertical: AppScrollBar {}
            Column {
                id: connectionForm
                width: connFlick.width
                spacing: 12
                Column {
                    visible: !unlocked
                    width: parent.width
                    spacing: 12
                    Text {
                        width: parent.width; wrapMode: Text.Wrap; color: theme.muted; font.family: uiFontFamily; font.pixelSize: 13
                        text: "仅当前进程有效；关闭 Test 仅断开通信，不会下电。"
                    }
                    ConnectionField {
                        id: password; label: "Test 密码"; width: parent.width
                        input.echoMode: TextInput.Password; input.maximumLength: 128
                        input.onAccepted: if (connPrimaryBtn.enabled) connPrimaryBtn.clicked()
                    }
                }
                Column {
                    visible: unlocked && !connected && !powerController.remote
                    width: parent.width; spacing: 12; enabled: !powerController.pending
                    ConnectionChoice { id: backend; width: parent.width; label: "连接方式"; model: ["RS232 串口", "远程"] }
                    Row {
                        width: parent.width; spacing: 8; visible: backend.index === 0
                        ConnectionChoice { id: port; label: "COM 口"; model: sessions.ports; width: parent.width - 36 }
                        Tool {
                            y: port.height - port.input.height; width: 28; height: port.input.height
                            glyph: 32; hint: "刷新串口列表"; enabled: !sessions.scanning
                            onClicked: sessions.refreshPorts()
                        }
                    }
                    Row {
                        width: parent.width; spacing: 8; visible: backend.index === 0
                        readonly property int colW: Math.floor((width - 24) / 4)
                        ConnectionChoice { id: baud; width: parent.colW + 14; label: "波特率"; model: ["9600","19200","38400","57600","115200"]; index: 4 }
                        ConnectionChoice { id: bits; width: parent.colW - 6; label: "数据位"; model: ["5","6","7","8"]; index: 3 }
                        ConnectionChoice { id: parity; width: parent.colW - 4; label: "校验"; model: ["无","奇","偶"] }
                        ConnectionChoice { id: stop; width: parent.width - baud.width - bits.width - parity.width - 24; label: "停止位"; model: ["1","2"] }
                    }
                    Row {
                        width: parent.width; spacing: 8; visible: backend.index === 1
                        ConnectionField {
                            id: host; width: parent.width - 36; label: "远端电脑 IP"
                            input.placeholderText: "例如 192.168.1.100"; input.maximumLength: 64
                        }
                        Tool {
                            y: host.height - host.input.height; width: 28; height: host.input.height
                            glyph: 32; hint: "查找远端电源"; enabled: !!host.text.trim() && !powerController.pending
                            onClicked: powerController.submit({ type: "discover", host: host.text.trim() })
                        }
                    }
                    ConnectionField {
                        id: pairing; width: parent.width; label: "配对码"; visible: backend.index === 1
                        input.placeholderText: "输入远端显示的配对码"; input.maximumLength: 16
                        input.font.capitalization: Font.AllUppercase
                        input.onAccepted: if (connPrimaryBtn.enabled) connPrimaryBtn.clicked()
                    }
                    Text {
                        width: parent.width; visible: backend.index === 1 && !!powerController.discovered.host
                        wrapMode: Text.Wrap; font.family: uiFontFamily; font.pixelSize: 13
                        color: powerController.discovered.ok ? theme.accent : theme.danger
                        text: powerController.discovered.ok ? (powerController.discovered.message || "") : (powerController.discovered.error || "")
                    }
                    Text {
                        width: parent.width; visible: backend.index === 0 && !!sessions.scanError
                        color: theme.danger; wrapMode: Text.Wrap; font.family: uiFontFamily; font.pixelSize: 13
                        text: sessions.scanError
                    }
                    Text {
                        width: parent.width; visible: backend.index === 0
                        wrapMode: Text.Wrap; color: theme.muted; font.family: uiFontFamily; font.pixelSize: 12
                        text: "提示：本次连接会关闭 CH1、CH2、CH3 正在提供的输出，并清零三路设定值。"
                    }
                }
                Text {
                    width: parent.width; visible: !!powerController.notice; text: powerController.notice
                    textFormat: Text.PlainText; wrapMode: Text.Wrap; font.family: uiFontFamily; font.pixelSize: 13
                    color: powerController.notice.indexOf("失败") >= 0 || powerController.notice.indexOf("未") >= 0 ? theme.danger : theme.muted
                }
            }
        }
        Item {
            anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
            height: 36
            Tool {
                anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
                visible: unlocked; label: "关闭 Test"; selected: true; ink: theme.danger
                onClicked: { editing = false; powerController.submit({ type: "lock" }) }
            }
            Row {
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                Tool { label: "取消"; selected: true; onClicked: connection.close() }
                Tool {
                    id: connPrimaryBtn
                    visible: !unlocked || (!connected && !powerController.remote)
                    label: !unlocked ? "开启 Test" : "连接"
                    primary: enabled; selected: !enabled
                    enabled: !unlocked
                        ? (password.text.length > 0 && !powerController.pending)
                        : (backend.index === 0 ? (port.index >= 0 && !sessions.scanning && !powerController.pending)
                                               : (!!host.text.trim() && !!pairing.text.trim() && !powerController.pending))
                    onClicked: {
                        if (!unlocked) {
                            powerController.submit({ type: "unlock", password: password.text })
                            password.text = ""
                        } else if (backend.index === 0) {
                            pane.submit({
                                type: "connect",
                                port: sessions.portNames[port.index],
                                baud: Number(baud.input.currentText),
                                dataBits: bits.index + 5,
                                parity: parity.index,
                                stopBits: stop.index * 2
                            })
                        } else {
                            pane.submit({ type: "pair", host: host.text.trim(), code: pairing.text.trim().toUpperCase() })
                            pairing.text = ""
                        }
                    }
                }
            }
        }
    }

    // Top Header
    readonly property bool narrowHeader: pane.width < 420
    Item {
        id: headerArea
        x: 16; y: 14
        width: parent.width - 32
        height: pane.narrowHeader ? 54 : 36
        Row {
            id: titleRow
            height: 36; spacing: 8
            Icon { anchors.verticalCenter: parent.verticalCenter; width: 18; height: width; glyph: 5; toolbar: true; white: theme.dark }
            Text { text: (powerController && (powerController.card.alias || powerController.card.address)) || "IT6332A"; font: titleFont; color: theme.ink; anchors.verticalCenter: parent.verticalCenter }
        }
        Text {
            visible: !pane.narrowHeader
            anchors.left: titleRow.right; anchors.leftMargin: 10
            anchors.right: connectBtn.left; anchors.rightMargin: 10
            anchors.verticalCenter: titleRow.verticalCenter
            elide: Text.ElideRight; textFormat: Text.PlainText
            text: pane.headerStatusText
            font.family: uiFontFamily; font.pixelSize: 13
            color: pane.headerStatusDanger ? theme.danger : theme.muted
        }
        Text {
            visible: pane.narrowHeader
            x: 0; y: 34; width: Math.max(0, connectBtn.x - 10)
            elide: Text.ElideRight; textFormat: Text.PlainText
            text: pane.headerStatusText
            font.family: uiFontFamily; font.pixelSize: 12
            color: pane.headerStatusDanger ? theme.danger : theme.muted
        }
        Tool {
            id: connectBtn
            anchors.right: parent.right; y: 0; height: 36
            label: connected || powerController.remote ? "断开" : "连接"
            primary: !connected && !powerController.remote
            selected: connected || powerController.remote
            enabled: !powerController.card.changing && (!powerController.pending || connected)
            onClicked: connected || powerController.remote ? pane.submit({ type: "disconnect" }) : pane.showConnection()
        }
    }

    // Tab bar + Self-test
    Flow {
        id: tabs
        x: 16; y: headerArea.y + headerArea.height + 10
        width: parent.width - 32
        spacing: pane.width < 380 ? 6 : 8
        Repeater {
            model: ["监测", "自动化", "日志"]
            Tool { height: 32; label: modelData; selected: pane.tab === index; onClicked: pane.tab = index }
        }
        Tool {
            height: 32; label: "一键自检"; selected: true
            enabled: pane.ready && pane.outputsOff && !editing && !pane.monitor.active
            onClicked: {
                if (powerController.remote) {
                    pane.ask("请断开负载并核对接线。远程自检将通过远程连接切换独立模式，逐路以 1 V / 0.1 A 上下电、验证远程禁止 batch 越权拦截，再对 CH1 进行 2 V / 0.15 A 上下电。完成后清零，原参数不会恢复。确认开始？",
                             { type: "selfTest", confirmed: true })
                } else if (pane.snapshot.pairingCode) {
                    pane.ask("请断开负载并核对接线。开始本地自检将先停止当前电源共享，切换独立模式，逐路以 1 V / 0.1 A 上电，再通过本机回环对 CH1 进行 2 V / 0.15 A 上下电。完成后清零，原参数不会恢复。确认开始？",
                             { type: "selfTest", confirmed: true })
                } else {
                    pane.ask("请断开负载并核对接线。自检将切换独立模式，逐路以 1 V / 0.1 A 上电，再通过本机回环对 CH1 进行 2 V / 0.15 A 上下电。完成后清零，原参数不会恢复。确认开始？",
                             { type: "selfTest", confirmed: true })
                }
            }
        }
        Tool {
            height: 32; selected: true
            visible: pane.hasReport && !pane.checking
            label: pane.selfTest.passed ? (pane.selfTest.remote ? "远程自检通过" : "自检通过") : (pane.selfTest.remote ? "远程自检中止" : "自检中止")
            ink: pane.selfTest.passed ? theme.accent : theme.danger
            onClicked: report.open()
        }
        Tool {
            height: 32; selected: true
            visible: connected && !powerController.remote && !!pane.snapshot.pairingCode
            label: "配对码 " + (pane.snapshot.pairingCode || "")
            ink: theme.accent
            hint: "点击复制远程配对码"
            onClicked: {
                powerController.copyPairingCode()
                statusPopup.show("已复制配对码：" + pane.snapshot.pairingCode)
            }
        }
        Tool {
            height: 32; selected: true
            visible: connected && !powerController.remote && !pane.snapshot.pairingCode && !pane.checking
            label: "共享电源"
            hint: "开启远程共享并显示配对码"
            onClicked: pane.ask("共享服务的客户端可以查看电源状态。读写模式下，配对后可远程上下电。仅在可信网络开启。", { type: "share" })
        }
    }
    Rectangle { id: topRule; x: 16; y: tabs.y + tabs.height + 10; width: parent.width - 32; height: theme.hairline; color: theme.border }

    readonly property bool twoRowAutoFooter: pane.tab === 1 && pane.width < 440
    readonly property int footerHeight: twoRowAutoFooter ? 132 : 92

    Flickable {
        id: body
        x: 16
        y: topRule.y + 10
        width: parent.width - 32
        height: Math.max(48, parent.height - y - pane.footerHeight - 16)
        contentHeight: form.implicitHeight + 8
        contentWidth: width
        clip: true; boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar { id: bodyScroll }

        Column {
            id: form
            width: body.width - (bodyScroll.visible ? 12 : 0)
            spacing: 12

            // ==================== TAB 0: 监测 ====================
            Column {
                visible: pane.tab === 0
                width: parent.width
                spacing: 12

                // Mode + Clear / Set / Save bar
                Item {
                    id: modeBar
                    readonly property bool narrow: width < 520
                    width: parent.width
                    height: narrow ? 64 : 28
                    Row {
                        id: modeLeftRow
                        width: modeBar.narrow ? parent.width : Math.max(150, parent.width - modeActionRow.width - 12)
                        height: 28; spacing: 8
                        Text {
                            height: 28; verticalAlignment: Text.AlignVCenter
                            text: "工作模式"; color: theme.ink
                            font.family: uiFontFamily; font.pixelSize: 14
                        }
                        ConnectionChoice {
                            id: modeBox
                            width: modeBar.narrow ? (parent.width - 64) : Math.min(200, Math.max(96, parent.width - 64))
                            showLabel: false; label: "工作模式"
                            model: ["独立", "CH1＋CH2 并联", "CH1＋CH2 串联", "跟踪"]
                            index: Math.max(0, pane.modes.indexOf(pane.modeName))
                            enabled: ready && !editing
                            input.onActivated: function(row) {
                                var actual = Math.max(0, pane.modes.indexOf(pane.modeName))
                                index = actual
                                if (row !== actual) pane.ask("切换模式将关闭三路输出并保持下电。请核对接线。", { type: "mode", mode: pane.modes[row] })
                            }
                        }
                    }
                    Row {
                        id: modeActionRow
                        x: modeBar.narrow ? 0 : (modeBar.width - width)
                        y: modeBar.narrow ? 36 : 0
                        width: modeBar.narrow ? modeBar.width : implicitWidth
                        spacing: 8
                        readonly property int btnW: modeBar.narrow ? Math.floor((modeBar.width - 16) / 3) : 68
                        Tool {
                            width: parent.btnW; height: 28; label: "清空"; selected: true
                            enabled: ready && !editing
                            onClicked: pane.ask("清空将关闭输出并清除三路设定参数，是否继续？", { type: "clear" })
                        }
                        Tool {
                            id: setParamsBtn
                            width: parent.btnW; height: 28; label: editing ? "取消" : "设置"; selected: true
                            enabled: editing || (ready && !powerController.remote && pane.selected.length > 0 && pane.outputsOff)
                            onClicked: { editing = !editing; problem = "" }
                        }
                        Tool {
                            width: parent.btnW; height: 28; label: "保存"
                            primary: editing && ready && !powerController.remote && pane.outputsOff
                            selected: !primary
                            enabled: editing && ready && !powerController.remote && pane.outputsOff
                            onClicked: pane.save()
                        }
                    }
                    MouseArea {
                        visible: powerController.remote
                        x: modeActionRow.x + setParamsBtn.x
                        y: modeActionRow.y + setParamsBtn.y
                        width: setParamsBtn.width * 2 + modeActionRow.spacing
                        height: setParamsBtn.height
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                        AppToolTip {
                            visible: parent.containsMouse
                            text: "电压和限流仅支持在直连电源的本机修改，远程端可查看状态并执行上下电及循环任务"
                        }
                    }
                }

                // Channel Cards (3-col when >= 780px, 1-col when narrow)
                Flow {
                    id: channelGrid
                    width: parent.width
                    spacing: 12
                    readonly property int cols: width >= 780 ? 3 : 1
                    readonly property int colW: Math.floor((width - (cols - 1) * 12) / cols)
                    readonly property int cardH: colW >= 440 ? 144 : 180
                    Repeater {
                        id: rows
                        model: 3
                        RoundedBox {
                            id: channel
                            readonly property var ch: pane.channels[index] || ({})
                            readonly property var ch2: pane.channels[1] || ({})
                            readonly property bool combined: pane.combineCh12 && index === 0
                            readonly property bool trackingFollower: pane.modeName === "tracking" && index === 1
                            readonly property int flag: (pane.syncCh12 && index < 2) ? 3 : (1 << index)
                            readonly property string name: combined ? "CH1＋CH2" : ("CH" + (index + 1))
                            readonly property bool marked: !!(mask & flag)
                            readonly property real maxV: index === 2 ? 5 : (combined && pane.modeName === "series") ? 60 : 30
                            readonly property real maxA: index === 2 ? 3 : (combined && pane.modeName === "parallel") ? 12 : 6
                            readonly property var measVoltage: {
                                if (!connected) return null
                                if (!combined) return ch.voltage
                                if (typeof ch.voltage !== "number" || typeof ch2.voltage !== "number") return null
                                return pane.modeName === "series" ? (ch.voltage + ch2.voltage) : ch.voltage
                            }
                            readonly property var measCurrent: {
                                if (!connected) return null
                                if (!combined) return ch.current
                                if (typeof ch.current !== "number" || typeof ch2.current !== "number") return null
                                return pane.modeName === "parallel" ? (ch.current + ch2.current) : ch.current
                            }
                            readonly property var measPower: {
                                if (!connected) return null
                                if (!combined) return ch.power
                                if (typeof ch.power !== "number" || typeof ch2.power !== "number") return null
                                return ch.power + ch2.power
                            }
                            readonly property var mergedOutput: {
                                if (!connected) return null
                                if (!combined) return ch.output
                                return ch.output === ch2.output ? ch.output : null
                            }
                            readonly property bool offUnconfirmed: pane.channelUnconfirmed(index, combined)
                            readonly property bool protectedFlag: !!(ch.deviceProtection && ch.deviceProtection.enabled) ||
                                (combined && !!(ch2.deviceProtection && ch2.deviceProtection.enabled))
                            readonly property real oldV: Number(ch.setVoltage || 0) + (combined && pane.modeName === "series" ? Number(ch2.setVoltage || 0) : 0)
                            readonly property real oldA: Number(ch.setCurrent || 0) + (combined && pane.modeName === "parallel" ? Number(ch2.setCurrent || 0) : 0)
                            readonly property bool hasSetV: connected && typeof ch.setVoltage === "number" && (!combined || pane.modeName !== "series" || typeof ch2.setVoltage === "number")
                            readonly property bool hasSetA: connected && typeof ch.setCurrent === "number" && (!combined || pane.modeName !== "parallel" || typeof ch2.setCurrent === "number")
                            readonly property alias volts: v.text
                            readonly property alias amps: a.text
                            readonly property bool inlineInputs: width >= 440

                            visible: !(pane.combineCh12 && index === 1)
                            width: channelGrid.cols === 1 ? channelGrid.width : (combined ? channelGrid.colW * 2 + 12 : channelGrid.colW)
                            height: channelGrid.cardH
                            color: theme.panel; radius: theme.cardRadius
                            borderWidth: theme.hairline; borderColor: theme.border

                            CompactCheck {
                                x: 14; y: 10; height: 24; text: channel.name; checked: channel.marked
                                enabled: connected && !editing && !running && !powerController.pending
                                onClicked: mask ^= channel.flag
                            }
                            Text {
                                anchors.right: parent.right; anchors.rightMargin: 16; y: 13
                                font.family: uiFontFamily; font.pixelSize: 13
                                color: channel.offUnconfirmed || channel.mergedOutput === true ? theme.danger : theme.muted
                                text: (pane.snapshot.readbackStale && connected ? "上次 · " : "") +
                                      (channel.offUnconfirmed ? "未知"
                                       : !connected ? "未连接"
                                       : channel.mergedOutput === true ? "输出中"
                                       : channel.mergedOutput === false ? "已关闭" : "未知") +
                                      (channel.protectedFlag ? " · 保护" : "")
                            }
                            Row {
                                x: 16; y: 42; width: parent.width - 32
                                Repeater {
                                    model: [
                                        ["电压（V）", channel.measVoltage],
                                        ["电流（A）", channel.measCurrent],
                                        ["功率（W）", channel.measPower]
                                    ]
                                    Column {
                                        width: (channel.width - 32) / 3; spacing: 4
                                        Text { text: modelData[0]; font.pixelSize: 12; font.family: uiFontFamily; color: theme.muted }
                                        Text {
                                            width: parent.width; elide: Text.ElideRight
                                            text: pane.value(modelData[1])
                                            font.pixelSize: 20; font.family: monoFontFamily; color: theme.ink
                                        }
                                    }
                                }
                            }
                            // Setpoint inputs (inline when wide, stacked when narrow)
                            Item {
                                x: 16; y: 102; width: parent.width - 32; height: channel.inlineInputs ? 28 : 64
                                readonly property int halfW: Math.floor((width - 12) / 2)
                                readonly property int vLblW: channel.combined && pane.modeName === "series" ? 84 : 88
                                readonly property int aLblW: channel.combined && pane.modeName === "parallel" ? 104 : 88
                                Text {
                                    x: 0; y: 0; width: parent.vLblW; height: 28; verticalAlignment: Text.AlignVCenter
                                    text: channel.combined && pane.modeName === "series" ? "总电压（V）" : "设定电压（V）"
                                    font.pixelSize: 13; font.family: uiFontFamily; color: theme.muted
                                }
                                TextField {
                                    id: v
                                    x: parent.vLblW; y: 0
                                    width: Math.max(48, (channel.inlineInputs ? parent.halfW : parent.width) - parent.vLblW)
                                    height: 28; leftPadding: 8; rightPadding: 8; topPadding: 0; bottomPadding: 0
                                    verticalAlignment: TextInput.AlignVCenter; selectByMouse: true
                                    font.family: monoFontFamily; font.pixelSize: 14
                                    enabled: editing && channel.marked && !channel.trackingFollower && ready
                                    color: enabled ? theme.ink : theme.muted
                                    background: RoundedBox {
                                        radius: theme.fieldRadius
                                        color: v.enabled ? theme.field : theme.raised
                                        borderWidth: theme.hairline
                                        borderColor: v.activeFocus ? theme.accent : theme.border
                                    }
                                    text: channel.hasSetV ? pane.value(channel.oldV) : "—"
                                    Connections { target: channel; function onOldVChanged() { if (!pane.editing) v.text = channel.hasSetV ? pane.value(channel.oldV) : "—" } }
                                    Connections { target: channel; function onHasSetVChanged() { if (!pane.editing) v.text = channel.hasSetV ? pane.value(channel.oldV) : "—" } }
                                    Connections { target: pane; function onEditingChanged() { v.text = channel.hasSetV ? pane.value(channel.oldV) : "—" } }
                                }
                                Text {
                                    x: channel.inlineInputs ? (parent.halfW + 12) : 0
                                    y: channel.inlineInputs ? 0 : 36
                                    width: parent.aLblW; height: 28; verticalAlignment: Text.AlignVCenter
                                    text: channel.combined && pane.modeName === "parallel" ? "总电流限值（A）" : "电流限值（A）"
                                    font.pixelSize: 13; font.family: uiFontFamily; color: theme.muted
                                }
                                TextField {
                                    id: a
                                    x: (channel.inlineInputs ? (parent.halfW + 12) : 0) + parent.aLblW
                                    y: channel.inlineInputs ? 0 : 36
                                    width: Math.max(48, (channel.inlineInputs ? (parent.width - parent.halfW - 12) : parent.width) - parent.aLblW)
                                    height: 28; leftPadding: 8; rightPadding: 8; topPadding: 0; bottomPadding: 0
                                    verticalAlignment: TextInput.AlignVCenter; selectByMouse: true
                                    font.family: monoFontFamily; font.pixelSize: 14
                                    enabled: editing && channel.marked && !channel.trackingFollower && ready
                                    color: enabled ? theme.ink : theme.muted
                                    background: RoundedBox {
                                        radius: theme.fieldRadius
                                        color: a.enabled ? theme.field : theme.raised
                                        borderWidth: theme.hairline
                                        borderColor: a.activeFocus ? theme.accent : theme.border
                                    }
                                    text: channel.hasSetA ? pane.value(channel.oldA) : "—"
                                    Connections { target: channel; function onOldAChanged() { if (!pane.editing) a.text = channel.hasSetA ? pane.value(channel.oldA) : "—" } }
                                    Connections { target: channel; function onHasSetAChanged() { if (!pane.editing) a.text = channel.hasSetA ? pane.value(channel.oldA) : "—" } }
                                    Connections { target: pane; function onEditingChanged() { a.text = channel.hasSetA ? pane.value(channel.oldA) : "—" } }
                                }
                            }
                        }
                    }
                }

                // Live Trend Section (V2.0.32 Parity)
                Column {
                    width: parent.width; spacing: 10; topPadding: 4
                    Text { text: "实时趋势"; font.family: uiFontFamily; font.pixelSize: 15; font.weight: Font.DemiBold; color: theme.ink }
                    Flow {
                        width: parent.width; spacing: 8
                        Tool {
                            height: 28; selected: true
                            label: pane.trendPaused ? "继续显示" : "暂停显示"
                            onClicked: pane.trendPaused = !pane.trendPaused
                        }
                        Tool {
                            height: 28; selected: true; label: "清空趋势"
                            enabled: pane.trendHistory.length > 0
                            onClicked: {
                                pane.trendHistory = []
                                pane.lastSampleStamp = ""
                                pane.requestChartsRepaint()
                            }
                        }
                        Tool {
                            height: 28; selected: true; label: "导出 CSV"
                            visible: !powerController.remote
                            enabled: connected && !powerController.pending
                            onClicked: powerController.exportLog(true)
                        }
                        Row {
                            height: 28; spacing: 6
                            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "采样"; font.family: uiFontFamily; font.pixelSize: 14; color: theme.muted }
                            ConnectionChoice {
                                id: sampleChoice
                                width: 92; showLabel: false; label: "采样间隔"
                                model: ["1 秒", "2 秒", "5 秒", "10 秒"]
                                enabled: ready
                                input.onActivated: function(idx) {
                                    pane.submit({ type: "interval", milliseconds: [1000, 2000, 5000, 10000][idx] })
                                }
                            }
                        }
                    }
                    Flow {
                        width: parent.width; spacing: 12
                        readonly property bool sideBySide: width >= 460
                        readonly property int chartW: sideBySide ? Math.floor((width - 12) / 2) : width
                        RoundedBox {
                            width: parent.chartW; height: 188
                            color: theme.panel; radius: theme.cardRadius
                            borderWidth: theme.hairline; borderColor: theme.border
                            Item {
                                x: 12; y: 8; width: parent.width - 24; height: 22
                                Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: "电压（V）"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted }
                                Row {
                                    anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                                    Repeater {
                                        model: [["CH1", theme.accent], ["CH2", theme.ink], ["CH3", theme.muted]]
                                        Row {
                                            spacing: 3
                                            Rectangle { width: 7; height: 7; radius: 3.5; color: modelData[1]; anchors.verticalCenter: parent.verticalCenter }
                                            Text { text: modelData[0]; font.family: monoFontFamily; font.pixelSize: 11; color: theme.muted }
                                        }
                                    }
                                }
                            }
                            Canvas {
                                id: voltageChart
                                x: 12; y: 36; width: parent.width - 24; height: parent.height - 48
                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    var w = width, h = height
                                    if (w <= 4 || h <= 4) return
                                    ctx.strokeStyle = theme.border.toString()
                                    ctx.lineWidth = 1
                                    for (var g = 0; g <= 4; ++g) {
                                        var gy = Math.round((h - 2) * g / 4) + 0.5
                                        ctx.beginPath()
                                        ctx.moveTo(0, gy)
                                        ctx.lineTo(w, gy)
                                        ctx.stroke()
                                    }
                                    var hist = pane.trendHistory
                                    if (!hist || hist.length === 0) return
                                    var maxVal = 0.001
                                    for (var i = 0; i < hist.length; ++i) {
                                        for (var c = 0; c < 3; ++c) {
                                            var val = hist[i][c].v
                                            if (typeof val === "number" && val > maxVal) maxVal = val
                                        }
                                    }
                                    var colors = [theme.accent.toString(), theme.ink.toString(), theme.muted.toString()]
                                    var denom = Math.max(1, hist.length - 1)
                                    for (var ch = 0; ch < 3; ++ch) {
                                        ctx.strokeStyle = colors[ch]
                                        ctx.fillStyle = colors[ch]
                                        ctx.lineWidth = 1.6
                                        ctx.beginPath()
                                        var started = false
                                        var pts = 0
                                        var lastX = 0, lastY = 0
                                        for (var idx = 0; idx < hist.length; ++idx) {
                                            var v = hist[idx][ch].v
                                            if (typeof v !== "number") { started = false; continue }
                                            var px = hist.length === 1 ? w : (w * idx / denom)
                                            var py = (h - 2) * (1 - Math.max(0, Math.min(1, v / maxVal))) + 1
                                            if (!started) { ctx.moveTo(px, py); started = true }
                                            else ctx.lineTo(px, py)
                                            lastX = px; lastY = py; ++pts
                                        }
                                        if (pts >= 2) ctx.stroke()
                                        else if (pts === 1) { ctx.beginPath(); ctx.arc(lastX, lastY, 2.5, 0, Math.PI * 2); ctx.fill() }
                                    }
                                }
                            }
                            Text {
                                anchors.centerIn: voltageChart
                                visible: pane.trendHistory.length === 0
                                text: "等待采样数据"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted
                            }
                        }
                        RoundedBox {
                            width: parent.chartW; height: 188
                            color: theme.panel; radius: theme.cardRadius
                            borderWidth: theme.hairline; borderColor: theme.border
                            Item {
                                x: 12; y: 8; width: parent.width - 24; height: 22
                                Text { anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter; text: "电流（A）"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted }
                                Row {
                                    anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                                    Repeater {
                                        model: [["CH1", theme.accent], ["CH2", theme.ink], ["CH3", theme.muted]]
                                        Row {
                                            spacing: 3
                                            Rectangle { width: 7; height: 7; radius: 3.5; color: modelData[1]; anchors.verticalCenter: parent.verticalCenter }
                                            Text { text: modelData[0]; font.family: monoFontFamily; font.pixelSize: 11; color: theme.muted }
                                        }
                                    }
                                }
                            }
                            Canvas {
                                id: currentChart
                                x: 12; y: 36; width: parent.width - 24; height: parent.height - 48
                                onWidthChanged: requestPaint()
                                onHeightChanged: requestPaint()
                                onPaint: {
                                    var ctx = getContext("2d")
                                    ctx.clearRect(0, 0, width, height)
                                    var w = width, h = height
                                    if (w <= 4 || h <= 4) return
                                    ctx.strokeStyle = theme.border.toString()
                                    ctx.lineWidth = 1
                                    for (var g = 0; g <= 4; ++g) {
                                        var gy = Math.round((h - 2) * g / 4) + 0.5
                                        ctx.beginPath()
                                        ctx.moveTo(0, gy)
                                        ctx.lineTo(w, gy)
                                        ctx.stroke()
                                    }
                                    var hist = pane.trendHistory
                                    if (!hist || hist.length === 0) return
                                    var maxVal = 0.001
                                    for (var i = 0; i < hist.length; ++i) {
                                        for (var c = 0; c < 3; ++c) {
                                            var val = hist[i][c].a
                                            if (typeof val === "number" && val > maxVal) maxVal = val
                                        }
                                    }
                                    var colors = [theme.accent.toString(), theme.ink.toString(), theme.muted.toString()]
                                    var denom = Math.max(1, hist.length - 1)
                                    for (var ch = 0; ch < 3; ++ch) {
                                        ctx.strokeStyle = colors[ch]
                                        ctx.fillStyle = colors[ch]
                                        ctx.lineWidth = 1.6
                                        ctx.beginPath()
                                        var started = false
                                        var pts = 0
                                        var lastX = 0, lastY = 0
                                        for (var idx = 0; idx < hist.length; ++idx) {
                                            var v = hist[idx][ch].a
                                            if (typeof v !== "number") { started = false; continue }
                                            var px = hist.length === 1 ? w : (w * idx / denom)
                                            var py = (h - 2) * (1 - Math.max(0, Math.min(1, v / maxVal))) + 1
                                            if (!started) { ctx.moveTo(px, py); started = true }
                                            else ctx.lineTo(px, py)
                                            lastX = px; lastY = py; ++pts
                                        }
                                        if (pts >= 2) ctx.stroke()
                                        else if (pts === 1) { ctx.beginPath(); ctx.arc(lastX, lastY, 2.5, 0, Math.PI * 2); ctx.fill() }
                                    }
                                }
                            }
                            Text {
                                anchors.centerIn: currentChart
                                visible: pane.trendHistory.length === 0
                                text: "等待采样数据"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted
                            }
                        }
                    }
                }
            }

            // ==================== TAB 1: 自动化 ====================
            RoundedBox {
                visible: pane.tab === 1
                width: parent.width
                height: autoCol.implicitHeight + 32
                color: theme.panel; radius: theme.cardRadius
                borderWidth: theme.hairline; borderColor: theme.border

                Column {
                    id: autoCol
                    x: 16; y: 16; width: parent.width - 32
                    spacing: 14

                    // Cycle timing fields (seconds, V2.0.32 parity)
                    Flow {
                        width: parent.width; spacing: 12
                        readonly property int cols: width >= 420 ? 2 : 1
                        readonly property int fieldW: cols === 2 ? Math.floor((width - 12) / 2) : width
                        ConnectionField {
                            id: onSec; width: parent.fieldW; label: "上电时长（秒）"; text: "5"
                            input.validator: DoubleValidator { bottom: 0; top: 604800; decimals: 3; notation: DoubleValidator.StandardNotation }
                            input.onEditingFinished: pane.persistTaskDefaults()
                        }
                        ConnectionField {
                            id: offSec; width: parent.fieldW; label: "断电等待（秒）"; text: "5"
                            input.validator: DoubleValidator { bottom: 0; top: 604800; decimals: 3; notation: DoubleValidator.StandardNotation }
                            input.onEditingFinished: pane.persistTaskDefaults()
                        }
                        ConnectionField {
                            id: cycleCount; width: parent.fieldW; label: "循环次数"; text: "10"
                            input.validator: IntValidator { bottom: 1; top: 1000000 }
                            input.onEditingFinished: pane.persistTaskDefaults()
                        }
                    }

                    // Automation options (V2.0.32 parity)
                    Column {
                        width: parent.width; spacing: 8
                        Text { text: "自动化测试选项"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted }
                        Flow {
                            width: parent.width; spacing: 10
                            CompactCheck {
                                id: kwEnableCheck
                                height: 32; text: "启用关键字检测"
                                checked: pane.linked
                                enabled: !running && !pane.monitor.active && !powerController.remote
                                onClicked: { pane.linked = checked; pane.persistTaskDefaults() }
                            }
                            Tool {
                                height: 32; label: "关键字配置"; selected: true
                                enabled: !pane.monitor.active
                                onClicked: rules.open()
                            }
                            Tool {
                                height: 32; label: "继续测试"; primary: true
                                visible: !!pane.monitor.paused
                                onClicked: powerController.resumeKeywords()
                            }
                        }
                    }

                    // Keyword Statistics Card (V2.0.32 parity)
                    RoundedBox {
                        visible: pane.linked || !!pane.monitor.active
                        width: parent.width
                        height: kwCardCol.implicitHeight + 24
                        color: theme.window; radius: theme.fieldRadius
                        borderWidth: theme.hairline; borderColor: theme.border
                        Column {
                            id: kwCardCol
                            x: 12; y: 12; width: parent.width - 24
                            spacing: 8
                            Text { text: "关键字统计"; font.family: uiFontFamily; font.pixelSize: 13; font.weight: Font.DemiBold; color: theme.muted }
                            Text {
                                visible: text.length > 0
                                width: parent.width; wrapMode: Text.Wrap; textFormat: Text.PlainText
                                font.family: uiFontFamily; font.pixelSize: 12
                                color: powerController.remote ? theme.danger : theme.muted
                                text: powerController.remote
                                    ? "启用关键字检测需要本机 RS232 电源连接"
                                    : pane.monitor.active
                                      ? ("终端：" + (pane.monitor.target || "—") + "  ·  第 " + (pane.monitor.round || 0) + " 轮" +
                                         (pane.monitor.paused ? "  ·  已暂停" : pane.monitor.timedOut ? "  ·  上电超时" : pane.monitor.ready ? "  ·  上电完成" : ""))
                                      : (pane.monitor.message || (rules.config.rules.length ? ("已配置 " + rules.config.rules.length + " 条规则") : "尚未配置关键字规则"))
                            }
                            // Table Header
                            RoundedBox {
                                width: parent.width; height: 28; radius: theme.itemRadius
                                color: theme.raised; borderWidth: 0
                                Row {
                                    anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8
                                    Text { width: Math.max(80, parent.width - 216); height: 28; verticalAlignment: Text.AlignVCenter; text: "规则"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted }
                                    Text { width: 48; height: 28; verticalAlignment: Text.AlignVCenter; text: "命中"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted }
                                    Text { width: 52; height: 28; verticalAlignment: Text.AlignVCenter; text: "未命中"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted }
                                    Text { width: 48; height: 28; verticalAlignment: Text.AlignVCenter; text: "写入"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted }
                                    Text { width: 68; height: 28; verticalAlignment: Text.AlignVCenter; text: "状态"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted }
                                }
                            }
                            Text {
                                visible: !rules.config.rules || rules.config.rules.length === 0
                                width: parent.width; horizontalAlignment: Text.AlignHCenter
                                topPadding: 6; bottomPadding: 6
                                text: "点击「关键字配置」添加检测规则"; font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted
                            }
                            Repeater {
                                model: rules.config.rules || []
                                Rectangle {
                                    readonly property var cnt: (pane.monitor.counts && pane.monitor.counts[index]) ? pane.monitor.counts[index] : ({ hits: 0, misses: 0, written: 0, failed: 0 })
                                    width: kwCardCol.width; height: 28; radius: theme.itemRadius
                                    color: index % 2 === 1 ? theme.raised : "transparent"
                                    Row {
                                        anchors.fill: parent; anchors.leftMargin: 8; anchors.rightMargin: 8
                                        Text {
                                            width: Math.max(80, parent.width - 216); height: 28; verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight; textFormat: Text.PlainText
                                            text: modelData.keyword || ("规则 " + (index + 1))
                                            font.family: uiFontFamily; font.pixelSize: 12; color: theme.ink
                                        }
                                        Text {
                                            width: 48; height: 28; verticalAlignment: Text.AlignVCenter
                                            text: String(cnt.hits || 0)
                                            font.family: monoFontFamily; font.pixelSize: 12
                                            color: (cnt.hits || 0) > 0 ? theme.accent : theme.ink
                                        }
                                        Text {
                                            width: 52; height: 28; verticalAlignment: Text.AlignVCenter
                                            text: String(cnt.misses || 0)
                                            font.family: monoFontFamily; font.pixelSize: 12
                                            color: (cnt.misses || 0) > 0 ? theme.danger : theme.ink
                                        }
                                        Text {
                                            width: 48; height: 28; verticalAlignment: Text.AlignVCenter
                                            text: String(cnt.written || 0)
                                            font.family: monoFontFamily; font.pixelSize: 12; color: theme.ink
                                        }
                                        Text {
                                            width: 68; height: 28; verticalAlignment: Text.AlignVCenter
                                            elide: Text.ElideRight
                                            text: (cnt.failed || 0) > 0 ? ("失败 " + cnt.failed)
                                                  : (cnt.hits || 0) > 0 ? "已命中"
                                                  : pane.monitor.active ? "等待中" : "已就绪"
                                            font.family: uiFontFamily; font.pixelSize: 12
                                            color: (cnt.failed || 0) > 0 ? theme.danger : (cnt.hits || 0) > 0 ? theme.accent : theme.muted
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Task Status Card (V2.0.32 parity)
                    RoundedBox {
                        width: parent.width
                        height: taskCardCol.implicitHeight + 24
                        color: theme.window; radius: theme.fieldRadius
                        borderWidth: theme.hairline; borderColor: theme.border
                        Column {
                            id: taskCardCol
                            x: 12; y: 12; width: parent.width - 24
                            spacing: 6
                            Text { text: "任务状态"; font.family: uiFontFamily; font.pixelSize: 13; font.weight: Font.DemiBold; color: theme.muted }
                            Text {
                                width: parent.width; wrapMode: Text.Wrap; textFormat: Text.PlainText
                                font.family: uiFontFamily; font.pixelSize: 14
                                color: pane.snapshot.error ? theme.danger : theme.ink
                                text: {
                                    if (pane.snapshot.error) return String(pane.snapshot.error)
                                    var t = pane.taskInfo
                                    if (t.type === "recover") {
                                        if (t.running) return "断电等待 · " + Math.ceil((Number(t.remainingMs || 0)) / 1000) + " 秒"
                                        return t.phase === "on_confirmed" ? "上电已确认" : "恢复已停止"
                                    }
                                    if (t.running) {
                                        var stateLabel = (t.paused || pane.monitor.paused) ? "已暂停" : "运行中"
                                        return stateLabel + " · 第 " + (Number(t.completed || 0) + 1) + " / " + (Number(t.count || 1)) + " 轮"
                                    }
                                    return "未运行"
                                }
                            }
                            Text {
                                visible: pane.recovering
                                width: parent.width; wrapMode: Text.Wrap
                                font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted
                                text: "确认断电后等待满 10 秒，再上电并读取设备启动日志。"
                            }
                        }
                    }
                }
            }

            // ==================== TAB 2: 日志 ====================
            RoundedBox {
                visible: pane.tab === 2
                width: parent.width
                height: logCol.implicitHeight + 32
                color: theme.panel; radius: theme.cardRadius
                borderWidth: theme.hairline; borderColor: theme.border

                Column {
                    id: logCol
                    x: 16; y: 16; width: parent.width - 32
                    spacing: 12

                    Flow {
                        width: parent.width; spacing: 8
                        Tool {
                            height: 32; selected: true; label: "测量 CSV"
                            visible: !powerController.remote
                            enabled: connected && !powerController.pending
                            onClicked: powerController.exportLog(true)
                        }
                        Tool {
                            height: 32; selected: true; label: "导出日志"
                            visible: !powerController.remote
                            enabled: connected && !powerController.pending
                            onClicked: powerController.exportLog(false)
                        }
                        Tool {
                            height: 32; selected: true
                            visible: connected && !powerController.remote
                            enabled: !pane.checking
                            label: pane.snapshot.pairingCode ? "停止共享电源" : "共享本机电源"
                            onClicked: {
                                if (pane.snapshot.pairingCode) pane.submit({ type: "unshare" })
                                else pane.ask("共享服务的客户端可以查看电源状态。读写模式下，配对后可远程上下电。仅在可信网络开启。", { type: "share" })
                            }
                        }
                        Tool {
                            height: 32; selected: true
                            visible: pane.hasReport && !pane.checking
                            label: pane.selfTest.passed ? "自检通过" : "自检中止"
                            ink: pane.selfTest.passed ? theme.accent : theme.danger
                            onClicked: report.open()
                        }
                    }

                    Row {
                        visible: connected && !!pane.snapshot.pairingCode
                        spacing: 8
                        Text { text: "远程配对码"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted; anchors.verticalCenter: parent.verticalCenter }
                        RoundedBox {
                            width: pairCodeTxt.implicitWidth + 16; height: 24; radius: theme.itemRadius
                            color: theme.raised; borderWidth: theme.hairline; borderColor: theme.border
                            Text {
                                id: pairCodeTxt; anchors.centerIn: parent
                                text: pane.snapshot.pairingCode || ""
                                font.family: monoFontFamily; font.pixelSize: 13; font.weight: Font.Bold; color: theme.accent
                            }
                        }
                    }

                    Text {
                        visible: connected
                        width: parent.width; elide: Text.ElideRight; textFormat: Text.PlainText
                        font.family: uiFontFamily; font.pixelSize: 12; color: theme.muted
                        text: (pane.snapshot.simulation ? "模拟设备 · " : "") + (pane.snapshot.remoteHost || "本地") + "  " + (pane.snapshot.identity || "")
                    }

                    Text { text: "操作记录"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: Font.DemiBold; color: theme.ink; topPadding: 4 }

                    Text {
                        visible: !unlocked || !(pane.snapshot.records && pane.snapshot.records.length > 0)
                        width: parent.width; topPadding: 8; bottomPadding: 8
                        text: "暂无操作记录"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
                    }

                    Repeater {
                        model: unlocked ? (pane.snapshot.records || []).slice(-12).reverse() : []
                        Column {
                            width: logCol.width; spacing: 3
                            readonly property bool hasUnconfirmed: !!(modelData.unconfirmedChannels && modelData.unconfirmedChannels.length > 0)
                            Rectangle { visible: index > 0; width: parent.width; height: theme.hairline; color: theme.border }
                            Text {
                                topPadding: index > 0 ? 6 : 0
                                width: parent.width; elide: Text.ElideRight; textFormat: Text.PlainText
                                font.family: uiFontFamily; font.pixelSize: 13; color: theme.ink
                                text: (modelData.timestamp || "") + " · " + (modelData.operation || "")
                            }
                            Text {
                                bottomPadding: 4
                                width: parent.width; wrapMode: Text.WrapAnywhere; textFormat: Text.PlainText
                                font.family: uiFontFamily; font.pixelSize: 12
                                color: parent.hasUnconfirmed ? theme.danger : theme.muted
                                text: (modelData.source || "local") + " · " +
                                      (parent.hasUnconfirmed ? ("输出未知 " + modelData.unconfirmedChannels.map(function(c){ return "CH" + c }).join(" ") + " · ") : "") +
                                      (modelData.result || "")
                            }
                        }
                    }
                }
            }
        }
    }

    // ==================== FOOTER ====================
    Rectangle {
        id: footerRule
        x: 16; y: parent.height - pane.footerHeight - 10
        width: parent.width - 32; height: theme.hairline; color: theme.border
    }

    Item {
        x: 16; y: footerRule.y + 8
        width: parent.width - 32; height: 28
        CompactCheck {
            id: recoveryCheck
            height: 28
            text: pane.width < 400 ? "允许 AI 恢复" : "允许 AI 恢复关联串口"
            enabled: connected && !powerController.remote && pane.selected.length > 0 && pane.recoveryEligible
            onClicked: {
                powerController.setRecoveryBinding(checked, pane.recoveryTarget ? pane.recoveryTarget.address : "", pane.selected)
            }
        }
        MouseArea {
            id: recoveryHover
            anchors.fill: recoveryCheck; hoverEnabled: true; acceptedButtons: Qt.NoButton
            AppToolTip {
                visible: recoveryHover.containsMouse
                text: recoveryCheck.enabled
                    ? ("允许 AI 对已勾选通道执行断电恢复（关联串口：" + (pane.recoveryTarget ? pane.recoveryTarget.address : "") + "）")
                    : "需连接本机电源、勾选通道，并在右侧选择已连接的串口终端"
            }
        }
    }

    // Tab 0 & Tab 2 Footer: status text + PowerOn / PowerOff
    Item {
        visible: pane.tab !== 1
        x: 16; anchors.bottom: parent.bottom; anchors.bottomMargin: 14
        width: parent.width - 32; height: 36
        Text {
            id: powerNotice
            anchors.left: parent.left; anchors.verticalCenter: parent.verticalCenter
            width: Math.max(0, outputButtons.x - 12)
            maximumLineCount: 2; elide: Text.ElideRight; wrapMode: Text.WrapAnywhere
            textFormat: Text.PlainText; font.family: uiFontFamily; font.pixelSize: 13
            color: pane.footerStatusColor
            text: pane.footerStatusText
            AppToolTip { visible: noticeHover.containsMouse && powerNotice.truncated; text: powerNotice.text }
            MouseArea { id: noticeHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        }
        Row {
            id: outputButtons
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Tool {
                height: 36; label: "上电"
                primary: enabled; selected: !enabled
                enabled: pane.saved
                onClicked: pane.submit({ type: "output", channels: pane.selected, enabled: true })
            }
            Tool {
                height: 36
                label: checking ? "停止自检" : recovering ? "停止恢复" : running ? "停止并掉电" : "下电"
                enabled: connected; ink: enabled ? theme.danger : theme.muted; selected: true
                onClicked: pane.submit(checking || running
                    ? { type: "stop" }
                    : { type: "output", channels: pane.selected.length ? pane.selected : [1, 2, 3], enabled: false })
            }
        }
    }

    // Tab 1 Footer: Start / Stop / Save / Load (V2.0.32 4-button layout)
    Grid {
        visible: pane.tab === 1
        x: 16; anchors.bottom: parent.bottom; anchors.bottomMargin: 14
        width: parent.width - 32
        columns: pane.twoRowAutoFooter ? 2 : 4
        columnSpacing: 10; rowSpacing: 8
        readonly property int btnW: Math.floor((width - (columns - 1) * columnSpacing) / columns)
        Tool {
            width: parent.btnW; height: 36; label: "开始测试"
            primary: enabled; selected: !enabled
            enabled: pane.saved && !pane.monitor.active && onSec.input.acceptableInput && offSec.input.acceptableInput && cycleCount.input.acceptableInput && (!pane.linked || !powerController.remote)
            onClicked: pane.startAutomationTest()
        }
        Tool {
            width: parent.btnW; height: 36; label: "停止并掉电"
            selected: true; enabled: connected; ink: enabled ? theme.danger : theme.muted
            onClicked: pane.submit({ type: "stop" })
        }
        Tool {
            width: parent.btnW; height: 36; label: "保存"; selected: true
            onClicked: {
                var err = powerController.saveTaskFile({
                    channels: pane.selected,
                    onSeconds: onSec.text.trim() || "5",
                    offSeconds: offSec.text.trim() || "5",
                    count: cycleCount.text.trim() || "10",
                    keywordEnabled: pane.linked,
                    keywords: rules.config
                })
                if (err) pane.problem = err
            }
        }
        Tool {
            width: parent.btnW; height: 36; label: "载入"; selected: true
            enabled: !pane.monitor.active
            onClicked: {
                var res = powerController.loadTaskFile()
                if (!res || Object.keys(res).length === 0) return
                if (res.error) { pane.problem = res.error; return }
                pane.problem = ""
                onSec.text = String(res.onSeconds || "5")
                offSec.text = String(res.offSeconds || "5")
                cycleCount.text = String(res.count || "10")
                if (res.keywords && res.keywords.rules) rules.config = res.keywords
                pane.linked = !!res.keywordEnabled
                pane.mask = Number(res.channels || 0)
            }
        }
    }
}
