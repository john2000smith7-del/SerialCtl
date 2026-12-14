import QtQuick 2.15
import QtQuick.Controls 2.15

Flickable {
    id: pane
    clip: true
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
                width: parent.width - 88
                label: "本机 IPv4"
                text: "127.0.0.1"
                input.leftPadding: 8
                input.rightPadding: 4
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
    }
}
