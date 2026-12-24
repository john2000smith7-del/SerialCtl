import QtQuick 2.15

Row {
    id: settings
    property var channel: null
    property bool serialMode: false
    property alias encoding: codec.index
    property alias ending: newline.index
    property alias echo: local.selected
    readonly property bool cmd: !!channel && channel.cmd
    readonly property bool serial: serialMode || (!!channel && channel.serial)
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
        width: 120
        label: "收发编码"
        model: settings.cmd ? ["UTF-8","GBK","GB2312","自动 (CMD)"]
             : settings.serial ? ["UTF-8","GBK","GB2312", settings.channel && settings.channel.encoding === 3 ? (settings.channel.detectedEncoding === 1 ? "自动 (GBK)" : "自动 (UTF-8)") : "自动"]
             : ["UTF-8","GBK","GB2312"]
        input.onActivated: settings.apply()
    }
    ConnectionChoice {
        id: newline
        width: 118
        label: "Enter 换行"
        model: ["CR","LF","CRLF","不追加换行"]
        enabled: !settings.cmd && !(settings.channel && settings.channel.ssh)
        opacity: enabled ? 1 : 0.6
        input.onActivated: settings.apply()
    }
    Tool {
        id: local
        y: 24
        height: 28
        label: (selected ? "✓ " : "") + "本地回显"
        hint: "在屏幕上显示发送的文本，包括手动输入的密码"
        enabled: !settings.cmd
        opacity: enabled ? 1 : 0.5
        onClicked: { selected = !selected; settings.apply() }
    }
}
