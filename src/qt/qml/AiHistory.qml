import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: dialog
    property var assistantChat
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(530,parent.width-16)
    height: Math.min(460,parent.height-16)
    padding: 18
    modal: true
    focus: true
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    property bool confirming: false
    property var rows: []
    readonly property int sourceIndex: list.currentIndex>=0 && list.currentIndex<rows.length ?
                                          rows[list.currentIndex].sourceIndex : -1
    function refresh() {
        rows=assistantChat.searchRecent(search.text)
        pick(rows.length ? 0 : -1)
        list.positionViewAtBeginning()
    }
    property bool importing: false
    property string notice: ""
    onClosed: {
        assistantChat.cancelHistoryImport()
        confirming=importing=false
        rows=[]
        notice=""
    }
    property bool removing: false
    property bool failed: false
    function pick(i) {
        list.currentIndex = i
        title.text = i>=0 ? rows[i].title : ""
        removing = failed = false
    }
    onOpened: { assistantChat.refreshRecent(); search.text=""; refresh(); search.forceActiveFocus() }
    Connections {
        target: assistantChat
        function onImportFinished(note) {
            dialog.importing=false
            dialog.notice=note
            dialog.refresh()
        }
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) dialog.close() }
    }
    Text {
        text: "历史会话"
        color: theme.ink
        font.pixelSize: 19
    }
    Tool {
        x: parent.width-192; y: -4; width: 150; ink: theme.accent
        label: dialog.importing ? "正在导入…" : dialog.confirming ? "确认导入" : "导入旧版历史…"
        enabled: !dialog.importing
        onClicked: {
            if (!dialog.confirming) {
                dialog.confirming=true
                dialog.notice="只追加当前连接的会话编号和标题。标题可能包含首条消息的内容。不会导入授权或修改旧版记录。"
                return
            }
            dialog.confirming=false
            dialog.importing=assistantChat.importHistory()
            dialog.notice=dialog.importing ? "" : "当前无法导入，请稍后再试"
        }
    }
    Tool { anchors.right: parent.right; y: -4; glyph: 29; hint: "关闭历史记录"; onClicked: dialog.close() }
    Text {
        id: help; y: 38; width: parent.width; wrapMode: Text.Wrap
        color: theme.muted; font.pixelSize: 13
        text: dialog.notice || (assistantChat.profile.mode === 0
              ? "仅保存当前网关的会话编号和名称。重新连接后，网关不会恢复之前的对话内容。"
              : "仅列出当前连接和工作目录的会话。历史内容由服务提供，打开时不会恢复终端授权。")
    }
    TextField {
        id: search; width: parent.width; height: 32
        anchors.top: help.bottom; anchors.topMargin: 8
        placeholderText: "搜索会话名称或项目路径"
        color: theme.ink; placeholderTextColor: theme.muted; selectByMouse: true
        background: Rectangle { radius: 8; color: theme.field; border.color: search.activeFocus ? theme.accent : theme.border }
        onTextEdited: dialog.refresh()
    }
    ListView {
        id: list; width: parent.width; clip: true
        anchors.top: search.bottom; anchors.topMargin: 8
        anchors.bottom: title.top; anchors.bottomMargin: 8
        spacing: 2; model: dialog.rows
        ScrollBar.vertical: ScrollBar {}
        delegate: ItemDelegate {
            width: list.width-10; height: modelData.directory ? 52 : 36
            contentItem: Text {
                text: modelData.title+(modelData.directory ? "\n"+modelData.directory : ""); textFormat: Text.PlainText; elide: Text.ElideRight
                color: theme.ink; verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                color: list.currentIndex === index ? theme.raised : theme.field
                radius: 7
            }
            onClicked: dialog.pick(index)
        }
        Text { visible: list.count===0; text: search.text ? "没有匹配的会话" : "暂无历史会话"; anchors.centerIn: parent; color: theme.muted }
    }
    ConnectionField {
        id: title; width: parent.width; enabled: list.currentIndex>=0
        anchors.bottom: actions.top; anchors.bottomMargin: 12
        label: dialog.failed ? "保存失败，请检查设置文件" :
               dialog.removing ? "仅移除本地记录，已打开的会话和服务器内容仍保留" : "会话名称"
        input.maximumLength: 80
    }
    Row {
        enabled: !dialog.importing
        id: actions; anchors.bottom: parent.bottom; spacing: 4
        Tool {
            width: 90; label: "打开"; enabled: list.currentIndex>=0; primary: enabled
            onClicked: { assistantChat.resumeRecent(dialog.sourceIndex); dialog.close() }
        }
        Tool {
            width: 100; label: "重命名"; enabled: list.currentIndex>=0 && !!title.text.trim()
            onClicked: {
                if (assistantChat.editRecent(dialog.sourceIndex,title.text,false)) dialog.refresh()
                else dialog.failed = true
            }
        }
        Tool {
            width: 100; label: dialog.removing ? "确认移除" : "移除"; enabled: list.currentIndex>=0
            onClicked: {
                if (!dialog.removing) dialog.removing=true
                else if (assistantChat.editRecent(dialog.sourceIndex,"",true)) dialog.refresh()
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
