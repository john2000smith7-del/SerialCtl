import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: box
    property var target: null
    property string selection
    readonly property bool exporting: !!target && target.session.exporting
    property int page: 0
    property bool draftTimestamps: true
    property bool draftAudit: false
    property bool draftPaste: true
    property int draftEncoding: 0
    property int draftEnding: 0
    property bool draftEcho: false
    readonly property bool editable: !!target && !target.session.running
    readonly property Item currentPage: page === 1 ? keys : page === 2 ? mcp : general
    anchors.centerIn: parent
    width: Math.min(root.width-24,page===0 ? 860 : page===1 ? 782 : 490)
    height: Math.min(root.height-16, currentPage.implicitHeight+(page===0 ? 184 : 114))
    padding: 16
    modal: true
    focus: true
    closePolicy: Popup.CloseOnEscape
    Overlay.modal: Rectangle { color: "transparent" }
    background: Rectangle { color: theme.panel; border.color: theme.border; radius: 14 }

    function present(view, index) {
        target = view
        selection = view ? view.selectionText() : ""
        draftTimestamps=root.timestamps; draftAudit=operationAudit.autoDelete; draftPaste=root.rightPaste
        draftEncoding=view ? view.session.encoding : 0; draftEnding=view ? view.session.ending : 0
        draftEcho=!!view && view.session.localEcho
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
            if (!box.opened || !item || !root.inPane(item,box.currentPage)) return
            const y = item.mapToItem(pages.contentItem,0,0).y
            if (y < pages.contentY) pages.contentY = y
            else if (y+item.height > pages.contentY+pages.height)
                pages.contentY = y+item.height-pages.height
        }
    }
    onOpened: tabs.itemAt(page).forceActiveFocus()
    onClosed: {
        selection = ""
        target = null
        keys.recording = -1
    }
    Text { text: "设置"; color: theme.ink; font.family: uiFontFamily; font.pixelSize: 14 }
    Tool { anchors.right: parent.right; y: -6; width: 32; label: "×"; hint: "关闭设置"; onClicked: box.close() }
    Row {
        y: 27; spacing: 8
        Repeater {
            id: tabs
            model: ["普通设置","快捷键设置","MCP 服务设置"]
            Tool {
                width: Math.min(132,(box.availableWidth-16)/3); height: 28
                label: modelData
                selected: true; ink: box.page===index ? theme.accent : theme.ink
                border.color: box.page===index ? theme.accent : theme.border; border.width: 1
                onClicked: box.selectPage(index)
            }
        }
    }
    Flickable {
        id: pages
        y: 76; width: parent.width; height: parent.height-y-(box.page===0 ? 70 : 0)
        clip: true
        contentWidth: width
        contentHeight: box.currentPage.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }
        Grid {
            id: general; visible: box.page===0; width: pages.width
            columns: width>=690 ? 2 : 1; columnSpacing: 18; rowSpacing: 18
            readonly property real columnWidth: (width-columnSpacing*(columns-1))/columns
            Column {
                width: general.columnWidth; spacing: 8
                Text { text: "全局"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
                Row {
                    width: parent.width; spacing: 8
                    CompactCheck { text: "本地回显"; checked: box.draftEcho; enabled: box.editable && !box.target.session.cmd; onToggled: box.draftEcho=checked }
                    CompactCheck { text: "毫秒时间戳"; checked: box.draftTimestamps; onToggled: box.draftTimestamps=checked }
                }
                Text { text: "当前会话"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
                CompactCheck {
                    text: "记录 RX/TX 原始字节"; enabled: !!box.target && (box.target.session.connected || box.target.session.tracing)
                    checked: !!box.target && box.target.session.tracing
                    onClicked: { const view=box.target; box.close(); view.toggleTrace() }
                    ToolTip.visible: hovered; ToolTip.text: "原始字节可能包含密码"
                }
                Row {
                    width: parent.width; spacing: 12
                    ConnectionChoice {
                        id: codec; width: (parent.width-12)/2; label: "收发编码"; enabled: box.editable
                        model: box.target && box.target.session.cmd ? ["UTF-8","GBK","GB2312","自动 (CMD)"] : ["UTF-8","GBK","GB2312"]
                        index: box.draftEncoding; input.onActivated: box.draftEncoding=index
                    }
                    ConnectionChoice {
                        width: codec.width; label: "Enter 换行方式"
                        enabled: box.editable && !box.target.session.cmd && !box.target.session.ssh
                        model: ["CR","LF","CRLF","不追加换行"]; index: box.draftEnding; input.onActivated: box.draftEnding=index
                    }
                }
                Text { text: "会话操作"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-8)/2; label: "保存日志…"; glyph: 2; selected: true; enabled: !!box.target && !box.exporting
                           onClicked: { const view=box.target; box.close(); view.saveLog() } }
                    Tool { width: (parent.width-8)/2; label: "打开上次保存位置"; glyph: 16; selected: true; enabled: !!box.target
                           onClicked: { const view=box.target; box.close(); view.openLogFolder() } }
                }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-16)/3; label: "复制"; glyph: 4; selected: true; enabled: !!box.target
                           onClicked: { const view=box.target; box.close(); view.copy() } }
                    Tool { width: (parent.width-16)/3; label: "粘贴"; glyph: 5; selected: true; enabled: !!box.target && box.target.session.connected
                           onClicked: { const view=box.target; box.close(); view.paste() } }
                    Tool { width: (parent.width-16)/3; label: "全选"; glyph: 6; selected: true; enabled: !!box.target
                           onClicked: { const view=box.target; box.close(); view.selectAll() } }
                }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-8)/2; label: "发送选中内容到 AI"; glyph: 9; toolbar: true; iconSize: 16; selected: true;
                           enabled: !!box.target && !!box.selection && box.target===root.activeTerminalView();
                           onClicked: { const text=box.selection; const address=box.target.session.address; box.close(); root.quoteAi(address,text) } }
                    Tool { width: (parent.width-8)/2; label: "清空终端"; glyph: 3; selected: true; enabled: !!box.target
                           onClicked: { const view=box.target; box.close(); view.clearScreen() } }
                }
            }
            Column {
                width: general.columnWidth; spacing: 8
                CompactCheck {
                    text: "Test"; checked: powerController.authorized; nextCheckState: function() { return checked ? Qt.Checked : Qt.Unchecked }
                    onClicked: {
                        box.close(); root.boardVisible=root.aiVisible=false; root.powerVisible=true
                        Qt.callLater(supply.showConnection)
                    }
                }
                CompactCheck { text: "退出时自动清理"; checked: box.draftAudit; onToggled: box.draftAudit=checked }
                Text { text: "操作审计日志"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-8)/2; label: "导出操作日志…"; selected: true; enabled: !operationAudit.busy
                           onClicked: operationAudit.save(sftpDialogs.auditPath()) }
                    Tool { width: (parent.width-8)/2; label: "清理记录"; selected: true; enabled: !operationAudit.busy
                           onClicked: if (sftpDialogs.confirm("清理操作记录？","此操作无法撤销。已导出的文件会保留。")) operationAudit.clear() }
                }
                Text { text: "诊断与日志导出"; font.family: uiFontFamily; font.pixelSize: 15; color: theme.ink }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-8)/2; label: "保存网络连接诊断…"; glyph: 2; selected: true;
                           enabled: serialSharing.active && !serialSharing.exporting
                           onClicked: serialSharing.saveDiagnostics(sftpDialogs.diagnosticsPath()) }
                    Tool { width: (parent.width-8)/2; label: "取消日志导出"; glyph: 7; selected: true; enabled: box.exporting
                           onClicked: box.target.session.cancelExport() }
                }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-8)/2; label: "查找终端"; selected: true; enabled: !!box.target
                           onClicked: { const view=box.target; box.close(); searchBar.openFor(view) } }
                    Tool { width: (parent.width-8)/2; selected: true; enabled: !!box.target && (box.target.session.connected || box.target.session.logging)
                           label: box.target && box.target.session.logging ? "停止持续保存" : "持续保存日志…"
                           onClicked: { const view=box.target; box.close(); view.toggleLogging() } }
                }
                Row {
                    width: parent.width; spacing: 8
                    Tool { width: (parent.width-16)/3; label: "宠物设置"; onClicked: { box.close(); petOptions.present() } }
                    Tool { width: (parent.width-16)/3; label: serialSharing.active ? "共享中" : "串口共享";
                           onClicked: { box.close(); serialShareDialog.open() } }
                    CompactCheck { width: (parent.width-16)/3; text: "右键粘贴"; checked: box.draftPaste; onToggled: box.draftPaste=checked }
                }
                Text { width: parent.width; text: operationAudit.status; color: theme.muted; textFormat: Text.PlainText; elide: Text.ElideRight }
            }
        }
        ShortcutSettings {
            id: keys; width: 736; x: (pages.width-width)/2
            visible: box.page === 1
            onClose: box.close()
        }
        McpSettings {
            id: mcp; width: 442; x: (pages.width-width)/2
            visible: box.page === 2
            onClose: box.close()
        }
    }
    Row {
        visible: box.page===0; anchors.bottom: parent.bottom; anchors.bottomMargin: 25; anchors.right: parent.right; spacing: 8
        Tool { width: 96; label: "取消"; selected: true; onClicked: box.close() }
        Tool { width: 96; label: "保存"; primary: true
            onClicked: {
                if (box.target && (box.draftEncoding!==box.target.session.encoding || box.draftEnding!==box.target.session.ending ||
                    box.draftEcho!==box.target.session.localEcho) && (!box.editable ||
                    !box.target.session.setTextOptions(box.draftEncoding,box.draftEnding,box.draftEcho))) {
                    statusPopup.show("会话输入选项已变化，未保存"); return
                }
                root.timestamps=box.draftTimestamps; root.rightPaste=box.draftPaste; operationAudit.autoDelete=box.draftAudit
                box.close()
            }
        }
    }
    Text { visible: box.page===0; anchors.bottom: parent.bottom; text: "SerialCtl "+appVersion;
           font.family: uiFontFamily; font.pixelSize: 13; color: theme.muted }
}
