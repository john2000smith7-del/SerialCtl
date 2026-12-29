import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: pane
    clip: true
    readonly property var transfers: tftp.progress.transfers || []
    readonly property var rawFiles: tftp.directory.files || []
    property int sortColumn: 0
    property bool ascending: true
    property string selectedName: ""
    readonly property var files: {
        const list = rawFiles.slice()
        const col = sortColumn
        const asc = ascending ? 1 : -1
        list.sort(function(a, b) {
            let cmp = 0
            if (col === 1) {
                cmp = (Number(a.size || 0) - Number(b.size || 0))
            } else if (col === 2) {
                const ma = String(a.modified || "")
                const mb = String(b.modified || "")
                cmp = ma < mb ? -1 : ma > mb ? 1 : 0
            }
            if (cmp === 0) {
                const na = String(a.name || "").toLowerCase()
                const nb = String(b.name || "").toLowerCase()
                cmp = na < nb ? -1 : na > nb ? 1 : 0
            }
            return cmp * asc
        })
        return list
    }
    readonly property int minFileBoxHeight: 120
    readonly property int minimumHeight: topFields.implicitHeight + 6 + minFileBoxHeight
    function sizeText(n) {
        const v = Number(n || 0)
        if (v < 1024) return v + " B"
        if (v < 1048576) return (v / 1024).toFixed(1) + " KB"
        return (v / 1048576).toFixed(1) + " MB"
    }
    function toggleSort(column) {
        if (sortColumn === column) ascending = !ascending
        else { sortColumn = column; ascending = true }
    }
    onRawFilesChanged: {
        if (selectedName && !rawFiles.some(function(item) { return item.name === selectedName }))
            selectedName = ""
    }
    Timer {
        id: inspect; interval: 450
        onTriggered: if (!tftp.busy) tftp.inspect(folder.text)
    }
    Connections {
        target: tftp
        function onChanged() {
            if (tftp.error) statusPopup.show(tftp.error)
        }
    }
    Column {
        id: topFields
        width: parent.width
        spacing: theme.rowGap
        Row {
            width: parent.width
            spacing: theme.rowGap
            enabled: !tftp.busy
            ConnectionField {
                id: folder
                width: parent.width - 36
                label: "工作目录"
                elideMiddle: true
                onTextChanged: {
                    tftp.inspect("")
                    inspect.restart()
                }
                input.placeholderText: "选择专用目录"
                AppToolTip { visible: folder.input.hovered && !folder.input.activeFocus && !!folder.text; text: folder.text }
            }
            Tool {
                y: 24; width: 28; height: 28; glyph: 16; hint: "选择本地 TFTP 目录"
                onClicked: {
                    var path = tftp.browse()
                    if (path.length) folder.text = path
                }
            }
        }
        Row {
            width: parent.width
            spacing: theme.rowGap
            enabled: !tftp.busy
            ConnectionChoice {
                id: ip
                width: parent.width - 88
                label: "本机 IPv4"
                model: tftp.interfaces()
                index: 0
                Component.onCompleted: {
                    const list = tftp.interfaces()
                    model = list
                    index = 0
                }
                onAboutToOpen: {
                    const current = input.currentText
                    const list = tftp.interfaces()
                    model = list
                    const found = list.indexOf(current)
                    index = found >= 0 ? found : 0
                }
            }
            ConnectionField {
                id: port
                width: 80
                label: "UDP 端口"
                text: "69"
                input.validator: IntValidator { bottom: 1; top: 65535 }
            }
        }
        Tool {
            width: parent.width
            height: 32
            enabled: !tftp.busy || tftp.listening
            primary: !tftp.busy
            selected: tftp.listening
            ink: theme.danger
            label: tftp.busy ? "停止服务" : "启动服务"
            onClicked: {
                if (tftp.listening) tftp.stop()
                else tftp.start(folder.text, ip.input.currentText, Number(port.text))
            }
        }
        Column {
            width: parent.width; spacing: 6
            visible: tftp.listening && (tftp.progress.unknown || pane.transfers.length > 0)
            Text {
                width: parent.width; color: theme.muted; font.pixelSize: 13
                visible: !!tftp.progress.unknown
                text: "传输状态未知"
            }
            Repeater {
                model: pane.transfers
                Column {
                    width: topFields.width; spacing: 4
                    Text {
                        width: parent.width; color: theme.ink; elide: Text.ElideMiddle
                        textFormat: Text.PlainText; text: modelData.name || "传输中"
                    }
                    Rectangle {
                        width: parent.width; height: 4; radius: 2; color: theme.border
                        Rectangle {
                            width: modelData.total ? parent.width*Math.min(1,modelData.sent/modelData.total) : 0
                            height: 4; radius: 2; color: theme.accent
                        }
                    }
                    Text { color: theme.muted; font.pixelSize: 12; text: modelData.sent+" / "+(modelData.total || "—")+" 字节" }
                }
            }
        }
        Row {
            width: parent.width
            spacing: theme.rowGap
            Text {
                width: parent.width - 36; height: 24; verticalAlignment: Text.AlignVCenter
                color: theme.ink; font.weight: theme.titleWeight; font.pixelSize: 13
                text: tftp.directory.loading ? "正在读取目录…" : "目录文件"+(tftp.directory.count!==undefined ? " · "+tftp.directory.count : "")
            }
            Tool {
                width: 28; height: 24
                glyph: 32; hint: "刷新目录文件列表"; enabled: !!folder.text && !tftp.directory.loading
                onClicked: tftp.inspect(folder.text)
            }
        }
    }
    RoundedBox {
        id: fileBox
        y: topFields.height + 6
        width: parent.width
        height: Math.max(pane.minFileBoxHeight, Math.floor(parent.height - y))
        radius: theme.cardRadius
        color: theme.field
        borderWidth: theme.hairline
        borderColor: theme.border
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
            x: 4; y: 1; width: Math.max(0, parent.width - 8 - (listBar.shown ? 12 : 0)); height: 30
            Repeater {
                model: ["名称", "大小", "修改时间"]
                Tool {
                    width: parent.width * [0.43, 0.24, 0.33][index]; height: 30
                    clip: true
                    label: modelData + (pane.sortColumn === index ? (pane.ascending ? " ↑" : " ↓") : "")
                    hint: "按" + modelData + "排序"
                    enabled: pane.files.length > 0
                    onClicked: pane.toggleSort(index)
                }
            }
        }
        Rectangle {
            x: 1; y: 31; width: Math.max(0, parent.width - 2); height: theme.hairline
            color: theme.border
        }
        ListView {
            id: fileList
            x: 4; y: 33; width: Math.max(0, parent.width - 8); height: Math.max(0, parent.height - y - 4)
            clip: true
            currentIndex: -1
            boundsBehavior: Flickable.StopAtBounds
            Keys.onEscapePressed: pane.selectedName = ""
            model: pane.files
            ScrollBar.vertical: AppScrollBar { id: listBar }
            MouseArea {
                anchors.fill: parent
                z: -1
                onClicked: pane.selectedName = ""
            }
            delegate: Rectangle {
                property var entry: modelData
                width: Math.max(0, fileList.width - (listBar.shown ? 12 : 0))
                height: 32
                radius: theme.itemRadius
                readonly property bool highlighted: pane.selectedName === entry.name
                color: highlighted ? theme.accent : rowArea.containsMouse ? theme.raised : "transparent"
                property color ink: highlighted ? "white" : theme.ink
                Icon {
                    x: 5; width: 18; height: width; anchors.verticalCenter: parent.verticalCenter
                    glyph: 2
                    tint: parent.highlighted ? "white" : theme.muted
                }
                Text {
                    x: 28; width: Math.max(0, parent.width * 0.43 - x - 3); anchors.verticalCenter: parent.verticalCenter
                    text: entry.name || ""
                    textFormat: Text.PlainText; elide: Text.ElideMiddle
                    color: parent.highlighted ? "white" : (theme.dark ? "#b8b8c0" : "#555b62")
                }
                Text {
                    x: parent.width * 0.43; width: parent.width * 0.24; anchors.verticalCenter: parent.verticalCenter
                    text: pane.sizeText(entry.size)
                    horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
                    font.pixelSize: 12; color: parent.ink
                }
                Text {
                    x: parent.width * 0.67; width: parent.width * 0.33; anchors.verticalCenter: parent.verticalCenter
                    text: entry.modified || "—"
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
                    font.pixelSize: 12; color: parent.ink
                }
                MouseArea {
                    id: rowArea; anchors.fill: parent; hoverEnabled: true
                    onClicked: {
                        fileList.forceActiveFocus()
                        pane.selectedName = entry.name || ""
                    }
                }
                AppToolTip {
                    visible: rowArea.containsMouse && !!entry.name
                    delay: 550
                    text: entry.name + "\n大小：" + pane.sizeText(entry.size) + " (" + Number(entry.size || 0) + " B)" +
                          (entry.modified ? ("\n修改时间：" + entry.modified) : "")
                }
            }
            Text {
                anchors.centerIn: parent
                width: parent.width - 16
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
                font.pixelSize: 13
                color: tftp.directory.error ? theme.danger : theme.muted
                visible: pane.files.length === 0
                text: tftp.directory.error ? tftp.directory.error :
                      tftp.directory.loading ? "正在读取目录…" :
                      tftp.directory.count === 0 ? "目录中没有普通文件" : "未选择目录"
            }
        }
    }
}
