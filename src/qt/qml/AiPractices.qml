import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: dialog
    parent: Overlay.overlay
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: Math.min(550, parent.width - 16)
    height: Math.min(440, parent.height - 16)
    padding: theme.dialogPadding
    modal: true
    focus: true
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }
    property string pending: ""
    property var assistantChat
    property var workspacePractices
    readonly property bool idle: !workspacePractices.busy
    closePolicy: idle ? Popup.CloseOnEscape : Popup.NoAutoClose
    onClosed: {
        pending = ""
        draft.clear()
        workspacePractices.clear()
    }
    Connections {
        target: workspacePractices
        function onSaved() { draft.clear() }
    }
    readonly property bool ssh: assistantChat.connected && assistantChat.profile.mode === 1 &&
                                !assistantChat.profile.provider && assistantChat.directory.startsWith("/")

    Item {
        id: headerRow
        width: parent.width; height: 28
        Text {
            height: 28; verticalAlignment: Text.AlignVCenter
            text: workspacePractices.remote ? "SSH 项目经验" : "本地项目经验"
            color: theme.ink; font: titleFont
        }
        Tool {
            visible: dialog.ssh; height: 28
            anchors.right: closeBtn.left; anchors.rightMargin: 8
            enabled: dialog.idle && !assistantChat.busy; opacity: enabled ? 1 : 0.45
            selected: true; label: "读取 SSH 项目"; ink: theme.accent
            onClicked: { dialog.pending = ""; assistantChat.loadRemotePractices() }
        }
        Tool {
            id: closeBtn
            anchors.right: parent.right; width: 28; height: 28; glyph: 29
            hint: "关闭项目经验"; enabled: dialog.idle; onClicked: dialog.close()
        }
    }

    Text {
        id: remoteSub
        anchors.top: headerRow.bottom; anchors.topMargin: visible ? 8 : 0
        width: parent.width
        visible: workspacePractices.remote
        height: visible ? implicitHeight : 0
        color: theme.muted; font.pixelSize: 13
        text: workspacePractices.remote
              ? "当前 SSH 对话项目 · " + assistantChat.profile.user + "@" + assistantChat.profile.host + ":" + assistantChat.profile.port
              : ""
        textFormat: Text.PlainText; maximumLineCount: 2; elide: Text.ElideRight; wrapMode: Text.Wrap
    }

    Item {
        id: folderRow
        anchors.top: remoteSub.bottom; anchors.topMargin: 12
        width: parent.width; height: 28
        Tool {
            id: choose; height: 28; selected: true; label: "本地目录"; ink: theme.accent
            enabled: dialog.idle
            onClicked: { dialog.pending = ""; workspacePractices.choose() }
        }
        Text {
            id: practicePath
            anchors.left: choose.right; anchors.leftMargin: 10
            anchors.right: reload.left; anchors.rightMargin: 10
            anchors.verticalCenter: choose.verticalCenter
            text: workspacePractices.folder ? workspacePractices.folder.replace(/\/$/, "") + "/AGENTS.md" : "未选择目录"
            elide: Text.ElideMiddle; textFormat: Text.PlainText
            color: workspacePractices.folder ? theme.ink : theme.muted; font.pixelSize: 13
            AppToolTip { visible: hovered.containsMouse && practicePath.truncated; text: practicePath.text }
            MouseArea { id: hovered; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
        }
        Tool {
            id: reload; anchors.right: parent.right; height: 28; selected: true; label: "重新读取"
            enabled: dialog.idle && !!workspacePractices.folder; opacity: enabled ? 1 : 0.45
            onClicked: {
                dialog.pending = ""
                if (workspacePractices.remote) assistantChat.loadRemotePractices()
                else workspacePractices.load(workspacePractices.folder)
            }
        }
    }

    RoundedBox {
        id: viewerBox
        anchors.top: folderRow.bottom; anchors.topMargin: 10
        anchors.bottom: draft.top; anchors.bottomMargin: 10
        width: parent.width
        color: theme.field; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius
        ScrollView {
            anchors.fill: parent; anchors.margins: 4; clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: AppScrollBar {}
            ScrollBar.horizontal: AppScrollBar { policy: ScrollBar.AlwaysOff }
            TextArea {
                width: parent.width
                readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap; textFormat: TextEdit.PlainText
                text: workspacePractices.content; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14
                placeholderText: workspacePractices.loaded ? "暂无项目经验" : "未选择目录"
                placeholderTextColor: theme.muted
                background: null
            }
        }
    }

    TextField {
        id: draft
        anchors.bottom: noticeLabel.top; anchors.bottomMargin: noticeLabel.visible ? 8 : 12
        width: parent.width; height: 32
        leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
        verticalAlignment: TextInput.AlignVCenter
        enabled: dialog.idle; selectByMouse: true; hoverEnabled: true
        color: enabled ? theme.ink : theme.muted; placeholderTextColor: theme.muted
        font.family: uiFontFamily; font.pixelSize: 14
        selectedTextColor: "white"; selectionColor: theme.accent
        placeholderText: "输入一条经验…"
        background: RoundedBox {
            color: draft.enabled ? theme.field : theme.raised
            borderWidth: theme.hairline
            borderColor: draft.activeFocus ? theme.accent : (draft.hovered && draft.enabled ? theme.borderHover : theme.border)
            radius: theme.fieldRadius
        }
        onTextEdited: dialog.pending = ""
    }

    Text {
        id: noticeLabel
        anchors.bottom: footerRow.top; anchors.bottomMargin: visible ? 10 : 0
        width: parent.width
        visible: text.length > 0
        height: visible ? implicitHeight : 0
        color: theme.muted; font.pixelSize: 13
        wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight; textFormat: Text.PlainText
        text: dialog.pending === "undo" ? "将恢复上次写入前的文件。若当时文件不存在，将删除新建的文件。" :
              dialog.pending === "append" ? "请核对上方路径和内容。确认后将写入项目的 AGENTS.md。" : workspacePractices.notice
    }

    Item {
        id: footerRow
        anchors.bottom: parent.bottom
        width: parent.width; height: 32
        Tool {
            selected: true
            label: dialog.pending ? "取消" : "撤销上次写入"
            enabled: dialog.idle && (dialog.pending !== "" || workspacePractices.canUndo)
            opacity: enabled ? 1 : 0.45
            onClicked: dialog.pending = dialog.pending ? "" : "undo"
        }
        Tool {
            anchors.right: parent.right
            primary: enabled; selected: !enabled
            ink: enabled ? theme.ink : theme.muted
            label: dialog.pending === "undo" ? "确认撤销" : dialog.pending ? "确认写入" : "添加经验"
            enabled: dialog.idle && workspacePractices.loaded && (dialog.pending === "undo" || !!draft.text.trim())
            onClicked: {
                if (!dialog.pending) { dialog.pending = "append"; return }
                if (dialog.pending === "undo") workspacePractices.undo()
                else workspacePractices.append(draft.text)
                dialog.pending = ""
            }
        }
    }
}
