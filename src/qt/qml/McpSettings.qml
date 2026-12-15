import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: box
    signal close()
    readonly property bool ready: mcpService.endpoint.length > 0
    readonly property bool validPort: listenPort.input.acceptableInput && Number(listenPort.text) <= 65535
    implicitHeight: content.height
    Column {
        id: content
        width: parent.width
        spacing: 10
        Row {
            height: 24; spacing: 8
            Text { width: 116; text: "MCP 本机服务"; font.bold: true; color: theme.ink }
            Rectangle {
                width: 8; height: 8; radius: 4; y: 6
                color: box.ready ? theme.accent : theme.muted
            }
            Text {
                width: 302; elide: Text.ElideRight
                color: box.ready ? theme.accent : theme.ink
                text: box.ready ? "运行中 · 本机只读 · " + mcpService.sessionCount + " 个会话" :
                      mcpService.status || "未启动"
            }
        }
        Text {
            width: parent.width; height: 60; wrapMode: Text.Wrap; color: theme.muted
            text: "开启后，本机程序可免密查询应用状态、会话地址和串口列表。仅监听 127.0.0.1，不提供终端内容或设备控制。关闭此窗口后继续运行，退出程序时停止。"
        }
        Row {
            spacing: 12
            ConnectionField {
                id: listenPort
                width: 150; label: "端口（0 为自动）"; text: "7080"
                enabled: !mcpService.active
                input.maximumLength: 5
                input.validator: RegExpValidator { regExp: /[0-9]{1,5}/ }
            }
            ConnectionField {
                id: endpoint
                width: 280; label: "服务地址"; text: mcpService.endpoint
                input.placeholderText: "启动后显示实际监听地址"
                input.readOnly: true
            }
        }
        Text {
            width: parent.width; color: box.validPort ? theme.muted : theme.danger; font.pixelSize: 13
            text: !box.validPort ? "请输入 0 到 65535 之间的整数" :
                  box.ready ? "可查询服务状态和会话信息，包括已断开的会话。" :
                  "程序启动时默认关闭服务。"
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            spacing: 12
            Tool {
                width: 154; primary: enabled && !mcpService.active
                ink: theme.danger
                enabled: !mcpService.stopping && (mcpService.active || box.validPort)
                opacity: enabled ? 1 : 0.45
                label: mcpService.active ? "停止服务" : "启动只读服务"
                onClicked: mcpService.active ? mcpService.stop() : mcpService.start(Number(listenPort.text))
            }
            Tool {
                width: 154; enabled: box.ready
                opacity: enabled ? 1 : 0.45; label: "复制地址"
                onClicked: { endpoint.input.selectAll(); endpoint.input.copy() }
            }
            Tool { width: 110; label: "关闭"; onClicked: box.close() }
        }
    }
}
