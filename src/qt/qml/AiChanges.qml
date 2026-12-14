import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: pane
    property var entries: assistantChat.changes
    property int selected: 0
    readonly property var current: entries[selected] || ({})
    function action(key) {
        return ({create:"新增", edit:"编辑", move:"移动", delete:"删除"})[key] || "修改"
    }
    onEntriesChanged: {
        selected=0
        viewer.close()
        files.positionViewAtBeginning()
    }
    Text {
        id: summary; width: parent.width; y: 6
        text: entries.length ? "本次对话  ·  " + entries.length + " 条改动" : "本次对话暂无文件改动"
        color: theme.ink; font.pixelSize: 15; font.bold: true
    }
    Text {
        id: guide; anchors.top: summary.bottom; anchors.topMargin: 8; width: parent.width
        wrapMode: Text.Wrap; font.pixelSize: 12; color: theme.muted
        text: "显示最近的工具和服务端变更报告，最多 100 条。点击文件查看差异。"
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
                    text: modelData.source+" · "+pane.action(modelData.action)+"    +"+modelData.addedLines+"   −"+modelData.removedLines
                }
            }
            onClicked: { pane.selected=index; viewer.open() }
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
        Tool { anchors.right: parent.right; label: "×"; onClicked: viewer.close() }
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
                text: viewer.visible ? pane.current.diff || pane.current.detail || "该操作未返回文本差异。" : ""
            }
        }
    }
}
