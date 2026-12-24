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
    readonly property bool configurable: session.serial && session.connected && !!info.supported && !pane.busy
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
    implicitHeight: controls.implicitHeight
    boundsBehavior: Flickable.StopAtBounds
    contentHeight: controls.implicitHeight
    ScrollBar.vertical: AppScrollBar { id: serialScroll }
    Column {
        id: controls
        width: pane.width - (serialScroll.shown ? 12 : 0)
        spacing: theme.rowGap
        Text {
            width: parent.width
            elide: Text.ElideRight
            text: pane.session.address
            visible: pane.session.serial && !!text
            color: theme.muted
            font.pixelSize: 13
        }
        Row {
            width: parent.width
            spacing: 8
            enabled: pane.configurable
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
            spacing: theme.rowGap
            enabled: pane.configurable
            ConnectionField {
                id: file
                width: parent.width - 36
                label: pane.receiving ? "接收文件" : "发送文件"
                elideMiddle: true
                input.readOnly: true
                input.placeholderText: pane.receiving ? "选择新文件名" : "选择本地文件"
                AppToolTip { visible: file.input.hovered && !!file.text; text: file.text }
            }
            Tool {
                y: 24; width: 28; height: 28
                glyph: 16; hint: "选择文件"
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
            enabled: pane.configurable
            label: "接收长度（字节）"
            text: "0"
            input.validator: RegularExpressionValidator { regularExpression: /[0-9]{0,10}/ }
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: pane.lengthValid ? theme.muted : theme.danger
            visible: pane.sized && !pane.lengthValid
            text: "接收长度应为 0 至 4294967296 字节"
        }
        Row {
            width: parent.width
            spacing: 8
            Tool {
                width: (parent.width - 8) / 2
                label: pane.canFinish ? "结束接收" : pane.busy ? "传输中" : pane.receiving ? "开始接收" : "开始发送"
                glyph: pane.canFinish ? 7 : pane.receiving ? 23 : 24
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
                glyph: 7
                enabled: pane.busy && !pane.info.stopping
                ink: enabled ? theme.danger : theme.muted
                onClicked: pane.session.transferAction("cancel")
            }
        }
        Rectangle {
            width: parent.width; height: 4; radius: 2
            visible: pane.busy || pane.info.bytes>0
            color: theme.border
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
            visible: pane.busy || pane.info.bytes>0
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            font.pixelSize: 13
            color: theme.muted
            text: pane.session.running ? "命令发送中" :
                  pane.session.serial && pane.session.connected && pane.info.supported === false ? "远端不支持文件传输" :
                  (pane.info.note || (pane.busy ? "正在传输…" : "")) +
                  (pane.info.partial && !pane.busy && !pane.info.success ? (pane.info.note ? "\n" : "") + pane.info.partial : "")
            visible: !!text.length
        }
    }
}
