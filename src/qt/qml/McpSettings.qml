import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: box
    signal close()
    readonly property bool ready: mcpService.endpoint.length > 0
    readonly property bool validPort: listenPort.input.acceptableInput && Number(listenPort.text) <= 65535
    readonly property bool local: bindAddress.input.currentText === "127.0.0.1"
    readonly property bool validStart: validPort && (local || accessToken.input.acceptableInput)
    function loadPreferences() {
        const interfaces=mcpService.interfaces()
        if (mcpService.active && !interfaces.includes(mcpService.preferredAddress)) interfaces.push(mcpService.preferredAddress)
        bindAddress.model=interfaces
        bindAddress.index=Math.max(0,interfaces.indexOf(mcpService.preferredAddress))
        listenPort.text=String(mcpService.preferredPort)
    }
    implicitHeight: content.height
    Column {
        id: content
        width: parent.width
        spacing: 10
        Row {
            height: 24; spacing: 8
            Text { width: 116; text: "MCP 只读服务"; font.bold: true; color: theme.ink }
            Rectangle {
                width: 8; height: 8; radius: 4; y: 6
                color: box.ready ? theme.accent : theme.muted
            }
            Text {
                width: 302; elide: Text.ElideRight
                color: box.ready ? theme.accent : theme.ink
                text: box.ready ? "运行中 · 只读 · " + mcpService.sessionCount + " 个会话" :
                      mcpService.status || "未启动"
            }
        }
        Row {
            spacing: 12
            ConnectionChoice {
                id: bindAddress; width: 150; label: "监听地址"
                model: ["127.0.0.1"]; enabled: !mcpService.active
                input.onActivated: accessToken.text=""
            }
            ConnectionField {
                id: accessToken; width: 280; label: "访问令牌"; enabled: !box.local && !mcpService.active
                input.echoMode: TextInput.Password; input.maximumLength: 128
                input.validator: RegularExpressionValidator { regularExpression: /[A-Za-z0-9._~-]{16,128}/ }
            }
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
            width: parent.width; wrapMode: Text.Wrap; color: theme.muted; font.pixelSize: 13
            visible: !box.local && !mcpService.active
            text: "仅在可信网络使用；HTTP 不加密访问令牌。"
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            spacing: 12
            Tool {
                width: 154; primary: enabled && !mcpService.active
                ink: theme.danger
                enabled: !mcpService.stopping && (mcpService.active || box.validStart)
                opacity: enabled ? 1 : 0.45
                label: mcpService.active ? "停止服务" : "启动只读服务"
                onClicked: {
                    if (mcpService.active) mcpService.stop()
                    else {
                        mcpService.start(Number(listenPort.text),bindAddress.input.currentText,accessToken.text)
                        accessToken.text=""
                    }
                }
            }
            Tool {
                width: 154; enabled: box.ready
                opacity: enabled ? 1 : 0.45; label: "复制地址"
                onClicked: { endpoint.input.selectAll(); endpoint.input.copy() }
            }
            Tool { width: 110; label: "关闭"; onClicked: box.close() }
        }
    }
    onVisibleChanged: {
        if (!accessToken) return
        if (visible) loadPreferences()
        else accessToken.text=""
    }
}
