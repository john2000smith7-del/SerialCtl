import QtQuick 2.15
import QtQuick.Controls 2.15
import SerialCtl 1.0

Item {
    id: pane
    clip: true
    readonly property var transfers: tftp.progress.transfers || []
    readonly property var files: tftp.directory.files || []
    readonly property int minFileBoxHeight: 38
    readonly property int minimumHeight: topFields.implicitHeight + 6 + minFileBoxHeight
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
        y: topFields.height + 6
        width: parent.width
        height: Math.max(pane.minFileBoxHeight, Math.floor(parent.height - y))
        radius: theme.cardRadius
        color: theme.field
        borderWidth: theme.hairline
        borderColor: theme.border
        clip: true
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
        ListView {
            id: fileList
            anchors.fill: parent
            anchors.margins: 4
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: pane.files
            ScrollBar.vertical: AppScrollBar { id: listBar }
            delegate: Rectangle {
                width: fileList.width - (listBar.shown ? 12 : 0)
                height: 28
                radius: theme.itemRadius
                color: rowArea.containsMouse ? theme.raised : "transparent"
                Row {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 6
                    Text {
                        width: Math.max(60, parent.width - sizeText.width - 6)
                        height: parent.height
                        verticalAlignment: Text.AlignVCenter
                        color: theme.ink
                        font.pixelSize: 13
                        textFormat: Text.PlainText
                        elide: Text.ElideMiddle
                        text: modelData.name
                    }
                    Text {
                        id: sizeText
                        width: Math.min(82, implicitWidth)
                        height: parent.height
                        verticalAlignment: Text.AlignVCenter
                        color: theme.muted
                        font.pixelSize: 12
                        horizontalAlignment: Text.AlignRight
                        text: modelData.size + " B"
                        elide: Text.ElideRight
                    }
                }
                MouseArea { id: rowArea; anchors.fill: parent; hoverEnabled: true }
            }
        }
    }
}
