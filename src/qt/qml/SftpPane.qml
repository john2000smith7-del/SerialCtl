import QtQuick 2.15
import SerialCtl 1.0
import QtQuick.Controls 2.15

Item {
    id: pane
    readonly property var session: root.terminalSession
    readonly property var info: session.sftp
    readonly property bool online: session.sftpAvailable
    readonly property bool ready: online && !info.busy && info.loaded === true
    property var selected: []
    property int anchorIndex: -1
    property int dropIndex: -1
    property bool navigating: false
    property string lastError: ""
    property var lastSyncedFollowSession: null
    property var lastSyncedFollowValue: undefined
    readonly property var entries: {
        const rows = session.files
        return selected.map(function(i) { return rows[i] }).filter(function(e) { return !!e })
    }
    readonly property var chosen: entries.length === 1 ? entries[0] : null
    readonly property bool usable: ready && entries.length > 0

    function focusList() { files.forceActiveFocus() }
    function focusPath() {
        if (!ready) return
        pathInput.text = info.path || ""
        pathInput.forceActiveFocus()
        pathInput.selectAll()
    }
    function submitPath() {
        const current = info.path || ""
        const raw = pathInput.text.trim()
        if (!ready || !raw || raw === current) {
            pathInput.text = current
            files.forceActiveFocus()
            return
        }
        if (!(raw.startsWith("/") || raw === "~" || raw.startsWith("~/")) || /[\r\n\x00\x1a]/.test(raw)) {
            pathInput.text = current
            statusPopup.show("路径格式无效，已保持原路径")
            files.forceActiveFocus()
            return
        }
        lastError = ""
        navigating = true
        session.fileAction({op: "navigate", path: current, target: raw})
        files.forceActiveFocus()
    }
    function syncFollow() {
        if (!online || !info.loaded) return
        const wanted = root.sftpFollowTerminal
        if (info.follow === wanted) {
            lastSyncedFollowSession = session
            lastSyncedFollowValue = wanted
            return
        }
        if (lastSyncedFollowSession === session && lastSyncedFollowValue === wanted) return
        lastSyncedFollowSession = session
        lastSyncedFollowValue = wanted
        session.fileAction({op: "follow", enabled: wanted})
    }
    function handleKey(event) {
        const action = terminalKeys.scopedAction(event.key, event.modifiers, TerminalShortcuts.Sftp)
        if (action === TerminalShortcuts.Native) return false
        event.accepted = true
        if (!event.isAutoRepeat && ready) {
            if (action === TerminalShortcuts.SftpPath) focusPath()
            if (action === TerminalShortcuts.SftpDelete && usable) removeItem()
        }
        return true
    }
    function ensureListing() {
        if (visible && online && !info.path) session.fileAction({op: "list"})
    }
    Connections {
        target: root
        function onSftpFollowTerminalChanged() {
            pane.lastSyncedFollowSession = null
            pane.syncFollow()
        }
    }
    onInfoChanged: {
        const err = info.error || ""
        if (err && err !== lastError) statusPopup.show(err)
        lastError = err
        if (!info.busy && (!pathInput.activeFocus || navigating)) {
            navigating = false
            const current = info.path || ""
            if (pathInput.text !== current) pathInput.text = current
        }
        syncFollow()
    }
    onVisibleChanged: {
        if (!visible) { context.close(); modeBox.close() }
        Qt.callLater(ensureListing)
    }
    onOnlineChanged: Qt.callLater(ensureListing)
    onSessionChanged: {
        ++listingRevision
        resetSelection()
        edit.close()
        navigating = false
        lastError = info.error || ""
        lastSyncedFollowSession = null
        pathInput.text = info.path || ""
        Qt.callLater(ensureListing)
    }
    function resetSelection() {
        context.close()
        modeBox.close()
        selected = []
        anchorIndex = -1
        dropIndex = -1
    }
    Connections {
        target: pane.session
        function onFilesChanged() { ++pane.listingRevision; pane.resetSelection() }
    }
    function selectEntry(row, modifiers) {
        const all = session.files
        const ctrl = modifiers & Qt.ControlModifier
        const range = (modifiers & Qt.ShiftModifier) && anchorIndex >= 0
        const next = ctrl ? selected.slice() : []
        const start = range ? Math.min(anchorIndex, row) : row
        const end = range ? Math.max(anchorIndex, row) : row
        for (let i = start; i <= end; ++i) {
            if (!all[i].safe) continue
            const pos = next.indexOf(i)
            if (pos < 0) next.push(i)
            else if (!range) next.splice(pos, 1)
        }
        selected = next
        if (!range) anchorIndex = row
        files.forceActiveFocus()
    }
    function transfer(upload, urls, folder) {
        const owner = session, path = info.path
        const names = entries.filter(function(e) { return !e.folder }).map(function(e) { return e.name })
        const existing = folder ? [] : owner.files.map(function(e) { return e.name })
        const items = upload ? sftpDialogs.uploads(urls || [], existing, owner.address + "\n" + path)
                             : sftpDialogs.downloads(names)
        if (!items.length || owner !== session || !ready || path !== info.path) return
        owner.fileAction({op: upload ? "uploads" : "downloads", path: path, folder: folder || "", items: items})
    }
    function removeItem() {
        const owner = session, path = info.path
        const items = entries.map(function(e) { return {name: e.name} })
        const detail = items.slice(0, 8).map(function(e) { return e.name }).join("\n")
        if (sftpDialogs.confirm("从服务器删除选中的 " + items.length + " 项？",
                owner.address + "\n" + path + "\n" + detail + (items.length > 8 ? "\n…" : ""))
                && owner === session && ready && info.path === path)
            owner.fileAction({op: "remove", path: path, items: items})
    }
    function showMenu(row, point) {
        if (!ready) return
        if (row < 0) resetSelection()
        else if (selected.indexOf(row) < 0) selectEntry(row, 0)
        context.x = Math.max(0, Math.min(point.x, pane.width - context.width))
        context.y = Math.max(0, Math.min(point.y, pane.height - context.height))
        context.open()
    }
    property int listingRevision: 0
    function shellAction(action) {
        const owner = session, directory = info.path, revision = listingRevision
        const name = action === "enter" && chosen ? chosen.name : ""
        const question = action === "enter" ? "在终端进入选中目录？" :
                         action === "hook" ? "为当前 Bash/Zsh 启用目录通知？不会修改配置文件。" :
                         "执行 pwd 并跟随当前终端目录？"
        const detail = owner.address + "\n请确认终端已回到空闲 Shell 提示符。" +
                       (name ? "\n" + directory + (directory.endsWith("/") ? "" : "/") + name : "")
        if (!sftpDialogs.confirm(question, detail)) return
        if (!visible || owner !== session || revision !== listingRevision ||
                !ready || !owner.sftpShellAction(action, directory, name))
            statusPopup.show("未发送，请检查 SSH 连接、目录和命令执行状态")
    }
    function copyPaths() {
        const prefix = info.path.endsWith("/") ? info.path : info.path + "/"
        sftpDialogs.copyRemotePaths(entries.map(function(e) { return prefix + e.name }))
        statusPopup.show("远端路径已复制")
    }
    function sizeText(n) {
        if (n < 1024) return n + " B"
        if (n < 1048576) return (n / 1024).toFixed(1) + " KB"
        return (n / 1048576).toFixed(1) + " MB"
    }

    Item {
        anchors.fill: parent
        visible: online
        TextField {
            id: pathInput
            x: 0; y: 0; width: parent.width; height: 28
            text: pane.info.path || ""
            placeholderText: "/远端路径"
            placeholderTextColor: theme.muted
            color: pathInput.activeFocus ? theme.ink : theme.muted
            font.family: uiFontFamily; font.pixelSize: 14
            leftPadding: 10; rightPadding: 10; topPadding: 0; bottomPadding: 0
            verticalAlignment: TextInput.AlignVCenter
            selectByMouse: true; autoScroll: true; maximumLength: 4096
            selectionColor: theme.accent; selectedTextColor: "white"
            enabled: pane.ready
            Accessible.name: "远端路径"
            background: RoundedBox {
                radius: theme.fieldRadius
                color: pathInput.enabled ? theme.field : theme.raised
                borderWidth: theme.hairline
                borderColor: pathInput.activeFocus ? theme.accent : (pathInput.hovered && pathInput.enabled ? theme.borderHover : theme.border)
            }
            onAccepted: pane.submitPath()
            Keys.onEscapePressed: {
                text = pane.info.path || ""
                files.forceActiveFocus()
            }
            onActiveFocusChanged: {
                if (!activeFocus && !pane.navigating) text = pane.info.path || ""
            }
            AppToolTip {
                visible: pathInput.hovered && !pathInput.activeFocus && pathInput.text.length > 0
                text: pathInput.text
            }
        }
        Row {
            y: 34
            Repeater {
                model: ["上级", "刷新", "上传", "下载"]
                Tool {
                    width: pane.width / 4
                    glyph: [18, 32, 24, 23][index]
                    hint: modelData
                    enabled: index === 1 ? !pane.info.busy : index === 3 ?
                             pane.usable && pane.entries.every(function(e) { return !e.folder }) : pane.ready
                    opacity: enabled ? 1 : 0.45
                    onClicked: {
                        if (index < 2) pane.session.fileAction({op: index ? "list" : "up"})
                        else pane.transfer(index === 2)
                    }
                }
            }
        }
        RoundedBox {
            id: fileBox
            y: 70
            width: parent.width
            height: Math.max(80, parent.height - y - 40)
            radius: theme.cardRadius
            color: theme.field
            borderWidth: theme.hairline
            borderColor: dropZone.containsDrag ? theme.accent : theme.border
            clip: true
            Rectangle {
                x: 1; y: 1; width: Math.max(0, parent.width - 2); height: 30
                radius: Math.max(0, theme.cardRadius - 1)
                color: theme.window
                Rectangle {
                    anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
                    height: 12; color: parent.color
                }
            }
            Row {
                x: 4; y: 1; width: Math.max(0, parent.width - 8 - (filesScroll.shown ? 12 : 0)); height: 30
                Repeater {
                    model: ["名称", "大小", "修改时间"]
                    Tool {
                        width: parent.width * [0.43, 0.24, 0.33][index]; height: 30
                        label: modelData + (pane.info.sortColumn === index ? (pane.info.ascending ? " ↑" : " ↓") : "")
                        enabled: pane.ready
                        onClicked: pane.session.fileAction({op: "sort", number: index})
                    }
                }
            }
            Rectangle {
                x: 1; y: 31; width: Math.max(0, parent.width - 2); height: theme.hairline
                color: theme.border
            }
            ListView {
                id: files
                x: 4; y: 33; width: Math.max(0, parent.width - 8); height: Math.max(0, parent.height - y - 4)
                clip: true
                currentIndex: -1
                boundsBehavior: Flickable.StopAtBounds
                Keys.onPressed: {
                    if (pane.handleKey(event)) return
                    if (event.matches(StandardKey.SelectAll)) {
                        const next = []
                        pane.session.files.forEach(function(e, i) { if (e.safe) next.push(i) })
                        pane.selected = next
                        event.accepted = true
                    } else if (event.key === Qt.Key_Escape) {
                        pane.resetSelection()
                        event.accepted = true
                    }
                }
                MouseArea {
                    anchors.fill: parent; z: -1; acceptedButtons: Qt.RightButton
                    onClicked: pane.showMenu(-1, mapToItem(pane, mouse.x, mouse.y))
                }
                model: pane.session.files
                ScrollBar.vertical: AppScrollBar { id: filesScroll }
                delegate: Rectangle {
                    property var entry: modelData
                    width: Math.max(0, files.width - (filesScroll.shown ? 12 : 0)); height: 32; radius: theme.itemRadius
                    readonly property bool highlighted: pane.dropIndex === index || pane.selected.indexOf(index) !== -1
                    color: highlighted ? theme.accent : hover.containsMouse ? theme.raised : "transparent"
                    property color ink: highlighted ? "white" : theme.ink
                    opacity: entry.safe ? 1 : 0.5
                    Icon {
                        x: 5; width: 18; height: width; anchors.verticalCenter: parent.verticalCenter
                        glyph: entry.symlink ? 17 : entry.folder ? 16 : 2
                        tint: parent.highlighted ? "white" : entry.folder ? theme.accent : theme.muted
                    }
                    Text {
                        x: 28; width: Math.max(0, parent.width * 0.43 - x - 3); anchors.verticalCenter: parent.verticalCenter
                        text: entry.name
                        textFormat: Text.PlainText; elide: Text.ElideMiddle
                        color: parent.highlighted ? "white" : (entry.folder ? theme.ink : (theme.dark ? "#b8b8c0" : "#555b62"))
                    }
                    Text {
                        x: parent.width * 0.43; width: parent.width * 0.24; anchors.verticalCenter: parent.verticalCenter
                        text: entry.folder ? "—" : pane.sizeText(entry.size)
                        horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
                        font.pixelSize: 12; color: parent.ink
                    }
                    Text {
                        x: parent.width * 0.67; width: parent.width * 0.33; anchors.verticalCenter: parent.verticalCenter
                        text: entry.modified; textFormat: Text.PlainText
                        horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
                        font.pixelSize: 12; color: parent.ink
                    }
                    MouseArea {
                        id: hover; anchors.fill: parent; hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        onClicked: {
                            if (mouse.button === Qt.RightButton) pane.showMenu(index, mapToItem(pane, mouse.x, mouse.y))
                            else pane.selectEntry(index, mouse.modifiers)
                        }
                        onDoubleClicked: {
                            if (mouse.button !== Qt.LeftButton) return
                            pane.selectEntry(index, 0)
                            if (!pane.ready || !entry.safe) return
                            if (entry.folder) pane.session.fileAction({op: "open", name: entry.name})
                            else pane.transfer(false)
                        }
                    }
                }
                Text {
                    anchors.centerIn: parent
                    visible: pane.ready && !files.count
                    color: theme.muted; text: "空目录"
                }
            }
            DropArea {
                id: dropZone
                property var dragOwner
                property string dragPath
                enabled: pane.ready
                anchors.fill: files
                function locate(drag) {
                    const row = files.indexAt(drag.x + files.contentX, drag.y + files.contentY)
                    const entry = row >= 0 ? pane.session.files[row] : null
                    pane.dropIndex = entry && entry.safe && entry.folder ? row : -1
                }
                onEntered: {
                    dragOwner = pane.session
                    dragPath = pane.info.path
                    drag.accepted = drag.hasUrls && drag.urls.length > 0
                    if (drag.accepted) locate(drag)
                }
                onPositionChanged: locate(drag)
                onExited: pane.dropIndex = -1
                onDropped: {
                    if (dragOwner !== pane.session || dragPath !== pane.info.path) {
                        pane.dropIndex = -1
                        drop.accepted = false
                        return
                    }
                    locate(drop)
                    const owner = pane.session, path = pane.info.path
                    const folder = pane.dropIndex < 0 ? "" : owner.files[pane.dropIndex].name
                    const urls = Array.prototype.slice.call(drop.urls)
                    pane.dropIndex = -1
                    if (!urls.length || !(drop.supportedActions & Qt.CopyAction)) return
                    drop.accept(Qt.CopyAction)
                    Qt.callLater(function() {
                        if (owner === pane.session && path === pane.info.path && pane.ready)
                            pane.transfer(true, urls, folder)
                    })
                }
            }
        }
        Row {
            y: parent.height - 32
            spacing: 6
            Repeater {
                model: ["新建目录", "重命名", "删除"]
                Tool {
                    width: (pane.width - 12) / 3; label: modelData
                    enabled: index === 0 ? pane.ready : pane.usable && (index === 2 || pane.chosen !== null)
                    opacity: enabled ? 1 : 0.45
                    ink: index === 2 ? theme.danger : theme.ink
                    onClicked: {
                        if (index === 2) pane.removeItem()
                        else edit.begin(index === 1)
                    }
                }
            }
        }
    }
    Popup {
        id: context
        width: 188; height: actions.height + 12; padding: 6; focus: true
        background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
        Column {
            id: actions
            Repeater {
                model: ["编辑路径", "下载", "上传文件…",
                        "新建文件夹…", "重命名…", "删除…", "修改权限…", "复制路径", "打开目录",
                        "在终端进入此目录…", "从当前终端获取目录…", "启用 Shell 目录通知…", "刷新"]
                Tool {
                    width: context.width - 12; height: 29; label: modelData
                    enabled: pane.ready && (index === 1 ? pane.entries.some(function(e) { return !e.folder }) :
                            index === 4 ? !!pane.chosen : index >= 5 && index <= 7 ? pane.usable :
                            index === 8 || index === 9 ? !!pane.chosen && pane.chosen.folder &&
                                (index === 8 || !pane.session.running) :
                            index === 10 || index === 11 ? !pane.session.running : true)
                    opacity: enabled ? 1 : 0.4
                    ink: index === 5 ? theme.danger : theme.ink
                    onClicked: {
                        context.close()
                        switch (index) {
                        case 0: pane.focusPath(); break
                        case 1: pane.transfer(false); break
                        case 2: pane.transfer(true); break
                        case 3: edit.begin(false); break
                        case 4: edit.begin(true); break
                        case 5: pane.removeItem(); break
                        case 6: modeBox.begin(); break
                        case 7: pane.copyPaths(); break
                        case 8: pane.session.fileAction({op: "open", name: pane.chosen.name}); break
                        case 9: pane.shellAction("enter"); break
                        case 10: pane.shellAction("pwd"); break
                        case 11: pane.shellAction("hook"); break
                        case 12: pane.session.fileAction({op: "list"}); break
                        }
                    }
                }
            }
        }
    }
    Popup {
        id: modeBox
        property string directory
        property var owner
        property var items: []
        function begin() {
            owner = pane.session
            directory = pane.info.path
            items = pane.entries.map(function(e) { return {name: e.name} })
            permission.text = pane.chosen && pane.chosen.folder ? "755" : "644"
            open()
            permission.input.forceActiveFocus()
            permission.input.selectAll()
        }
        width: pane.width; height: 168; y: theme.snap((pane.height - height) / 2); modal: true; focus: true
        background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
        Column {
            width: parent.width; spacing: 10
            Text {
                width: parent.width; textFormat: Text.PlainText; elide: Text.ElideMiddle; color: theme.ink
                text: pane.chosen ? pane.chosen.name + "  " + (pane.chosen.permissions || "") : "已选 " + modeBox.items.length + " 项"
            }
            ConnectionField {
                id: permission; width: parent.width; label: "权限（3 或 4 位八进制数）"
                input.maximumLength: 4
                input.validator: RegExpValidator { regExp: /[0-7]{3,4}/ }
                input.onAccepted: if (applyMode.enabled) applyMode.clicked()
            }
            Row {
                Tool { width: (modeBox.width - 24) / 2; label: "取消"; onClicked: modeBox.close() }
                Tool {
                    id: applyMode; width: (modeBox.width - 24) / 2; label: "修改权限"; primary: enabled
                    enabled: pane.usable && permission.input.acceptableInput && modeBox.owner === pane.session &&
                             modeBox.directory === pane.info.path
                    onClicked: {
                        pane.session.fileAction({op: "chmod", path: modeBox.directory, items: modeBox.items, mode: permission.text})
                        modeBox.close()
                    }
                }
            }
        }
    }
    Popup {
        id: edit
        property string original
        property string directory
        function begin(rename) {
            directory = pane.info.path
            original = rename ? pane.chosen.name : ""
            field.text = original
            open()
            field.input.forceActiveFocus()
            field.input.selectAll()
        }
        width: pane.width; height: 132; y: theme.snap((parent.height - height) / 2); modal: true; focus: true
        background: RoundedBox { radius: theme.cardRadius; color: theme.panel; borderWidth: theme.hairline; borderColor: theme.border }
        ConnectionField {
            id: field; width: parent.width; label: edit.original ? "重命名" : "新建目录"
            input.maximumLength: 255
            input.onAccepted: if (submit.enabled) submit.clicked()
        }
        Row {
            y: 68
            Tool { width: (edit.width - 24) / 2; label: "取消"; onClicked: edit.close() }
            Tool {
                id: submit; width: (edit.width - 24) / 2; label: "确定"; primary: enabled
                enabled: pane.ready && field.text.trim().length && edit.directory === pane.info.path
                onClicked: {
                    pane.session.fileAction({op: edit.original ? "rename" : "mkdir", name: edit.original,
                                             path: edit.directory, target: field.text})
                    edit.close()
                }
            }
        }
    }
}
