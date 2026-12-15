import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: menuBox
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
        actions.refresh()
        x = Math.min(point.x, root.width - width - 12)
        y = Math.min(point.y, root.height - height - 12)
        open()
    }
    Column {
        width: parent.width
        spacing: 5
        Row {
            Tool { width: 80; height: 26; label: "宠物设置"; ink: theme.accent; onClicked: { menuBox.close(); petOptions.present() } }
            Tool {
                width: 80; height: 26; label: serialSharing.active ? "共享中" : "串口共享"
                selected: serialSharing.active; ink: theme.accent
                onClicked: { menuBox.close(); serialShareDialog.open() }
            }
            Tool {
                width: 80; height: 26; label: "快捷键设置"; ink: theme.accent
                onClicked: { menuBox.close(); settingsDialog.present(terminals.itemAt(sessions.selected),1) }
            }
            Tool { width: 80; height: 26; label: "操作审计"; ink: theme.accent; onClicked: { menuBox.close(); auditDialog.open() } }
            Tool { width: 55; height: 26; label: "MCP"; selected: mcpService.active; ink: theme.accent; onClicked: { menuBox.close(); settingsDialog.present(terminals.itemAt(sessions.selected),2) } }
        }
        TerminalActions { id: actions; width: parent.width; menu: menuBox }
    }
}
