import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: evidence
    property int tab: 0
    property var view: boardTest.state.view || ({})
    Row {
        width: parent.width-34; spacing: 6
        Repeater {
            model: ["终端","测试项","命令执行"]
            Tool { height: 28; label: modelData; selected: true; primary: index===evidence.tab
                onClicked: evidence.tab=index }
        }
    }
    Rectangle { y: 36; width: parent.width; height: 1; color: theme.border }
    Tool {
        anchors.right: parent.right; width: 30; height: 28; glyph: 22; hint: "保存测试记录"
        enabled: !!evidence.view.log || !!evidence.view.terminal
        opacity: enabled ? 1 : 0.5
        onClicked: { const message=boardTest.exportEvidence(); if (message) statusPopup.show(message) }
    }
    ScrollView {
        visible: evidence.tab!==1; y: 44; width: parent.width; height: parent.height-y; clip: true
        contentWidth: availableWidth
        ScrollBar.vertical: AppScrollBar {}
        ScrollBar.horizontal: AppScrollBar { policy: ScrollBar.AlwaysOff }
        TextArea {
            id: record; width: parent.width; readOnly: true; selectByMouse: true; textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap; color: theme.ink; font.pixelSize: 14
            background: RoundedBox { color: theme.field; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
            text: evidence.tab===2 ? evidence.view.log || "" : evidence.view.terminal || ""
            onTextChanged: if (!selectedText.length) cursorPosition=length
        }
    }
    ListView {
        visible: evidence.tab===1; clip: true; spacing: 6
        y: 44; width: parent.width; height: parent.height-y
        model: evidence.view.results || []
        ScrollBar.vertical: AppScrollBar {}
        Text { width: parent.width; visible: !parent.count; text: "暂无测试项"; color: theme.muted }
        delegate: Rectangle {
            width: ListView.view.width-8; height: card.implicitHeight+20; radius: theme.cardRadius; color: theme.field
            Column {
                id: card; x: 10; y: 10; width: parent.width-20; spacing: 6
                Text { width: parent.width; text: modelData.name+" · "+modelData.state; color: theme.accent
                    textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere }
                Repeater {
                    model: modelData.instructions.length ? modelData.instructions : [modelData]
                    Text {
                        width: card.width; color: theme.ink; textFormat: Text.PlainText; wrapMode: Text.WrapAnywhere
                        text: modelData.command+"  ·  "+modelData.state+"\n预期  "+modelData.expected+
                              (modelData.actual ? "\n实测  "+modelData.actual : "")+(modelData.source ? "\n依据  "+modelData.source : "")
                    }
                }
            }
        }
    }
}
