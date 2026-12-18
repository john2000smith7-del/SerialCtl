import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: pane
    property int scope: 0
    property string folder: ""
    property string requested: ""
    readonly property bool git: scope >= 2
    property var assistantChat: null
    onAssistantChatChanged: if (!git && viewer) { viewer.close(); selected=0 }
    property var entries: git ? gitChanges.entries : !assistantChat ? [] : scope===0 ? assistantChat.turnChanges : assistantChat.changes
    property int selected: 0
    readonly property var current: entries[selected] || ({})
    function refresh(id) {
        if (git && folder) gitChanges.query(folder, scope===3, id || "")
        else gitChanges.clear()
    }
    function changeScope(index) {
        if (scope===index) return
        viewer.close()
        selected=0
        scope=index
        refresh("")
    }
    Connections {
        target: gitChanges
        function onUpdated() {
            if (!pane.git || gitChanges.busy || !viewer.visible) return
            if (gitChanges.preview !== pane.requested) { viewer.close(); return }
            for (var i=0; i<gitChanges.entries.length; ++i) {
                if (gitChanges.entries[i].id===pane.requested) { pane.selected=i; return }
            }
            viewer.close()
        }
    }
    Timer {
        interval: 10000; repeat: true
        running: pane.visible && pane.git && !!pane.folder && !viewer.visible && !gitChanges.busy && (!gitChanges.notice || gitChanges.notice==="Git 工作区干净" || gitChanges.notice==="仓库暂无提交")
        onTriggered: pane.refresh("")
    }
    function action(key) {
        return ({create:"新增", edit:"编辑", move:"移动", delete:"删除"})[key] || "修改"
    }
    onEntriesChanged: {
        if (git) return
        selected=0
        viewer.close()
        files.positionViewAtBeginning()
    }
    Row {
        id: scopes; width: parent.width; spacing: 3
        Repeater {
            model: ["本轮","全部","Git 状态","Git 历史"]
            Tool {
                width: (scopes.width-9)/4; label: modelData; selected: pane.scope===index
                onClicked: pane.changeScope(index)
            }
        }
    }
    Row {
        id: controls; anchors.top: scopes.bottom; visible: pane.git
        height: visible ? 34 : 0; width: parent.width
        Tool { width: parent.width*0.4; glyph: 16; hint: "选择目录"; ink: theme.accent
            onClicked: {
                var path=sftpDialogs.gitDirectory()
                if (path) { pane.folder=path; pane.refresh("") }
            }
        }
        Tool { width: parent.width*0.3; glyph: 14; hint: "刷新"; enabled: !!pane.folder && !gitChanges.busy
            onClicked: pane.refresh("") }
        Tool { width: parent.width*0.3; label: "清除"; enabled: !!pane.folder
            onClicked: { pane.folder=""; gitChanges.clear() } }
    }
    Text {
        id: summary; width: parent.width; anchors.top: controls.bottom; anchors.topMargin: 6
        text: pane.git ? pane.folder || "选择可信的本地 Git 工作区" :
              (pane.scope===0 ? "本轮" : "本次对话") + (entries.length ? "  ·  " + entries.length + " 条改动" : "暂无文件改动")
        elide: Text.ElideMiddle; textFormat: Text.PlainText
        color: theme.ink; font.pixelSize: 15; font.bold: true
    }
    Text {
        id: guide; anchors.top: summary.bottom; anchors.topMargin: 8; width: parent.width
        wrapMode: Text.Wrap; font.pixelSize: 12; color: theme.muted
        maximumLineCount: 4; elide: Text.ElideRight; textFormat: Text.PlainText
        text: !pane.git ? "显示最近的工具和服务端变更报告，最多 100 条。点击文件查看差异。" :
              !pane.folder ? "仅在本机预览，不授予 AI 访问权限。" :
              gitChanges.busy ? "正在读取 Git 数据…" : gitChanges.notice ||
              (pane.scope===3 ? "最近 30 次提交" : "工作区") + " · " + pane.entries.length + " 条文件改动"
    }
    ListView {
        id: files; anchors.top: guide.bottom; anchors.topMargin: 10; width: parent.width
        anchors.bottom: parent.bottom; clip: true; spacing: 5
        model: pane.entries
        ScrollBar.vertical: ScrollBar {}
        delegate: ItemDelegate {
            width: files.width-10; height: 62; padding: 9
            background: Rectangle {
                radius: 9; color: pane.selected===index ? theme.raised : theme.field
            }
            contentItem: Column {
                spacing: 4
                Text {
                    width: parent.width; text: modelData.path; textFormat: Text.PlainText
                    color: theme.ink; elide: Text.ElideMiddle; font.pixelSize: 14
                }
                Text {
                    width: parent.width; elide: Text.ElideRight; color: theme.accent; font.pixelSize: 12
                    textFormat: Text.PlainText
                    text: modelData.source+" · "+pane.action(modelData.action)+
                          (pane.scope===3 ? "  "+modelData.detail.split("\n")[0].replace(/^[a-f0-9]+ +/, "") :
                           pane.git ? "" : "    +"+modelData.addedLines+"   −"+modelData.removedLines)
                }
            }
            onClicked: {
                pane.selected=index
                pane.requested=modelData.id || ""
                viewer.open()
                if (pane.git && gitChanges.preview!==pane.requested) pane.refresh(pane.requested)
            }
        }
    }
    Popup {
        id: viewer
        parent: Overlay.overlay; anchors.centerIn: parent
        width: Math.min(900,parent.width-48); height: Math.min(640,parent.height-48)
        padding: 16; modal: true; focus: true
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        Text {
            id: name; width: parent.width-52; color: theme.ink; textFormat: Text.PlainText
            wrapMode: Text.WrapAnywhere; maximumLineCount: 3; elide: Text.ElideMiddle
            text: pane.current.path || ""; font.pixelSize: 16
        }
        Tool { anchors.right: parent.right; glyph: 29; hint: "关闭修改预览"; onClicked: viewer.close() }
        Text {
            id: subtitle; anchors.top: name.bottom; anchors.topMargin: 10; color: theme.accent
            text: (pane.current.source||"")+" · "+pane.action(pane.current.action)+"   +"+(pane.current.addedLines||0)+
                  "   −"+(pane.current.removedLines||0)+(pane.current.truncated ? "  ·  已截断" : "")
        }
        ScrollView {
            clip: true; width: parent.width
            anchors.top: subtitle.bottom; anchors.topMargin: 12; anchors.bottom: parent.bottom
            TextArea {
                readOnly: true; selectByMouse: true; wrapMode: TextEdit.WrapAnywhere
                textFormat: TextEdit.PlainText; font.family: "Consolas"; font.pixelSize: 14
                color: theme.ink; background: Rectangle { color: theme.field; radius: 8 }
                text: !viewer.visible ? "" : pane.git && gitChanges.busy ? "正在读取 Git 补丁…" :
                      pane.git ? (pane.current.detail || "")+"\n\n"+(pane.current.diff || "") :
                      pane.current.diff || pane.current.detail || "该操作未返回文本差异。"
            }
        }
    }
}
