import QtQuick 2.15
import QtQuick.Controls 2.15

Popup {
    id: dialog
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: 488; height: Math.min(parent.height - 16, form.implicitHeight+46)
    modal: true; focus: true; padding: 22
    property bool forBuild: false
    property var assistantChat
    readonly property bool gateway: mode.index === 0
    readonly property bool ssh: mode.index === 1
    background: Rectangle { radius: 12; color: theme.panel; border.color: theme.border }
    onOpened: {
        var p = assistantChat.profile
        mode.index = forBuild ? 1 : p.mode === undefined ? 0 : p.mode
        provider.index = p.provider || 0
        url.text = p.url || ""
        modelName.text = p.model || ""
        host.text = p.host || ""
        user.text = p.user || ""
        port.text = String(p.port || 22)
        path.text = p.cwd || ""
        if (gateway) url.input.forceActiveFocus()
        else if (ssh) host.input.forceActiveFocus()
        else path.input.forceActiveFocus()
    }
    onClosed: { secret.text = ""; forBuild=false }
    function connectNow() {
        if (!connectButton.enabled) return
        var profile = {mode: mode.index, provider: provider.index, cwd: gateway ? "" : path.text.trim(),
                       url: url.text.trim(), model: gateway ? modelName.text.trim() : "",
                       host: host.text.trim(), user: user.text.trim(), port: Number(port.text)}
        assistantChat.open(profile,secret.text)
        secret.text = ""
        close()
    }
    Column {
        id: form
        width: parent.width; spacing: 12
        Text { text: "连接 AI"; color: theme.ink; font.pixelSize: 20; font.bold: true }
        Row {
            spacing: 12
            ConnectionChoice {
                id: mode; enabled: !dialog.forBuild; label: "连接方式"; width: 216
                model: ["API 网关","远程 SSH","本地 CLI"]
                input.onActivated: { secret.text = ""; path.text = "" }
            }
            ConnectionChoice {
                id: provider; label: "服务"; width: 216; visible: !dialog.gateway
                model: ["Codex","Antigravity"]
            }
        }
        ConnectionField {
            id: url; width: parent.width; visible: dialog.gateway
            label: "网关地址"; input.placeholderText: "https://…/v1"
        }
        ConnectionField {
            id: modelName; width: parent.width; visible: dialog.gateway
            label: "默认模型"; input.placeholderText: "留空时使用网关返回的首个模型"
        }
        Row {
            spacing: 12; visible: dialog.ssh
            ConnectionField { id: host; width: 326; label: "服务器" }
            ConnectionField { id: port; width: 106; label: "端口"; input.validator: IntValidator { bottom: 1; top: 65535 } }
        }
        ConnectionField { id: user; width: parent.width; visible: dialog.ssh; label: "用户名" }
        ConnectionField {
            id: path; width: parent.width; visible: !dialog.gateway; label: "工作目录"
            input.placeholderText: dialog.ssh ? "/home/linux/workspace" : "本地目录"
        }
        ConnectionField {
            id: secret; width: parent.width; visible: dialog.gateway || dialog.ssh
            label: dialog.gateway ? "API 密钥" : "SSH 密码"
            input.echoMode: TextInput.Password
            input.onAccepted: dialog.connectNow()
        }
        Text {
            width: parent.width; wrapMode: Text.Wrap; color: theme.muted; font.pixelSize: 13
            text: dialog.gateway ? "消息会提交到指定网关。密钥仅用于本次连接。" :
                  "服务可使用当前账号的权限读写文件并执行命令，请核对工作目录。"
        }
        Row {
            spacing: 12
            Tool { width: 216; label: "取消"; selected: true; onClicked: dialog.close() }
            Tool {
                id: connectButton
                width: 216; label: "连接"; primary: enabled
                enabled: !assistantChat.active && (dialog.gateway ? !!url.text.trim() && !!secret.text :
                         dialog.ssh ? !!host.text.trim() && !!user.text.trim() && port.input.acceptableInput && !!secret.text :
                         !!path.text.trim())
                onClicked: dialog.connectNow()
            }
        }
    }
}
