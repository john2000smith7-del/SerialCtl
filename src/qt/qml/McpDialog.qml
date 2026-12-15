import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    anchors.centerIn: parent
    width: 478; height: 277; padding: 18
    modal: true
    focus: true
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    Column {
        width: parent.width
        spacing: 10
        Text { height: 24; text: "MCP 本机服务"; font.bold: true; color: theme.ink }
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
                input.validator: IntValidator { bottom: 0; top: 65535 }
            }
            ConnectionField {
                id: endpoint
                width: 280; label: "服务地址"; text: mcpService.status || "未启动"
                input.readOnly: true
            }
        }
        Item { height: 5; width: 1 }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            spacing: 12
            Tool {
                width: 154; primary: !mcpService.active
                ink: theme.danger
                enabled: mcpService.active || listenPort.input.acceptableInput
                label: mcpService.active ? "停止服务" : "启动只读服务"
                onClicked: mcpService.active ? mcpService.stop() : mcpService.start(Number(listenPort.text))
            }
            Tool {
                width: 154; enabled: mcpService.port > 0
                opacity: enabled ? 1 : 0.45; label: "复制地址"
                onClicked: { endpoint.input.selectAll(); endpoint.input.copy() }
            }
            Tool { width: 110; label: "关闭"; onClicked: box.close() }
        }
    }
}
