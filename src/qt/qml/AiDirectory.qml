import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: browser
    property var assistantChat
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(560,parent.width-16)
    height: Math.min(480,parent.height-16)
    padding: 18; modal: true; focus: true
    background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
    property string notice: ""
    property bool loading: false
    property var sources: []
    property var channel: null
    property string key: ""
    property string verifiedPath: ""
    function validSource() {
        return !key || (channel && channel.connected &&
                        sessions.projectSource(assistantChat.profile,key) === channel)
    }
    function cancel() {
        assistantChat.cancelBrowse()
        if (channel) channel.cancelProject()
        loading=false
        verifiedPath=""
    }
    function choose(index) {
        cancel()
        key=index>0 ? sources[index-1].key : ""
        channel=key ? sessions.projectSource(assistantChat.profile,key) : null
        folder.text=key ? (channel && channel.sftp.loaded ? channel.sftp.path : "") : assistantChat.directory
        browse(folder.text)
    }
    function browse(path) {
        list.model=[]
        verifiedPath=""
        if (!validSource()) {
            notice="所选 SSH 会话已断开，请重新打开项目目录"
            return
        }
        notice="正在读取服务器目录…"
        loading=true
        if (key) channel.browseProject(path)
        else assistantChat.browseDirectory(path)
    }
    function complete(path,children,error) {
        if (!visible || !loading || !validSource()) return
        loading=false
        notice=error || (children.length ? "点击子目录进入" : "没有可见子目录")
        if (!error) {
            folder.text=verifiedPath=path
            list.model=children
        }
    }
    onOpened: {
        sources=sessions.projectSources(assistantChat.profile)
        source.model=["AI 连接"].concat(sources.map(function(item){return item.label}))
        source.index=0
        choose(0)
    }
    onClosed: {
        cancel()
        channel=null
        key=""
        sources=[]
        list.model=[]
    }
    Connections {
        target: browser.channel
        function onProjectResult(path,children,error) { browser.complete(path,children,error) }
        function onStateChanged() { if (!browser.validSource()) browser.close() }
    }
    Connections {
        target: assistantChat
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) browser.close() }
        function onDirectoryResult(path,children,error) {
            if (!browser.key) browser.complete(path,children,error)
        }
    }
    ConnectionChoice {
        id: source; width: parent.width
        visible: browser.sources.length>0
        label: "浏览目录使用的连接"
        input.onActivated: browser.choose(index)
    }
    ConnectionField {
        id: folder; y: source.visible ? 60 : 0; width: parent.width; label: "SSH 项目目录"
        input.enabled: !browser.loading
        input.onAccepted: browser.browse(folder.text)
    }
    Row {
        id: actions; y: folder.y+62; spacing: 6
        Tool { width: 90; glyph: 16; label: "主目录"; enabled: !browser.loading; onClicked: browser.browse("") }
        Tool {
            width: 90; glyph: 33; label: "上一级"; enabled: !browser.loading && folder.text.length>1
            onClicked: {
                var path=folder.text.replace(/\/+$/, "")
                browser.browse(path.slice(0,path.lastIndexOf("/")) || "/")
            }
        }
        Tool { width: 80; glyph: 14; label: "浏览"; enabled: !browser.loading; onClicked: browser.browse(folder.text) }
    }
    Text {
        id: note; y: actions.y+42; width: parent.width; wrapMode: Text.WrapAnywhere; maximumLineCount: 2; elide: Text.ElideRight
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
            enabled: !browser.loading && folder.text.charAt(0)==="/" &&
                     (!browser.key || (browser.validSource() && folder.text===browser.verifiedPath))
            onClicked: {
                if (!browser.validSource()) return
                assistantChat.newChat(folder.text)
                browser.close()
            }
        }
    }
}
