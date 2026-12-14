import QtQuick 2.15
import SerialCtl 1.0
import QtQuick.Controls 2.15

Item {
    id: pane
    property bool transfers
    readonly property var session: root.terminalSession
    readonly property var info: session.sftp
    readonly property bool online: session.ssh && session.connected
    readonly property bool ready: online && !info.busy && info.loaded === true
    property var selected: []
    property int anchorIndex: -1
    property int dropIndex: -1
    readonly property var entries: {
        const rows = session.files
        return selected.map(function(i) { return rows[i] }).filter(function(e) { return !!e })
    }
    readonly property var chosen: entries.length === 1 ? entries[0] : null
    readonly property bool usable: ready && entries.length > 0
    ListModel { id: tasks }
    onInfoChanged: {
        const rows = info.tasks || []
        if (tasks.count > rows.length) tasks.remove(rows.length, tasks.count - rows.length)
        for (let i = 0; i < rows.length; ++i) {
            if (i === tasks.count) tasks.append(rows[i])
            else tasks.set(i, rows[i])
        }
    }
    function focusList() { (transfers ? queue : files).forceActiveFocus() }
    function handleKey(event) {
        const action=terminalKeys.scopedAction(event.key,event.modifiers,TerminalShortcuts.Sftp)
        if (action===TerminalShortcuts.Native) return false
        event.accepted=true
        if (!event.isAutoRepeat && ready) {
            if (action===TerminalShortcuts.SftpPath) pathEditor.begin()
            if (action===TerminalShortcuts.SftpDelete && !transfers && usable) removeItem()
        }
        return true
    }
    function ensureListing() {
        if (visible && !transfers && online && !info.path) session.fileAction({op:"list"})
    }
    onVisibleChanged: Qt.callLater(ensureListing)
    onTransfersChanged: Qt.callLater(ensureListing)
    onOnlineChanged: Qt.callLater(ensureListing)
    onSessionChanged: {
        resetSelection()
        edit.close()
        pathEditor.close()
        Qt.callLater(ensureListing)
    }
    function resetSelection() {
        selected = []
        anchorIndex = -1
        dropIndex = -1
    }
    Connections {
        target: pane.session
        function onFilesChanged() { pane.resetSelection() }
    }
    function selectEntry(row, modifiers) {
        const all = session.files
        const ctrl = modifiers & Qt.ControlModifier
        const range = (modifiers & Qt.ShiftModifier) && anchorIndex >= 0
        const next = ctrl ? selected.slice() : []
        const start = range ? Math.min(anchorIndex,row) : row
        const end = range ? Math.max(anchorIndex,row) : row
        for (let i = start; i <= end; ++i) {
            if (!all[i].safe) continue
            const pos = next.indexOf(i)
            if (pos < 0) next.push(i)
            else if (!range) next.splice(pos,1)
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
        owner.fileAction({op:upload ? "uploads" : "downloads", path:path, folder:folder || "", items:items})
    }
    function removeItem() {
        const owner = session, path = info.path
        const items = entries.map(function(e) { return {name:e.name} })
        const detail = items.slice(0,8).map(function(e) { return e.name }).join("\n")
        if (sftpDialogs.confirm("从服务器删除选中的 " + items.length + " 项？",
                owner.address + "\n" + path + "\n" + detail + (items.length > 8 ? "\n…" : ""))
                && owner === session && ready && info.path === path)
            owner.fileAction({op:"remove", path:path, items:items})
    }
    function sizeText(n) {
        if (n < 1024) return n + " B"
        if (n < 1048576) return (n / 1024).toFixed(1) + " KB"
        return (n / 1048576).toFixed(1) + " MB"
    }
    Text {
        anchors.centerIn: parent
        visible: !online
        text: "请先连接 SSH 会话"
        color: theme.muted
    }
    Item {
        anchors.fill: parent
        visible: online && !transfers
        Text {
            x: 6; width: parent.width - 106; height: 32
            text: pane.info.path || "."
            MouseArea {
                anchors.fill: parent
                enabled: pane.ready
                cursorShape: Qt.PointingHandCursor
                onClicked: pathEditor.begin()
            }
            textFormat: Text.PlainText
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideLeft
            color: theme.ink
        }
        Tool {
            anchors.right: parent.right
            width: 96
            primary: pane.info.follow === true
            enabled: pane.ready
            label: primary ? "跟随终端" : "手动浏览"
            hint: "切换终端目录跟随"
            onClicked: pane.session.fileAction({op:"follow",enabled:!pane.info.follow})
        }
        Row {
            y: 36
            Repeater {
                model: ["上级","刷新","上传","下载"]
                Tool {
                    width: pane.width / 4
                    label: modelData
                    enabled: index === 1 ? !pane.info.busy : index === 3 ?
                             pane.usable && pane.entries.every(function(e) { return !e.folder }) : pane.ready
                    opacity: enabled ? 1 : 0.45
                    onClicked: {
                        if (index < 2) pane.session.fileAction({op:index ? "list" : "up"})
                        else pane.transfer(index === 2)
                    }
                }
            }
        }
        Row {
            y: 74
            Repeater {
                model: ["名称", "大小", "修改时间"]
                Tool {
                    width: pane.width * [0.43,0.24,0.33][index]
                    label: modelData
                    enabled: pane.ready
                    onClicked: pane.session.fileAction({op:"sort",number:index})
                }
            }
        }
        ListView {
            id: files
            y: 110; width: parent.width; height: parent.height - y - 90
            clip: true
            currentIndex: -1
            Keys.onPressed: {
                if (pane.handleKey(event)) return
                if (event.matches(StandardKey.SelectAll)) {
                    const next = []
                    pane.session.files.forEach(function(e,i) { if (e.safe) next.push(i) })
                    pane.selected = next
                    event.accepted = true
                } else if (event.key === Qt.Key_Escape) {
                    pane.resetSelection()
                    event.accepted = true
                }
            }
            model: pane.session.files
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                property var entry: modelData
                width: files.width; height: 34; radius: 7
                readonly property bool highlighted: pane.dropIndex === index || pane.selected.indexOf(index) !== -1
                color: highlighted ? theme.accent : hover.containsMouse ? theme.raised : "transparent"
                property color ink: highlighted ? "white" : theme.ink
                opacity: entry.safe ? 1 : 0.5
                Text {
                    x: 5; width: parent.width * 0.43 - 8; anchors.verticalCenter: parent.verticalCenter
                    text: entry.name + (entry.folder ? "/" : "")
                    textFormat: Text.PlainText; elide: Text.ElideMiddle; color: parent.ink
                    font.bold: entry.folder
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
                    onClicked: pane.selectEntry(index, mouse.modifiers)
                    onDoubleClicked: {
                        pane.selectEntry(index, 0)
                        if (!pane.ready || !entry.safe) return
                        if (entry.folder) pane.session.fileAction({op:"open",name:entry.name})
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
            x: files.x; y: files.y; width: files.width; height: files.height
            function locate(drag) {
                const row = files.indexAt(drag.x + files.contentX,drag.y + files.contentY)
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
                        pane.transfer(true,urls,folder)
                })
            }
            Rectangle {
                anchors.fill: parent; visible: dropZone.containsDrag
                color: "transparent"; border.color: theme.accent; border.width: 2; radius: 8
            }
        }
        Row {
            y: parent.height - 88
            Repeater {
                model: ["新建目录","重命名","删除"]
                Tool {
                    width: pane.width / 3; label: modelData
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
        id: pathEditor
        property string original
        property var owner
        function begin() {
            original=pane.info.path
            owner=pane.session
            destination.text=original
            open()
            destination.input.forceActiveFocus()
            destination.input.selectAll()
        }
        onClosed: if (pane.visible) pane.focusList()
        width: pane.width; height: 132; y: (parent.height-height)/2; modal: true; focus: true
        background: Rectangle { radius: 10; color: theme.panel; border.color: theme.border }
        ConnectionField {
            id: destination; width: parent.width; label: "绝对路径或 ~/ 路径"
            input.maximumLength: 4096
            input.onAccepted: if (navigate.enabled) navigate.clicked()
        }
        Row {
            y: 68
            Tool { width: (pathEditor.width-24)/2; label: "取消"; onClicked: pathEditor.close() }
            Tool {
                id: navigate; width: (pathEditor.width-24)/2; label: "打开"; primary: enabled
                enabled: pane.ready && pane.session===pathEditor.owner && pane.info.path===pathEditor.original &&
                         (destination.text.startsWith("/") || destination.text==="~" || destination.text.startsWith("~/"))
                onClicked: {
                    pane.session.fileAction({op:"navigate",path:pathEditor.original,target:destination.text})
                    pathEditor.close()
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
        width: pane.width; height: 132; y: (parent.height-height)/2; modal: true; focus: true
        background: Rectangle { radius: 10; color: theme.panel; border.color: theme.border }
        ConnectionField {
            id: field; width: parent.width; label: edit.original ? "重命名" : "新建目录"
            input.maximumLength: 255
            input.onAccepted: if (submit.enabled) submit.clicked()
        }
        Row {
            y: 68
            Tool { width: (edit.width-24)/2; label: "取消"; onClicked: edit.close() }
            Tool {
                id: submit; width: (edit.width-24)/2; label: "确定"; primary: enabled
                enabled: pane.ready && field.text.trim().length && edit.directory === pane.info.path
                onClicked: {
                    pane.session.fileAction({op:edit.original ? "rename" : "mkdir", name:edit.original,
                                             path:edit.directory, target:field.text})
                    edit.close()
                }
            }
        }
    }
    Item {
        anchors.fill: parent
        visible: online && transfers
        Text {
            x: 6; y: 7; width: parent.width-72; elide: Text.ElideMiddle
            color: theme.ink; textFormat: Text.PlainText; text: pane.session.address
        }
        Tool {
            anchors.right: parent.right; width: 62; label: "清理"
            hint: "清理已结束记录"
            onClicked: pane.session.fileAction({op:"clear"})
        }
        ListView {
            id: queue
            Keys.onPressed: pane.handleKey(event)
            y: 42; height: parent.height - y - 52; width: parent.width; clip: true
            model: tasks
            ScrollBar.vertical: ScrollBar {}
            Text {
                anchors.centerIn: parent
                visible: !queue.count; text: "暂无传输任务"; color: theme.muted
            }
            delegate: Item {
                width: queue.width; height: 86
                Text {
                    x: 4; y: 4; width: parent.width-68; color: theme.ink; elide: Text.ElideMiddle
                    textFormat: Text.PlainText; text: (model.upload ? "上传  " : "下载  ") + model.name
                }
                Tool {
                    anchors.right: parent.right; width: 58
                    visible: model.state < 2 || (model.state > 2 && !model.replace)
                    label: model.state < 2 ? "取消" : "重试"
                    onClicked: pane.session.fileAction({op:model.state < 2 ? "cancel":"retry",number:model.number})
                }
                Rectangle {
                    y: 36; width: parent.width; height: 4; radius: 2; color: theme.raised
                    Rectangle {
                        id: bar
                        readonly property bool waiting: model.state === 1 && model.percent <= 0
                        width: parent.width * (waiting ? 0.22 : Math.max(0,Math.min(100,model.percent))/100)
                        SequentialAnimation on x {
                            running: bar.visible && bar.waiting
                            loops: Animation.Infinite
                            NumberAnimation { to: queue.width * 0.78; duration: 850; easing.type: Easing.InOutQuad }
                            NumberAnimation { to: 0; duration: 850; easing.type: Easing.InOutQuad }
                            onStopped: bar.x = 0
                        }
                        height: 4; radius: 2; color: theme.accent
                    }
                }
                Text {
                    y: 46; x: 4; width: parent.width - 8; elide: Text.ElideRight
                    font.pixelSize: 13; textFormat: Text.PlainText
                    color: model.state === 3 ? theme.danger : theme.muted
                    text: model.error || (["等待中","传输中","已完成","失败","已取消"][model.state] +
                        "  " + (model.state === 1 && !model.bytes ? pane.sizeText(model.total) :
                                pane.sizeText(model.bytes) + " / " + pane.sizeText(model.total)) +
                        (model.state === 1 && model.speed > 0 ? "  " + pane.sizeText(model.speed) + "/s" : ""))
                }
            }
        }
    }
    Text {
        visible: pane.online
        y: parent.height - 48; width: parent.width; height: 48
        text: dropZone.containsDrag ? "上传到 " + (pane.dropIndex < 0 ? pane.info.path : pane.session.files[pane.dropIndex].name) :
              pane.info.error || (pane.info.busy ? "正在更新目录…" :
              pane.info.active && !pane.transfers ? "文件传输中 · 在传输页查看进度" :
              pane.transfers ? "" : pane.selected.length ? "已选 " + pane.selected.length + " 项" : (files.count + " 个项目"))
        wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight
        textFormat: Text.PlainText; font.pixelSize: 13
        color: pane.info.error ? theme.danger : theme.muted
    }
}
