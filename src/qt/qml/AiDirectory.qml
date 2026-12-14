import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: browser
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560,parent.width-16)
    height: Math.min(480,parent.height-16)
    padding: 18; modal: true; focus: true
    background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
    property string notice: ""
    property bool loading: false
    function browse(path) {
        notice = "正在读取服务器目录…"
        loading = true
        list.model = []
        assistantChat.browseDirectory(path)
    }
    onOpened: {
        folder.text = assistantChat.directory
        browse(folder.text)
    }
    onClosed: assistantChat.cancelBrowse()
    Connections {
        target: assistantChat
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) browser.close() }
        function onDirectoryResult(path, children, error) {
            if (!browser.visible) return
            browser.loading = false
            browser.notice = error || (children.length ? "点击子目录进入" : "没有可见子目录")
            if (!error) {
                folder.text = path
                list.model = children
            }
        }
    }
    ConnectionField {
        id: folder; width: parent.width; label: "SSH 项目目录"
        input.enabled: !browser.loading
        input.onAccepted: browser.browse(folder.text)
    }
    Row {
        id: actions; y: 62; spacing: 6
        Tool { width: 90; label: "主目录"; enabled: !browser.loading; onClicked: browser.browse("") }
        Tool {
            width: 90; label: "上一级"; enabled: !browser.loading && folder.text.length>1
            onClicked: {
                var path=folder.text.replace(/\/+$/, "")
                browser.browse(path.slice(0,path.lastIndexOf("/")) || "/")
            }
        }
        Tool { width: 80; label: "浏览"; enabled: !browser.loading; onClicked: browser.browse(folder.text) }
    }
    Text {
        id: note; y: 106; width: parent.width; wrapMode: Text.WrapAnywhere
        color: theme.muted; textFormat: Text.PlainText; text: browser.notice
    }
    ListView {
        id: list; anchors.top: note.bottom; anchors.topMargin: 10
        anchors.bottom: apply.top; anchors.bottomMargin: 12
        width: parent.width; clip: true; spacing: 2
        ScrollBar.vertical: ScrollBar {}
        delegate: ItemDelegate {
            width: list.width-10; height: 34
            contentItem: Text {
                text: modelData.slice(modelData.lastIndexOf("/")+1); textFormat: Text.PlainText
                color: theme.ink; elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle { radius: 7; color: parent.hovered ? theme.raised : theme.field }
            onClicked: browser.browse(modelData)
        }
    }
    Row {
        id: apply; anchors.bottom: parent.bottom; width: parent.width
        Tool { width: parent.width/2; label: "取消"; onClicked: browser.close() }
        Tool {
            width: parent.width/2; label: "在此目录新建对话"; primary: enabled
            enabled: !browser.loading && folder.text.charAt(0)==="/"
            onClicked: { assistantChat.newChat(folder.text); browser.close() }
        }
    }
}
