import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: box
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: 466; height: content.implicitHeight + theme.dialogPadding * 2; padding: theme.dialogPadding
    modal: true
    focus: true
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }
    Column {
        id: content
        width: parent.width
        spacing: theme.dialogGap
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "操作审计"; font: titleFont; color: theme.ink }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: box.close() }
        }
        Tool {
            selected: operationAudit.autoDelete
            label: (selected ? "✓  " : "") + "退出时自动清理"
            onClicked: operationAudit.autoDelete = !selected
        }
        Text { width: parent.width; height: 22; visible: !!text; text: operationAudit.status; color: theme.muted; elide: Text.ElideRight }
        Rectangle { width: parent.width; height: theme.hairline; color: theme.border }
        Row {
            anchors.right: parent.right
            spacing: theme.rowGap
            Tool {
                selected: true; label: "清理记录"; ink: theme.danger; enabled: !operationAudit.busy
                onClicked: if (sftpDialogs.confirm("清理操作记录？", "此操作无法撤销。已导出的文件会保留。")) operationAudit.clear()
            }
            Tool {
                primary: true; label: "导出操作日志…"; enabled: !operationAudit.busy
                onClicked: operationAudit.save(sftpDialogs.auditPath())
            }
            Tool { label: "关闭"; selected: true; onClicked: box.close() }
        }
    }
}
