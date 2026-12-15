import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    anchors.centerIn: parent
    width: 466; height: 248; padding: 18
    modal: true
    focus: true
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    Column {
        width: parent.width
        spacing: 10
        Text { height: 24; text: "操作审计"; font.bold: true; color: theme.ink }
        Text {
            width: parent.width; height: 46; wrapMode: Text.Wrap; color: theme.muted
            text: "记录会话连接、串口发送字节数和设备操作结果。导出的日志可能包含设备信息，请妥善保管。"
        }
        Tool {
            width: 176
            selected: operationAudit.autoDelete
            label: (selected ? "✓  " : "") + "退出时自动清理"
            onClicked: operationAudit.autoDelete = !selected
        }
        Text { width: parent.width; height: 22; text: operationAudit.status; color: theme.muted; elide: Text.ElideRight }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            spacing: 10
            Tool {
                width: 124; label: "清理记录"; ink: theme.danger; enabled: !operationAudit.busy
                onClicked: if (sftpDialogs.confirm("清理操作记录？", "此操作无法撤销。已导出的文件会保留。")) operationAudit.clear()
            }
            Tool {
                width: 174; primary: true; label: "导出操作日志…"; enabled: !operationAudit.busy
                onClicked: operationAudit.save(sftpDialogs.auditPath())
            }
            Tool { width: 112; label: "关闭"; onClicked: box.close() }
        }
    }
}
