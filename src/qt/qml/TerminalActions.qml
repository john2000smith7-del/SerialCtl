import QtQuick 2.15
import QtQuick.Controls 2.15

Column {
    id: actions
    property var menu
    function refresh() { options.refresh() }
    spacing: 5
    Row {
        width: parent.width; spacing: 5
        Tool {
            width: (parent.width - 10) / 3; label: (selected ? "✓ " : "") + "毫秒时间戳"
            selected: root.timestamps
            onClicked: root.timestamps = !root.timestamps
        }
        Tool {
            width: (parent.width - 10) / 3; label: (selected ? "✓ " : "") + "右键粘贴"
            selected: root.rightPaste
            onClicked: root.rightPaste = !root.rightPaste
        }
        Tool {
            width: (parent.width - 10) / 3; label: (selected ? "✓ " : "") + "长行显示"
            selected: root.terminalLongLines
            hint: "长行不折行，支持 Shift+滚轮 左右查看"
            onClicked: root.terminalLongLines = !root.terminalLongLines
        }
    }
    TextSettings {
        id: options
        channel: menu.target ? menu.target.session : null
        visible: !!channel
    }
    Rectangle { width: parent.width; height: 1; color: theme.border }
    Row {
        Tool { width: 125; opacity: enabled ? 1 : 0.45; label: "复制"; enabled: !!menu.target; onClicked: { const view = menu.target; menu.close(); view.copy() } }
        Tool { width: 125; opacity: enabled ? 1 : 0.45; label: "粘贴"; enabled: !!menu.target && menu.target.session.connected
               onClicked: { const view = menu.target; menu.close(); view.paste() } }
        Tool { width: 125; opacity: enabled ? 1 : 0.45; label: "全选"; enabled: !!menu.target; onClicked: { const view = menu.target; menu.close(); view.selectAll() } }
    }
    Repeater {
        model: ["查找终端","保存日志…","打开上次保存位置","清空当前屏幕"]
        delegate: ItemDelegate {
            width: actions.width; height: 38
            enabled: !!menu.target && (index !== 1 || !menu.exporting)
            opacity: enabled ? 1 : 0.45
            readonly property bool activeLog: index === 1 && !!menu.target && menu.target.session.logging
            background: Rectangle { radius: theme.itemRadius; color: parent.hovered || parent.down ? theme.raised : "transparent" }
            Text { x: 10; anchors.verticalCenter: parent.verticalCenter; text: parent.activeLog ? "停止保存日志" : modelData; color: parent.activeLog ? theme.danger : theme.ink }
            Text { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                   text: terminalKeys.labels[index]; color: theme.muted; font.pixelSize: 13 }
            onClicked: {
                const view = menu.target
                menu.close()
                if (index === 0) searchBar.openFor(view)
                if (index === 1) view.toggleLogging()
                if (index === 2) view.openLogFolder()
                if (index === 3) view.clearScreen()
            }
        }
    }
    Row {
        spacing: 5
        Tool {
            width: 175
            label: "发送选中内容到 AI"
            hint: "将选区加入 AI 草稿，确认后再发送  "+terminalKeys.labels[8]
            enabled: !!menu.selection && !!menu.target && menu.target===root.activeTerminalView()
            opacity: enabled ? 1 : 0.45
            onClicked: {
                const text=menu.selection
                const address=menu.target.session.address
                menu.close()
                root.quoteAi(address,text)
            }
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
    Tool {
        width: parent.width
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
