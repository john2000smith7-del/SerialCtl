import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    modal: true
    focus: true
    width: 424; height: contents.implicitHeight + 42; padding: 21
    anchors.centerIn: parent
    background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
    onClosed: root.focusTerminal()
    Column {
        id: contents
        width: parent.width
        spacing: 14
        Text { text: "本地串口共享"; font.bold: true; color: theme.ink }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            color: theme.muted
            text: "开启后将共享所有已连接和后续打开的本地串口。关闭共享不会断开本地串口。"
        }
        Row {
            visible: !serialSharing.active
            enabled: !serialSharing.pending
            spacing: 8
            Tool { width: 187; label: "只读观察"; selected: !box.writable; onClicked: box.writable = false }
            Tool { width: 187; label: "允许读写"; selected: box.writable; onClicked: box.writable = true }
        }
        Text {
            width: parent.width
            textFormat: Text.PlainText
            color: serialSharing.active ? theme.accent : theme.muted
            wrapMode: Text.Wrap
            text: serialSharing.pending ? "正在切换共享状态…" :
                  serialSharing.active ? serialSharing.status + "\n已共享 " + serialSharing.count + " 个本地串口" :
                  serialSharing.status || "监听地址、来源和口令沿用 settings.ini 的 SerialShare 配置。只读配置优先。"
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            font.pixelSize: 13
            color: theme.danger
            text: "仅在可信网络开启。默认仅监听本机，未配置口令时无需认证。允许读写后，远端可发送命令和传输文件。"
        }
        Row {
            spacing: 8
            Tool { width: 187; selected: true; label: "返回"; onClicked: box.close() }
            Tool {
                width: 187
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
