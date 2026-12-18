import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: sidebar
    property var pane: null
    property bool power: false
    property alias viewport: terminal
    readonly property int tab: !power && pane ? pane.sidebarTab : 0
    readonly property var selected: pane ? pane.monitorTarget : null
    readonly property var executions: !power && pane ? pane.assistantChat.executions : []
    Rectangle {
        id: header
        width: parent.width; height: sidebar.power ? 37 : sidebar.tab===1 ? 45 : 89
        radius: 8; color: sidebar.power ? "transparent" : theme.panel; border.color: sidebar.power ? "transparent" : theme.border
        Text { visible: sidebar.power && parent.width>=410; x: 0; y: 8; text: "实时终端"; color: theme.muted; font.family: uiFontFamily; font.pixelSize: 15 }
        Row {
            visible: !sidebar.power
            x: 8; y: 6; spacing: parent.width<280 ? 4 : 8
            Repeater {
                model: ["终端","修改","命令执行"]
                Tool {
                    width: index===2 ? 84 : 58; height: 32
                    label: modelData; selected: true
                    primary: sidebar.tab===index
                    onClicked: if (pane) pane.sidebarTab=index
                }
            }
        }
        Tool {
            id: wrapTool
            readonly property bool wide: parent.width>=352
            visible: sidebar.tab===0
            width: wide ? 88 : 32; height: 32
            y: sidebar.power ? 2 : wide ? 6 : 51
            anchors.right: parent.right; anchors.rightMargin: sidebar.power || wide ? 38 : 8
            glyph: wide ? -1 : 20; compact: !wide
            label: pane && pane.longLines ? "自动折行" : "长行查看"
            selected: !!pane && pane.longLines
            enabled: !!sidebar.selected
            onClicked: pane.longLines=!pane.longLines
        }
        Rectangle { x: sidebar.power ? 0 : 8; anchors.bottom: parent.bottom; anchors.bottomMargin: sidebar.power ? 0 : parent.height-45;
                    width: parent.width-2*x; height: 1; color: theme.border }
        ConnectionChoice {
            id: targetChoice; x: sidebar.power && parent.width>=410 ? 96 : 8; y: sidebar.power ? 2 : 51
            width: sidebar.power || !wrapTool.wide ? Math.max(0,wrapTool.x-x-6) : parent.width-x-8
            visible: sidebar.tab===0; showLabel: false; label: "实时终端"
            model: sessions.monitorTargets; input.textRole: "label"; input.height: 32
            function sync() {
                index=0
                if (!pane || !model) return
                for(let i=1;i<model.length;i++) if(model[i].target===pane.monitorTarget){ index=i; return }
                if (pane.monitorTarget) pane.monitorTarget=null
            }
            onModelChanged: Qt.callLater(sync)
            input.onActivated: if (pane) { pane.monitorTarget=model[index].target; pane.longLines=false }
        }
        ConnectionChoice {
            id: commands; x: 8; y: 51; width: copyOutput.x-x-6
            visible: sidebar.tab===2; showLabel: false; label: "命令执行"
            model: sidebar.executions.length ? sidebar.executions : [{command:"暂无命令执行记录"}]
            input.textRole: "command"; input.height: 32; enabled: sidebar.executions.length>0
            onModelChanged: if(index<0) index=0
        }
        Tool {
            id: copyOutput
            anchors.right: parent.right; anchors.rightMargin: 8; y: 51
            visible: sidebar.tab===2; glyph: 4; hint: "复制全部输出"
            enabled: !!sidebar.executions[commands.index]
            onClicked: {
                if (execText.selectedText.length) execText.copy()
                else pane.assistantChat.copyExecutionOutput(commands.index)
            }
        }
    }
    onPaneChanged: Qt.callLater(targetChoice.sync)
    onSelectedChanged: Qt.callLater(targetChoice.sync)
    AiChanges {
        assistantChat: !sidebar.power && pane ? pane.assistantChat : null; visible: sidebar.tab===1
        y: header.height+(sidebar.power ? 7 : 8); width: parent.width; height: parent.height-y
    }
    Rectangle {
        id: terminal; visible: sidebar.tab===0
        y: header.height+8; width: parent.width; height: parent.height-y
        clip: true; radius: 8; color: theme.field; border.color: theme.border
        Text {
            anchors.centerIn: parent; width: parent.width-20; horizontalAlignment: Text.AlignHCenter
            visible: !sidebar.power && !sidebar.selected; text: "请在上方选择已连接的实时终端"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
        }
        ScrollView {
            id: longViewer; anchors.fill: parent; anchors.margins: 3
            visible: !!sidebar.selected && pane.longLines
            TextArea {
                id: longText; readOnly: true; selectByMouse: true; wrapMode: TextEdit.NoWrap; textFormat: TextEdit.PlainText
                font.family: "Consolas"; font.pixelSize: 14; color: theme.ink; background: null
            }
            Timer {
                running: longViewer.visible; repeat: true; triggeredOnStart: true; interval: 300
                onTriggered: { const view=root.activeTerminalView(); if (view) longText.text=view.monitorText() }
                onRunningChanged: if (!running) longText.clear()
            }
        }
    }
    Rectangle {
        visible: sidebar.tab===2; y: header.height+8; width: parent.width; height: parent.height-y
        radius: 8; color: theme.field; border.color: theme.border
        Text {
            anchors.centerIn: parent; visible: !sidebar.executions.length
            text: "暂无命令执行记录"; font.pixelSize: 13; color: theme.muted
        }
        ScrollView {
            anchors.fill: parent; anchors.margins: 8; clip: true
            visible: sidebar.executions.length>0
            TextArea {
                id: execText
                readonly property var record: sidebar.executions[commands.index] || ({})
                text: (record.command || "") + "\n" + (record.state || "") + "\n\n" + (record.output || "")
                readOnly: true; selectByMouse: true; wrapMode: TextEdit.NoWrap; textFormat: TextEdit.PlainText
                font.family: "Consolas"; font.pixelSize: 14; color: theme.ink; background: null
            }
        }
    }
}
