import QtQuick 2.15
import QtQuick.Controls 2.15
import QtQml.Models 2.15
import SerialCtl 1.0

Item {
    id: page
    clip: true
    property var state: boardTest.state
    readonly property var view: state.view || ({})
    readonly property bool locked: !!state.running || boardTest.pending
    readonly property var assistantChat: aiCards.boardChat
    readonly property bool linked: !!state.bound && !!assistantChat && assistantChat.connected && assistantChat.profile.mode===1
    readonly property var supply: powerController.state
    readonly property string powerId: supply.connectionId || ""
    readonly property string powerMode: supply.mode || ""
    onPowerIdChanged: channel.index=0
    onPowerModeChanged: channel.index=0
    readonly property var output: (supply.channels||[])[channel.index-1] || ({})
    readonly property string limits: output.paramsConfirmed ? output.setVoltage+" V / "+output.setCurrent+" A" : ""
    readonly property string prerequisite: !linked ? "请先连接 SSH 构建服务器" :
        !repo.text.trim() ? "请填写 HTTPS 仓库地址" : !boardTest.target ? "请选择已连接的板卡串口" :
        !powerController.authorized || powerController.remote || !powerId || powerMode!=="independent" ?
            "请在电源面板解锁并连接本机独立模式电源" :
        !channel.index || !limits || output.output!==false || supply.readbackStale ?
            "请选择已确认参数且回读为关闭的通道" :
        !nic.input.currentText ? "请选择板卡可访问的本机网卡" :
        tftp.busy ? "请先停止普通 TFTP 服务" : powerController.pending ? "等待电源操作完成" : ""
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
    function chooseFullRun() {
        if (page.locked || page.prerequisite) return
        page.selectedPhase=7
        confirmRun.device=boardTest.target
        confirmRun.supplyId=page.powerId
        confirmRun.number=channel.index
        confirmRun.params=page.limits
        confirmRun.ip=nic.input.currentText
        confirmRun.server=assistantChat.profile.user+"@"+assistantChat.profile.host
        confirmRun.open()
    }
    Column {
        id: header; x: 23; y: 23; width: parent.width-46; spacing: 8
        Text { height: 20; text: "测试配置"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
        Row {
            width: parent.width; spacing: 12
            ConnectionField { id: repo; width: parent.width-ref.width-12; label: "GitLab 仓库"; enabled: !page.locked }
            ConnectionField { id: ref; width: Math.min(112,parent.width*0.4); label: "分支或提交"; text: "main"; enabled: !page.locked }
        }
        Row {
            width: parent.width; spacing: 12
            ConnectionChoice {
                id: buildChoice; width: (parent.width-12)/2; label: "构建服务器"
                model: page.linked ? [assistantChat.profile.user+"@"+assistantChat.profile.host,"查看构建连接…"] : ["请选择","连接构建服务器…"]
                input.onActivated: if (index===1) { index=0; root.openAi(true) }
            }
            ConnectionChoice {
                id: serial; label: "串口"; width: buildChoice.width; enabled: !page.locked
                model: boardTest.devices
                onModelChanged: Qt.callLater(function(){ serial.index=boardTest.selected })
                input.onActivated: boardTest.select(index)
            }
        }
        Row {
            width: parent.width; spacing: 12
            ConnectionChoice { id: channel; label: "电源通道"; width: (parent.width-12)/2
                enabled: !page.locked; model: ["请选择","CH1","CH2","CH3"] }
            ConnectionChoice { id: nic; label: "传输网卡"; width: channel.width
                enabled: !page.locked; model: page.state.addresses || [] }
        }
        Row {
            width: parent.width; spacing: 8
            Tool {
                glyph: label === "暂停测试" ? 27 : 8
                label: !page.state.running ? "选择工序" : page.state.control===1 ? "撤回暂停" :
                       page.state.control===2 ? "继续测试" : "暂停测试"
                primary: enabled; enabled: page.state.running ? page.state.control<3 : !page.locked
                onClicked: page.state.running ? boardTest.togglePause() : stagesMenu.open()
                AppMenu {
                    id: stagesMenu; y: 36
                    AppMenuItem { text: "完整测试"; enabled: !page.prerequisite; onTriggered: page.chooseFullRun() }
                    Instantiator {
                        model: page.phases.slice(0,3)
                        delegate: AppMenuItem { text: modelData; enabled: page.linked && !page.locked && (index===0 || !!repo.text.trim())
                            onTriggered: { page.selectedPhase=index; confirmRun.open() } }
                        onObjectAdded: (index, item) => stagesMenu.insertItem(index+1,item)
                        onObjectRemoved: (index, item) => stagesMenu.removeItem(item)
                    }
                    AppMenuItem { text: "分析提示词"; onTriggered: { prompt.text=page.customPrompt || page.state.defaultPrompt || ""; editor.open() } }
                    AppMenuItem { text: "刷新传输网卡"; onTriggered: boardTest.init() }
                }
            }
            Tool { label: "取消测试"; glyph: 7; selected: true; ink: theme.danger; enabled: !!page.state.running; onClicked: boardTest.cancel() }
        }
        Rectangle { width: parent.width; height: 1; color: theme.border }
        Row {
            width: parent.width; spacing: 12
            Text { text: "执行流程"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
            Text { width: parent.width-72; text: page.state.notice || page.view.stage || page.prerequisite || "准备就绪";
                   textFormat: Text.PlainText; elide: Text.ElideRight; font.family: uiFontFamily; font.pixelSize: 14; color: theme.muted }
        }
    }
    ListView {
        id: pipeline; x: 23; width: parent.width-46
        anchors.top: header.bottom; anchors.topMargin: 8; anchors.bottom: parent.bottom; anchors.bottomMargin: 23
        model: page.phases; clip: true; spacing: 8
        ScrollBar.vertical: AppScrollBar {}
        delegate: RoundedBox {
            width: pipeline.width-8; height: step.detail ? 52 : 44; radius: theme.cardRadius
            property var step: (page.view.phases||[])[index] || ({})
            color: theme.raised
            borderWidth: theme.hairline
            borderColor: step.code===1 ? theme.accent : theme.raised
            RoundedBox {
                x: 8; y: 11; width: 22; height: 22; radius: 11; color: step.code===1 ? theme.accent : theme.raised; borderWidth: theme.hairline; borderColor: theme.border
                Icon { anchors.centerIn: parent; width: 16; height: width; glyph: 15;
                       tint: theme.dark ? "#30d158" : "#1c893d"; visible: step.code===2 }
                Text { anchors.centerIn: parent; color: step.code===1 ? "white" : theme.muted; text: String(index+1);
                       font.family: uiFontFamily; visible: step.code!==2 }
            }
            Text { x: 38; y: step.detail ? 5 : 11; width: parent.width-x-12; elide: Text.ElideRight; color: theme.ink;
                   text: modelData+"  "+(step.state||"待执行"); font.family: uiFontFamily; font.pixelSize: 15 }
            Text { x: 38; y: 28; width: parent.width-x-12; elide: Text.ElideRight; visible: !!parent.step.detail
                color: parent.step.code===3 ? theme.danger : theme.muted; textFormat: Text.PlainText
                text: parent.step.detail||""
            }
        }
    }
    Popup {
        id: confirmRun; parent: Overlay.overlay
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        property var device
        property string supplyId
        property string ip
        property string params
        property string server
        property int number
        readonly property bool full: page.selectedPhase===7
        readonly property bool valid: !full || (!page.prerequisite && device===boardTest.target &&
            supplyId===page.powerId && params===page.limits && number===channel.index &&
            ip===nic.input.currentText && assistantChat && server===assistantChat.profile.user+"@"+assistantChat.profile.host)
        width: 480; height: warning.implicitHeight+100; padding: 18; modal: true; focus: true
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        Text {
            id: warning; width: parent.width; wrapMode: Text.WrapAnywhere; color: theme.ink; textFormat: Text.PlainText
            text: confirmRun.full ? (confirmRun.valid ?
                  "完整测试  ·  "+confirmRun.server+"\n\n"+repo.text+"  "+(ref.text||"HEAD")+"\n"+
                  confirmRun.device.address+"   ·   TFTP "+confirmRun.ip+"\n本机电源 CH"+confirmRun.number+
                  "   "+confirmRun.params+"\n\n将执行远程编译与分析，下载固件，独占串口，给板卡上电并烧录。测试结束后执行下电，请核对接线和通道。" :
                  "设备或参数已变化，请取消并重新核对。") :
                  "运行"+page.phases[page.selectedPhase]+"  ·  "+(assistantChat ? assistantChat.profile.host||"" : "")+"\n\n"+
                  (page.selectedPhase ? repo.text+"  "+(ref.text||"HEAD")+"\n" : "")+
                  ["检查远程构建依赖。","在服务器临时目录检出指定版本。","在服务器拉取源码并执行编译与分析，可能调用远程 Codex。"][page.selectedPhase]+
                  "本次不操作板卡串口和电源。"
        }
        Row {
            anchors.bottom: parent.bottom
            Tool { width: 222; label: "取消"; onClicked: confirmRun.close() }
            Tool { width: 222; label: confirmRun.full ? "确认上电并烧录" : "开始"; primary: true
                enabled: page.linked && !page.locked && confirmRun.valid
                onClicked: {
                    if (confirmRun.full)
                        boardTest.startFull(repo.text,ref.text,page.customPrompt,confirmRun.device,
                                            confirmRun.supplyId,confirmRun.number,confirmRun.ip)
                    else boardTest.start(page.selectedPhase,repo.text,ref.text,page.customPrompt)
                    confirmRun.close()
                }
            }
        }
    }
    Popup {
        id: editor; parent: Overlay.overlay
        x: parent ? theme.snap((parent.width - width) / 2) : 0
        y: parent ? theme.snap((parent.height - height) / 2) : 0
        width: 540; height: 344; padding: 18; modal: true; focus: true
        background: RoundedBox { color: theme.panel; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
        ScrollView {
            width: parent.width; height: parent.height-50; clip: true
            contentWidth: availableWidth
            ScrollBar.vertical: AppScrollBar {}
            ScrollBar.horizontal: AppScrollBar { policy: ScrollBar.AlwaysOff }
            TextArea {
                id: prompt; width: parent.width; color: theme.ink; wrapMode: TextEdit.Wrap; selectByMouse: true; textFormat: TextEdit.PlainText
                background: RoundedBox { color: theme.field; radius: theme.cardRadius; borderWidth: theme.hairline; borderColor: theme.border }
            }
        }
        Row {
            anchors.right: parent.right; anchors.bottom: parent.bottom; spacing: theme.rowGap
            Tool { selected: true; label: "恢复默认"; onClicked: prompt.text=page.state.defaultPrompt||"" }
            Tool { selected: true; label: "取消"; onClicked: editor.close() }
            Tool { label: "本次使用"; primary: true; enabled: !!prompt.text.trim() && prompt.text.length<=8192
                onClicked: { page.customPrompt=prompt.text.trim(); editor.close() } }
        }
    }
}
