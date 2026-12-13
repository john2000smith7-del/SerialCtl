import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: menu
    property var target: null
    modal: true
    focus: true
    width: 403; height: 450; padding: 14
    Overlay.modal: Rectangle { color: "transparent" }
    background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
    function show(view, point) {
        target = view
        options.refresh()
        x = Math.min(point.x, root.width - width - 12)
        y = Math.min(point.y, root.height - height - 12)
        open()
    }
    Column {
        width: parent.width
        spacing: 5
        Row {
            Text { width: 255; text: "终端设置"; color: theme.ink; font.bold: true; height: 26 }
            Tool {
                width: 120; height: 26; label: "快捷键设置"; ink: theme.accent
                onClicked: { menu.close(); shortcutDialog.open() }
            }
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
                Text { x: 10; anchors.verticalCenter: parent.verticalCenter; text: modelData; color: theme.ink }
                Text { anchors.right: parent.right; anchors.rightMargin: 10; anchors.verticalCenter: parent.verticalCenter
                       text: terminalKeys.labels[index]; color: theme.muted; font.pixelSize: 13 }
                onClicked: {
                    const view = menu.target
                    menu.close()
                    if (index === 0) searchBar.openFor(view)
                    if (index === 1) view.saveLog()
                    if (index === 2) view.openLogFolder()
                    if (index === 3) view.clearScreen()
                }
            }
        }
        Tool {
            width: menu.availableWidth
            enabled: !!menu.target && (menu.target.session.connected || menu.target.session.logging)
            selected: !!menu.target && menu.target.session.logging
            opacity: enabled ? 1 : 0.45
            ink: selected ? theme.danger : theme.accent
            label: selected ? "停止持续保存" : "持续保存日志…"
            onClicked: { const view = menu.target; menu.close(); view.toggleLogging() }
        }
        Text {
            color: theme.muted; font.pixelSize: 12
            text: "保存当前屏幕及回滚记录。开启持续保存后，\n新输出自动追加，原会话重连后继续。"
        }
    }
}
