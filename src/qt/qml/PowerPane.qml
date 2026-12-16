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
        if (!visible) { rules.close(); password.text = ""; pairing.text = ""; editing = false; confirm.close() }
    }
    onUnlockedChanged: if (unlocked) sessions.refreshPorts()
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
    Row {
        x: 14; y: 10; spacing: 6
        Text { text: "IT6332A"; font.bold: true; color: theme.ink; height: 32; verticalAlignment: Text.AlignVCenter }
        Tool {
            width: 110
            label: unlocked ? "关闭 Test" : "Test 未授权"
            ink: unlocked ? theme.danger : theme.muted
            enabled: unlocked
            onClicked: { editing = false; powerController.submit({type:"lock"}) }
        }
        Tool {
            width: 72; visible: connected || powerController.remote
            enabled: !boardTest.fullRun && !powerController.card.changing
            selected: true; label: "断开"
            onClicked: pane.submit({type:"disconnect"})
        }
    }
    Tool {
        anchors.right: parent.right; anchors.rightMargin: 12; y: 10
        label: "×"; hint: "返回终端"
        onClicked: { root.powerVisible = false; root.focusTerminal() }
    }
    Text {
        id: banner
        x: 16; y: 49; width: parent.width - 32
        textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
        color: problem || pane.snapshot.error || pane.snapshot.unconfirmedPowerOff || pane.snapshot.readbackStale ? theme.danger : theme.accent
        text: pane.checking ? ("正在自检  " + ((pane.selfTest.lines || []).slice(-1)[0] || "核对设备")) :
              (pane.snapshot.unconfirmedPowerOff ? "输出未确认，请检查硬件。 " : "") +
              (pane.snapshot.readbackStale ? "读数过期。 " : "") +
              (problem || pane.snapshot.error || powerController.notice ||
                (hasReport ? pane.selfTest.lines.slice(-1)[0] : connected ? "电源已连接" : "电源连接默认关闭"))
        maximumLineCount: 3; elide: Text.ElideRight
    }
    Flickable {
        anchors.fill: parent
        anchors.topMargin: banner.y + banner.height + 10
        anchors.leftMargin: 16; anchors.rightMargin: 16
        anchors.bottomMargin: pane.connected ? 51 : 10
        contentHeight: form.implicitHeight + 8
        contentWidth: Math.max(width, 345)
        clip: true; boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        Column {
            id: form
            width: parent.width
            spacing: 12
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
                    ConnectionChoice { id: port; label: "串口"; model: sessions.ports; width: Math.min(form.width - 93, 300) }
                    Tool { y: 22; width: 86; label: "重新查找"; enabled: !sessions.scanning; onClicked: sessions.refreshPorts() }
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
            Column {
                width: parent.width; spacing: 8; visible: connected
                Text {
                    width: parent.width; elide: Text.ElideRight; color: theme.muted; textFormat: Text.PlainText
                    text: (pane.snapshot.simulation ? "模拟设备 · " : "") + (pane.snapshot.remoteHost || "本地") + "  " + (pane.snapshot.identity || "")
                }
                Row {
                    visible: !powerController.remote && serialSharing.active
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
                Flow {
                    width: parent.width; spacing: 4
                    Repeater {
                        model: ["独立","并联","串联","跟踪"]
                        Tool {
                            width: 62; label: modelData; selected: pane.snapshot.mode === pane.modes[index]
                            enabled: ready && !editing && !selected
                            onClicked: pane.ask("切换模式将关闭三路输出并保持下电。请确认接线符合" + modelData + "模式。",
                                                {type:"mode",mode:pane.modes[index]})
                        }
                    }
                    Tool { width: 64; label: "清空"; enabled: ready && !editing
                           onClicked: pane.ask("清空将关闭输出并清除参数，是否继续？",{type:"clear"}) }
                    Tool {
                        width: 96; label: "一键自检"; visible: !powerController.remote
                        enabled: pane.ready && pane.outputsOff && !editing && !pane.monitor.active
                        onClicked: {
                            if (pane.snapshot.pairingCode) { pane.problem = "请先停止共享电源"; return }
                            pane.ask("请断开负载并核对接线。自检将切换独立模式，逐路以 1 V / 0.1 A 上电，再通过本机回环对 CH1 进行 2 V / 0.15 A 上下电。完成后清零，原参数不会恢复。确认开始？",
                                     {type:"selfTest",confirmed:true})
                        }
                    }
                    Tool { width: 106; selected: true; visible: pane.hasReport && !pane.checking
                           label: pane.selfTest.passed ? "自检通过" : "自检中止"
                           ink: pane.selfTest.passed ? theme.accent : theme.danger
                           onClicked: report.open() }
                }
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
                        visible: !(grouped && index === 1)
                        width: form.width; height: 88; color: theme.panel; radius: 10
                        border.color: marked ? theme.accent : theme.border
                        Tool {
                            x: 4; y: 8; width: 92; label: (channel.marked ? "✓ " : "") + channel.name
                            ink: channel.marked ? theme.accent : theme.ink
                            enabled: !editing && !running && !powerController.pending
                            onClicked: mask ^= channel.flag
                        }
                        Row {
                            x: 98; y: 7; spacing: 6
                            Repeater {
                                model: channel.combined ? 2 : 1
                                Text {
                                    property var item: pane.channels[channel.combined ? index : channel.ch.channel - 1] || ({})
                                    color: item.output === true ? theme.danger : theme.muted
                                    text: (channel.combined ? "CH"+(index+1)+" " : "") + (item.output === true ? "输出" : item.output === false ? "关闭" : "未知")
                                          + (item.deviceProtection && item.deviceProtection.enabled ? " · 保护" : "")
                                    font.pixelSize: 13
                                }
                            }
                        }
                        Text {
                            x: 98; y: 28; width: parent.width - 104; color: theme.ink; font.pixelSize: 13
                            text: pane.value(channel.ch.voltage) + " V    " + pane.value(channel.ch.current) + " A    " + pane.value(channel.ch.power) + " W"
                        }
                        Text {
                            x: 12; y: 55; color: theme.muted; font.pixelSize: 13
                            text: channel.ch.paramsConfirmed ? "已锁定" : "未锁定"
                        }
                        Row {
                            x: 98; y: 48; spacing: 5
                            TextField {
                                id: v; width: 86; height: 30; padding: 5; selectByMouse: true
                                enabled: editing && channel.marked && ready
                                color: theme.ink; background: Rectangle { radius: 6; color: theme.field; border.color: v.activeFocus ? theme.accent : theme.border }
                                text: pane.value(channel.oldV)
                                Connections { target: channel; function onOldVChanged() { if (!pane.editing) v.text = pane.value(channel.oldV) } }
                                Connections { target: pane; function onEditingChanged() { v.text = pane.value(channel.oldV) } }
                            }
                            Text { text: "V"; y: 6; color: theme.muted }
                            TextField {
                                id: a; width: 86; height: 30; padding: 5; selectByMouse: true
                                enabled: editing && channel.marked && ready
                                color: theme.ink; background: Rectangle { radius: 6; color: theme.field; border.color: a.activeFocus ? theme.accent : theme.border }
                                text: pane.value(channel.oldA)
                                Connections { target: channel; function onOldAChanged() { if (!pane.editing) a.text = pane.value(channel.oldA) } }
                                Connections { target: pane; function onEditingChanged() { a.text = pane.value(channel.oldA) } }
                            }
                            Text { text: "A"; y: 6; color: theme.muted }
                        }
                    }
                }
                Row {
                    spacing: 8
                    ConnectionField { id: onMs; label: "上电 ms"; width: 104; text: "1000"; input.validator: IntValidator { bottom: 100; top: 604800000 } }
                    ConnectionField { id: offMs; label: "下电 ms"; width: 104; text: "1000"; input.validator: IntValidator { bottom: 100; top: 604800000 } }
                    ConnectionField { id: count; label: "循环次数"; width: 103; text: "1"; input.validator: IntValidator { bottom: 1; top: 1000000 } }
                }
                Flow {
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
                    color: theme.muted; width: parent.width; wrapMode: Text.Wrap; textFormat: Text.PlainText
                    text: (running ? "已完成 " + (pane.snapshot.task.completed || 0) + " / " + pane.snapshot.task.count :
                        linked ? "已启用 " + rules.config.rules.length + " 条规则" : "选择通道并保存参数后可启动") +
                        (pane.monitor.active ? "  ·  " + pane.monitor.target + "  第 " + (pane.monitor.round || 0) + " 轮" +
                        (pane.monitor.paused ? "  已暂停" : pane.monitor.timedOut ? "  上电超时" : pane.monitor.ready ? "  上电完成" : "") :
                        linked && pane.monitor.message ? "  ·  " + pane.monitor.message : "")
                }
                Repeater {
                    model: linked ? (pane.monitor.counts || []) : []
                    Text { width: parent.width; wrapMode: Text.Wrap; color: modelData.failed ? theme.danger : theme.muted
                           text: "规则 " + (index+1) + "    命中 " + modelData.hits + "    未命中 " + modelData.misses +
                                 "    写入 " + modelData.written + "    失败 " + modelData.failed }
                }
                Flow {
                    width: parent.width; spacing: 6
                    ConnectionChoice { id: sample; width: 110; label: "采样间隔"; model: ["1 秒","2 秒","5 秒","10 秒"] }
                    Tool { y: 22; label: "应用"; width: 58; enabled: ready; onClicked: pane.submit({type:"interval",milliseconds:[1000,2000,5000,10000][sample.index]}) }
                    Tool { y: 22; label: "导出日志"; width: 84; visible: !powerController.remote; onClicked: powerController.exportLog(false) }
                    Tool { y: 22; label: "CSV"; width: 56; visible: !powerController.remote; onClicked: powerController.exportLog(true) }
                }
            }
            Repeater {
                model: unlocked ? (pane.snapshot.records || []).slice(-12).reverse() : []
                Text {
                    width: form.width; color: theme.muted; font.pixelSize: 13
                    textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
                    text: modelData.timestamp + "  " + modelData.operation + "  " + modelData.result
                }
            }
        }
    }
    Row {
        visible: connected; anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 10; spacing: 4
        Tool { width: 64; label: editing ? "取消" : "设置"; selected: true
               enabled: editing || (ready && pane.selected.length > 0 && pane.outputsOff)
               onClicked: { editing = !editing; problem = "" } }
        Tool { width: 74; label: "保存"; primary: enabled; enabled: editing && ready && pane.outputsOff; onClicked: pane.save() }
        Tool { width: 64; label: "上电"; primary: enabled; enabled: pane.saved; onClicked: pane.submit({type:"output",channels:pane.selected,enabled:true}) }
        Tool { width: 96; label: checking ? "停止自检" : running ? "停止循环" : pane.selected.length ? "下电" : "全部下电"; ink: theme.danger; selected: true
               onClicked: pane.submit(checking || running ? {type:"stop"} : {type:"output",channels:pane.selected.length ? pane.selected : [1,2,3],enabled:false}) }
    }
}
