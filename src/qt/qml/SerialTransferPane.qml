import QtQuick 2.15
import QtQuick.Controls 2.15

Flickable {
    id: pane
    readonly property var session: root.terminalSession
    readonly property var info: session.transfer
    readonly property bool busy: !!info.busy
    readonly property bool receiving: direction.index === 1
    readonly property bool sized: receiving && protocol.index < 2
    readonly property bool canFinish: busy && info.receive && info.protocol === 0 && !info.length && !info.stopping
    readonly property bool ready: session.connected && !!info.supported && !session.running
    readonly property bool lengthValid: !sized || (/^[0-9]+$/.test(lengthField.text) && Number(lengthField.text) <= 4294967296)
    onSessionChanged: {
        // Derived bindings may still refer to the previous session during this signal.
        const current = session.transfer
        direction.index = current.receive ? 1 : 0
        protocol.index = current.localPath ? current.protocol : 2
        lengthField.text = String(current.length || 0)
        file.text = current.localPath || ""
    }
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentHeight: controls.height + 12
    ScrollBar.vertical: ScrollBar {}
    Column {
        id: controls
        width: pane.width - 4
        spacing: 13
        Text {
            width: parent.width
            elide: Text.ElideRight
            text: pane.session.address
            color: theme.muted
            font.pixelSize: 13
        }
        Row {
            width: parent.width
            spacing: 8
            enabled: !pane.busy
            ConnectionChoice {
                id: direction
                width: (parent.width - 8) / 2
                label: "方向"
                model: ["发送文件", "接收文件"]
                input.onActivated: file.text = ""
            }
            ConnectionChoice {
                id: protocol
                width: (parent.width - 8) / 2
                label: "协议"
                model: ["RAW", "XMODEM", "YMODEM", "ZMODEM"]
                index: 2
            }
        }
        Row {
            width: parent.width
            spacing: 4
            enabled: !pane.busy
            ConnectionField {
                id: file
                width: parent.width - 52
                label: pane.receiving ? "接收文件" : "发送文件"
                input.readOnly: true
                input.placeholderText: pane.receiving ? "选择新文件名" : "选择本地文件"
                ToolTip.visible: input.hovered && !!file.text
                ToolTip.text: file.text
            }
            Tool {
                y: 22; width: 48
                label: "浏览"
                selected: true
                onClicked: {
                    const owner = pane.session
                    const path = sftpDialogs.serialFile(pane.receiving)
                    if (path && owner === pane.session && !pane.busy) file.text = path
                }
            }
        }
        ConnectionField {
            id: lengthField
            width: parent.width
            visible: pane.sized
            enabled: !pane.busy
            label: "接收长度（字节）"
            text: "0"
            input.validator: RegularExpressionValidator { regularExpression: /[0-9]{0,10}/ }
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: pane.lengthValid ? theme.muted : theme.danger
            text: !pane.lengthValid ? "接收长度应为 0 至 4294967296 字节" :
                  pane.sized ? (protocol.index === 0 ? "长度为 0 时，点击“结束接收”保存。" : "长度为 0 时，文件可能包含尾部填充。") :
                  pane.receiving ? "接收时不会覆盖已有文件。" : "请先让对端进入对应的接收模式。"
        }
        Row {
            width: parent.width
            spacing: 8
            Tool {
                width: (parent.width - 8) / 2
                label: pane.canFinish ? "结束接收" : pane.busy ? "传输中" : pane.receiving ? "开始接收" : "开始发送"
                enabled: pane.canFinish || (pane.ready && !pane.busy && !!file.text && pane.lengthValid)
                primary: enabled
                selected: !enabled
                ink: theme.muted
                onClicked: {
                    if (pane.canFinish) pane.session.transferAction("finish")
                    else pane.session.transferAction("start", file.text, protocol.index, pane.receiving,
                                                     pane.sized ? Number(lengthField.text) : 0)
                }
            }
            Tool {
                width: (parent.width - 8) / 2
                label: "取消传输"
                enabled: pane.busy && !pane.info.stopping
                ink: enabled ? theme.danger : theme.muted
                onClicked: pane.session.transferAction("cancel")
            }
        }
        Rectangle {
            width: parent.width; height: 5; radius: 2
            color: theme.raised
            Rectangle {
                radius: 2; height: parent.height; color: theme.accent
                width: parent.width * (pane.info.success ? 1 : pane.info.total ? Math.min(1, pane.info.bytes / pane.info.total) : 0)
            }
        }
        Text {
            width: parent.width
            color: theme.ink
            wrapMode: Text.Wrap
            text: (pane.info.bytes || 0) + (pane.info.total ? " / " + pane.info.total : "") + " 字节"
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: theme.muted
            text: !pane.session.connected ? "请先连接串口" : pane.session.running ? "请先停止命令发送" :
                  pane.info.supported === false ? "远端不支持文件传输" :
                  (pane.info.note || (pane.busy ? "正在传输…" : "等待传输")) +
                  (pane.info.partial && !pane.busy && !pane.info.success ? "\n" + pane.info.partial : "")
        }
    }
}
