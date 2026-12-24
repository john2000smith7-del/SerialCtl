import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: menu
    parent: Overlay.overlay
    modal: true
    focus: true
    padding: operation ? theme.dialogPadding : theme.menuPadding
    width: operation ? Math.min(390,root.width-24) : 182
    height: operation ? 186 : 190
    Overlay.modal: Rectangle { color: "transparent" }
    background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
    property var owner: null
    property var info: ({})
    property bool powerTarget: false
    property bool aiTarget: false
    property bool boardTarget: false
    property var groupPower: ({})
    property var groupAi: ({})
    property string operation: ""
    property string error: ""
    readonly property bool blocked: boardTest.fullRun && powerTarget ||
        aiTarget && owner===aiCards.boardChat && (boardTest.fullRun || boardTest.pending || !!boardTest.state.running) ||
        (boardTest.fullRun || boardTest.state.running===true) &&
        (operation==="all" || (!powerTarget && !aiTarget && owner && owner===boardTest.target))
    function place(point) {
        x=theme.snap(Math.max(8,Math.min(point.x,root.width-width-8)))
        y=theme.snap(Math.max(8,Math.min(point.y,root.height-height-8)))
    }
    function move(step) {
        let next=step>0 ? -1 : choices.count
        for (let i=0;i<choices.count;++i) if (choices.itemAt(i).activeFocus) next=i
        for (let j=0;j<choices.count;++j) {
            next=(next+step+choices.count)%choices.count
            if (choices.itemAt(next).enabled) {
                choices.itemAt(next).forceActiveFocus()
                return
            }
        }
    }
    function present(item,point,isAi,isBoard) {
        owner=item
        boardTarget=!!isBoard
        aiTarget=!!isAi && !boardTarget
        powerTarget=!item && !aiTarget && !boardTarget
        info=boardTarget ? ({
            stamp: "board:" + (root.boardAlias || "") + ":" + (!!boardTest.state.running),
            address: "板卡测试",
            alias: root.boardAlias || "",
            close: !boardTest.pending && !boardTest.state.running && !boardTest.fullRun,
            disconnect: false,
            reconnect: false,
            rename: !boardTest.pending && !boardTest.state.running && !boardTest.fullRun
        }) : aiTarget ? aiCards.cardInfo(item) : powerTarget ? powerController.card : sessions.cardInfo(item)
        if (!info.stamp) return
        error=operation=""
        place(point)
        open()
        actions.forceActiveFocus()
    }
    function header(item,action,isPower,isAi) {
        owner=item
        powerTarget=!!isPower
        aiTarget=!!isAi
        groupPower=action==="all" ? powerController.card : ({})
        groupAi=action==="all" ? aiCards.groupInfo() : ({})
        info=action==="all" ? sessions.groupInfo() : aiTarget ? aiCards.cardInfo(item) : powerTarget ? powerController.card : sessions.cardInfo(item)
        error=operation=""
        if (!info.stamp && !(action==="all" && (groupPower.stamp || aiCards.count || root.boardVisited))) return
        choose(action)
    }
    function applyGroup(confirmed) {
        const power=powerController.card
        if (groupPower.stamp!==power.stamp || (power.open && !power.close)) return "电源连接已变化或正忙，请重试"
        const ai=aiCards.groupInfo()
        if (groupAi.stamp!==ai.stamp || !ai.ready) return "AI 连接已变化或正忙，请重试"
        if (info.stamp!==sessions.groupInfo().stamp) return "连接或传输已变化，请重试"
        const disconnect=sessions.busy || !!power.live || aiCards.live
        const failure=info.stamp ? sessions.groupAction(info.stamp,confirmed,disconnect) : ""
        if (failure) return failure
        const powerFailure=power.open && (power.live || !disconnect) ? powerController.cardAction(power.stamp,"all","") : ""
        aiCards.groupAction(disconnect)
        if (!disconnect && !boardTest.pending && !boardTest.state.running) root.boardVisited=root.boardVisible=false
        return powerFailure
    }
    function choose(action) {
        operation=action
        if (blocked) { statusPopup.show("板卡测试正在使用连接"); close(); return }
        if (action!=="rename" && (!info.transfer || action==="reconnect")) return apply(false)
        name.text=info.alias || ""
        place(Qt.point((root.width-width)/2,(root.height-height)/2))
        if (!visible) open()
        if (action==="rename") { name.forceActiveFocus(); name.selectAll() }
        else cancel.forceActiveFocus()
    }
    function apply(confirmed) {
        if (blocked) { close(); statusPopup.show("板卡测试正在使用连接"); return }
        if (boardTarget) {
            if (operation === "rename") {
                const trimmed = name.text.trim()
                if (trimmed.length > 64 || /[\x00-\x1f\x7f]/.test(trimmed)) { error = "名称最多 64 个字符，不能包含控制字符"; return }
                root.boardAlias = trimmed
                close()
                return
            }
            if (operation === "close") {
                if (!boardTest.pending && !boardTest.state.running && !boardTest.fullRun) root.boardVisited = root.boardVisible = false
                close()
                return
            }
        }
        const failure=operation==="all" ? applyGroup(confirmed) : aiTarget ? aiCards.cardAction(owner,info.stamp,operation,name.text) : powerTarget ?
              powerController.cardAction(info.stamp,operation,name.text) :
              sessions.cardAction(owner,info.stamp,operation,name.text,confirmed)
        if (failure && operation==="rename") { error=failure; return }
        close()
        if (failure) statusPopup.show(failure)
    }
    onClosed: { owner=null; powerTarget=aiTarget=boardTarget=false; groupPower=groupAi=info=({}); name.clear(); error=operation="" }
    Column {
        id: actions
        Keys.onDownPressed: menu.move(1)
        Keys.onUpPressed: menu.move(-1)
        visible: !menu.operation
        width: parent.width; spacing: 2
        Text {
            width: parent.width; height: 30; leftPadding: 8; rightPadding: 8
            verticalAlignment: Text.AlignVCenter; elide: Text.ElideMiddle
            textFormat: Text.PlainText; font.pixelSize: 13; color: theme.muted
            text: menu.info.alias || menu.info.address || ""
        }
        Repeater {
            id: choices
            model: [["close","关闭"],["reconnect","重连"],["disconnect","断开"],["rename","重命名"]]
            Tool {
                width: parent.width; height: 34
                label: modelData[1]; selected: activeFocus
                enabled: !menu.blocked && !!menu.info[modelData[0]]
                opacity: enabled ? 1 : 0.4
                onClicked: menu.choose(modelData[0])
            }
        }
    }
    Item {
        visible: !!menu.operation
        anchors.fill: parent
        Text {
            x: 10; y: 4; color: theme.ink; font: titleFont
            text: menu.operation==="rename" ? "重命名连接卡片" : "确认中断文件传输"
        }
        Text {
            x: 10; y: 33; width: parent.width-20; elide: Text.ElideMiddle
            text: menu.operation==="all" ? "全部会话" : menu.info.address || ""
            textFormat: Text.PlainText; color: theme.muted; font.pixelSize: 13
        }
        TextField {
            id: name; visible: menu.operation==="rename"
            x: 10; y: 57; height: 34; width: parent.width-20
            maximumLength: 64; selectByMouse: true; color: theme.ink
            placeholderText: "留空恢复默认名称"; placeholderTextColor: theme.muted
            hoverEnabled: true
            background: RoundedBox { color: theme.field; radius: theme.fieldRadius; borderWidth: theme.hairline; borderColor: name.activeFocus ? theme.accent : (name.hovered ? theme.borderHover : theme.border) }
            onAccepted: menu.apply(true)
        }
        Text {
            x: 10; width: parent.width-20; y: menu.operation==="rename" ? 94 : 58
            color: theme.danger; font.pixelSize: 13; wrapMode: Text.Wrap
            text: menu.operation==="rename" ? menu.error : "断开后，正在传输和排队的文件可能不完整。"
        }
        Row {
            anchors.right: parent.right; anchors.bottom: parent.bottom; spacing: 8
            Tool { id: cancel; selected: true; label: "取消"; onClicked: menu.close() }
            Tool {
                primary: true
                label: menu.operation==="rename" ? "保存" : menu.operation==="close" ? "确认关闭" :
                       menu.operation==="all" ? "全部断开" : "确认断开"
                onClicked: menu.apply(true)
            }
        }
    }
}
