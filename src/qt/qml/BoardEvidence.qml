import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: evidence
    property int tab: 2
    property var view: boardTest.state.view || ({})
    Row {
        width: parent.width-24; spacing: 3
        Repeater {
            model: ["终端","测试项","记录"]
            Tool { width: (evidence.width-32)/3; label: modelData; selected: index===evidence.tab
                onClicked: evidence.tab=index }
        }
    }
    ScrollView {
        visible: evidence.tab!==1; y: 44; width: parent.width; height: parent.height-y; clip: true
        TextArea {
            id: record; readOnly: true; selectByMouse: true; textFormat: TextEdit.PlainText
            wrapMode: TextEdit.Wrap; color: theme.ink; font.pixelSize: 14
            background: Rectangle { color: theme.field; radius: 8 }
            text: evidence.tab===2 ? evidence.view.log || "暂无执行记录" : evidence.view.terminal || "暂无工位串口输出"
            onTextChanged: if (!selectedText.length) cursorPosition=length
        }
    }
    ListView {
        visible: evidence.tab===1; clip: true; spacing: 6
        y: 44; width: parent.width; height: parent.height-y
        model: evidence.view.results || []
        ScrollBar.vertical: ScrollBar {}
        Text { width: parent.width; visible: !parent.count; text: "暂无测试项"; color: theme.muted }
        delegate: Rectangle {
            width: ListView.view.width-8; height: card.implicitHeight+20; radius: 9; color: theme.field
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
