import QtQuick 2.15
import QtQuick.Controls 2.15

Flickable {
    id: pane
    clip: true
    readonly property var transfers: tftp.progress.transfers || []
    readonly property var files: tftp.directory.files || []
    Timer {
        id: inspect; interval: 450
        onTriggered: if (!tftp.busy) tftp.inspect(folder.text)
    }
    contentHeight: form.implicitHeight
    boundsBehavior: Flickable.StopAtBounds
    ScrollBar.vertical: ScrollBar {}
    Column {
        id: form
        width: pane.width
        spacing: 8
        Row {
            width: parent.width
            spacing: 6
            enabled: !tftp.busy
            ConnectionField {
                id: folder
                width: parent.width - 34
                label: "下载目录"
                onTextChanged: {
                    tftp.inspect("")
                    inspect.restart()
                }
                input.placeholderText: "选择专用目录"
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
            spacing: 8
            enabled: !tftp.busy
            ConnectionChoice {
                id: ip
                width: parent.width - 88
                label: "本机 IPv4"
                model: ["127.0.0.1"]
                input.editable: true
                input.inputMethodHints: Qt.ImhFormattedNumbersOnly
                onAboutToOpen: {
                    const typed = input.editText
                    model = tftp.interfaces()
                    index = model.indexOf(typed)
                    input.editText = typed
                }
            }
            ConnectionField {
                id: port
                width: 80
                label: "UDP 端口"
                text: "69"
                input.validator: IntValidator { bottom: 1; top: 65535 }
                input.leftPadding: 8
            }
        }
        Tool {
            width: parent.width
            enabled: !tftp.busy || tftp.listening
            primary: !tftp.busy
            selected: tftp.listening
            ink: theme.danger
            label: tftp.busy ? "停止服务" : "启动只读服务"
            onClicked: {
                if (tftp.listening) tftp.stop()
                else if (ip.input.editText.trim()==="127.0.0.1" || sftpDialogs.confirm("启动只读 TFTP？", "TFTP 无认证，请确认网卡和下载目录仅用于可信网络。"))
                    tftp.start(folder.text, ip.input.editText, Number(port.text))
            }
        }
        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            color: tftp.listening ? theme.accent : theme.muted
            text: tftp.status || "服务未启动"
        }
        Column {
            width: parent.width; spacing: 6; visible: tftp.listening
            Text {
                width: parent.width; color: theme.ink
                text: tftp.progress.unknown ? "传输状态未知" : !tftp.progress.transfers ? "正在读取进度…" :
                      pane.transfers.length ? pane.transfers.length+" 个传输进行中" : "等待下载"
            }
            Repeater {
                model: pane.transfers
                Column {
                    width: form.width; spacing: 4
                    Text {
                        width: parent.width; color: theme.ink; elide: Text.ElideMiddle
                        textFormat: Text.PlainText; text: modelData.name || "下载中"
                    }
                    Rectangle {
                        width: parent.width; height: 6; radius: 3; color: theme.border
                        Rectangle {
                            width: modelData.total ? parent.width*Math.min(1,modelData.sent/modelData.total) : 0
                            height: 6; radius: 3; color: theme.accent
                        }
                    }
                    Text { color: theme.muted; text: modelData.sent+" / "+(modelData.total || "—")+" 字节" }
                }
            }
        }
        Row {
            width: parent.width
            Text {
                width: parent.width-32; height: 32; verticalAlignment: Text.AlignVCenter
                color: theme.ink; font.bold: true
                text: tftp.directory.loading ? "正在读取目录…" : "目录文件"+(tftp.directory.count!==undefined ? " · "+tftp.directory.count : "")
            }
            Tool {
                glyph: 14; hint: "刷新目录文件列表"; enabled: !!folder.text && !tftp.directory.loading
                onClicked: tftp.inspect(folder.text)
            }
        }
        Text {
            width: parent.width; color: tftp.directory.error ? theme.danger : theme.muted
            wrapMode: Text.Wrap; textFormat: Text.PlainText; visible: !!text.length
            text: tftp.directory.error || (tftp.directory.count>500 ? "仅预览前 500 项，下载范围仍为所选目录。" :
                  tftp.directory.count===0 ? "目录中没有普通文件" : "")
        }
        ListView {
            width: parent.width; height: Math.min(180,count*30); clip: true
            model: pane.files
            ScrollBar.vertical: ScrollBar {}
            delegate: Row {
                width: form.width-10; height: 30; spacing: 6
                Text { width: parent.width-118; color: theme.ink; textFormat: Text.PlainText
                    elide: Text.ElideMiddle; text: modelData.name }
                Text { width: 112; color: theme.muted; horizontalAlignment: Text.AlignRight
                    text: modelData.size+" B"; elide: Text.ElideRight }
            }
        }
    }
}
