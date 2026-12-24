import QtQuick 2.15
import SerialCtl 1.0
import QtQuick.Controls 2.15

Item {
    id: pane
    property bool syncing: true
    readonly property bool editing: editor.activeFocus
    readonly property real rowHeight: editor.contentHeight / Math.max(1, editor.lineCount)
    readonly property int selFirstRow: {
        var text = editor.text
        var a = Math.min(editor.selectionStart, editor.selectionEnd)
        var b = Math.max(editor.selectionStart, editor.selectionEnd)
        return rowForOffset(text, a === b ? editor.cursorPosition : a)
    }
    readonly property int selLastRow: {
        var text = editor.text
        var a = Math.min(editor.selectionStart, editor.selectionEnd)
        var b = Math.max(editor.selectionStart, editor.selectionEnd)
        return rowForOffset(text, a === b ? editor.cursorPosition : Math.max(a, b - 1))
    }

    function rowForOffset(text, offset) {
        if (!text || offset <= 0) return 0
        var clamped = Math.min(offset, text.length)
        var count = 0
        var pos = text.indexOf("\n")
        while (pos >= 0 && pos < clamped) {
            ++count
            pos = text.indexOf("\n", pos + 1)
        }
        return count
    }
    function lineBounds(row) {
        var text = editor.text
        var start = 0
        for (var i = 0; i < row; ++i) {
            var nl = text.indexOf("\n", start)
            if (nl < 0) return { start: -1, end: -1 }
            start = nl + 1
        }
        var eol = text.indexOf("\n", start)
        return { start: start, end: eol < 0 ? text.length : eol }
    }
    function selectRow(row) {
        var b = lineBounds(row)
        if (b.start < 0) return
        editor.forceActiveFocus()
        editor.cursorPosition = b.start
    }
    function runRow(row) {
        if (!terminalSession.connected || terminalSession.running) return
        var b = lineBounds(row)
        if (b.start < 0) return
        var text = editor.text
        if (!notebook.lineRunnable(text.slice(b.start, b.end))) return
        editor.forceActiveFocus()
        editor.select(b.start, b.end)
        terminalSession.runSelection(text, b.start, b.end, notebook.interval, false)
    }
    function runLine(x, y) {
        if (!terminalSession.connected || terminalSession.running) return
        if (y < 0 || y >= editor.contentHeight || pane.rowHeight <= 0) return
        const row = Math.floor(y / pane.rowHeight)
        if (row < 0 || row >= editor.lineCount) return
        runRow(row)
    }
    function runSelection(repeat) {
        if (!terminalSession.connected) return
        if (terminalSession.running) terminalSession.stopSelection()
        else terminalSession.runSelection(editor.text, editor.selectionStart, editor.selectionEnd, notebook.interval, repeat === true)
    }
    function focusEditor() { editor.forceActiveFocus() }
    function importPath(path) {
        if (!path) return
        if (!notebook.dirty) notebook.loadFile(path)
        else confirm.openFor(path)
    }
    function chooseImport() {
        const url = notebook.chooseFile(false)
        if (url.toString().length) importPath(url)
    }
    function loadEditor() {
        syncing = true
        editor.text = notebook.text
        editor.cursorPosition = 0
        view.contentX = view.contentY = 0
        syncing = false
    }
    Component.onCompleted: loadEditor()
    Connections {
        target: notebook
        function onLoaded() { pane.loadEditor() }
    }

    NotebookHighlighter {
        target: editor.textDocument
        commentColor: theme.dark ? "#82828a" : theme.christmas ? "#7d8882" : "#86868c"
    }

    Icon { x: 4; y: 6; width: 16; height: 16; glyph: 2 }
    Text {
        x: 24
        y: 4
        width: parent.width - 64
        height: 20
        verticalAlignment: Text.AlignVCenter
        text: notebook.name + (notebook.dirty ? "  •" : "")
        textFormat: Text.PlainText
        elide: Text.ElideMiddle
        font.family: uiFontFamily
        font.pixelSize: 13
        color: theme.ink
    }
    Tool {
        id: moreBtn
        anchors.right: parent.right
        y: -1
        width: 34
        height: 28
        glyph: 35; hint: "更多选项"
        onClicked: options.popup(moreBtn.width - options.width, moreBtn.height + 4)
        AppMenu {
            id: options
            AppMenuItem {
                text: "正文双击运行"
                checkable: true
                checked: notebook.doubleClickRun
                onTriggered: notebook.doubleClickRun = checked
            }
            AppMenuSeparator {}
            Repeater {
                model: [100, 500, 1500, 5000].indexOf(notebook.interval) >= 0 ? [100, 500, 1500, 5000] :
                       [notebook.interval, 100, 500, 1500, 5000].sort(function(a, b) { return a-b })
                AppMenuItem {
                    text: "发送间隔 " + modelData + " ms"
                    checkable: true
                    checked: notebook.interval === modelData
                    onTriggered: notebook.interval = modelData
                }
            }
        }
    }
    Row {
        y: 34
        width: pane.width
        Repeater {
            model: [8,22,23,24]
            Tool {
                width: pane.width / 4
                height: 32
                readonly property bool stopping: index === 0 && terminalSession.running
                glyph: stopping ? 27 : modelData
                ink: stopping ? theme.danger : theme.ink
                opacity: enabled ? 1 : 0.55
                hint: [stopping ? "停止后续提交" : "运行当前行或选中行  Ctrl+Enter · 右键持续发送", "保存命令笔记  Ctrl+S", "导入  Ctrl+O", "导出"][index]
                enabled: index === 0 ? terminalSession.connected : index !== 2 || !terminalSession.running
                MouseArea {
                    anchors.fill: parent
                    enabled: index === 0
                    acceptedButtons: Qt.RightButton
                    onClicked: pane.runSelection(true)
                }
                onClicked: {
                    if (index === 0) pane.runSelection()
                    if (index === 1) notebook.save()
                    if (index === 2) pane.chooseImport()
                    if (index === 3) {
                        const url = notebook.chooseFile(true)
                        if (url.toString().length) notebook.exportFile(url)
                    }
                }
            }
        }
    }

    readonly property int gutterDigits: String(Math.max(1, editor.lineCount)).length
    readonly property int gutterW: Math.max(30, gutterDigits * 8 + 16)

    RoundedBox {
        id: editorBox
        x: 0
        y: 70
        width: pane.width
        height: Math.max(80, pane.height - y)
        radius: theme.cardRadius
        color: theme.field
        borderWidth: theme.hairline
        borderColor: theme.border
        clip: true

        // Subtle tinted gutter strip (rounded on left to match editorBox, crisp straight edge on right)
        RoundedBox {
            x: 1; y: 1
            width: pane.gutterW + theme.cardRadius
            height: Math.max(0, parent.height - 2)
            radius: Math.max(0, theme.cardRadius - 1)
            color: theme.dark ? "#1b1b1e" : theme.christmas ? "#f7f4ec" : "#f7f7fa"
            borderWidth: 0
        }
        Rectangle {
            x: pane.gutterW; y: 1
            width: theme.cardRadius + 2
            height: Math.max(0, parent.height - 2)
            color: theme.field
        }
        Rectangle {
            x: pane.gutterW
            y: 1
            width: theme.hairline
            height: Math.max(0, parent.height - 2)
            color: theme.border
        }

        readonly property real innerTop: 6
        readonly property real innerBottom: 6
        readonly property real availW: Math.max(0, width - pane.gutterW - 2)
        readonly property real availH: Math.max(0, height - innerTop - innerBottom)
        readonly property bool needH0: editor.contentWidth + 16 > availW
        readonly property bool needV: editor.contentHeight + 4 > (needH0 ? Math.max(0, availH - 12) : availH)
        readonly property bool needH: editor.contentWidth + 16 > (needV ? Math.max(0, availW - 12) : availW)

        Flickable {
            id: view
            x: pane.gutterW + 1
            y: editorBox.innerTop
            width: Math.max(0, editorBox.availW - (editorBox.needV ? 12 : 0))
            height: Math.max(0, editorBox.availH - (editorBox.needH ? 12 : 0))
            clip: true
            contentWidth: Math.max(width, editor.contentWidth + 16)
            contentHeight: Math.max(height, editor.contentHeight + 4)
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: AppScrollBar {
                id: vBar
                parent: editorBox
                x: editorBox.width - width - 2
                y: view.y
                height: view.height
                policy: editorBox.needV ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }
            ScrollBar.horizontal: AppScrollBar {
                id: hBar
                parent: editorBox
                x: view.x
                y: editorBox.height - height - 2
                width: view.width
                policy: editorBox.needH ? ScrollBar.AlwaysOn : ScrollBar.AlwaysOff
            }

            // Active / selected line band behind text
            Rectangle {
                x: 0
                y: Math.round(pane.selFirstRow * pane.rowHeight)
                width: view.contentWidth
                height: Math.max(1, Math.round((pane.selLastRow - pane.selFirstRow + 1) * pane.rowHeight))
                color: theme.dark ? "#1c4a82ff" : theme.christmas ? "#12235a47" : "#101f4fd8"
                visible: editor.lineCount > 0
            }

            TextEdit {
                id: editor
                width: view.contentWidth
                height: view.contentHeight
                leftPadding: 8
                rightPadding: 8
                topPadding: 0
                bottomPadding: 0
                textFormat: TextEdit.PlainText
                color: theme.ink
                selectionColor: theme.accent
                selectedTextColor: "white"
                font.family: monoFontFamily
                font.pixelSize: 15
                selectByMouse: true
                wrapMode: TextEdit.NoWrap
                TapHandler {
                    enabled: notebook.doubleClickRun && terminalSession.connected && !terminalSession.running
                    acceptedButtons: Qt.LeftButton
                    onDoubleTapped: pane.runLine(eventPoint.position.x, eventPoint.position.y)
                }
                onTextChanged: if (!pane.syncing && text !== notebook.text) notebook.edit(text)
                onCursorRectangleChanged: {
                    if (!activeFocus) return
                    const r = cursorRectangle
                    view.contentY = Math.max(0, Math.min(r.y, Math.max(view.contentY, r.y + r.height + 6 - view.height)))
                    view.contentX = Math.max(0, Math.min(r.x - 8, Math.max(view.contentX, r.x + 12 - view.width)))
                }
                Keys.onPressed: {
                    const action=terminalKeys.scopedAction(event.key,event.modifiers,TerminalShortcuts.Editor)
                    if (action===TerminalShortcuts.Native) return
                    event.accepted=true
                    if (event.isAutoRepeat) return
                    switch (action) {
                    case TerminalShortcuts.Save: notebook.save(); break
                    case TerminalShortcuts.ImportNotes: if (!terminalSession.running) pane.chooseImport(); break
                    case TerminalShortcuts.SelectAll: editor.selectAll(); break
                    case TerminalShortcuts.Run: pane.runSelection(); break
                    case TerminalShortcuts.Copy: editor.copy(); break
                    case TerminalShortcuts.PasteEditor: editor.paste(); break
                    case TerminalShortcuts.Cut: editor.cut(); break
                    case TerminalShortcuts.Undo: editor.undo(); break
                    case TerminalShortcuts.Redo: editor.redo(); break
                    }
                }
            }
        }

        // Compact line-number gutter (click selects row)
        ListView {
            id: gutterList
            x: 1
            y: editorBox.innerTop
            width: pane.gutterW - 1
            height: view.height
            clip: true
            interactive: false
            contentY: view.contentY
            model: editor.lineCount
            delegate: Item {
                id: gutterRow
                readonly property bool rowSelected: index >= pane.selFirstRow && index <= pane.selLastRow
                width: gutterList.width
                height: pane.rowHeight

                Rectangle {
                    anchors.fill: parent
                    color: theme.dark ? "#1c4a82ff" : theme.christmas ? "#12235a47" : "#101f4fd8"
                    visible: gutterRow.rowSelected
                }

                Text {
                    x: 8
                    width: parent.width - 16
                    height: parent.height
                    horizontalAlignment: Text.AlignRight
                    verticalAlignment: Text.AlignVCenter
                    text: index + 1
                    color: gutterRow.rowSelected ? theme.ink : theme.muted
                    font.family: monoFontFamily
                    font.pixelSize: 13
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: pane.selectRow(index)
                    onDoubleClicked: if (notebook.doubleClickRun) pane.runRow(index)
                }
            }
        }

        // Shift + wheel horizontal pan over both gutter and editor
        MouseArea {
            x: 0
            y: view.y
            width: editorBox.width - (editorBox.needV ? 12 : 0)
            height: view.height
            acceptedButtons: Qt.NoButton
            onWheel: {
                const horizontalMod = (wheel.modifiers & Qt.ShiftModifier) !== 0
                if (horizontalMod || wheel.angleDelta.x !== 0) {
                    const maxX = Math.max(0, view.contentWidth - view.width)
                    const delta = wheel.angleDelta.x !== 0 ? wheel.angleDelta.x : wheel.angleDelta.y
                    if (maxX > 0 && delta !== 0) {
                        const step = Math.round(delta * 0.45) || (delta > 0 ? 1 : -1)
                        view.contentX = Math.max(0, Math.min(maxX, view.contentX - step))
                    }
                    wheel.accepted = true
                    return
                }
                wheel.accepted = false
            }
        }
    }

    DropArea {
        enabled: !terminalSession.running
        anchors.fill: parent
        onEntered: drag.accepted = drag.hasUrls && drag.urls.length === 1
        onDropped: {
            if (drop.urls.length !== 1) return
            const path = drop.urls[0]
            drop.acceptProposedAction()
            Qt.callLater(function() { pane.importPath(path) })
        }
    }
}
