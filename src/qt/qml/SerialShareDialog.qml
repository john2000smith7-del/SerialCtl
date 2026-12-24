import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: box
    modal: true
    focus: true
    width: 424; height: contents.implicitHeight + theme.dialogPadding * 2; padding: theme.dialogPadding
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
    onClosed: root.focusTerminal()
    Column {
        id: contents
        width: parent.width
        spacing: theme.dialogGap
        Item {
            width: parent.width; height: 28
            Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "本地串口共享"; font: titleFont; color: theme.ink }
            Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: box.close() }
        }
        Row {
            width: parent.width
            visible: !serialSharing.active
            enabled: !serialSharing.pending
            spacing: theme.rowGap
            Tool { width: (parent.width - theme.rowGap) / 2; label: "只读观察"; selected: !box.writable; onClicked: box.writable = false }
            Tool { width: (parent.width - theme.rowGap) / 2; label: "允许读写"; selected: box.writable; onClicked: box.writable = true }
        }
        Text {
            width: parent.width
            textFormat: Text.PlainText
            color: serialSharing.active ? theme.accent : theme.muted
            wrapMode: Text.Wrap
            font.pixelSize: 13
            visible: !!text
            text: serialSharing.pending ? "正在切换共享状态…" :
                  serialSharing.active ? serialSharing.status + "\n已共享 " + serialSharing.count + " 个本地串口" :
                  serialSharing.status
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: theme.danger
            text: "仅在可信网络开启。允许读写后，远端可发送命令和传输文件。"
        }
        Row {
            width: parent.width
            spacing: theme.dialogGap
            Tool { width: (parent.width - theme.dialogGap) / 2; selected: true; label: "返回"; onClicked: box.close() }
            Tool {
                width: (parent.width - theme.dialogGap) / 2
                enabled: !serialSharing.pending
                primary: enabled && !serialSharing.active
                ink: theme.danger
                label: serialSharing.active ? "停止共享" : "开启共享"
                onClicked: {
                    if (serialSharing.active) serialSharing.stop()
                    else serialSharing.start(!box.writable)
                }
            }
        }
    }
    property bool writable: false
    onOpened: if (!serialSharing.active) writable = false
}
