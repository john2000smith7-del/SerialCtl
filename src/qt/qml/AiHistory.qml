import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(530,parent.width-16)
    height: Math.min(460,parent.height-16)
    padding: 18
    modal: true
    focus: true
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    property bool removing: false
    property bool failed: false
    function pick(i) {
        list.currentIndex = i
        title.text = assistantChat.recent[i] || ""
        removing = failed = false
    }
    onOpened: pick(list.count ? 0 : -1)
    Connections {
        target: assistantChat
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) dialog.close() }
    }
    Text {
        text: "历史会话"
        color: theme.ink
        font.pixelSize: 19
    }
    Tool { anchors.right: parent.right; y: -4; label: "×"; onClicked: dialog.close() }
    Text {
        id: help; y: 38; width: parent.width; wrapMode: Text.Wrap
        color: theme.muted; font.pixelSize: 13
        text: assistantChat.profile.mode === 0
              ? "仅保存当前网关的会话编号和名称。重新连接后，网关不会恢复之前的对话内容。"
              : "仅列出当前连接和工作目录的会话。历史内容由服务提供，打开时不会恢复终端授权。"
    }
    ListView {
        id: list; width: parent.width; clip: true
        anchors.top: help.bottom; anchors.topMargin: 10
        anchors.bottom: title.top; anchors.bottomMargin: 8
        spacing: 2; model: assistantChat.recent
        ScrollBar.vertical: ScrollBar {}
        delegate: ItemDelegate {
            width: list.width-10; height: 36
            contentItem: Text {
                text: modelData; textFormat: Text.PlainText; elide: Text.ElideRight
                color: theme.ink; verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: list.currentIndex === index ? theme.raised : theme.field
                radius: 7
            }
            onClicked: dialog.pick(index)
        }
        Text { visible: list.count===0; text: "暂无历史会话"; anchors.centerIn: parent; color: theme.muted }
    }
    ConnectionField {
        id: title; width: parent.width; enabled: list.currentIndex>=0
        anchors.bottom: actions.top; anchors.bottomMargin: 12
        label: dialog.failed ? "保存失败，请检查设置文件" :
               dialog.removing ? "仅移除本地记录，已打开的会话和服务器内容仍保留" : "会话名称"
        input.maximumLength: 80
    }
    Row {
        id: actions; anchors.bottom: parent.bottom; spacing: 4
        Tool {
            width: 90; label: "打开"; enabled: list.currentIndex>=0; primary: enabled
            onClicked: { assistantChat.resumeRecent(list.currentIndex); dialog.close() }
        }
        Tool {
            width: 100; label: "重命名"; enabled: list.currentIndex>=0 && !!title.text.trim()
            onClicked: {
                if (assistantChat.editRecent(list.currentIndex,title.text,false)) dialog.pick(0)
                else dialog.failed = true
            }
        }
        Tool {
            width: 100; label: dialog.removing ? "确认移除" : "移除"; enabled: list.currentIndex>=0
            onClicked: {
                if (!dialog.removing) dialog.removing=true
                else if (assistantChat.editRecent(list.currentIndex,"",true)) dialog.pick(list.count ? 0 : -1)
                else dialog.failed=true
            }
        }
        Tool {
            width: 150; label: "压缩当前对话"
            visible: assistantChat.profile.mode !== 0 && !assistantChat.profile.provider
            enabled: assistantChat.current>=0
            onClicked: { assistantChat.compact(); dialog.close() }
        }
    }
}
