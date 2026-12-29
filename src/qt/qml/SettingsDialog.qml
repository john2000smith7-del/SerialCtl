import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Popup {
    id: box
    property var target: null
    property string selection
    readonly property bool exporting: !!target && target.session.exporting
    property int page: 0
    property bool draftTimestamps: true
    property bool draftAudit: false
    property bool draftPaste: true
    property bool draftLongLines: false
    property int draftCursorStyle: 0
    property bool draftSftpFollow: true
    property int draftEncoding: 0
    property int draftEnding: 0
    property bool draftEcho: false
    property bool draftLineEditor: true
    readonly property bool editable: !!target && !target.session.running
    readonly property Item currentPage: page === 1 ? keys : page === 2 ? mcp : general
    x: parent ? theme.snap((parent.width - width) / 2) : 0
    y: parent ? theme.snap((parent.height - height) / 2) : 0
    width: Math.min(root.width - 24, 840)
    height: Math.min(root.height - 24, 580)
    padding: theme.dialogPadding
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: "transparent" }
    background: RoundedBox { color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border; radius: theme.cardRadius }

    function present(view, index) {
        target = view
        selection = view ? view.selectionText() : ""
        draftTimestamps = root.timestamps
        draftAudit = operationAudit.autoDelete
        draftPaste = root.rightPaste
        draftLongLines = root.terminalLongLines
        draftCursorStyle = root.terminalCursorStyle
        draftSftpFollow = root.sftpFollowTerminal
        draftEncoding = view ? view.session.encoding : 0
        draftEnding = view ? view.session.ending : 0
        draftEcho = !!view && view.session.localEcho
        draftLineEditor = !!view && view.session.lineEditor
        keys.reset(false)
        selectPage(index)
        open()
    }
    function selectPage(index) {
        keys.recording = -1
        keys.warning = ""
        page = index
        pages.contentY = 0
        if (opened) tabs.itemAt(index).forceActiveFocus()
    }
    Connections {
        target: root
        function onActiveFocusItemChanged() {
            const item = root.activeFocusItem
            if (!box.opened || !item || !root.inPane(item, box.currentPage)) return
            const y = item.mapToItem(pages.contentItem, 0, 0).y
            if (y < pages.contentY) pages.contentY = y
            else if (y + item.height > pages.contentY + pages.height)
                pages.contentY = y + item.height - pages.height
        }
    }
    onOpened: tabs.itemAt(page).forceActiveFocus()
    onClosed: {
        selection = ""
        target = null
        keys.recording = -1
    }

    // Header: Title + Tabs (fixed height across all tabs)
    Item {
        width: parent.width; height: 28
        Text { height: 28; verticalAlignment: Text.AlignVCenter; text: "设置"; color: theme.ink; font: titleFont }
        Tool { anchors.right: parent.right; width: 28; height: 28; glyph: 29; hint: "关闭设置"; onClicked: box.close() }
    }
    Row {
        y: 38; spacing: theme.rowGap
        Repeater {
            id: tabs
            model: ["普通设置", "快捷键设置", "MCP 服务设置"]
            Tool {
                height: 30
                label: modelData
                primary: box.page === index
                selected: box.page !== index
                onClicked: box.selectPage(index)
            }
        }
    }

    // Framed scrollable content viewport isolating title/tabs from page body
    RoundedBox {
        id: contentFrame
        y: 80
        width: parent.width
        height: Math.max(120, parent.height - y - 50)
        color: theme.window
        radius: theme.cardRadius
        borderWidth: theme.hairline
        borderColor: theme.border
        clip: true

        Flickable {
            id: pages
            anchors.fill: parent
            anchors.margins: 14
            clip: true
            contentWidth: width
            contentHeight: box.currentPage.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar { id: settingsScroll }

            Grid {
                id: general
                visible: box.page === 0
                width: pages.width - 12
                columns: width >= 660 ? 2 : 1
                columnSpacing: 14
                rowSpacing: 14
                readonly property real columnWidth: (width - columnSpacing * (columns - 1)) / columns

                RoundedBox {
                    width: general.columnWidth
                    height: leftCol.implicitHeight + 28
                    color: theme.field
                    radius: theme.cardRadius
                    borderWidth: theme.hairline
                    borderColor: theme.border
                    Column {
                        id: leftCol
                        x: 14; y: 14; width: parent.width - 28; spacing: 10
                        Text { text: "全局"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink }
                        Row {
                            width: parent.width; spacing: 8
                            CompactCheck { text: "本地回显"; checked: box.draftEcho; enabled: box.editable && !box.target.session.cmd; onToggled: box.draftEcho = checked }
                            CompactCheck { text: "毫秒时间戳"; checked: box.draftTimestamps; onToggled: box.draftTimestamps = checked }
                            CompactCheck { text: "SFTP 跟随终端"; checked: box.draftSftpFollow; onToggled: box.draftSftpFollow = checked }
                        }
                        Row {
                            width: parent.width; spacing: 10
                            Text {
                                height: 32; verticalAlignment: Text.AlignVCenter
                                text: "终端显示"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.ink
                            }
                            RoundedBox {
                                width: segRow.implicitWidth + 4; height: 30; radius: 15
                                color: theme.window; borderWidth: theme.hairline; borderColor: theme.border
                                Row {
                                    id: segRow
                                    x: 2; y: 2; spacing: 0
                                    Tool {
                                        height: 26
                                        label: "折行"
                                        primary: !box.draftLongLines
                                        hint: "折叠显示：按窗口宽度自动折行"
                                        onClicked: box.draftLongLines = false
                                    }
                                    Tool {
                                        height: 26
                                        label: "长行"
                                        primary: box.draftLongLines
                                        hint: "长行显示：保留完整长行，支持 Shift+滚轮 左右查看"
                                        onClicked: box.draftLongLines = true
                                    }
                                }
                            }
                            CompactCheck { text: "右键粘贴"; checked: box.draftPaste; onToggled: box.draftPaste = checked }
                        }
                        Row {
                            width: parent.width; spacing: 10
                            Text {
                                height: 32; verticalAlignment: Text.AlignVCenter
                                text: "光标样式"; font.family: uiFontFamily; font.pixelSize: 13; color: theme.ink
                            }
                            RoundedBox {
                                width: cursorSegRow.implicitWidth + 4; height: 30; radius: 15
                                color: theme.window; borderWidth: theme.hairline; borderColor: theme.border
                                Row {
                                    id: cursorSegRow
                                    x: 2; y: 2; spacing: 0
                                    Tool {
                                        height: 26
                                        label: "横杠"
                                        primary: box.draftCursorStyle === 0
                                        hint: "横杠光标（默认）"
                                        onClicked: box.draftCursorStyle = 0
                                    }
                                    Tool {
                                        height: 26
                                        label: "竖线"
                                        primary: box.draftCursorStyle === 1
                                        hint: "竖线光标"
                                        onClicked: box.draftCursorStyle = 1
                                    }
                                }
                            }
                        }
                        Rectangle { width: parent.width; height: theme.hairline; color: theme.border }
                        Text { text: "当前会话"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink }
                        Row {
                            width: parent.width; spacing: 12
                            CompactCheck {
                                id: rawTraceCheck
                                text: "记录 RX/TX 原始字节"
                                enabled: !!box.target && (box.target.session.connected || box.target.session.tracing)
                                checked: !!box.target && box.target.session.tracing
                                onClicked: { const view = box.target; box.close(); view.toggleTrace() }
                                AppToolTip { visible: rawTraceCheck.hovered; text: "原始字节可能包含密码" }
                            }
                            CompactCheck {
                                visible: !!box.target && box.target.session.testHelper
                                text: "本地行编辑（↑/↓ 历史）"
                                checked: box.draftLineEditor
                                enabled: box.editable
                                onToggled: box.draftLineEditor = checked
                            }
                        }
                        Row {
                            width: parent.width; spacing: 10
                            ConnectionChoice {
                                id: codec; width: (parent.width - 10) / 2; label: "收发编码"; enabled: box.editable
                                model: box.target && box.target.session.cmd ? ["UTF-8", "GBK", "GB2312", "自动 (CMD)"]
                                     : box.target && box.target.session.serial ? ["UTF-8", "GBK", "GB2312", box.target.session.encoding === 3 ? (box.target.session.detectedEncoding === 1 ? "自动 (当前 GBK)" : "自动 (当前 UTF-8)") : "自动"]
                                     : ["UTF-8", "GBK", "GB2312"]
                                index: box.draftEncoding; input.onActivated: box.draftEncoding = index
                            }
                            ConnectionChoice {
                                width: codec.width; label: "Enter 换行方式"
                                enabled: box.editable && !box.target.session.cmd && !box.target.session.ssh
                                model: ["CR", "LF", "CRLF", "不追加换行"]; index: box.draftEnding; input.onActivated: box.draftEnding = index
                            }
                        }
                        Rectangle { width: parent.width; height: theme.hairline; color: theme.border }
                        Text { text: "会话操作"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink }
                        Row {
                            width: parent.width; spacing: 8
                            Tool {
                                width: (parent.width - 8) / 2
                                label: box.target && box.target.session.logging ? "停止保存日志" : "保存日志…"
                                glyph: 2; selected: true
                                ink: box.target && box.target.session.logging ? theme.danger : theme.ink
                                enabled: !!box.target && !box.exporting
                                onClicked: { const view = box.target; box.close(); view.toggleLogging() }
                            }
                            Tool {
                                width: (parent.width - 8) / 2; label: "打开上次保存位置"; glyph: 16; selected: true; enabled: !!box.target
                                onClicked: { const view = box.target; box.close(); view.openLogFolder() }
                            }
                        }
                        Row {
                            width: parent.width; spacing: 8
                            Tool { width: (parent.width - 16) / 3; label: "复制"; glyph: 4; selected: true; enabled: !!box.target
                                   onClicked: { const view = box.target; box.close(); view.copy() } }
                            Tool { width: (parent.width - 16) / 3; label: "粘贴"; glyph: 5; selected: true; enabled: !!box.target && box.target.session.connected
                                   onClicked: { const view = box.target; box.close(); view.paste() } }
                            Tool { width: (parent.width - 16) / 3; label: "全选"; glyph: 6; selected: true; enabled: !!box.target
                                   onClicked: { const view = box.target; box.close(); view.selectAll() } }
                        }
                        Row {
                            width: parent.width; spacing: 8
                            Tool {
                                width: (parent.width - 8) / 2; label: "发送选中内容到 AI"; glyph: 9; toolbar: true; iconSize: 16; selected: true
                                enabled: !!box.target && !!box.selection && box.target === root.activeTerminalView()
                                onClicked: { const text = box.selection; const address = box.target.session.address; box.close(); root.quoteAi(address, text) }
                            }
                            Tool {
                                width: (parent.width - 8) / 2; label: "清空终端"; glyph: 3; selected: true; enabled: !!box.target
                                onClicked: { const view = box.target; box.close(); view.clearScreen() }
                            }
                        }
                    }
                }

                RoundedBox {
                    width: general.columnWidth
                    height: general.columns === 2 ? Math.max(leftCol.implicitHeight, rightCol.implicitHeight) + 28 : rightCol.implicitHeight + 28
                    color: theme.field
                    radius: theme.cardRadius
                    borderWidth: theme.hairline
                    borderColor: theme.border
                    Column {
                        id: rightCol
                        x: 14; y: 14; width: parent.width - 28; spacing: 10
                        Text { text: "安全与审计"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink }
                        Row {
                            width: parent.width; spacing: 16
                            CompactCheck {
                                text: "Test"
                                checked: powerCards.authorized
                                nextCheckState: function() { return checked ? Qt.Checked : Qt.Unchecked }
                                onClicked: {
                                    box.close(); root.aiVisible = false
                                    if (!powerCards.count) root.openPower()
                                    else {
                                        root.activatePower(Math.max(0, powerCards.selected), false)
                                        Qt.callLater(function() { if (root.supply) root.supply.showConnection() })
                                    }
                                }
                            }
                            CompactCheck { text: "退出时自动清理"; checked: box.draftAudit; onToggled: box.draftAudit = checked }
                        }
                        Row {
                            width: parent.width; spacing: 8
                            Tool { width: (parent.width - 8) / 2; label: "导出操作日志…"; selected: true; enabled: !operationAudit.busy
                                   onClicked: operationAudit.save(sftpDialogs.auditPath()) }
                            Tool { width: (parent.width - 8) / 2; label: "清理记录"; selected: true; enabled: !operationAudit.busy
                                   onClicked: if (sftpDialogs.confirm("清理操作记录？", "此操作无法撤销。已导出的文件会保留。")) operationAudit.clear() }
                        }
                        Rectangle { width: parent.width; height: theme.hairline; color: theme.border }
                        Text { text: "诊断与工具"; font.family: uiFontFamily; font.pixelSize: 14; font.weight: theme.titleWeight; color: theme.ink }
                        Row {
                            width: parent.width; spacing: 8
                            Tool { width: (parent.width - 8) / 2; label: "查找终端"; selected: true; enabled: !!box.target
                                   onClicked: { const view = box.target; box.close(); searchBar.openFor(view) } }
                            Tool { width: (parent.width - 8) / 2; selected: true; label: "宠物设置"; onClicked: { box.close(); petOptions.present() } }
                        }
                        Tool {
                            width: parent.width; label: "保存网络连接诊断…"; glyph: 2; selected: true
                            enabled: serialSharing.active && !serialSharing.exporting
                            onClicked: serialSharing.saveDiagnostics(sftpDialogs.diagnosticsPath())
                        }
                        Text {
                            width: parent.width; visible: !!text
                            text: operationAudit.status; color: theme.muted; font.pixelSize: 12
                            textFormat: Text.PlainText; elide: Text.ElideRight
                        }
                    }
                }
            }

            ShortcutSettings {
                id: keys
                width: pages.width - 12
                visible: box.page === 1
                onClose: box.close()
            }

            McpSettings {
                id: mcp
                width: pages.width - 12
                visible: box.page === 2
                onClose: box.close()
            }
        }
    }

    // Unified fixed bottom footer bar across all 3 tabs
    Item {
        anchors.bottom: parent.bottom
        width: parent.width
        height: 36

        Text {
            anchors.verticalCenter: parent.verticalCenter
            text: "SerialCtl " + appVersion
            font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted
        }

        // Tab 0 footer actions
        Row {
            visible: box.page === 0
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Tool { label: "取消"; selected: true; onClicked: box.close() }
            Tool {
                label: "保存"; primary: true
                onClicked: {
                    if (box.target && (box.draftEncoding !== box.target.session.encoding || box.draftEnding !== box.target.session.ending ||
                        box.draftEcho !== box.target.session.localEcho) && (!box.editable ||
                        !box.target.session.setTextOptions(box.draftEncoding, box.draftEnding, box.draftEcho))) {
                        statusPopup.show("会话输入选项已变化，未保存"); return
                    }
                    if (box.target && box.target.session.testHelper && box.draftLineEditor !== box.target.session.lineEditor)
                        box.target.session.setLineEditor(box.draftLineEditor)
                    root.timestamps = box.draftTimestamps
                    root.rightPaste = box.draftPaste
                    root.terminalLongLines = box.draftLongLines
                    root.terminalCursorStyle = box.draftCursorStyle
                    root.sftpFollowTerminal = box.draftSftpFollow
                    operationAudit.autoDelete = box.draftAudit
                    box.close()
                }
            }
        }

        // Tab 1 footer actions
        Row {
            visible: box.page === 1
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Tool { label: "恢复默认"; selected: true; onClicked: keys.reset(true) }
            Tool { label: "取消"; selected: true; onClicked: box.close() }
            Tool {
                label: "保存"; primary: enabled; enabled: keys.recording < 0
                onClicked: keys.saveBindings()
            }
        }

        // Tab 2 footer actions
        Row {
            visible: box.page === 2
            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; spacing: 8
            Tool {
                primary: enabled && !mcpService.active
                selected: mcpService.active
                ink: mcpService.active ? theme.danger : theme.ink
                enabled: !mcpService.stopping && (mcpService.active || mcp.validStart)
                opacity: enabled ? 1 : 0.45
                label: mcpService.active ? "停止服务" : "启动服务"
                onClicked: mcp.toggleService()
            }
            Tool {
                selected: true; enabled: mcp.ready
                opacity: enabled ? 1 : 0.45; label: "复制地址"
                onClicked: mcp.copyEndpoint()
            }
            Tool {
                selected: true; enabled: mcp.ready
                opacity: enabled ? 1 : 0.45; label: "复制 MCP 配置"
                hint: "复制包含服务地址与访问令牌的 MCP 客户端配置"
                onClicked: mcp.copyConfig()
            }
            Tool { selected: true; label: "关闭"; onClicked: box.close() }
        }
    }
}
