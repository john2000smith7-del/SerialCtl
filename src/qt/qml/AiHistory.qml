import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: dialog
    property var assistantChat
    parent: Overlay.overlay
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: Math.min(530, parent.width - 16)
    height: Math.min(460, parent.height - 16)
    padding: theme.dialogPadding
    modal: true
    focus: true
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }
    property bool confirming: false
    property var rows: []
    readonly property int sourceIndex: list.currentIndex >= 0 && list.currentIndex < rows.length ?
                                          rows[list.currentIndex].sourceIndex : -1
    function refresh() {
        rows = assistantChat.searchRecent(search.text)
        pick(rows.length ? 0 : -1)
        list.positionViewAtBeginning()
    }
    property bool importing: false
    property string notice: ""
    onClosed: {
        assistantChat.cancelHistoryImport()
        confirming = importing = false
        rows = []
        notice = ""
    }
    property bool removing: false
    property bool failed: false
    function pick(i) {
        list.currentIndex = i
        title.text = i >= 0 ? rows[i].title : ""
        removing = failed = false
    }
    onOpened: { assistantChat.refreshRecent(); search.text = ""; refresh(); search.forceActiveFocus() }
    Connections {
        target: assistantChat
        function onImportFinished(note) {
            dialog.importing = false
            dialog.notice = note
            dialog.refresh()
        }
        function onChanged() { if (!assistantChat.connected || assistantChat.busy) dialog.close() }
    }

    Item {
        id: headerRow
        width: parent.width; height: 28
        Text {
            height: 28; verticalAlignment: Text.AlignVCenter
            text: "历史会话"; color: theme.ink; font: titleFont
        }
        Tool {
            anchors.right: closeBtn.left; anchors.rightMargin: 8
            height: 28; selected: true; ink: theme.accent
            label: dialog.importing ? "正在导入…" : dialog.confirming ? "确认导入" : "导入旧版历史…"
            enabled: !dialog.importing
            onClicked: {
                if (!dialog.confirming) {
                    dialog.confirming = true
                    dialog.notice = "只追加当前连接的会话编号和标题。标题可能包含首条消息的内容。不会导入授权或修改旧版记录。"
                    return
                }
                dialog.confirming = false
                dialog.importing = assistantChat.importHistory()
                dialog.notice = dialog.importing ? "" : "当前无法导入，请稍后再试"
            }
        }
        Tool {
            id: closeBtn
            anchors.right: parent.right; width: 28; height: 28
            glyph: 29; hint: "关闭历史记录"; onClicked: dialog.close()
        }
    }

    Text {
        id: help
        anchors.top: headerRow.bottom; anchors.topMargin: visible ? 8 : 0
        width: parent.width; wrapMode: Text.Wrap
        visible: dialog.notice.length > 0
        height: visible ? implicitHeight : 0
        color: theme.muted; font.pixelSize: 13
        text: dialog.notice
    }

    TextField {
        id: search
        width: parent.width; height: 32
        anchors.top: help.bottom; anchors.topMargin: 10
        leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
        verticalAlignment: TextInput.AlignVCenter
        placeholderText: "搜索会话名称或项目路径"
        color: theme.ink; placeholderTextColor: theme.muted; selectByMouse: true; hoverEnabled: true
        font.family: uiFontFamily; font.pixelSize: 14
        selectedTextColor: "white"; selectionColor: theme.accent
        background: RoundedBox {
            radius: theme.fieldRadius; color: theme.field; borderWidth: theme.hairline
            borderColor: search.activeFocus ? theme.accent : (search.hovered ? theme.borderHover : theme.border)
        }
        onTextEdited: dialog.refresh()
    }

    RoundedBox {
        id: listFrame
        width: parent.width
        anchors.top: search.bottom; anchors.topMargin: 10
        anchors.bottom: title.top; anchors.bottomMargin: 10
        color: theme.field; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius
        ListView {
            id: list
            anchors.fill: parent; anchors.margins: 6; clip: true
            spacing: 2; model: dialog.rows; boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { id: historyScroll }
            delegate: ItemDelegate {
                width: list.width - (historyScroll.visible ? 12 : 0)
                readonly property bool hasSubLine: !!(modelData.directory || modelData.timestamp || modelData.changeCount > 0)
                height: hasSubLine ? 48 : 34
                topPadding: 5; bottomPadding: 5; leftPadding: 10; rightPadding: 10
                contentItem: Column {
                    spacing: 2
                    anchors.verticalCenter: parent.verticalCenter
                    Text {
                        width: parent.width
                        text: modelData.title
                        textFormat: Text.PlainText; elide: Text.ElideRight; maximumLineCount: 1
                        color: theme.ink
                        font.family: uiFontFamily; font.pixelSize: 14
                    }
                    Text {
                        visible: hasSubLine
                        width: parent.width
                        readonly property string changeTag: modelData.changeCount > 0 ? (modelData.changeCount + " 个修改") : ""
                        readonly property string timeTag: modelData.timestamp || ""
                        readonly property string dirTag: modelData.directory || ""
                        text: [timeTag, changeTag, dirTag].filter(function(s) { return !!s }).join(" · ")
                        textFormat: Text.PlainText; elide: Text.ElideMiddle; maximumLineCount: 1
                        color: theme.muted
                        font.family: uiFontFamily; font.pixelSize: 12
                    }
                }
                background: Rectangle {
                    color: list.currentIndex === index ? theme.raised : (parent.hovered ? theme.window : "transparent")
                    radius: theme.itemRadius
                }
                onClicked: dialog.pick(index)
                onDoubleClicked: {
                    dialog.pick(index)
                    if (dialog.sourceIndex >= 0) {
                        assistantChat.resumeRecent(dialog.sourceIndex)
                        dialog.close()
                    }
                }
            }
            Text {
                visible: list.count === 0
                text: search.text ? "没有匹配的会话" : "暂无历史会话"
                anchors.centerIn: parent; color: theme.muted; font.pixelSize: 14
            }
        }
    }

    ConnectionField {
        id: title; width: parent.width; enabled: list.currentIndex >= 0
        anchors.bottom: actions.top; anchors.bottomMargin: 12
        label: dialog.failed ? "保存失败，请检查设置文件" :
               dialog.removing ? "确认移除本地记录？" : "会话名称"
        input.maximumLength: 80
        input.onTextEdited: dialog.removing = false
    }

    Row {
        enabled: !dialog.importing
        id: actions; anchors.bottom: parent.bottom; spacing: 8
        Tool {
            label: "打开"; enabled: list.currentIndex >= 0
            primary: enabled; selected: !enabled; ink: enabled ? theme.ink : theme.muted
            onClicked: { assistantChat.resumeRecent(dialog.sourceIndex); dialog.close() }
        }
        Tool {
            label: "重命名"; selected: true
            enabled: list.currentIndex >= 0 && !!title.text.trim(); opacity: enabled ? 1 : 0.45
            onClicked: {
                if (assistantChat.editRecent(dialog.sourceIndex, title.text, false)) dialog.refresh()
                else dialog.failed = true
            }
        }
        Tool {
            label: dialog.removing ? "确认移除" : "移除"; selected: true
            ink: dialog.removing ? theme.danger : theme.ink
            enabled: list.currentIndex >= 0; opacity: enabled ? 1 : 0.45
            onClicked: {
                if (!dialog.removing) dialog.removing = true
                else if (assistantChat.editRecent(dialog.sourceIndex, "", true)) dialog.refresh()
                else dialog.failed = true
            }
        }
        Tool {
            label: "压缩当前对话"; selected: true
            visible: assistantChat.profile.mode === 0 || !assistantChat.profile.provider
            enabled: assistantChat.current >= 0; opacity: enabled ? 1 : 0.45
            onClicked: { assistantChat.compact(); dialog.close() }
        }
    }
}
