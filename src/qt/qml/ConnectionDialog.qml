import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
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
    readonly property bool remembered: remember.checked && !retry && sessions.history.some(function(row) {
        return row.host === host.text.trim().toLowerCase() && row.port === Number(port.text) && row.user === user.text.trim()
    })
    signal connected()
    Connections {
        target: sessions
        function onPasswordNeeded(owner,server, number, login, save, reason) {
            if (box.visible) return
            box.showFor(0)
            box.retry = owner
            host.text = server
            port.text = String(number)
            user.text = login
            remember.checked = save
            box.message = reason
            password.input.forceActiveFocus()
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
            options.echo = false
            sessions.refreshPorts()
        }
        open()
        if (serial) location.input.forceActiveFocus()
        else { host.input.forceActiveFocus(); host.input.selectAll() }
    }
    onClosed: {
        password.text = ""
        discovery.stop()
        if (shared) sessions.discoverShared("")
    }
    anchors.centerIn: parent
    modal: true
    focus: true
    width: 417
    property bool advanced: false
    readonly property bool validStop: bits.index === 0 ? stop.index !== 2 : stop.index !== 1
    height: 30 + (shared ? 328 : serial ? (advanced ? 484 : 404) : ssh ? 378 : 187)
    padding: 0
    Overlay.modal: Rectangle { color: "transparent" }
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 10 }
    Text { x: 12; y: 7; font.family: uiFontFamily; font.pixelSize: 13; color: theme.ink;
           text: box.ssh ? "新建 SSH 连接" : box.serial ? "新建串口连接" : "新建 Telnet 连接" }
    Tool { x: parent.width-34; width: 32; height: 30; glyph: 29; hint: "关闭"; onClicked: box.close() }
    Rectangle { x: 1; y: 29; width: parent.width-2; height: 1; color: theme.border }
    Item {
        visible: !box.serial
        x: 21
        y: 53
        ConnectionChoice {
            visible: box.ssh
            id: history
            label: "历史连接"
            width: 305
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
            visible: box.ssh; x: 332; y: 22; glyph: 3
            enabled: history.index > 0
            hint: "删除历史连接及已保存的密码"
            onClicked: removal.open()
        }
        Popup {
            id: removal
            width: 370; height: 134; y: 85; padding: 16; focus: true; modal: true
            background: Rectangle { color: theme.panel; radius: 10; border.color: theme.border }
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
            input.maximumLength: 253
            input.onAccepted: port.input.forceActiveFocus()
        }
        ConnectionField {
            id: port
            input.onTextEdited: box.resetIdentity()
            x: 198
            y: host.y
            label: "端口"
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
            input.placeholderText: box.remembered ? "已保存，留空直接登录" : ""
            input.onAccepted: if (connectButton.enabled) connectButton.clicked()
        }
        CompactCheck {
            id: remember
            visible: box.ssh
            y: 215
            leftPadding: 0
            checked: true
            text: "成功后保存连接"
        }
    }
    Item {
        visible: box.serial
        x: 21
        y: 53
        ConnectionChoice { id: location; width: 90; label: "连接方式"; model: ["本地", "远程"] }
        ConnectionField {
            id: remote
            visible: box.shared
            x: 112; width: 263
            label: "远端 IP"
            input.placeholderText: "输入 IPv4 或 IPv6 地址"
            onTextChanged: if (box.shared) box.queryRemote()
        }
        ConnectionChoice {
            id: sharedDevice
            visible: box.shared
            y: 72; width: 375
            label: "共享串口"
            model: sessions.sharedPorts.length ? sessions.sharedPorts :
                   [sessions.discovering || discovery.running ? "正在自动发现串口…" : "等待发现共享串口"]
            input.enabled: sessions.sharedPorts.length > 0
        }
        Tool {
            visible: box.shared
            x: 285; y: 65; width: 90; height: 28
            label: "重新查找"
            enabled: !!remote.text.trim() && !sessions.discovering
            onClicked: { discovery.stop(); sessions.discoverShared(remote.text) }
        }
        TextSettings { id: options; y: box.shared ? 144 : 288; visible: box.shared || box.advanced }
        Item {
            visible: !box.shared
            ConnectionChoice {
                id: device
                x: 112
                width: 263
                label: "串口"
                model: sessions.ports.length ? sessions.ports : [sessions.scanning ? "正在查找串口…" : "未检测到串口"]
                input.enabled: sessions.ports.length > 0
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
            Tool {
                x: 275; y: 236; width: 100; label: "重新查找"
                enabled: !sessions.scanning
                onClicked: sessions.refreshPorts()
            }
        }
    }
    Text {
        x: 21; y: box.height - 87
        color: theme.danger
        font.pixelSize: 13
        width: 375
        elide: Text.ElideRight
        ToolTip.visible: truncated && hover.containsMouse
        ToolTip.text: text
        MouseArea { id: hover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        text: box.shared ? sessions.sharedError : box.serial ? (box.validStop ? sessions.scanError :
              "5 数据位可选 1 或 1.5 停止位，其他可选 1 或 2。") : box.ssh ? box.message || sessions.historyError :
              !root.terminalSession.available ? "未找到可用的 Telnet 组件" : ""
    }
    Tool {
        x: box.serial ? 21 : 144
        y: box.height - 55
        label: "取消"; selected: true; width: box.serial ? 115 : 119; height: 38
        onClicked: box.close()
    }
    Tool {
        visible: box.serial
        x: 151; y: box.height - 55; width: 115; height: 38
        enabled: !box.shared || connectButton.enabled
        label: box.shared ? "全部连接" : box.advanced ? "收起高级" : options.echo ? "回显已开启" : "高级设置"
        selected: options.echo
        onClicked: { if (box.shared) box.connectShared(true); else box.advanced = !box.advanced }
    }
    Tool {
        id: connectButton
        x: box.serial ? 281 : 277
        y: box.height - 55
        width: box.serial ? 115 : 119
        height: 38
        label: "连接"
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
