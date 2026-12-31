import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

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
    width: 403; height: menuColumn.implicitHeight + theme.dialogPadding * 2; padding: theme.dialogPadding
    Overlay.modal: Rectangle { color: "transparent" }
    background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
    function show(view, point) {
        target = view
        selection = view ? view.selectionText() : ""
        actions.refresh()
        x = Math.min(point.x, root.width - width - 12)
        y = Math.min(point.y, root.height - height - 12)
        open()
    }
    Column {
        id: menuColumn
        width: parent.width
        spacing: 5
        Row {
            width: parent.width
            spacing: 4
            Tool { height: 26; label: "宠物设置"; ink: theme.accent; onClicked: { menuBox.close(); petOptions.present() } }
            Tool {
                height: 26; label: "快捷键设置"; ink: theme.accent
                onClicked: { menuBox.close(); settingsDialog.present(terminals.itemAt(sessions.selected),1) }
            }
            Tool { height: 26; label: "操作审计"; ink: theme.accent; onClicked: { menuBox.close(); auditDialog.open() } }
            Tool { height: 26; label: "MCP"; selected: mcpService.active; ink: theme.accent; onClicked: { menuBox.close(); settingsDialog.present(terminals.itemAt(sessions.selected),2) } }
        }
        TerminalActions { id: actions; width: parent.width; menu: menuBox }
    }
}
