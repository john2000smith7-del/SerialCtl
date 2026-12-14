import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: page
    clip: true
    property var state: boardTest.state
    readonly property var view: state.view || ({})
    readonly property bool locked: !!state.running || boardTest.pending
    readonly property bool linked: !!state.bound && assistantChat.connected && assistantChat.profile.mode===1
    property string customPrompt: ""
    property int selectedPhase: 0
    property var phases: ["环境检查","拉取源码","编译与生成测试项","传输并部署","等待板卡就绪","依次执行测试","下电并出结果"]
    onVisibleChanged: if (visible) boardTest.init()
    Connections {
        target: boardTest
        function onChanged() {
            var steps=page.view.phases || []
            for (var i=0;i<steps.length;++i)
                if (steps[i].code===1 && pipeline.currentIndex!==i) {
                    pipeline.currentIndex=i
                    pipeline.positionViewAtIndex(i,ListView.Contain)
                    break
                }
        }
    }
    Column {
        id: header; x: 14; y: 12; width: parent.width-28; spacing: 8
        Row {
            width: parent.width
            Text {
                width: parent.width-194; height: 32; verticalAlignment: Text.AlignVCenter
                text: "板卡测试工位"; font.bold: true; color: theme.ink; font.pixelSize: 18
            }
            Tool { label: page.state.control===2 || page.state.control===1 ? "继续" : "暂停"; width: 78
                enabled: !!page.state.running && page.state.control<3; opacity: enabled ? 1 : 0.4
                onClicked: boardTest.togglePause() }
            Tool { label: "停止"; width: 78; ink: theme.danger; enabled: !!page.state.running
                opacity: enabled ? 1 : 0.4; onClicked: boardTest.cancel() }
            Tool { label: "×"; onClicked: { root.boardVisible=false; root.focusTerminal() } }
        }
        Row {
            width: parent.width; spacing: 6
            Text {
                width: parent.width-112; height: 32; verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText; color: page.linked ? theme.accent : theme.muted; elide: Text.ElideRight
                text: page.linked ? "构建服务器  "+assistantChat.profile.user+"@"+assistantChat.profile.host :
                      assistantChat.active ? "请使用远程 SSH AI 连接构建服务器" : "构建服务器未连接"
            }
            Tool {
                label: assistantChat.active ? "查看 AI" : "连接服务器"; width: 106; selected: true
                onClicked: {
                    if (assistantChat.active) { root.boardVisible=false; root.aiVisible=true }
                    else assistantPane.connectBuildServer()
                }
            }
        }
        Row {
            width: parent.width; spacing: 10
            ConnectionField { id: repo; width: parent.width*0.62; label: "GitLab 仓库"; enabled: !page.locked
                input.placeholderText: "https://…/project.git" }
            ConnectionField { id: ref; width: parent.width-repo.width-10; label: "分支或提交"; text: "HEAD"; enabled: !page.locked }
        }
        Row {
            width: parent.width; spacing: 10
            ConnectionChoice {
                id: serial; label: "工位串口"; width: parent.width*0.62; enabled: !page.locked
                model: boardTest.devices
                onModelChanged: Qt.callLater(function(){ serial.index=boardTest.selected })
                input.onActivated: boardTest.select(index)
            }
            Tool { width: ref.width; y: 21; selected: true; label: "分析提示词"; enabled: !page.locked
                onClicked: { prompt.text=page.customPrompt || page.state.defaultPrompt || ""; editor.open() } }
        }
        Text {
            width: parent.width; wrapMode: Text.WrapAnywhere; textFormat: Text.PlainText; color: theme.muted
            text: page.state.notice || page.view.stage || "前三道工序可单独运行。完整烧录和上下电尚未开放。"
            maximumLineCount: 2; elide: Text.ElideRight
        }
    }
    ListView {
        id: pipeline; x: 14; width: parent.width-28
        anchors.top: header.bottom; anchors.topMargin: 10; anchors.bottom: parent.bottom; anchors.bottomMargin: 10
        model: page.phases; clip: true; spacing: 6
        ScrollBar.vertical: ScrollBar {}
        delegate: Rectangle {
            width: pipeline.width-8; height: 62; radius: 9
            property var step: (page.view.phases||[])[index] || ({})
            color: step.code===1 ? theme.raised : theme.panel
            border.color: step.code===1 ? theme.accent : theme.border
            Text { x: 12; y: 8; color: theme.ink; text: (index+1)+"   "+modelData; font.bold: true }
            Text { x: 12; y: 33; width: parent.width-(index<3 ? 102 : 22); elide: Text.ElideRight
                color: parent.step.code===3 ? theme.danger : theme.muted; textFormat: Text.PlainText
                text: (parent.step.state||"待执行")+(parent.step.elapsed ? " · "+(parent.step.elapsed/1000).toFixed(1)+" 秒" : "")+
                      (parent.step.detail ? "  "+parent.step.detail : "")
            }
            Tool {
                visible: index<3; width: 76; anchors.right: parent.right; anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter; label: "运行"; selected: enabled
                enabled: page.linked && !page.locked && (index===0 || !!repo.text.trim())
                opacity: enabled ? 1 : 0.4
                onClicked: { page.selectedPhase=index; confirmRun.open() }
            }
        }
    }
    Popup {
        id: confirmRun; parent: Overlay.overlay; anchors.centerIn: parent
        width: 480; height: warning.implicitHeight+100; padding: 18; modal: true; focus: true
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        Text {
            id: warning; width: parent.width; wrapMode: Text.WrapAnywhere; color: theme.ink; textFormat: Text.PlainText
            text: "运行"+page.phases[page.selectedPhase]+"  ·  "+(assistantChat.profile.host||"")+"\n\n"+
                  (page.selectedPhase ? repo.text+"  "+(ref.text||"HEAD")+"\n" : "")+
                  ["检查远程构建依赖。","在服务器临时目录检出指定版本。","在服务器拉取源码并执行编译与分析，可能调用远程 Codex。"][page.selectedPhase]+
                  "本次不操作板卡串口和电源。"
        }
        Row {
            anchors.bottom: parent.bottom
            Tool { width: 222; label: "取消"; onClicked: confirmRun.close() }
            Tool { width: 222; label: "开始"; primary: true; enabled: page.linked && !page.locked
                onClicked: { boardTest.start(page.selectedPhase,repo.text,ref.text,page.customPrompt); confirmRun.close() } }
        }
    }
    Popup {
        id: editor; parent: Overlay.overlay; anchors.centerIn: parent
        width: 540; height: 344; padding: 18; modal: true; focus: true
        background: Rectangle { color: theme.panel; radius: 12; border.color: theme.border }
        ScrollView {
            width: parent.width; height: parent.height-50; clip: true
            TextArea {
                id: prompt; color: theme.ink; wrapMode: TextEdit.Wrap; selectByMouse: true; textFormat: TextEdit.PlainText
                background: Rectangle { color: theme.field; radius: 8 }
            }
        }
        Row {
            anchors.bottom: parent.bottom
            Tool { width: 168; label: "恢复默认"; onClicked: prompt.text=page.state.defaultPrompt||"" }
            Tool { width: 168; label: "取消"; onClicked: editor.close() }
            Tool { width: 168; label: "本次使用"; primary: true; enabled: !!prompt.text.trim() && prompt.text.length<=8192
                onClicked: { page.customPrompt=prompt.text.trim(); editor.close() } }
        }
    }
}
