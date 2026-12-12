import QtQuick 2.15
import QtQuick.Controls 2.15

Item {
    id: pane
    property bool transfers
    readonly property var session: root.terminalSession
    readonly property var info: session.sftp
    readonly property bool online: session.ssh && session.connected
    readonly property bool ready: online && !info.busy && info.loaded === true
    readonly property var chosen: files.currentItem ? files.currentItem.entry : null
    readonly property bool usable: ready && chosen !== null && chosen.safe
    ListModel { id: tasks }
    onInfoChanged: {
        const rows = info.tasks || []
        if (tasks.count > rows.length) tasks.remove(rows.length, tasks.count - rows.length)
        for (let i = 0; i < rows.length; ++i) {
            if (i === tasks.count) tasks.append(rows[i])
            else tasks.set(i, rows[i])
        }
    }
    function ensureListing() {
        if (visible && !transfers && online && !info.path) session.fileAction({op:"list"})
    }
    onVisibleChanged: Qt.callLater(ensureListing)
    onTransfersChanged: Qt.callLater(ensureListing)
    onOnlineChanged: Qt.callLater(ensureListing)
    onSessionChanged: {
        files.currentIndex = -1
        edit.close()
        Qt.callLater(ensureListing)
    }
    function transfer(upload) {
        const owner = session, path = info.path
        const name = upload ? "" : chosen.name
        const choice = sftpDialogs.choose(upload, name)
        if (!choice.local || owner !== session || !ready || path !== info.path) return
        if (upload) {
            const exists = session.files.some(function(e) { return e.name === choice.name })
            if (exists && !sftpDialogs.confirm("覆盖远端同名文件？", owner.address + "\n" + path + "/" + choice.name)) return
            choice.replace = exists
        }
        if (owner !== session || !ready || path !== info.path) return
        owner.fileAction({op:upload ? "upload" : "download", path:path, local:choice.local,
                          name:name, replace:choice.replace})
    }
    function removeItem() {
        const owner = session, path = info.path, name = chosen.name
        if (sftpDialogs.confirm("从服务器删除以下项目？", owner.address + "\n" + path + "/" + name)
                && owner === session && ready && info.path === path)
            owner.fileAction({op:"delete", path:path, name:name})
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
            x: 6; width: parent.width - 12; height: 32
            text: pane.info.path || "."
            textFormat: Text.PlainText
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideLeft
            color: theme.ink
        }
        Row {
            y: 36
            Repeater {
                model: ["上级","刷新","上传","下载"]
                Tool {
                    width: pane.width / 4
                    label: modelData
                    enabled: index === 1 ? !pane.info.busy : index === 3 ?
                             pane.usable && !pane.chosen.folder : pane.ready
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
            model: pane.session.files
            ScrollBar.vertical: ScrollBar {}
            delegate: Rectangle {
                property var entry: modelData
                width: files.width; height: 34; radius: 7
                color: ListView.isCurrentItem ? theme.accent : hover.containsMouse ? theme.raised : "transparent"
                property color ink: ListView.isCurrentItem ? "white" : theme.ink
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
                    onClicked: files.currentIndex = index
                    onDoubleClicked: {
                        files.currentIndex = index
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
        Row {
            y: parent.height - 88
            Repeater {
                model: ["新建目录","重命名","删除"]
                Tool {
                    width: pane.width / 3; label: modelData
                    enabled: index === 0 ? pane.ready : pane.usable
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
        text: pane.info.error || (pane.info.busy ? "正在更新目录…" :
              pane.info.active && !pane.transfers ? "文件传输中 · 在传输页查看进度" :
              pane.transfers ? "" : (files.count + " 个项目"))
        wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight
        textFormat: Text.PlainText; font.pixelSize: 13
        color: pane.info.error ? theme.danger : theme.muted
    }
}
