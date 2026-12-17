import QtQuick 2.15
import SerialCtl 1.0
import QtQuick.Controls 2.15

Item {
    id: pane
    readonly property bool editing: editor.activeFocus
    function runLine(x, y) {
        if (!terminalSession.connected || terminalSession.running) return
        const pos = editor.positionAt(x, y)
        const text = editor.text
        const start = pos > 0 ? text.lastIndexOf("\n", pos - 1) + 1 : 0
        const eol = text.indexOf("\n", start)
        const end = eol < 0 ? text.length : eol
        const first = text.slice(start, end).search(/\S/)
        if (first < 0) return
        const rect = editor.positionToRectangle(start + first)
        if (y < rect.y || y >= rect.y + rect.height || x < rect.x ||
            x >= editor.positionToRectangle(end).x) return
        editor.select(start, end)
        terminalSession.runSelection(text, start, end, notebook.interval, false)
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
        editor.text = notebook.text
        editor.cursorPosition = 0
        view.contentX = view.contentY = 0
    }
    Component.onCompleted: loadEditor()
    Connections {
        target: notebook
        function onLoaded() { pane.loadEditor() }
    }
    Icon { x: 10; y: 8; width: 16; height: 16; glyph: 2 }
    Text {
        x: 30
        y: 4
        width: parent.width - 84
        text: notebook.name + (notebook.dirty ? "  •" : "")
        textFormat: Text.PlainText
        elide: Text.ElideMiddle
        font.pixelSize: 13
        color: theme.ink
    }
    Text { anchors.right: parent.right; y: 4; text: "···"; font.letterSpacing: 8; color: theme.ink }
    MouseArea {
        anchors.right: parent.right
        width: 44
        height: 32
        onClicked: options.popup()
        Menu {
            id: options
            MenuItem {
                text: "正文双击运行"
                checkable: true
                checked: notebook.doubleClickRun
                onTriggered: notebook.doubleClickRun = checked
            }
            MenuSeparator {}
            Repeater {
                model: [100, 500, 1500, 5000].indexOf(notebook.interval) >= 0 ? [100, 500, 1500, 5000] :
                       [notebook.interval, 100, 500, 1500, 5000].sort(function(a, b) { return a-b })
                MenuItem {
                    text: "发送间隔 " + modelData + " ms"
                    checkable: true
                    checked: notebook.interval === modelData
                    onTriggered: notebook.interval = modelData
                }
            }
        }
    }
    Row {
        y: 38
        Repeater {
            model: [8,22,23,24]
            Tool {
                width: pane.width / 4
                readonly property bool stopping: index === 0 && terminalSession.running
                glyph: stopping ? -1 : modelData
                label: stopping ? "■" : ""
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
    Flickable {
        id: view
        x: 50
        y: 80
        width: parent.width - x
        height: parent.height - y
        clip: true
        contentWidth: Math.max(width, editor.contentWidth + 8)
        contentHeight: Math.max(height, editor.contentHeight + 8)
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        ScrollBar.horizontal: ScrollBar {}
        TextEdit {
            id: editor
            width: view.contentWidth
            height: view.contentHeight
            textFormat: TextEdit.PlainText
            color: theme.ink
            selectionColor: theme.accent
            selectedTextColor: "white"
            font.family: Qt.platform.os === "windows" ? "Consolas" : "DejaVu Sans Mono"
            font.pixelSize: 16
            font.letterSpacing: -1
            selectByMouse: true
            wrapMode: TextEdit.NoWrap
            TapHandler {
                enabled: notebook.doubleClickRun && terminalSession.connected && !terminalSession.running
                acceptedButtons: Qt.LeftButton
                onDoubleTapped: pane.runLine(eventPoint.position.x, eventPoint.position.y)
            }
            onTextChanged: notebook.edit(text)
            onCursorRectangleChanged: {
                if (!activeFocus) return
                const r = cursorRectangle
                view.contentY = Math.max(0, Math.min(r.y, Math.max(view.contentY, r.y + r.height + 6 - view.height)))
                view.contentX = Math.max(0, Math.min(r.x, Math.max(view.contentX, r.x + 8 - view.width)))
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
    ListView {
        y: view.y
        width: 42
        height: view.height
        clip: true
        interactive: false
        contentY: view.contentY
        model: editor.lineCount
        delegate: Text {
            width: 42
            height: editor.contentHeight / Math.max(1, editor.lineCount)
            horizontalAlignment: Text.AlignRight
            verticalAlignment: Text.AlignVCenter
            text: index + 1
            color: theme.muted
            font.pixelSize: 15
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
