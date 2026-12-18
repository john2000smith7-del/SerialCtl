import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: pane
    clip: true
    readonly property var snapshot: powerController.state
    readonly property bool unlocked: powerController.authorized
    readonly property bool connected: unlocked && !!pane.snapshot.connected
    readonly property var selfTest: powerController.selfTest
    readonly property bool checking: !!selfTest.running
    readonly property bool hasReport: connected && selfTest.target === pane.snapshot.connectionId && !!selfTest.lines
    readonly property bool running: connected && !!pane.snapshot.task && !!pane.snapshot.task.running
    readonly property bool ready: connected && !running && !powerController.pending && !pane.snapshot.readbackStale
    readonly property var modes: ["independent", "parallel", "series", "tracking"]
    readonly property bool grouped: connected && pane.snapshot.mode !== "independent"
    readonly property var channels: pane.snapshot.channels || []
    readonly property bool outputsOff: channels.length === 3 && channels.every(function(c) { return c.output === false })
    property bool linked: false
    property int tab: 0
    property var monitorTarget: null
    property bool longLines: false
    readonly property var monitor: powerController.keyword
    PowerRules { id: rules; onApplied: { powerController.clearKeywordResult(); pane.linked = true } }
    property bool editing: false
    property int mask: 0
    property string problem: ""
    readonly property var selected: [1,2,3].filter(function(n) { return mask & (1 << (n-1)) })
    readonly property bool saved: ready && !editing && selected.length > 0 && selected.every(function(n) {
        var ch = channels[n-1]
        return ch && ch.paramsConfirmed && typeof ch.setVoltage === "number" && typeof ch.setCurrent === "number"
    })
    readonly property string identity: connected ? pane.snapshot.connectionId + "/" + pane.snapshot.mode : ""
    onIdentityChanged: { mask = 0; editing = false; linked = false; rules.close(); confirm.close(); problem = "" }
    onVisibleChanged: {
        if (visible && unlocked && !connected) sessions.refreshPorts()
        if (!visible && connection) { rules.close(); connection.close(); editing = false; confirm.close() }
    }
    onUnlockedChanged: if (unlocked) sessions.refreshPorts()
    onConnectedChanged: if (connected) connection.close()
    onTabChanged: if (body) body.contentY=0
    function showConnection() { if (unlocked && !connected) sessions.refreshPorts(); connection.open() }
    function submit(cmd) {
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
    function save() {
        var settings = [], warnings = []
        for (var i = 0; i < 3; ++i) {
            var row = rows.itemAt(i)
            if (!row.visible || !row.marked) continue
            var v = Number(row.volts), a = Number(row.amps)
            if (!/^(?:[0-9]+\.?[0-9]*|\.[0-9]+)$/.test(row.volts) ||
                !/^(?:[0-9]+\.?[0-9]*|\.[0-9]+)$/.test(row.amps) || v > row.maxV || a > row.maxA) {
                problem = row.name + " 范围为 0–" + row.maxV + " V，0–" + row.maxA + " A"
                return
            }
            if (v >= 5 || v - row.oldV > 1) warnings.push(row.name + " " + v + " V")
            settings.push({channels: row.combined ? [1,2] : [i+1], voltage:v, current:a})
        }
        var cmd = {type:"batch", mode:pane.snapshot.mode, settings:settings}
        if (warnings.length) ask("检测到高压或较大升压（" + warnings.join("、") + "）。请核对负载安全，确认写入并锁定？", cmd)
        else { submit(cmd); editing = false }
    }
    Popup {
        id: confirm
        property var boundSession
        property string message
        property var command
        anchors.centerIn: parent
        width: Math.min(376, pane.width - 20)
        height: question.implicitHeight + 84
        padding: 16
        modal: true
        focus: true
        background: Rectangle { color: theme.panel; radius: 10; border.color: theme.border }
        Text {
            id: question; width: parent.width; text: confirm.message
            textFormat: Text.PlainText; color: theme.ink; wrapMode: Text.Wrap
        }
        Row {
            anchors.bottom: parent.bottom
            Tool { label: "取消"; selected: true; width: confirm.availableWidth / 2; onClicked: confirm.close() }
            Tool {
                width: confirm.availableWidth / 2; label: "确认"; ink: theme.danger
                enabled: pane.ready && (!confirm.command ||
                    (confirm.command.type !== "batch" && confirm.command.type !== "selfTest") || pane.outputsOff)
                onClicked: {
                    if (confirm.command.type === "task") {
                        if (confirm.boundSession && confirm.boundSession === sessions.current && confirm.boundSession.connected)
                            powerController.startKeywords(confirm.boundSession,confirm.command,rules.config)
                        else pane.problem = "终端已变化，请重新启动循环"
                    } else pane.submit(confirm.command)
                    editing = false
                    confirm.close()
                }
            }
        }
    }
    Popup {
        id: report
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(490,parent.width - 32)
        height: Math.min(390,parent.height - 32)
        modal: true; focus: true; padding: 18
        background: Rectangle { color: theme.panel; radius: 10; border.color: theme.border }
        Text { text: "电源自检记录"; color: theme.ink; font.bold: true; font.pixelSize: 18 }
        ScrollView {
            anchors.fill: parent; anchors.topMargin: 40; anchors.bottomMargin: 44; clip: true
            Text {
                width: report.availableWidth; color: theme.ink; wrapMode: Text.WrapAnywhere
                textFormat: Text.PlainText; lineHeight: 1.4
                text: (pane.selfTest.lines || []).join("\n")
            }
        }
        Tool { anchors.bottom: parent.bottom; anchors.right: parent.right; width: 80; primary: true; label: "关闭"; onClicked: report.close() }
    }
    Popup {
        id: connection
        parent: Overlay.overlay; anchors.centerIn: parent
        width: Math.min(436,root.width-32); height: Math.min(parent.height-24,connectionForm.implicitHeight+32)
        modal: true; focus: true; padding: 16
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        onOpened: if (!unlocked) password.input.forceActiveFocus()
        onClosed: { password.text=""; pairing.text="" }
        ScrollView {
            anchors.fill: parent; clip: true
            Column {
                id: connectionForm; width: connection.availableWidth; spacing: 12
                Text { text: "连接电源"; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 18; font.bold: true }
            Column {
                visible: !unlocked
                width: parent.width
                spacing: 14
                Text {
                    width: parent.width; wrapMode: Text.Wrap; color: theme.muted
                    text: "本地密码验证仅在本次运行生效。开启 Test 不会连接设备或改变输出。关闭 Test 将断开通信，设备可能仍在输出。"
                }
                ConnectionField {
                    id: password; label: "Test 密码"; width: Math.min(parent.width, 300)
                    input.echoMode: TextInput.Password; input.maximumLength: 128
                    input.onAccepted: if (authorize.enabled) authorize.clicked()
                }
                Tool {
                    id: authorize; label: "开启 Test"; width: 120; primary: enabled; selected: true
                    enabled: password.text.length > 0 && !powerController.pending
                    onClicked: { powerController.submit({type:"unlock", password:password.text}); password.text = "" }
                }
            }
            Column {
                visible: unlocked && !connected && !powerController.remote
                width: parent.width; spacing: 12; enabled: !powerController.pending
                ConnectionChoice { id: backend; label: "连接方式"; model: ["本地串口", "远程电源"] }
                Row {
                    spacing: 6; visible: backend.index === 0
                    ConnectionChoice { id: port; label: "串口"; model: sessions.ports; width: Math.min(connectionForm.width - 38, 300) }
                    Tool { y: port.height-port.input.height; height: port.input.height; glyph: 14; hint: "刷新串口列表"
                           enabled: !sessions.scanning; onClicked: sessions.refreshPorts() }
                }
                Flow {
                    width: parent.width; spacing: 8; visible: backend.index === 0
                    ConnectionChoice { id: baud; width: 109; label: "波特率"; model: ["9600","19200","38400","57600","115200"]; index: 4 }
                    ConnectionChoice { id: bits; width: 85; label: "数据位"; model: ["5","6","7","8"]; index: 3 }
                    ConnectionChoice { id: parity; width: 82; label: "校验"; model: ["无","奇","偶"] }
                    ConnectionChoice { id: stop; width: 85; label: "停止位"; model: ["1","2"] }
                }
                ConnectionField { id: host; label: "远程 IP"; visible: backend.index === 1 }
                ConnectionField { id: pairing; label: "远程配对码"; visible: backend.index === 1; input.echoMode: TextInput.Password }
                Tool {
                    label: "连接"; width: 108; primary: enabled; selected: true
                    enabled: backend.index === 0 ? port.index >= 0 && !sessions.scanning : !!host.text.trim() && !!pairing.text
                    onClicked: {
                        if (backend.index === 0)
                            pane.submit({type:"connect",port:sessions.portNames[port.index],baud:Number(baud.input.currentText),
                                         dataBits:bits.index+5,parity:parity.index,stopBits:stop.index*2})
                        else { pane.submit({type:"pair",host:host.text.trim(),code:pairing.text}); pairing.text = "" }
                    }
                }
                Text { width: parent.width; color: theme.muted; wrapMode: Text.Wrap; text: backend.index === 0 ? sessions.scanError : "请使用远端当前连接显示的配对码。" }
            }
                Text {
                    width: parent.width; visible: !!powerController.notice; text: powerController.notice
                    textFormat: Text.PlainText; wrapMode: Text.Wrap; color: theme.muted
                }
                Row {
                    width: parent.width; spacing: 8; layoutDirection: Qt.RightToLeft
                    Tool { width: 80; label: "关闭"; onClicked: connection.close() }
                    Tool { width: 105; label: "关闭 Test"; ink: theme.danger; enabled: unlocked && !boardTest.fullRun
                           onClicked: { editing=false; powerController.submit({type:"lock"}) } }
                }
            }
        }
    }
    Row {
        x: 15; y: 15; height: 36; spacing: 8
        Icon { anchors.verticalCenter: parent.verticalCenter; width: 18; height: width; glyph: 5; toolbar: true; white: theme.dark }
        Text { text: "IT6332A"; font.family: uiFontFamily; font.bold: true; font.pixelSize: 18; color: theme.ink; anchors.verticalCenter: parent.verticalCenter }
        Text { text: connected ? "已连接" : powerController.remote ? "连接中" : "未连接"; font.family: uiFontFamily; font.pixelSize: 13;
               color: theme.muted; anchors.verticalCenter: parent.verticalCenter }
    }
    Tool {
        anchors.right: parent.right; anchors.rightMargin: 15; y: 15; width: 96; height: 36
        label: connected || powerController.remote ? "断开" : "连接"
        primary: !connected && !powerController.remote
        enabled: !boardTest.fullRun && !powerController.card.changing && (!powerController.pending || connected)
        onClicked: connected || powerController.remote ? pane.submit({type:"disconnect"}) : pane.showConnection()
    }
    Row {
        id: tabs; x: 15; y: 63; spacing: pane.width<380 ? 4 : 10
        Repeater {
            model: ["监测","自动化","日志"]
            Tool { width: 56; height: 32; label: modelData; selected: pane.tab===index; onClicked: pane.tab=index }
        }
        Tool {
            width: 88; height: 32; label: "一键自检"; selected: true
            enabled: pane.ready && pane.outputsOff && !powerController.remote && !editing && !pane.monitor.active
            onClicked: {
                if (pane.snapshot.pairingCode) { pane.problem="请先停止共享电源"; return }
                pane.ask("请断开负载并核对接线。自检将切换独立模式，逐路以 1 V / 0.1 A 上电，再通过本机回环对 CH1 进行 2 V / 0.15 A 上下电。完成后清零，原参数不会恢复。确认开始？",
                         {type:"selfTest",confirmed:true})
            }
        }
    }
    Rectangle { x: 15; y: 99; width: parent.width-30; height: 1; color: theme.border }
    Flickable {
        id: body
        anchors.fill: parent
        anchors.topMargin: 107
        anchors.leftMargin: 15; anchors.rightMargin: 15
        anchors.bottomMargin: 108
        contentHeight: form.implicitHeight
        contentWidth: width
        clip: true; boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        Column {
            id: form
            width: body.width-12
            spacing: 12
            Column {
                width: parent.width; spacing: 12
                Text {
                    width: parent.width; elide: Text.ElideRight; color: theme.muted; textFormat: Text.PlainText; visible: connected && pane.tab===2
                    text: (pane.snapshot.simulation ? "模拟设备 · " : "") + (pane.snapshot.remoteHost || "本地") + "  " + (pane.snapshot.identity || "")
                }
                Row {
                    visible: connected && pane.tab===2 && !powerController.remote && serialSharing.active
                    spacing: 12
                    Tool {
                        width: 136; selected: true; enabled: !pane.checking
                        label: pane.snapshot.pairingCode ? "停止共享电源" : "共享本机电源"
                        onClicked: {
                            if (pane.snapshot.pairingCode) pane.submit({type:"unshare"})
                            else pane.ask("共享服务的客户端可以查看电源状态。读写模式下，配对后可远程上下电。仅在可信网络开启。", {type:"share"})
                        }
                    }
                    Text { y: 6; text: pane.snapshot.pairingCode ? "配对码  " + pane.snapshot.pairingCode : ""; color: theme.ink }
                }
                Row {
                    visible: pane.tab===0; width: parent.width; spacing: 8
                    Text { width: 68; height: 28; verticalAlignment: Text.AlignVCenter; text: "工作模式"; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 15 }
                    ConnectionChoice {
                        id: modeBox; width: parent.width-76; showLabel: false; label: "工作模式"
                        model: ["独立","并联","串联","跟踪"]
                        index: Math.max(0,pane.modes.indexOf(pane.snapshot.mode)); enabled: ready && !editing
                        input.onActivated: function(row) {
                            const actual=Math.max(0,pane.modes.indexOf(pane.snapshot.mode))
                            index=actual
                            if (row!==actual) pane.ask("切换模式将关闭三路输出并保持下电。请核对接线。",{type:"mode",mode:pane.modes[row]})
                        }
                    }
                }
                Row {
                    visible: pane.tab===0; width: parent.width; spacing: 8; bottomPadding: 8
                    Tool { width: (parent.width-16)/3; height: 28; label: "清空"; selected: true; enabled: ready && !editing
                           onClicked: pane.ask("清空将关闭输出并清除参数，是否继续？",{type:"clear"}) }
                    Tool { width: (parent.width-16)/3; height: 28; label: editing ? "取消" : "设置"; selected: true
                           enabled: editing || (ready && pane.selected.length>0 && pane.outputsOff)
                           onClicked: { editing=!editing; problem="" } }
                    Tool { width: (parent.width-16)/3; height: 28; label: "保存"; selected: true; enabled: editing && ready && pane.outputsOff; onClicked: pane.save() }
                }
                Tool { width: 106; selected: true; visible: pane.tab===2 && pane.hasReport && !pane.checking
                           label: pane.selfTest.passed ? "自检通过" : "自检中止"
                           ink: pane.selfTest.passed ? theme.accent : theme.danger
                           onClicked: report.open() }
                Repeater {
                    id: rows
                    model: 3
                    Rectangle {
                        id: channel
                        readonly property var ch: pane.channels[index] || ({})
                        readonly property bool combined: grouped && index === 0
                        readonly property int flag: combined ? 3 : (1 << index)
                        readonly property string name: combined ? "CH1+2" : "CH" + (index+1)
                        readonly property bool marked: !!(mask & flag)
                        readonly property real maxV: index === 2 ? 5 : combined && pane.snapshot.mode === "series" ? 60 : 30
                        readonly property real maxA: index === 2 ? 3 : combined && pane.snapshot.mode === "parallel" ? 12 : 6
                        readonly property real oldV: Number(ch.setVoltage || 0) + (combined && pane.snapshot.mode === "series" ? Number(channels[1].setVoltage || 0) : 0)
                        readonly property real oldA: Number(ch.setCurrent || 0) + (combined && pane.snapshot.mode === "parallel" ? Number(channels[1].setCurrent || 0) : 0)
                        readonly property alias volts: v.text
                        readonly property alias amps: a.text
                        visible: pane.tab===0 && !(grouped && index===1)
                        width: form.width; height: 144; color: theme.panel; radius: 12
                        border.color: theme.border
                        CompactCheck {
                            x: 10; y: 8; height: 24; text: channel.name; checked: channel.marked
                            enabled: connected && !editing && !running && !powerController.pending
                            onClicked: mask ^= channel.flag
                        }
                        Row {
                            anchors.right: parent.right; anchors.rightMargin: 14; y: 13; spacing: 6
                            Repeater {
                                model: channel.combined ? 2 : 1
                                Text {
                                    property var item: pane.channels[channel.combined ? index : channel.ch.channel - 1] || ({})
                                    color: item.output === true ? theme.danger : theme.muted
                                    text: !connected ? "未连接" : (channel.combined ? "CH"+(index+1)+" " : "") + (item.output === true ? "输出" : item.output === false ? "关闭" : "未知")
                                          + (item.deviceProtection && item.deviceProtection.enabled ? " · 保护" : "")
                                    font.pixelSize: 13
                                }
                            }
                        }
                        Row {
                            x: 15; y: 43; width: parent.width-30
                            Repeater {
                                model: [["电压（V）",channel.ch.voltage],["电流（A）",channel.ch.current],["功率（W）",channel.ch.power]]
                                Column {
                                    width: (channel.width-30)/3; spacing: 7
                                    Text { text: modelData[0]; font.pixelSize: 13; font.family: uiFontFamily; color: theme.muted }
                                    Text { text: pane.value(modelData[1]); font.pixelSize: 18; font.family: uiFontFamily; color: theme.ink }
                                }
                            }
                        }
                        Row {
                            x: 15; y: 103; width: parent.width-30; spacing: 5
                            Text { id: voltsLabel; text: parent.width<330 ? "电压（V）" : "设定电压（V）"; width: parent.width<330 ? 60 : 85;
                                   y: 6; font.pixelSize: 13; font.family: uiFontFamily; color: theme.muted }
                            TextField {
                                id: v; width: Math.max(18,(parent.width-voltsLabel.width-ampsLabel.width-15)/2); height: 28; padding: 5; selectByMouse: true
                                enabled: editing && channel.marked && ready
                                color: theme.ink; background: Rectangle { radius: 6; color: theme.field; border.color: v.activeFocus ? theme.accent : theme.border }
                                text: connected ? pane.value(channel.oldV) : "—"
                                Connections { target: channel; function onOldVChanged() { if (!pane.editing) v.text = pane.value(channel.oldV) } }
                                Connections { target: pane; function onEditingChanged() { v.text = pane.value(channel.oldV) } }
                            }
                            Text { id: ampsLabel; text: parent.width<330 ? "限流（A）" : "电流限值（A）"; width: parent.width<330 ? 60 : 96;
                                   y: 6; font.pixelSize: 13; font.family: uiFontFamily; color: theme.muted }
                            TextField {
                                id: a; width: v.width; height: 28; padding: 5; selectByMouse: true
                                enabled: editing && channel.marked && ready
                                color: theme.ink; background: Rectangle { radius: 6; color: theme.field; border.color: a.activeFocus ? theme.accent : theme.border }
                                text: connected ? pane.value(channel.oldA) : "—"
                                Connections { target: channel; function onOldAChanged() { if (!pane.editing) a.text = pane.value(channel.oldA) } }
                                Connections { target: pane; function onEditingChanged() { a.text = pane.value(channel.oldA) } }
                            }
                        }
                    }
                }
                Row {
                    visible: pane.tab===1
                    spacing: 8
                    ConnectionField { id: onMs; label: "上电 ms"; width: 104; text: "1000"; input.validator: IntValidator { bottom: 100; top: 604800000 } }
                    ConnectionField { id: offMs; label: "下电 ms"; width: 104; text: "1000"; input.validator: IntValidator { bottom: 100; top: 604800000 } }
                    ConnectionField { id: count; label: "循环次数"; width: 103; text: "1"; input.validator: IntValidator { bottom: 1; top: 1000000 } }
                }
                Flow {
                    visible: pane.tab===1
                    width: parent.width; spacing: 8
                    Tool {
                        width: 106; label: "开始循环"; selected: true
                        enabled: pane.saved && !pane.monitor.active && onMs.input.acceptableInput && offMs.input.acceptableInput && count.input.acceptableInput
                        onClicked: {
                            var cmd = {type:"task",channels:pane.selected,onMs:Number(onMs.text),offMs:Number(offMs.text),count:Number(count.text)}
                            if (!pane.linked || powerController.remote) { pane.submit(cmd); return }
                            if (!sessions.current.connected) { pane.problem = "请先连接要联动的终端"; return }
                            pane.problem = ""
                            confirm.boundSession = sessions.current
                            pane.ask("将 " + rules.config.rules.length + " 条规则绑定到 " + sessions.current.address +
                                     "。切换终端后，命令仍发送到此会话。确认开始循环？",cmd)
                        }
                    }
                    Tool { width: 112; label: linked ? "编辑关键词" : "关键词联动"; visible: !powerController.remote
                           enabled: pane.ready && !pane.monitor.active; onClicked: rules.open() }
                    Tool { width: 94; label: "取消联动"; visible: linked && !running && !pane.monitor.active
                           onClicked: pane.linked = false }
                    Tool { width: 94; label: "继续循环"; primary: true; visible: !!pane.monitor.paused
                           onClicked: powerController.resumeKeywords() }
                }
                Text {
                    visible: pane.tab===1
                    color: theme.muted; width: parent.width; wrapMode: Text.Wrap; textFormat: Text.PlainText
                    text: (running ? "已完成 " + (pane.snapshot.task.completed || 0) + " / " + pane.snapshot.task.count :
                        linked ? "已启用 " + rules.config.rules.length + " 条规则" : "选择通道并保存参数后可启动") +
                        (pane.monitor.active ? "  ·  " + pane.monitor.target + "  第 " + (pane.monitor.round || 0) + " 轮" +
                        (pane.monitor.paused ? "  已暂停" : pane.monitor.timedOut ? "  上电超时" : pane.monitor.ready ? "  上电完成" : "") :
                        linked && pane.monitor.message ? "  ·  " + pane.monitor.message : "")
                }
                Repeater {
                    model: pane.tab===1 && linked ? (pane.monitor.counts || []) : []
                    Text { width: parent.width; wrapMode: Text.Wrap; color: modelData.failed ? theme.danger : theme.muted
                           text: "规则 " + (index+1) + "    命中 " + modelData.hits + "    未命中 " + modelData.misses +
                                 "    写入 " + modelData.written + "    失败 " + modelData.failed }
                }
                Flow {
                    visible: pane.tab===2
                    width: parent.width; spacing: 6
                    ConnectionChoice { id: sample; width: 110; label: "采样间隔"; model: ["1 秒","2 秒","5 秒","10 秒"] }
                    Tool { y: 22; label: "应用"; width: 58; enabled: ready; onClicked: pane.submit({type:"interval",milliseconds:[1000,2000,5000,10000][sample.index]}) }
                    Tool { y: 22; label: "导出日志"; width: 84; visible: !powerController.remote; onClicked: powerController.exportLog(false) }
                    Tool { y: 22; label: "CSV"; width: 56; visible: !powerController.remote; onClicked: powerController.exportLog(true) }
                }
            }
            Repeater {
                model: pane.tab===2 && unlocked ? (pane.snapshot.records || []).slice(-12).reverse() : []
                Text {
                    width: form.width; color: theme.muted; font.pixelSize: 13
                    textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
                    text: modelData.timestamp + "  " + modelData.operation + "  " + modelData.result
                }
            }
        }
    }
    Rectangle { x: 15; y: parent.height-107; width: parent.width-30; height: 1; color: theme.border }
    CompactCheck {
        x: 12; y: parent.height-95; height: 28; text: "允许 AI 恢复关联串口"; enabled: false
    }
    Text {
        x: 15; anchors.bottom: parent.bottom; anchors.bottomMargin: 17
        width: Math.max(0,outputButtons.x-x-10); maximumLineCount: 2; elide: Text.ElideRight; wrapMode: Text.WrapAnywhere
        textFormat: Text.PlainText; font.family: uiFontFamily; font.pixelSize: 13
        color: problem || pane.snapshot.unconfirmedPowerOff || pane.snapshot.error || pane.snapshot.readbackStale ? theme.danger : theme.muted
        text: (pane.snapshot.unconfirmedPowerOff ? "输出未确认，请检查硬件。 " : "") +
              (pane.snapshot.readbackStale ? "读数过期。 " : "") +
              (pane.checking ? "正在自检" : problem || pane.snapshot.error || powerController.notice || (connected ? "已连接" : "未连接"))
        ToolTip.visible: noticeHover.containsMouse && truncated; ToolTip.text: text
        MouseArea { id: noticeHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
    }
    Row {
        id: outputButtons; anchors.right: parent.right; anchors.rightMargin: 15
        anchors.bottom: parent.bottom; anchors.bottomMargin: 15; spacing: 12
        Tool { width: pane.width<380 ? 72 : 96; height: 36; label: "上电"; primary: enabled; selected: !enabled
               enabled: pane.saved; onClicked: pane.submit({type:"output",channels:pane.selected,enabled:true}) }
        Tool { width: pane.width<380 ? 72 : 96; height: 36; label: checking ? "停止自检" : running ? "停止循环" : "下电";
               enabled: connected; ink: enabled ? theme.danger : theme.muted; selected: true
               onClicked: pane.submit(checking || running ? {type:"stop"} : {type:"output",channels:pane.selected.length ? pane.selected : [1,2,3],enabled:false}) }
    }
}
