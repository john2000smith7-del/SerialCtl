import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: box
    parent: Overlay.overlay
    property int mode: 2
    readonly property bool ssh: mode === 0
    readonly property bool serial: mode === 1
    readonly property bool shared: serial && location.index === 1
    function queryRemote() {
        discovery.stop()
        sessions.discoverShared("")
        if (shared && visible && remote.text.trim()) discovery.restart()
    }
    Timer {
        id: discovery
        interval: 400
        onTriggered: sessions.discoverShared(remote.text)
    }
    onSharedChanged: {
        queryRemote()
        if (shared && visible) {
            remote.input.forceActiveFocus()
            remote.input.selectAll()
        }
    }
    function connectShared(all) {
        if (!sessions.openShared(remote.text, sharedDevice.index, all, options.encoding, options.ending, options.echo)) return
        close()
        connected()
    }
    property var retry: null
    property string message: ""
    readonly property bool remembered: !retry && sessions.history.some(function(row) {
        return row.host === host.text.trim().toLowerCase() && row.port === Number(port.text) && row.user === user.text.trim()
    })
    function focusPasswordLater() {
        Qt.callLater(function() {
            if (!box.visible || !box.ssh) return
            password.input.forceActiveFocus()
            password.input.selectAll()
        })
    }
    function openForPasswordRetry(owner, serverHost, serverPort, serverUser, savePassword, reason) {
        if (box.visible) return
        box.showFor(0)
        box.retry = owner
        host.text = serverHost
        port.text = String(serverPort)
        user.text = serverUser
        const known = sessions.history.some(function(row) {
            return row.host === serverHost.trim().toLowerCase() && row.port === Number(serverPort) && row.user === serverUser.trim()
        })
        remember.checked = savePassword || known
        box.message = reason || "认证失败，请输入新密码"
        box.focusPasswordLater()
    }
    signal connected()
    Connections {
        target: sessions
        function onPasswordNeeded(target, serverHost, serverPort, serverUser, savePassword, reason) {
            box.openForPasswordRetry(target, serverHost, serverPort, serverUser, savePassword, reason)
        }
    }
    function resetIdentity() {
        history.index = 0
        password.text = ""
        retry = null
        message = ""
    }
    function showFor(kind) {
        mode = kind
        resetIdentity()
        user.text = ""
        remember.checked = true
        if (ssh) sessions.refreshHistory()
        host.text = "127.0.0.1"
        port.text = ssh ? "22" : "23"
        if (serial) {
            location.index = 0
            options.encoding = 3
            options.ending = 0
            options.echo = false
            sessions.refreshPorts()
        }
        open()
        if (serial) location.input.forceActiveFocus()
        else { host.input.forceActiveFocus(); host.input.selectAll() }
    }
    onClosed: {
        password.text = ""
        retry = null
        message = ""
        discovery.stop()
        if (shared) sessions.discoverShared("")
    }
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    modal: true
    focus: true
    closePolicy: box.retry ? Popup.CloseOnEscape : (Popup.CloseOnEscape | Popup.CloseOnPressOutside)
    width: 417
    property bool advanced: false
    readonly property bool validStop: bits.index === 0 ? stop.index !== 2 : stop.index !== 1
    height: 30 + (shared ? 328 : serial ? (advanced ? 484 : 404) : ssh ? 378 : 187)
    padding: 0
    Overlay.modal: Rectangle { color: "transparent" }
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }
    Item {
        x: 20; y: 18; width: parent.width - 40; height: 28
        Text {
            height: 28; verticalAlignment: Text.AlignVCenter
            font: titleFont; color: theme.ink
            text: box.ssh ? (box.retry ? "重新验证 SSH 密码" : "新建 SSH 连接") : box.serial ? "新建串口连接" : "新建 Telnet 连接"
        }
        Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: box.close() }
    }
    Item {
        visible: !box.serial
        x: 21
        y: 58
        ConnectionChoice {
            visible: box.ssh
            id: history
            label: "历史连接"
            width: 339
            model: ["历史连接…"].concat(sessions.history.map(function(row) {
                return row.user + "@" + row.host + ":" + row.port
            }))
            input.onActivated: {
                box.message = ""
                box.retry = null
                password.text = ""
                if (index < 1) return
                const row = sessions.history[index - 1]
                host.text = row.host
                port.text = String(row.port)
                user.text = row.user
                connectButton.forceActiveFocus()
            }
        }
        Tool {
            visible: box.ssh; x: 347; y: 24; width: 28; height: 28; glyph: 3
            enabled: history.index > 0
            hint: "删除历史连接及已保存的密码"
            onClicked: removal.open()
        }
        Popup {
            id: removal
            width: 370; height: 142; y: 85; padding: theme.dialogPadding; focus: true; modal: true
            background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
            Column {
                spacing: 8
                Text { text: "删除这条连接和已保存的密码？"; color: theme.ink }
                Text { text: history.input.currentText; textFormat: Text.PlainText; width: 330; elide: Text.ElideMiddle; color: theme.muted }
                Row {
                    spacing: 18
                    Tool { label: "取消"; width: 155; selected: true; onClicked: removal.close() }
                    Tool {
                        label: "删除"; ink: theme.danger; width: 155
                        onClicked: {
                            sessions.forget(history.index - 1)
                            box.resetIdentity()
                            user.text = ""
                            removal.close()
                        }
                    }
                }
            }
        }
        ConnectionField {
            id: host
            input.onTextEdited: box.resetIdentity()
            y: box.ssh ? 72 : 0
            label: "主机"
            input.placeholderText: "服务器 IP 或域名"
            input.maximumLength: 253
            input.onAccepted: port.input.forceActiveFocus()
        }
        ConnectionField {
            id: port
            input.onTextEdited: box.resetIdentity()
            x: 198
            y: host.y
            label: "端口"
            input.placeholderText: box.ssh ? "22" : "23"
            input.validator: IntValidator { bottom: 1; top: 65535 }
            input.onAccepted: {
                if (box.ssh) user.input.forceActiveFocus()
                else if (connectButton.enabled) connectButton.clicked()
            }
        }
        ConnectionField {
            id: user
            input.onTextEdited: box.resetIdentity()
            visible: box.ssh
            y: 144
            label: "用户名"
            input.placeholderText: "例如 linux"
            input.maximumLength: 128
            input.onAccepted: password.input.forceActiveFocus()
        }
        ConnectionField {
            id: password
            visible: box.ssh
            x: 198
            y: 144
            label: "密码"
            input.echoMode: TextInput.Password
            input.maximumLength: 1024
            input.placeholderText: box.retry ? "输入新的 SSH 密码" : box.remembered ? "已保存，留空直接登录" : "输入 SSH 密码"
            input.onAccepted: if (connectButton.enabled) connectButton.clicked()
        }
        CompactCheck {
            id: remember
            visible: box.ssh
            y: 216
            leftPadding: 0
            checked: true
            text: box.retry ? "成功后更新已保存密码" : "成功后保存连接"
        }
    }
    Item {
        visible: box.serial
        x: 21
        y: 58
        ConnectionChoice { id: location; width: 90; label: "连接方式"; model: ["本地", "远程"] }
        ConnectionField {
            id: remote
            visible: box.shared
            x: 102; width: 273
            label: "远端 IP"
            input.placeholderText: "输入 IPv4 或 IPv6 地址"
            onTextChanged: if (box.shared) box.queryRemote()
        }
        ConnectionChoice {
            id: sharedDevice
            visible: box.shared
            y: 72; width: 339
            label: "共享串口"
            model: sessions.sharedPorts.length ? sessions.sharedPorts :
                   [sessions.discovering || discovery.running ? "正在自动发现串口…" : "等待发现共享串口"]
            input.enabled: sessions.sharedPorts.length > 0
        }
        Tool {
            visible: box.shared
            x: 347; y: 96; width: 28; height: 28
            glyph: 32; hint: "重新查找"
            enabled: !!remote.text.trim() && !sessions.discovering
            onClicked: { discovery.stop(); sessions.discoverShared(remote.text) }
        }
        TextSettings { id: options; serialMode: true; y: box.shared ? 144 : 288; visible: box.shared || box.advanced }
        Item {
            visible: !box.shared
            ConnectionChoice {
                id: device
                x: 102
                width: 237
                label: "串口"
                model: sessions.ports.length ? sessions.ports : [sessions.scanning ? "正在查找串口…" : "未检测到串口"]
                input.enabled: sessions.ports.length > 0
            }
            Tool {
                x: 347; y: 24; width: 28; height: 28
                glyph: 32; hint: "重新查找"
                enabled: !sessions.scanning
                onClicked: sessions.refreshPorts()
            }
            ConnectionChoice {
                id: baud
                y: 72
                label: "波特率"
                model: ["9600", "38400", "57600", "115200", "230400", "460800", "921600", "1500000"]
                index: 3
                input.editable: true
                input.validator: IntValidator { bottom: 1; top: 2147483647 }
            }
            ConnectionChoice { id: bits; x: 198; y: 72; label: "数据位"; model: ["5","6","7","8"]; index: 3 }
            ConnectionChoice { id: parity; y: 144; label: "校验"; model: ["无","奇","偶"] }
            ConnectionChoice { id: stop; x: 198; y: 144; label: "停止位"; model: ["1","1.5","2"] }
            ConnectionChoice { id: flow; y: 216; label: "流控"; model: ["无","CTS/RTS","XON/XOFF"] }
        }
    }
    Text {
        id: errorLabel
        x: 21; y: box.height - 87
        color: theme.danger
        font.pixelSize: 13
        width: 375
        elide: Text.ElideRight
        AppToolTip { visible: errorLabel.truncated && hover.containsMouse; text: errorLabel.text }
        MouseArea { id: hover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        text: box.shared ? sessions.sharedError : box.serial ? (box.validStop ? sessions.scanError :
              "5 数据位可选 1 或 1.5 停止位，其他可选 1 或 2。") : box.ssh ? box.message || sessions.historyError :
              !root.terminalSession.available ? "未找到可用的 Telnet 组件" : ""
    }
    Tool {
        visible: box.serial
        x: 21; y: box.height - 55; height: 36
        enabled: !box.shared || connectButton.enabled
        label: box.shared ? "全部连接" : box.advanced ? "收起高级" : options.echo ? "回显已开启" : "高级设置"
        selected: true
        ink: options.echo && !box.shared ? theme.accent : theme.ink
        onClicked: { if (box.shared) box.connectShared(true); else box.advanced = !box.advanced }
    }
    Row {
        anchors.right: parent.right; anchors.rightMargin: 21
        y: box.height - 55; spacing: theme.rowGap
        Tool {
            label: "取消"; selected: true; height: 36
            onClicked: box.close()
        }
        Tool {
            id: connectButton
            height: 36
            label: box.retry ? "重新连接" : "连接"
            primary: enabled
            selected: !enabled
            ink: enabled ? theme.ink : theme.muted
            enabled: box.shared ? sessions.sharedPorts.length > 0 && sharedDevice.index >= 0 :
                     box.serial ? box.validStop && sessions.ports.length > 0 && device.index >= 0 &&
                                  /^[1-9][0-9]*$/.test(baud.input.editText) && Number(baud.input.editText) <= 2147483647
                                : (!box.ssh || (user.text.trim().length > 0 && !/[\s@]/.test(host.text.trim()) &&
                                  (password.text.length > 0 || box.remembered))) &&
                                  root.terminalSession.available && host.text.trim().length > 0 &&
                                  !host.text.trim().startsWith("-") && port.input.acceptableInput
            onClicked: {
                if (box.shared) return box.connectShared(false)
                if (box.serial) {
                    if (!sessions.openSerial(device.index, Number(baud.input.editText), bits.index + 5,
                                             parity.index, stop.index, flow.index,
                                             options.encoding, options.ending, options.echo)) return
                } else if (box.ssh) {
                    sessions.openSsh(host.text, Number(port.text), user.text, password.text, remember.checked, box.retry)
                    password.text = ""
                } else sessions.openTelnet(host.text, Number(port.text))
                box.close()
                box.connected()
            }
        }
    }
}
