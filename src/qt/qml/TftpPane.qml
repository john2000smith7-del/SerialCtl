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
        spacing: 16
        topPadding: 12
        Text { text: "TFTP 下载服务"; color: theme.ink; font.bold: true; font.pixelSize: 16 }
        Text {
            width: parent.width
            color: theme.muted
            wrapMode: Text.Wrap
            text: "仅允许下载，禁止上传和覆盖。切换页面或收起侧栏后，服务仍会运行。"
        }
        Row {
            width: parent.width
            spacing: 6
            enabled: !tftp.busy
            ConnectionField {
                id: folder
                width: parent.width - 68
                label: "下载目录"
                onTextChanged: {
                    tftp.inspect("")
                    inspect.restart()
                }
                input.placeholderText: "选择专用目录"
            }
            Tool {
                y: 22; width: 62; selected: true; label: "浏览"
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
            ConnectionField {
                id: ip
                width: parent.width - 124
                label: "本机 IPv4"
                text: "127.0.0.1"
                input.leftPadding: 8
                input.rightPadding: 4
            }
            Tool {
                width: 28; y: 22; label: "▾"; hint: "选择本机 IPv4"; selected: true
                onClicked: {
                    choices.model=tftp.interfaces()
                    interfaces.open()
                }
                Popup {
                    id: interfaces; x: -128; y: parent.height; width: 184
                    height: Math.min(198,choices.contentHeight+12); padding: 6; modal: true; focus: true
                    background: Rectangle { color: theme.panel; radius: 9; border.color: theme.border }
                    ListView {
                        id: choices; anchors.fill: parent; clip: true
                        ScrollBar.vertical: ScrollBar {}
                        delegate: Tool {
                            width: choices.width; label: modelData; selected: ip.text===modelData
                            onClicked: { ip.text=modelData; interfaces.close() }
                        }
                    }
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
        Text {
            width: parent.width
            color: theme.muted
            wrapMode: Text.Wrap
            text: "127.0.0.1 仅供本机测试。连接板卡时填写对应网卡地址。TFTP 无认证，请仅在可信网络共享所需文件。"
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
                else tftp.start(folder.text, ip.text, Number(port.text))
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
                width: parent.width-62; height: 32; verticalAlignment: Text.AlignVCenter
                color: theme.ink; font.bold: true
                text: tftp.directory.loading ? "正在读取目录…" : "目录文件"+(tftp.directory.count!==undefined ? " · "+tftp.directory.count : "")
            }
            Tool {
                width: 62; selected: true; label: "刷新"; enabled: !!folder.text && !tftp.directory.loading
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
