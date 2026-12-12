import QtQuick 2.15

Row {
    id: settings
    property var channel: null
    property alias encoding: codec.index
    property alias ending: newline.index
    property alias echo: local.selected
    readonly property bool cmd: !!channel && channel.cmd
    spacing: 8
    enabled: !channel || !channel.running
    opacity: enabled ? 1 : 0.5
    function refresh() {
        if (!channel) return
        encoding = channel.encoding
        ending = channel.ending
        echo = channel.localEcho
    }
    function apply() {
        if (channel && !channel.setTextOptions(encoding, ending, echo)) refresh()
    }
    ConnectionChoice {
        id: codec
        width: 130
        label: "收发编码"
        model: settings.cmd ? ["UTF-8","GBK","GB2312","自动 (CMD)"] : ["UTF-8","GBK","GB2312"]
        input.onActivated: settings.apply()
    }
    ConnectionChoice {
        id: newline
        width: 125
        label: "Enter 换行"
        model: ["CR","LF","CRLF","不追加换行"]
        enabled: !settings.cmd && !(settings.channel && settings.channel.ssh)
        opacity: enabled ? 1 : 0.6
        input.onActivated: settings.apply()
    }
    Tool {
        id: local
        y: 21
        width: 104
        label: (selected ? "✓ " : "") + "本地回显"
        hint: "在屏幕上显示发送的文本，包括手动输入的密码"
        enabled: !settings.cmd
        opacity: enabled ? 1 : 0.5
        onClicked: { selected = !selected; settings.apply() }
    }
}
