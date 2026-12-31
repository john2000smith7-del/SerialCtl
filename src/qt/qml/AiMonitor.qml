import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: sidebar
    property var pane: null
    property bool power: false
    property alias viewport: terminal
    readonly property int tab: !power && pane ? pane.sidebarTab : 0
    readonly property var selected: pane ? pane.monitorTarget : null
    readonly property var executions: !power && pane ? pane.assistantChat.executions : []
    readonly property bool wrapLines: !pane || !pane.longLines
    readonly property var activeExec: executions.length > 0 && commands.index >= 0 && commands.index < executions.length
                                      ? executions[commands.index] : null
    property var execRows: []
    property int execMaxChars: 40
    property int execCmdLines: 0
    property int execOutLines: 0

    function rebuildExecRows() {
        const rec = sidebar.activeExec
        if (!rec) {
            execRows = []
            execMaxChars = 40
            execCmdLines = 0
            execOutLines = 0
            return
        }
        const cmdFormatted = aiMarkdown.formatCommand(rec.command || "")
        const rawCmd = cmdFormatted.length ? cmdFormatted.split("\n") : []
        const rawOut = (rec.output || "").replace(/\r\n/g, "\n").replace(/\r/g, "\n")
        const outLines = rawOut.length ? rawOut.split("\n") : []
        if (outLines.length > 1 && outLines[outLines.length - 1] === "") outLines.pop()

        const cmdHtml = rawCmd.length ? aiMarkdown.highlightLines(rawCmd, "bash", theme.dark, theme.christmas) : []
        const rows = []
        let longest = 40

        if (rawCmd.length) {
            rows.push({ kind: "section", label: "$ 命令", count: rawCmd.length, num: "", text: "", html: "" })
            for (let i = 0; i < rawCmd.length; ++i) {
                const expanded = rawCmd[i].replace(/\t/g, "    ")
                if (expanded.length > longest) longest = expanded.length
                rows.push({ kind: "cmd", num: String(i + 1), text: expanded, html: cmdHtml[i] || "" })
            }
        }
        rows.push({ kind: "section", label: "输出", count: outLines.length, num: "", text: "", html: "" })
        if (!outLines.length) {
            rows.push({ kind: "empty", num: "", text: rec.running ? "等待命令输出…" : "无输出", html: "" })
        } else {
            for (let j = 0; j < outLines.length; ++j) {
                const expanded = outLines[j].replace(/\t/g, "    ")
                if (expanded.length > longest) longest = expanded.length
                const lower = expanded.toLowerCase()
                let tone = "out"
                if (/(?:^|\b)(error|fatal|failed|fail|exception|traceback)(?:\b|:)/.test(lower)) tone = "err"
                else if (/(?:^|\b)(warning|warn)(?:\b|:)/.test(lower)) tone = "warn"
                else if (/(?:^|\b)(pass|passed|ok|success)(?:\b|:)/.test(lower)) tone = "ok"
                rows.push({ kind: tone, num: String(j + 1), text: expanded, html: "" })
            }
        }
        execCmdLines = rawCmd.length
        execOutLines = outLines.length
        execMaxChars = longest
        execRows = rows
    }

    onActiveExecChanged: rebuildExecRows()
    Connections {
        target: theme
        function onModeChanged() { sidebar.rebuildExecRows() }
    }
    FontMetrics { id: execMetrics; font.family: monoFontFamily; font.pixelSize: 13 }

    RoundedBox {
        id: header
        width: parent.width; height: sidebar.power ? 37 : 89
        radius: theme.cardRadius
        color: sidebar.power ? "transparent" : theme.panel
        borderWidth: sidebar.power ? 0 : theme.hairline
        borderColor: sidebar.power ? "transparent" : theme.border
        Text { visible: sidebar.power && parent.width>=410; x: 0; y: 8; text: "实时终端"; color: theme.muted; font.family: uiFontFamily; font.pixelSize: 15 }
        Row {
            id: tabRow
            visible: !sidebar.power
            x: 8; y: 6
            readonly property int gap: parent.width < 300 ? 4 : 8
            spacing: gap
            readonly property int budget: Math.max(120, wrapTool.x - x - 8 - gap * 2)
            readonly property real scaleFactor: Math.min(1, budget / 220)
            Repeater {
                model: ["终端","修改","命令执行"]
                Tool {
                    width: tabRow.scaleFactor < 1 ? Math.max(36, Math.round(implicitWidth * tabRow.scaleFactor)) : implicitWidth
                    height: 32
                    label: modelData; selected: true
                    primary: sidebar.tab===index
                    onClicked: if (pane) {
                        if (typeof pane.setSidebarTab === "function") pane.setSidebarTab(index)
                        else pane.sidebarTab = index
                    }
                }
            }
        }
        Tool {
            id: wrapTool
            readonly property bool wide: sidebar.power ? parent.width >= 352 : parent.width >= 376
            visible: true
            width: wide ? implicitWidth : 32; height: 32
            y: sidebar.power ? 2 : 6
            anchors.right: parent.right; anchors.rightMargin: sidebar.power ? 38 : 44
            glyph: wide ? -1 : 20; compact: !wide
            label: pane && pane.longLines ? "自动折行" : "长行查看"
            hint: pane && pane.longLines ? "切换为自动折行" : "切换为长行查看（支持 Shift+滚轮 左右查看）"
            selected: false
            enabled: sidebar.tab===0 ? !!sidebar.selected : !!pane
            onClicked: if (pane) pane.longLines=!pane.longLines
        }
        Rectangle { x: sidebar.power ? 0 : 8; y: sidebar.power ? parent.height - 1 : 44;
                    width: parent.width-2*x; height: 1; color: theme.border }
        ConnectionChoice {
            id: targetChoice; x: sidebar.power && parent.width>=410 ? 96 : 8; y: sidebar.power ? 2 : 51
            width: sidebar.power ? Math.max(0,wrapTool.x-x-6) : parent.width-16
            visible: sidebar.tab===0; showLabel: false; label: "实时终端"
            model: sessions.monitorTargets; input.textRole: "label"; input.height: 32
            function sync() {
                index=0
                if (!pane || !model) return
                for(let i=1;i<model.length;i++) if(model[i].target===pane.monitorTarget){ index=i; return }
                if (pane.monitorTarget) {
                    if (typeof pane.setMonitorTarget === "function") pane.setMonitorTarget(null)
                    else pane.monitorTarget = null
                }
            }
            onModelChanged: Qt.callLater(sync)
            input.onActivated: if (pane) {
                if (typeof pane.setMonitorTarget === "function") pane.setMonitorTarget(model[index].target)
                else pane.monitorTarget = model[index].target
            }
        }
        ConnectionChoice {
            id: commands; x: 8; y: 51; width: copyOutput.x-x-6
            visible: sidebar.tab===2; showLabel: false; label: "命令执行"
            model: sidebar.executions.length
                   ? sidebar.executions.map(function(item) { return aiMarkdown.commandSummary(item.command || "命令执行") })
                   : ["暂无命令执行记录"]
            input.height: 32; enabled: sidebar.executions.length>0
            onModelChanged: {
                if (index < 0 || index >= sidebar.executions.length) index = 0
                sidebar.rebuildExecRows()
            }
            input.onActivated: sidebar.rebuildExecRows()
        }
        Tool {
            id: copyOutput
            anchors.right: parent.right; anchors.rightMargin: 8; y: 51
            visible: sidebar.tab===2; glyph: 4; hint: "复制全部输出"
            enabled: !!sidebar.activeExec
            onClicked: {
                pane.assistantChat.copyExecutionOutput(commands.index)
                statusPopup.show("已复制命令与输出")
            }
        }
    }
    onPaneChanged: { Qt.callLater(targetChoice.sync); Qt.callLater(rebuildExecRows) }
    onSelectedChanged: Qt.callLater(targetChoice.sync)
    AiChanges {
        anchors.fill: parent
        assistantChat: !sidebar.power && pane ? pane.assistantChat : null
        localFolder: !sidebar.power && pane && pane.hasLocalWorkspace ? pane.activeLocalFolder : ""
        visible: !sidebar.power && sidebar.tab===1
        wrapLines: sidebar.wrapLines
        headerHeight: header.height
    }
    RoundedBox {
        id: terminal; visible: sidebar.tab===0
        y: header.height+8; width: parent.width; height: parent.height-y
        clip: true; radius: theme.cardRadius
        color: theme.terminal; borderWidth: theme.hairline; borderColor: theme.border
        Text {
            anchors.centerIn: parent; width: parent.width-20; horizontalAlignment: Text.AlignHCenter
            visible: !sidebar.power && !sidebar.selected; text: "未选择实时终端"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
        }
    }
    RoundedBox {
        id: execCard
        visible: sidebar.tab===2; y: header.height+8; width: parent.width; height: parent.height-y
        radius: theme.cardRadius; color: theme.codeSurface; borderWidth: theme.hairline; borderColor: theme.border
        clip: true
        Text {
            anchors.centerIn: parent; visible: !sidebar.executions.length
            text: "暂无命令执行记录"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
        }

        // Sticky execution status header bar
        Rectangle {
            id: execStatusHeader
            visible: !!sidebar.activeExec
            x: 1; y: 1; width: parent.width - 2; height: visible ? 32 : 0
            color: theme.dark ? theme.panel : theme.raised
            readonly property string stateText: sidebar.activeExec ? (sidebar.activeExec.state || "") : ""
            readonly property bool isRunning: !!sidebar.activeExec && !!sidebar.activeExec.running
            readonly property bool isFailed: stateText.indexOf("失败") >= 0
            readonly property bool isUnknown: stateText.indexOf("未确认") >= 0
            Row {
                anchors.left: parent.left; anchors.leftMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                spacing: 6
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 8; height: 8; radius: 4
                    color: execStatusHeader.isFailed ? theme.danger
                         : execStatusHeader.isRunning ? theme.accent
                         : execStatusHeader.isUnknown ? theme.statusPending
                         : theme.statusOnline
                }
                Text {
                    anchors.verticalCenter: parent.verticalCenter
                    text: execStatusHeader.stateText || "执行完成"
                    color: execStatusHeader.isFailed ? theme.danger : theme.ink
                    font.family: uiFontFamily; font.pixelSize: 12; font.weight: Font.DemiBold
                    textFormat: Text.PlainText
                }
            }
            Text {
                anchors.right: parent.right; anchors.rightMargin: 10
                anchors.verticalCenter: parent.verticalCenter
                text: "命令 " + sidebar.execCmdLines + " 行 · 输出 " + sidebar.execOutLines + " 行"
                color: theme.muted
                font.family: uiFontFamily; font.pixelSize: 12
                textFormat: Text.PlainText
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
        }

        // Line-numbered, syntax-highlighted command + output viewer
        ListView {
            id: execList
            visible: !!sidebar.activeExec
            x: 1; y: execStatusHeader.height + 1
            width: parent.width - 2
            height: Math.max(0, parent.height - y - 1)
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            flickableDirection: sidebar.wrapLines ? Flickable.VerticalFlick : Flickable.HorizontalAndVerticalFlick
            readonly property int gutterW: Math.max(38, Math.ceil(Math.max(3, String(Math.max(sidebar.execCmdLines, sidebar.execOutLines)).length) * execMetrics.averageCharacterWidth) + 14)
            contentWidth: sidebar.wrapLines
                ? width
                : Math.max(width, gutterW + Math.ceil(sidebar.execMaxChars * Math.max(7.2, execMetrics.averageCharacterWidth)) + 36)
            model: sidebar.execRows
            topMargin: 2; bottomMargin: sidebar.wrapLines ? 6 : 14
            ScrollBar.vertical: AppScrollBar {}
            ScrollBar.horizontal: AppScrollBar {
                policy: !sidebar.wrapLines && execList.contentWidth > execList.width + 4 ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.NoButton
                onWheel: {
                    if (!sidebar.wrapLines && ((wheel.modifiers & Qt.ShiftModifier) || wheel.angleDelta.x !== 0)) {
                        const delta = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.angleDelta.y
                        const maxX = Math.max(0, execList.contentWidth - execList.width)
                        execList.contentX = Math.max(0, Math.min(maxX, execList.contentX - delta * 0.6))
                        wheel.accepted = true
                    } else {
                        wheel.accepted = false
                    }
                }
            }
            delegate: Item {
                id: execRow
                readonly property bool isSection: modelData.kind === "section"
                readonly property bool isCmd: modelData.kind === "cmd"
                readonly property bool isEmpty: modelData.kind === "empty"
                width: sidebar.wrapLines ? execList.width : execList.contentWidth
                height: isSection ? 26 : Math.max(20, execLineEdit.implicitHeight + 4)

                // Section header strip ("$ 命令" / "输出")
                Rectangle {
                    visible: execRow.isSection
                    anchors.fill: parent
                    color: theme.dark ? "#20222a" : theme.christmas ? "#e8e0cf" : "#e8ebf2"
                    Rectangle { anchors.top: parent.top; visible: index > 0; width: parent.width; height: 1; color: theme.border }
                    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: theme.border }
                    Text {
                        x: (sidebar.wrapLines ? 0 : Math.max(0, execList.contentX)) + 10
                        anchors.verticalCenter: parent.verticalCenter
                        text: (modelData.label || "") + (modelData.count > 0 ? (" · " + modelData.count) : "")
                        color: modelData.label === "$ 命令" ? theme.accent : theme.muted
                        font.family: uiFontFamily; font.pixelSize: 11; font.weight: Font.DemiBold
                        textFormat: Text.PlainText
                    }
                }

                // Command row subtle tinted backdrop
                Rectangle {
                    visible: !execRow.isSection
                    anchors.fill: parent
                    color: execRow.isCmd
                           ? (theme.dark ? "#1c2028" : theme.christmas ? "#eee7d8" : "#eef1f6")
                           : (modelData.kind === "err" ? (theme.dark ? "#33191b" : "#fbe8e8")
                              : modelData.kind === "warn" ? (theme.dark ? "#312714" : "#fdf3dc")
                              : "transparent")
                }

                // Code / output text
                TextEdit {
                    id: execLineEdit
                    visible: !execRow.isSection
                    x: execList.gutterW + 10
                    y: 2
                    width: sidebar.wrapLines ? Math.max(40, execList.width - execList.gutterW - 22) : Math.max(40, execRow.width - x - 12)
                    readOnly: true; selectByMouse: true
                    wrapMode: sidebar.wrapLines ? TextEdit.WrapAnywhere : TextEdit.NoWrap
                    textFormat: (execRow.isCmd && modelData.html.length > 0) ? TextEdit.RichText : TextEdit.PlainText
                    text: (execRow.isCmd && modelData.html.length > 0) ? modelData.html : (modelData.text || "")
                    font.family: monoFontFamily; font.pixelSize: 13
                    selectionColor: theme.accent; selectedTextColor: "white"
                    color: execRow.isEmpty ? theme.muted
                         : modelData.kind === "err" ? theme.danger
                         : modelData.kind === "warn" ? theme.statusPending
                         : modelData.kind === "ok" ? theme.statusOnline
                         : theme.ink
                }

                // Pinned line-number gutter
                Rectangle {
                    visible: !execRow.isSection
                    z: 2
                    x: sidebar.wrapLines ? 0 : Math.max(0, execList.contentX)
                    width: execList.gutterW
                    height: parent.height
                    color: execRow.isCmd
                           ? (theme.dark ? "#20242e" : theme.christmas ? "#e8e0cf" : "#e7ebf2")
                           : theme.codeSurface
                    Rectangle {
                        visible: execRow.isCmd
                        anchors.left: parent.left
                        width: 3; height: parent.height
                        color: theme.accent
                    }
                    Text {
                        anchors.right: parent.right; anchors.rightMargin: 6
                        y: 2
                        text: modelData.num || ""
                        font.family: monoFontFamily; font.pixelSize: 12
                        color: execRow.isCmd ? theme.accent : theme.muted
                    }
                    Rectangle {
                        anchors.right: parent.right
                        width: 1; height: parent.height
                        color: theme.border
                    }
                }
            }
        }
    }
}
