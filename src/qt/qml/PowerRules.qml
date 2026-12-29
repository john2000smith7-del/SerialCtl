import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: editor
    parent: Overlay.overlay
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: Math.min(674, parent.width - 24)
    height: Math.min(560, parent.height - 24)
    modal: true
    focus: true
    padding: theme.dialogPadding
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }
    property var powerController: null
    property var config: ({ready:"",rules:[]})
    property var draft: []
    property string problem
    readonly property var actions: ["none","commands","stop","stop_off","off_continue","commands_stop","pause"]
    readonly property var titles: ["仅计数","执行命令","停止并保持供电","停止并下电","下电并继续","执行命令后停止","暂停所有动作"]
    readonly property var triggers: ["hit","miss","both"]
    signal applied()
    function blank() { return {keyword:"",begin:"",end:"",hitAction:"none",missAction:"none",hitDelayMs:0,missDelayMs:0,commands:[]} }
    onOpened: {
        problem = ""
        marker.text = config.ready
        draft = config.rules.length ? JSON.parse(JSON.stringify(config.rules)) : [blank()]
        scroll.contentY = 0
    }
    function apply(exportOnly) {
        for (var i = 0; i < draft.length; ++i) {
            var r = draft[i], prefix = "规则 " + (i+1) + "  "
            if (r.hitDelayMs < 0 || r.missDelayMs < 0) { problem = prefix + "请检查动作延迟"; return }
            if (!r.keyword.trim()) { problem = prefix + "请填写关键词"; return }
            var hit = false, miss = false
            for (var j = 0; j < r.commands.length; ++j) {
                var c = r.commands[j]
                if (!c.text.trim() || c.delayMs < 0 || c.intervalMs < 0) {
                    problem = prefix + "请补全命令和时间"; return
                }
                if (c.trigger !== "miss") hit = true
                if (c.trigger !== "hit") miss = true
            }
            if ((!hit && r.hitAction.indexOf("commands") === 0) || (!miss && r.missAction.indexOf("commands") === 0)) {
                problem = prefix + "请添加对应触发条件的命令"; return
            }
        }
        var result = {ready:marker.text,rules:draft}
        if (exportOnly) { problem = powerController ? powerController.exportRules(result) : ""; return }
        config = result
        applied()
        close()
    }
    Item {
        width: parent.width; height: 28
        Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "关键词联动 · 本地电源循环"; font: titleFont; color: theme.ink }
        Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭"; onClicked: editor.close() }
    }
    Flickable {
        id: scroll
        anchors.fill: parent
        anchors.topMargin: 36; anchors.bottomMargin: 60
        clip: true
        contentHeight: rows.implicitHeight + 8
        contentWidth: Math.max(width, 555)
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: AppScrollBar {}
        ScrollBar.horizontal: AppScrollBar {}
        Column {
            id: rows
            spacing: 12
            width: scroll.contentWidth - 12
            Row {
                spacing: 8
                ConnectionField { id: marker; width: rows.width - importRuleBtn.width - exportRuleBtn.width - 16; label: "上电完成标志（可选）" }
                Tool { id: importRuleBtn; y: 24; height: 28; label: "导入规则"; selected: true
                    onClicked: {
                        if (!powerController) return
                        var incoming = powerController.importRules()
                        editor.problem = incoming.error || ""
                        if (!incoming.rules) return
                        marker.text = incoming.ready
                        editor.draft = JSON.parse(JSON.stringify(incoming.rules))
                    }
                }
                Tool { id: exportRuleBtn; y: 24; height: 28; label: "导出规则"; selected: true; onClicked: editor.apply(true) }
            }
            Repeater {
                model: editor.draft
                Column {
                    id: rule
                    property var dataRow: editor.draft[index]
                    property int number: index
                    property var commands: dataRow.commands
                    width: rows.width
                    spacing: 6
                    Rectangle { width: parent.width; height: 1; color: theme.border }
                    Row {
                        spacing: 8
                        ConnectionField { width: (rule.width-16)/3; label: "关键词 " + (rule.number+1)
                            text: rule.dataRow.keyword; input.onTextEdited: rule.dataRow.keyword = text }
                        ConnectionField { width: (rule.width-16)/3; label: "开始标志（可选）"
                            text: rule.dataRow.begin; input.onTextEdited: rule.dataRow.begin = text }
                        ConnectionField { width: (rule.width-16)/3; label: "结束标志（可选）"
                            text: rule.dataRow.end; input.onTextEdited: rule.dataRow.end = text }
                    }
                    Row {
                        spacing: 8
                        ConnectionChoice { width: 166; label: "命中时"; model: editor.titles
                            index: editor.actions.indexOf(rule.dataRow.hitAction)
                            input.onActivated: rule.dataRow.hitAction = editor.actions[index] }
                        ConnectionChoice { width: 166; label: "未命中时"; model: editor.titles
                            index: editor.actions.indexOf(rule.dataRow.missAction)
                            input.onActivated: rule.dataRow.missAction = editor.actions[index] }
                        Tool { y: 24; height: 28; label: "+ 命令"; selected: true
                            onClicked: {
                                rule.dataRow.commands = rule.commands.concat([{text:"",delayMs:0,intervalMs:0,trigger:"hit"}])
                                rule.commands = rule.dataRow.commands
                            }
                        }
                        Tool { y: 24; height: 28; selected: true; label: "删除规则"; ink: theme.danger
                            enabled: editor.draft.length > 1
                            onClicked: editor.draft = editor.draft.filter(function(r,i){ return i !== rule.number }) }
                    }
                    Row {
                        spacing: 8
                        ConnectionField { width: 166; label: "命中延迟 ms"; text: rule.dataRow.hitDelayMs
                            input.validator: IntValidator { bottom: 0; top: 604800000 }
                            input.onTextEdited: rule.dataRow.hitDelayMs = input.acceptableInput ? Number(text) : -1 }
                        ConnectionField { width: 166; label: "未命中延迟 ms"; text: rule.dataRow.missDelayMs
                            input.validator: IntValidator { bottom: 0; top: 604800000 }
                            input.onTextEdited: rule.dataRow.missDelayMs = input.acceptableInput ? Number(text) : -1 }
                    }
                    Repeater {
                        model: rule.commands
                        Row {
                            id: cmd
                            readonly property var entry: rule.commands[index]
                            readonly property int number: index
                            spacing: 6
                            ConnectionChoice { width: 98; label: "触发条件"; model: ["命中","未命中","两者"]
                                index: editor.triggers.indexOf(cmd.entry.trigger)
                                input.onActivated: cmd.entry.trigger = editor.triggers[index] }
                            ConnectionField { width: rule.width - 98 - 86 - 86 - delCmdBtn.width - 24; label: "命令"
                                text: cmd.entry.text; input.onTextEdited: cmd.entry.text = text }
                            ConnectionField { width: 86; label: "延迟 ms"; text: cmd.entry.delayMs
                                input.validator: IntValidator { bottom: 0; top: 604800000 }
                                input.onTextEdited: cmd.entry.delayMs = input.acceptableInput ? Number(text) : -1 }
                            ConnectionField { width: 86; label: "间隔 ms"; text: cmd.entry.intervalMs
                                input.validator: IntValidator { bottom: 0; top: 604800000 }
                                input.onTextEdited: cmd.entry.intervalMs = input.acceptableInput ? Number(text) : -1 }
                            Tool { id: delCmdBtn; y: 24; height: 28; selected: true; label: "删除"; ink: theme.danger
                                onClicked: {
                                    rule.dataRow.commands = rule.commands.filter(function(c,i){ return i !== cmd.number })
                                    rule.commands = rule.dataRow.commands
                                }
                            }
                        }
                    }
                }
            }
            Tool { label: "+ 添加规则"; selected: true; enabled: editor.draft.length < 64
                onClicked: {
                    editor.draft = editor.draft.concat([editor.blank()])
                    Qt.callLater(function(){ scroll.contentY = Math.max(0,scroll.contentHeight - scroll.height) })
                }
            }
        }
    }
    Text {
        anchors.bottom: parent.bottom; anchors.bottomMargin: 6
        width: parent.width - footerButtons.width - 12; wrapMode: Text.Wrap
        visible: !!editor.problem
        text: editor.problem
        color: theme.danger
    }
    Row {
        id: footerButtons
        anchors.right: parent.right; anchors.bottom: parent.bottom; spacing: 8
        Tool { label: "取消"; selected: true; onClicked: editor.close() }
        Tool { label: "应用并启用"; primary: true; onClicked: editor.apply(false) }
    }
}
