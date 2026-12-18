import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(550,parent.width-16)
    height: Math.min(440,parent.height-16)
    padding: 18
    modal: true
    focus: true
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 12 }
    property string pending: ""
    property var assistantChat
    property var workspacePractices
    readonly property bool idle: !workspacePractices.busy
    closePolicy: idle ? Popup.CloseOnEscape : Popup.NoAutoClose
    onClosed: {
        pending=""
        draft.clear()
        workspacePractices.clear()
    }
    Connections {
        target: workspacePractices
        function onSaved() { draft.clear() }
    }
    readonly property bool ssh: assistantChat.connected && assistantChat.profile.mode===1 &&
                                !assistantChat.profile.provider && assistantChat.directory.startsWith("/")
    Text { text: workspacePractices.remote ? "SSH 项目经验" : "本地项目经验"; color: theme.ink; font.pixelSize: 19 }
    Tool { anchors.right: parent.right; y: -4; glyph: 29; hint: "关闭项目经验"; enabled: dialog.idle; onClicked: dialog.close() }
    Tool {
        visible: dialog.ssh; width: 130; y: -4; anchors.right: parent.right; anchors.rightMargin: 38
        enabled: dialog.idle && !assistantChat.busy; opacity: enabled ? 1 : 0.45
        label: "读取 SSH 项目"; ink: theme.accent
        onClicked: { dialog.pending=""; assistantChat.loadRemotePractices() }
    }
    Text {
        y: 34; width: parent.width; color: theme.muted; font.pixelSize: 13
        text: workspacePractices.remote ? "当前 SSH 对话项目 · "+assistantChat.profile.user+"@"+assistantChat.profile.host+":"+assistantChat.profile.port : "仅编辑本地 AGENTS.md。此操作不会发送给 AI 或授予目录访问权限。"
        textFormat: Text.PlainText; maximumLineCount: 2; elide: Text.ElideRight; wrapMode: Text.Wrap
    }
    Tool {
        id: choose; y: 73; width: 86; label: "本地目录"; ink: theme.accent
        enabled: dialog.idle
        onClicked: { dialog.pending=""; workspacePractices.choose() }
    }
    Text {
        anchors.left: choose.right; anchors.right: reload.left; anchors.verticalCenter: choose.verticalCenter
        text: workspacePractices.folder ? workspacePractices.folder.replace(/\/$/,"")+"/AGENTS.md" : "尚未选择本地项目"
        elide: Text.ElideMiddle; textFormat: Text.PlainText; color: theme.ink; font.pixelSize: 13
        ToolTip.visible: hovered.containsMouse && truncated
        ToolTip.text: text.replace(/&/g,"&amp;").replace(/</g,"&lt;")
        MouseArea { id: hovered; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
    }
    Tool {
        id: reload; y: 73; anchors.right: parent.right; width: 80; label: "重新读取"
        enabled: dialog.idle && !!workspacePractices.folder; opacity: enabled ? 1 : 0.4
        onClicked: { dialog.pending=""; if (workspacePractices.remote) assistantChat.loadRemotePractices(); else workspacePractices.load(workspacePractices.folder) }
    }
    ScrollView {
        anchors.top: choose.bottom; anchors.bottom: draft.top; anchors.margins: 8
        width: parent.width; clip: true
        TextArea {
            readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
            text: workspacePractices.content; color: theme.ink; font.pixelSize: 14
            placeholderText: workspacePractices.loaded ? "暂无项目经验" : "选择项目目录后在这里查看经验"
            placeholderTextColor: theme.muted
            background: Rectangle { color: theme.field; border.color: theme.border; radius: 8 }
        }
    }
    TextField {
        id: draft; width: parent.width; height: 34; y: parent.height-124
        enabled: dialog.idle; selectByMouse: true
        color: theme.ink; placeholderTextColor: theme.muted
        placeholderText: "输入一条经验，最多 300 个 UTF-8 字节"
        background: Rectangle { color: theme.field; border.color: activeFocus ? theme.accent : theme.border; radius: 8 }
        onTextEdited: dialog.pending=""
    }
    Text {
        y: draft.y+39; width: parent.width; color: theme.muted; font.pixelSize: 13
        wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight; textFormat: Text.PlainText
        text: dialog.pending==="undo" ? "将恢复上次写入前的文件。若当时文件不存在，将删除新建的文件。" :
              dialog.pending==="append" ? "请核对上方路径和内容。确认后将写入项目的 AGENTS.md。" : workspacePractices.notice
    }
    Tool {
        anchors.bottom: parent.bottom; width: 108
        label: dialog.pending ? "取消" : "撤销上次写入"
        enabled: dialog.idle && (dialog.pending!=="" || workspacePractices.canUndo)
        opacity: enabled ? 1 : 0.4
        onClicked: dialog.pending=dialog.pending ? "" : "undo"
    }
    Tool {
        anchors.bottom: parent.bottom; anchors.right: parent.right; width: 110; primary: true
        anchors.rightMargin: dialog.pending ? 116 : 0
        label: dialog.pending==="undo" ? "确认撤销" : dialog.pending ? "确认写入" : "添加经验"
        enabled: dialog.idle && workspacePractices.loaded && (dialog.pending==="undo" || !!draft.text.trim())
        opacity: enabled ? 1 : 0.4
        onClicked: {
            if (!dialog.pending) { dialog.pending="append"; return }
            if (dialog.pending==="undo") workspacePractices.undo()
            else workspacePractices.append(draft.text)
            dialog.pending=""
        }
    }
}
