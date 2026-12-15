import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: menu
    property var target: null
    property string selection
    onClosed: selection=""
    readonly property bool exporting: !!target && target.session.exporting
    Connections {
        target: serialSharing
        function onDiagnosticsSaved(message) { statusPopup.show(message) }
    }
    modal: true
    focus: true
    width: 403; height: 486; padding: 14
    Overlay.modal: Rectangle { color: "transparent" }
    background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
    function show(view, point) {
        target = view
        selection = view ? view.selectionText() : ""
        options.refresh()
        x = Math.min(point.x, root.width - width - 12)
        y = Math.min(point.y, root.height - height - 12)
        open()
    }
    Column {
        width: parent.width
        spacing: 5
        Row {
            Tool { width: 80; height: 26; label: "宠物设置"; ink: theme.accent; onClicked: { menu.close(); petOptions.present() } }
            Tool {
                width: 80; height: 26; label: serialSharing.active ? "共享中" : "串口共享"
                selected: serialSharing.active; ink: theme.accent
                onClicked: { menu.close(); serialShareDialog.open() }
            }
            Tool {
                width: 80; height: 26; label: "快捷键设置"; ink: theme.accent
                onClicked: { menu.close(); shortcutDialog.open() }
            }
            Tool { width: 80; height: 26; label: "操作审计"; ink: theme.accent; onClicked: { menu.close(); auditDialog.open() } }
            Tool { width: 55; height: 26; label: "MCP"; selected: mcpService.active; ink: theme.accent; onClicked: { menu.close(); mcpDialog.open() } }
        }
        Row {
            width: parent.width
            Tool {
                width: 187; label: (selected ? "✓  " : "") + "毫秒时间戳"
                selected: root.timestamps
                onClicked: root.timestamps = !root.timestamps
            }
            Tool {
                width: 187; label: (selected ? "✓  " : "") + "右键直接粘贴"
                selected: root.rightPaste
                onClicked: root.rightPaste = !root.rightPaste
            }
        }
        TextSettings {
            id: options
            channel: menu.target ? menu.target.session : null
            visible: !!channel
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            Tool { width: 125; label: "复制"; enabled: !!menu.target; onClicked: { menu.close(); menu.target.copy() } }
            Tool { width: 125; label: "粘贴"; enabled: !!menu.target && menu.target.session.connected
                   onClicked: { menu.close(); menu.target.paste() } }
            Tool { width: 125; label: "全选"; enabled: !!menu.target; onClicked: { menu.close(); menu.target.selectAll() } }
        }
        Repeater {
            model: ["查找终端","保存日志…","打开上次保存位置","清空当前屏幕"]
            delegate: ItemDelegate {
                width: menu.availableWidth; height: 38
                enabled: !!menu.target
                opacity: enabled ? 1 : 0.45
                background: Rectangle { radius: 8; color: parent.hovered || parent.down ? theme.raised : "transparent" }
                Text { x: 10; anchors.verticalCenter: parent.verticalCenter; text: index===1 && menu.exporting ? "取消日志导出" : modelData; color: index===1 && menu.exporting ? theme.danger : theme.ink }
                Text { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                       text: index===1 && menu.exporting ? "" : terminalKeys.labels[index]; color: theme.muted; font.pixelSize: 13 }
                onClicked: {
                    const view = menu.target
                    menu.close()
                    if (index === 0) searchBar.openFor(view)
                    if (index === 1) {
                        if (view.session.exporting) view.session.cancelExport()
                        else view.saveLog()
                    }
                    if (index === 2) view.openLogFolder()
                    if (index === 3) view.clearScreen()
                }
            }
        }
        Row {
            spacing: 5
            Tool {
                width: 175
                enabled: !!menu.target && (menu.target.session.connected || menu.target.session.logging)
                selected: !!menu.target && menu.target.session.logging
                opacity: enabled ? 1 : 0.45
                ink: selected ? theme.danger : theme.accent
                label: selected ? "停止持续保存" : "持续保存日志…"
                onClicked: { const view = menu.target; menu.close(); view.toggleLogging() }
            }
            Tool {
                width: 195
                enabled: !!menu.target && (menu.target.session.connected || menu.target.session.tracing)
                selected: !!menu.target && menu.target.session.tracing
                opacity: enabled ? 1 : 0.45
                ink: selected ? theme.danger : theme.accent
                label: selected ? "停止 RX/TX 记录" : "记录 RX/TX 原始字节…"
                onClicked: { const view = menu.target; menu.close(); view.toggleTrace() }
            }
        }
        Row {
            spacing: 5
            Tool {
                width: 175
                label: "发送选中内容到 AI"
                hint: "将选区加入 AI 草稿，确认后再发送  "+terminalKeys.labels[8]
                enabled: !!menu.selection && !!menu.target && menu.target.session===sessions.current
                opacity: enabled ? 1 : 0.45
                onClicked: {
                    const text=menu.selection
                    const address=menu.target.session.address
                    menu.close()
                    assistantPane.insertQuote(address,text)
                }
            }
            Tool {
                width: 195
                label: serialSharing.exporting ? "正在导出网络诊断…" : "保存网络连接诊断…"
                enabled: serialSharing.active && !serialSharing.exporting
                opacity: enabled ? 1 : 0.45
                hint: "导出当前共享服务的连接记录，包含客户端地址和请求标识"
                onClicked: {
                    menu.close()
                    serialSharing.saveDiagnostics(sftpDialogs.diagnosticsPath())
                }
            }
        }
        Text {
            color: theme.muted; font.pixelSize: 12
            text: "持续保存会在重连后继续。RX/TX 单独记录，断线即停止。"
        }
        Text {
            color: theme.danger; font.pixelSize: 12
            text: "原始字节可还原输入的密码，请妥善保管诊断文件。"
        }
    }
}
